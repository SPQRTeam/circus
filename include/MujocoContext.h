#pragma once

#include <mujoco/mjrender.h>
#include <mujoco/mujoco.h>

#include <mutex>
#include <string>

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

        MujocoContext(const std::string& xmlString);
        ~MujocoContext();

        // Copying could potentially lead to freeing the model or data twice.
        // Deleting the copy constructors prevents this.
        MujocoContext(const MujocoContext&) = delete;
        MujocoContext& operator=(const MujocoContext&) = delete;

        MujocoContext& operator=(MujocoContext&& other) noexcept;
};
}  // namespace spqr
