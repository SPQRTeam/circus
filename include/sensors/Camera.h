#pragma once
#include <mujoco/mujoco.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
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
// the encodings of the real camera. Rendering needs the GL context, so it runs on the GUI thread
// (SimulationViewport); the simulation thread only copies the latest frames out.
class Camera : public Sensor {
    public:
        // Set by the simulation thread when it wants new frames, cleared by the GUI thread once it
        // rendered them: cameras are not rendered more often than frames are published.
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
            if (depthEncoding == "16UC1")
                depth.resize(pixels * sizeof(uint16_t));
            else if (depthEncoding == "32FC1")
                depth.resize(pixels * sizeof(float));
            else
                throw std::runtime_error("Unsupported depth encoding for " + cameraName + ": " + depthEncoding);
            rgbBytes = rgb.size();
            depthBytes = depth.size();
            backRgb.resize(rgbBytes);
            backDepth.resize(depthBytes);
            rawRgb.resize(pixels * 3);
            rawDepth.resize(pixels);
            mjv_defaultScene(&scene);
            mjv_makeScene(mujContext->model, &scene, 1000);
        }

        ~Camera() override {
            mjv_freeScene(&scene);
        }

        Camera(const Camera&) = delete;
        Camera& operator=(const Camera&) = delete;

        /**
         * @brief Renders the camera view offscreen and stores the colour and depth frames. Must run on
         * the GUI thread with the GL context current; the offscreen buffer must be at least as large
         * as the camera resolution (see SimulationViewport::initializeGL).
         */
        void render() {
            mjvOption opt = mujContext->opt;
            opt.geomgroup[4] = 0;  // robot number labels are for the 3D view only
            {
                std::lock_guard<std::mutex> lock(mujContext->mutex);
                mjv_updateScene(mujContext->model, mujContext->data, &opt, nullptr, &cam, mjCAT_ALL, &scene);
            }

            const mjrRect viewport = {0, 0, w, h};
            mjr_setBuffer(mjFB_OFFSCREEN, &mujContext->ctx);
            mjr_render(viewport, &scene, &mujContext->ctx);
            mjr_readPixels(rawRgb.data(), rawDepth.data(), viewport, &mujContext->ctx);
            mjr_setBuffer(mjFB_WINDOW, &mujContext->ctx);

            // MuJoCo znear/zfar are fractions of the model extent
            const float extent = static_cast<float>(mujContext->model->stat.extent);
            const float znear = static_cast<float>(mujContext->model->vis.map.znear) * extent;
            const float zfar = static_cast<float>(mujContext->model->vis.map.zfar) * extent;

            // OpenGL rows go bottom to top: row y of the image is row h - 1 - y of the buffers
            for (int y = 0; y < h; ++y) {
                const int src = (h - 1 - y) * w;
                for (int x = 0; x < w; ++x) {
                    const float metres = znear * zfar / (zfar - rawDepth[src + x] * (zfar - znear));
                    const size_t i = static_cast<size_t>(y) * w + x;
                    if (depthEncoding == "32FC1") {
                        std::memcpy(&backDepth[i * sizeof(float)], &metres, sizeof(float));
                    } else {  // millimetres, saturating at ~65 m
                        const uint16_t millimetres = static_cast<uint16_t>(std::clamp(metres * 1000.f, 0.f, 65535.f));
                        std::memcpy(&backDepth[i * sizeof(uint16_t)], &millimetres, sizeof(uint16_t));
                    }
                }
                if (rgbEncoding == "rgb8")
                    std::memcpy(&backRgb[static_cast<size_t>(y) * w * 3], &rawRgb[static_cast<size_t>(src) * 3], w * 3);
            }
            if (rgbEncoding == "nv12")
                encodeNv12();

            std::lock_guard<std::mutex> lock(frameMutex);
            rgb.swap(backRgb);
            depth.swap(backDepth);
            fresh = true;
        }

        /**
         * @brief Copies the frames to out, the colour frame followed by the depth frame (little endian), if they were
         * rendered since the last copy.
         *
         * Each frame is copied once: published again later, it would be stamped with a time it no longer shows, and
         * whoever matches it with the head pose of that time would see the world turned by as much as the head
         * turned meanwhile.
         * @return Whether it copied them.
         */
        bool copyNewFrames(uint8_t* out) {
            std::lock_guard<std::mutex> lock(frameMutex);
            if (!fresh)
                return false;
            std::memcpy(out, rgb.data(), rgb.size());
            std::memcpy(out + rgb.size(), depth.data(), depth.size());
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
            return rgbBytes + depthBytes;
        }

        /// Shape and encoding of the colour frame.
        ImageMeta rgbMeta() const {
            return meta(rgbEncoding, rgbEncoding == "nv12" ? w : w * 3, rgbBytes);
        }

        /// Shape and encoding of the depth frame.
        ImageMeta depthMeta() const {
            return meta(depthEncoding, static_cast<uint32_t>(depthBytes / h), depthBytes);
        }

        int getWidth() const {
            return w;
        }

        int getHeight() const {
            return h;
        }

    protected:
        void doUpdate() override {}  // frames come from render(), on the GUI thread

        msgpack::object doSerialize(msgpack::zone& z) override {
            std::lock_guard<std::mutex> lock(frameMutex);
            return msgpack::object(rgb, z);
        }

    private:
        ImageMeta meta(const std::string& encoding, uint32_t step, size_t bytes) const {
            ImageMeta m{static_cast<uint32_t>(w), static_cast<uint32_t>(h), step, static_cast<uint32_t>(bytes)};
            std::strncpy(m.encoding, encoding.c_str(), sizeof(m.encoding) - 1);
            return m;
        }

        // rawRgb (bottom to top) to nv12 in backRgb: full resolution Y plane, then interleaved U, V at half
        // resolution (one pair per 2x2 block), BT.601 limited range like the Booster camera stack.
        void encodeNv12() {
            uint8_t* yPlane = backRgb.data();
            uint8_t* uvPlane = yPlane + static_cast<size_t>(w) * h;
            auto pixel = [&](int x, int y) { return &rawRgb[(static_cast<size_t>(h - 1 - y) * w + x) * 3]; };
            for (int y = 0; y < h; y += 2) {
                for (int x = 0; x < w; x += 2) {
                    int r = 0, g = 0, b = 0;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const uint8_t* p = pixel(x + dx, y + dy);
                            yPlane[static_cast<size_t>(y + dy) * w + x + dx]
                                = static_cast<uint8_t>(16 + ((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8));
                            r += p[0];
                            g += p[1];
                            b += p[2];
                        }
                    r /= 4;
                    g /= 4;
                    b /= 4;
                    uint8_t* uv = &uvPlane[static_cast<size_t>(y / 2) * w + x];
                    uv[0] = static_cast<uint8_t>(128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8));
                    uv[1] = static_cast<uint8_t>(128 + ((112 * r - 94 * g - 18 * b + 128) >> 8));
                }
            }
        }

        MujocoContext* mujContext;
        const std::string rgbEncoding, depthEncoding;
        mjvCamera cam{};
        mjvScene scene{};
        int w, h;
        std::vector<uint8_t> rawRgb;  // render buffers, GUI thread only
        std::vector<float> rawDepth;
        std::vector<uint8_t> rgb;  // published frames, in their encodings, guarded by frameMutex
        std::vector<uint8_t> depth;
        std::vector<uint8_t> backRgb;
        std::vector<uint8_t> backDepth;
        size_t rgbBytes = 0;
        size_t depthBytes = 0;
        bool fresh = false;  // rendered since the last copyNewFrames, guarded by frameMutex
        std::atomic<uint64_t> framesPublished_{0};
        mutable std::mutex frameMutex;
};

}  // namespace spqr
