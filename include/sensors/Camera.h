#pragma once
#include <mujoco/mujoco.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <msgpack.hpp>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "MujocoContext.h"
#include "sensors/Sensor.h"

namespace spqr {

// A robot camera: one offscreen render gives both the RGB frame and the aligned depth frame.
// Rendering needs the GL context, so it runs on the GUI thread (SimulationViewport); the
// simulation thread only copies the latest frames out.
class Camera : public Sensor {
    public:
        // Set by the simulation thread when it wants new frames, cleared by the GUI thread once it
        // rendered them: cameras are not rendered more often than frames are published.
        static inline std::atomic<bool> frameRequested{true};

        /**
         * @brief Binds the camera to the MuJoCo camera cameraName.
         * @param mujContext The MuJoCo model, data and render context.
         * @param cameraName Name of the camera in the model.
         * @throws std::runtime_error if the model has no such camera.
         */
        Camera(MujocoContext* mujContext, const std::string& cameraName) : mujContext(mujContext) {
            cam.type = mjCAMERA_FIXED;
            cam.fixedcamid = mj_name2id(mujContext->model, mjOBJ_CAMERA, cameraName.c_str());
            if (cam.fixedcamid < 0)
                throw std::runtime_error("Camera not found: " + cameraName);
            w = mujContext->model->cam_resolution[2 * cam.fixedcamid + 0];
            h = mujContext->model->cam_resolution[2 * cam.fixedcamid + 1];
            rgb.resize(w * h * 3);
            depth.resize(w * h);
            rawRgb.resize(w * h * 3);
            rawDepth.resize(w * h);
            mjv_defaultScene(&scene);
            mjv_makeScene(mujContext->model, &scene, 1000);
        }

        ~Camera() override {
            mjv_freeScene(&scene);
        }

        Camera(const Camera&) = delete;
        Camera& operator=(const Camera&) = delete;

        /**
         * @brief Renders the camera view offscreen and stores the RGB and depth frames. Must run on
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

            // MuJoCo znear/zfar are fractions of the model extent; depth goes out as uint16 millimetres
            // (ROS 16UC1), saturating at ~65 m.
            const float extent = static_cast<float>(mujContext->model->stat.extent);
            const float znear = static_cast<float>(mujContext->model->vis.map.znear) * extent;
            const float zfar = static_cast<float>(mujContext->model->vis.map.zfar) * extent;
            constexpr float maxMillimetres = std::numeric_limits<uint16_t>::max();

            // OpenGL rows go bottom to top
            std::lock_guard<std::mutex> lock(frameMutex);
            for (int y = 0; y < h; ++y) {
                const int src = (h - 1 - y) * w;
                std::memcpy(&rgb[y * w * 3], &rawRgb[src * 3], w * 3);
                for (int x = 0; x < w; ++x) {
                    const float metres = znear * zfar / (zfar - rawDepth[src + x] * (zfar - znear));
                    depth[y * w + x] = static_cast<uint16_t>(std::clamp(metres * 1000.f, 0.f, maxMillimetres));
                }
            }
        }

        /**
         * @brief Copies the latest frames to out: the RGB frame (w*h*3 bytes) followed by the depth
         * frame (w*h uint16, little endian like the hosts circus runs on).
         */
        void copyFrames(uint8_t* out) const {
            std::lock_guard<std::mutex> lock(frameMutex);
            std::memcpy(out, rgb.data(), rgb.size());
            std::memcpy(out + rgb.size(), depth.data(), depth.size() * sizeof(uint16_t));
        }

        /// Size in bytes of what copyFrames writes.
        size_t framesBytes() const {
            return rgb.size() + depth.size() * sizeof(uint16_t);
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
        MujocoContext* mujContext;
        mjvCamera cam{};
        mjvScene scene{};
        int w, h;
        std::vector<uint8_t> rawRgb;  // render buffers, GUI thread only
        std::vector<float> rawDepth;
        std::vector<uint8_t> rgb;  // published frames, guarded by frameMutex
        std::vector<uint16_t> depth;
        mutable std::mutex frameMutex;
};

}  // namespace spqr
