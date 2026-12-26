#pragma once

#include <mujoco/mjrender.h>
#include <mujoco/mujoco.h>

#include <mutex>
#include <string>
#include <vector>

namespace spqr {

struct MujocoContext {
        mjModel* model = nullptr;
        mjData* data = nullptr;
        mjrContext ctx{};
        mjvCamera cam{};
        mjvOption opt{};
        mjvScene scene{};
        // Guards data: the simulation thread steps it while the GUI thread reads it (3D view, robot
        // cameras) and moves bodies (mouse, console). Held for short sections only.
        std::mutex mutex;
        bool cameraDepth = true;  // whether the robot cameras render depth frames (simulation.yaml, cameras.depth); without, they are empty

        // A body held by the mouse (-1: none), with the pose its root is held at: its whole subtree
        // stands still, the joints as they were when it was picked, whatever its actuators do.
        // Guarded by mutex.
        struct Held {
                int body = -1;
                mjtNum pos[3] = {0, 0, 0};
                mjtNum quat[4] = {1, 0, 0, 0};
                std::vector<mjtNum> qpos;  // of the whole model, when the body was picked
        } held;

        /// Puts the held body, if any, where it is held, standing still. Needs mutex.
        void applyHeld();

        MujocoContext(const std::string& xmlString);
        ~MujocoContext();

        // Copying could potentially lead to freeing the model or data twice.
        // Deleting the copy constructors prevents this.
        MujocoContext(const MujocoContext&) = delete;
        MujocoContext& operator=(const MujocoContext&) = delete;

        MujocoContext& operator=(MujocoContext&& other) noexcept;
};
}  // namespace spqr
