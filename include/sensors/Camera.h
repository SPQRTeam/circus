#pragma once
#include <mujoco/mujoco.h>

#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <msgpack.hpp>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "MujocoContext.h"
#include "ipc/SharedMemoryWriter.h"
#include "sensors/Sensor.h"

namespace spqr {

// A robot camera: one offscreen render gives both the colour frame and the aligned depth frame, in
// the encodings of the real camera. Rendering needs a GL context, so it runs on the CameraRenderer
// thread; the simulation thread only copies the latest frames out.
class Camera : public Sensor {
    public:
        // Set (and notified) by the simulation thread when it wants new frames, cleared by the CameraRenderer
        // when it renders them: cameras are not rendered more often than frames are published.
        static inline std::atomic<bool> frameRequested{true};

        /**
         * @brief Binds the camera to the MuJoCo camera cameraName.
         * @param mujContext The MuJoCo model, data and render context.
         * @param cameraName Name of the camera in the model.
         * @param rgbEncoding Colour encoding (ROS): "rgb8", or "nv12" (YUV 4:2:0, BT.601 limited range).
         * @param depthEncoding Depth encoding (ROS): "16UC1" (millimetres) or "32FC1" (metres).
         * @throws std::runtime_error if the model has no such camera, or an encoding is not supported
         *         (nv12 needs an even width and height).
         */
        Camera(MujocoContext* mujContext, const std::string& cameraName, const std::string& rgbEncoding, const std::string& depthEncoding)
            : mujContext(mujContext), rgbEncoding(rgbEncoding), depthEncoding(depthEncoding) {
            cam.type = mjCAMERA_FIXED;
            cam.fixedcamid = mj_name2id(mujContext->model, mjOBJ_CAMERA, cameraName.c_str());
            if (cam.fixedcamid < 0)
                throw std::runtime_error("Camera not found: " + cameraName);
            w = mujContext->model->cam_resolution[2 * cam.fixedcamid + 0];
            h = mujContext->model->cam_resolution[2 * cam.fixedcamid + 1];
            const size_t pixels = static_cast<size_t>(w) * h;
            if (rgbEncoding == "rgb8")
                rgb.resize(pixels * 3);
            else if (rgbEncoding == "nv12" && w % 2 == 0 && h % 2 == 0)
                rgb.resize(pixels * 3 / 2);
            else
                throw std::runtime_error("Unsupported colour encoding for " + cameraName + ": " + rgbEncoding);
            if (depthEncoding != "16UC1" && depthEncoding != "32FC1")
                throw std::runtime_error("Unsupported depth encoding for " + cameraName + ": " + depthEncoding);
            if (mujContext->cameraDepth)
                depth.resize(pixels * (depthEncoding == "16UC1" ? sizeof(uint16_t) : sizeof(float)));
            raw.resize(kColourOffset + pixels * (depth.empty() ? 4 : 8));
            mjv_defaultScene(&scene);
            mjv_makeScene(mujContext->model, &scene, 1000);
        }

        ~Camera() override {
            mjv_freeScene(&scene);
        }

        Camera(const Camera&) = delete;
        Camera& operator=(const Camera&) = delete;

        /// Updates the scene with what the camera sees now. Needs the context's mutex.
        void look() {
            mjvOption opt = mujContext->opt;
            opt.geomgroup[4] = 0;  // robot number labels are for the 3D view only
            mjv_updateScene(mujContext->model, mujContext->data, &opt, nullptr, &cam, mjCAT_ALL, &scene);
            sceneTime = mujContext->data->time;
        }

        /**
         * @brief Renders offscreen what the last look() saw, and starts copying the frames from the GPU without waiting
         * for them: collect() does, so that the other cameras can be drawn meanwhile.
         * @param context The render context, current on the calling thread; its offscreen buffer must be at least
         *        as large as the camera resolution (see CameraRenderer).
         */
        void draw(mjrContext& context) {
            dropUnseen();
            const mjrRect viewport = {0, 0, w, h};
            mjr_setBuffer(mjFB_OFFSCREEN, &context);
            mjr_render(viewport, &scene, &context);

            if (!buffer.isCreated() && buffer.create() && buffer.bind())
                buffer.allocate(static_cast<int>(raw.size()));
            if (!buffer.bind())
                return;  // collect() reports it
            // With a pack buffer bound the pixels go there, and the pointers are offsets in it (not 0: no frame for MuJoCo).
            // RGBA and depth 0 far: the GPU's own formats, copied without the CPU.
            context.readPixelFormat = GL_RGBA;
            context.readDepthMap = mjDEPTH_ZEROFAR;
            mjr_readPixels(reinterpret_cast<unsigned char*>(kColourOffset),
                           depth.empty() ? nullptr : reinterpret_cast<float*>(kColourOffset + static_cast<size_t>(w) * h * 4), viewport, &context);
            buffer.release();
            QOpenGLContext::currentContext()->functions()->glFlush();  // the GPU starts now
        }

        /// Waits for the frames of the last draw() and stores them in their encodings, to be published.
        void collect() {
            const bool read = buffer.bind() && buffer.read(0, raw.data(), static_cast<int>(raw.size()));
            buffer.release();
            if (!read) {
                std::cerr << "[Camera] a frame could not be read from the GPU" << std::endl;
                return;
            }
            const uint8_t* rawColour = raw.data() + kColourOffset;
            const float* rawDepth = reinterpret_cast<const float*>(rawColour + static_cast<size_t>(w) * h * 4);

            // MuJoCo znear/zfar are fractions of the model extent
            const float extent = static_cast<float>(mujContext->model->stat.extent);
            const float znear = static_cast<float>(mujContext->model->vis.map.znear) * extent;
            const float zfar = static_cast<float>(mujContext->model->vis.map.zfar) * extent;

            std::lock_guard<std::mutex> lock(frameMutex);
            // OpenGL rows go bottom to top: row y of the image is row h - 1 - y of the buffers
            for (int y = 0; y < h; ++y) {
                const int src = (h - 1 - y) * w;
                if (!depth.empty()) {
                    for (int x = 0; x < w; ++x) {
                        const float metres = znear * zfar / (zfar - (1.f - rawDepth[src + x]) * (zfar - znear));
                        const size_t i = static_cast<size_t>(y) * w + x;
                        if (depthEncoding == "32FC1") {
                            std::memcpy(&depth[i * sizeof(float)], &metres, sizeof(float));
                        } else {  // millimetres, saturating at ~65 m
                            const uint16_t millimetres = static_cast<uint16_t>(std::clamp(metres * 1000.f, 0.f, 65535.f));
                            std::memcpy(&depth[i * sizeof(uint16_t)], &millimetres, sizeof(uint16_t));
                        }
                    }
                }
                if (rgbEncoding == "rgb8") {
                    for (int x = 0; x < w; ++x)
                        std::memcpy(&rgb[(static_cast<size_t>(y) * w + x) * 3], &rawColour[static_cast<size_t>(src + x) * 4], 3);
                }
            }
            if (rgbEncoding == "nv12")
                encodeNv12(rawColour);
            frameTime = sceneTime;
            fresh = true;
        }

        /**
         * @brief Copies to out the colour frame, the depth frame (little endian) and the simulation time they show (a
         * double, in seconds), if they were rendered since the last copy.
         *
         * The time is that of the scene the frames were rendered from: they reach the robot a control step or so
         * later, and stamped with the time of their arrival they would be matched with a head pose that turned
         * meanwhile. Each frame is copied once.
         * @return Whether it copied them.
         */
        bool copyNewFrames(uint8_t* out) {
            std::lock_guard<std::mutex> lock(frameMutex);
            if (!fresh)
                return false;
            std::memcpy(out, rgb.data(), rgb.size());
            std::memcpy(out + rgb.size(), depth.data(), depth.size());
            std::memcpy(out + rgb.size() + depth.size(), &frameTime, sizeof(frameTime));
            fresh = false;
            ++framesPublished_;
            return true;
        }

        /// Frames copied by copyNewFrames so far: those sent to the robot.
        uint64_t framesPublished() const {
            return framesPublished_.load(std::memory_order_relaxed);
        }

        /// Size in bytes of what copyNewFrames writes.
        size_t framesBytes() const {
            return rgb.size() + depth.size() + sizeof(frameTime);
        }

        /// Shape and encoding of the colour frame.
        ImageMeta rgbMeta() const {
            return meta(rgbEncoding, rgbEncoding == "nv12" ? w : w * 3, rgb.size());
        }

        /// Shape and encoding of the depth frame.
        ImageMeta depthMeta() const {
            return meta(depthEncoding, static_cast<uint32_t>(depth.size() / h), depth.size());
        }

        int getWidth() const {
            return w;
        }

        int getHeight() const {
            return h;
        }

    protected:
        void doUpdate() override {}  // frames come from collect(), on the CameraRenderer thread

        msgpack::object doSerialize(msgpack::zone& z) override {
            std::lock_guard<std::mutex> lock(frameMutex);
            return msgpack::object(rgb, z);
        }

    private:
        static constexpr size_t kColourOffset = 64;  // [bytes] of the colour frame in the buffers

        // Drops the scene's geoms whose bounding sphere is outside the cone around the view: MuJoCo sends the GPU all of
        // them, most of a frame's time with ten robots. The scenes have no shadows or reflections to miss them.
        void dropUnseen() {
            const mjvGLCamera eye = mjv_averageCamera(&scene.camera[0], &scene.camera[1]);
            const float up = std::max(eye.frustum_top, -eye.frustum_bottom), side = std::abs(eye.frustum_center) + up * w / h;
            const float cone = std::atan2(std::hypot(up, side), eye.frustum_near);
            const auto unseen = [&](const mjvGeom& geom) {
                if (geom.objtype != mjOBJ_GEOM)
                    return false;
                const float radius = geom.type == mjGEOM_PLANE ? std::hypot(geom.size[0], geom.size[1]) : mujContext->model->geom_rbound[geom.objid];
                const float to[3] = {geom.pos[0] - eye.pos[0], geom.pos[1] - eye.pos[1], geom.pos[2] - eye.pos[2]};
                const float distance = std::hypot(to[0], to[1], to[2]);
                return radius > 0.f && distance > radius
                       && std::acos((to[0] * eye.forward[0] + to[1] * eye.forward[1] + to[2] * eye.forward[2]) / distance)
                              > cone + std::asin(radius / distance);
            };
            scene.ngeom = static_cast<int>(std::remove_if(scene.geoms, scene.geoms + scene.ngeom, unseen) - scene.geoms);
        }

        ImageMeta meta(const std::string& encoding, uint32_t step, size_t bytes) const {
            ImageMeta m{static_cast<uint32_t>(w), static_cast<uint32_t>(h), step, static_cast<uint32_t>(bytes)};
            std::strncpy(m.encoding, encoding.c_str(), sizeof(m.encoding) - 1);
            return m;
        }

        // rawColour (bottom to top) to nv12 in rgb: full resolution Y plane, then interleaved U, V at half
        // resolution (one pair per 2x2 block), BT.601 limited range like the Booster camera stack. Row by row, with the
        // sizes in local constants, so that the compiler does many pixels at once.
        void encodeNv12(const uint8_t* rawColour) {
            const int width = w, height = h;
            const size_t rawRow = static_cast<size_t>(width) * 4;
            const auto row = [&](int y) { return rawColour + (height - 1 - y) * rawRow; };
            for (int y = 0; y < height; ++y) {
                const uint8_t* __restrict p = row(y);
                uint8_t* __restrict luma = rgb.data() + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x)
                    luma[x] = static_cast<uint8_t>(16 + ((66 * p[4 * x] + 129 * p[4 * x + 1] + 25 * p[4 * x + 2] + 128) >> 8));
            }
            for (int y = 0; y < height; y += 2) {
                const uint8_t* __restrict p = row(y);
                const uint8_t* __restrict q = row(y + 1);
                uint8_t* __restrict uv = rgb.data() + static_cast<size_t>(height + y / 2) * width;
                for (int x = 0; x < width / 2; ++x) {
                    const auto mean = [&](int c) { return (p[8 * x + c] + p[8 * x + 4 + c] + q[8 * x + c] + q[8 * x + 4 + c]) / 4; };
                    const int r = mean(0), g = mean(1), b = mean(2);
                    uv[2 * x] = static_cast<uint8_t>(128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8));
                    uv[2 * x + 1] = static_cast<uint8_t>(128 + ((112 * r - 94 * g - 18 * b + 128) >> 8));
                }
            }
        }

        MujocoContext* mujContext;
        const std::string rgbEncoding, depthEncoding;
        mjvCamera cam{};
        mjvScene scene{};
        int w, h;
        QOpenGLBuffer buffer{QOpenGLBuffer::PixelPackBuffer};  // the frames on their way from the GPU
        std::vector<uint8_t> raw;                              // and as read back: RGBA, then depth. CameraRenderer thread only
        double sceneTime = 0.0;                                // [s] simulation time of the last look()
        std::vector<uint8_t> rgb;                              // published frames, in their encodings, guarded by frameMutex
        std::vector<uint8_t> depth;
        double frameTime = 0.0;  // [s] simulation time the frames show, guarded by frameMutex
        bool fresh = false;      // rendered since the last copyNewFrames, guarded by frameMutex
        std::atomic<uint64_t> framesPublished_{0};
        mutable std::mutex frameMutex;
};

}  // namespace spqr
