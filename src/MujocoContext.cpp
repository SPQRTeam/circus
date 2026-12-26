#include "MujocoContext.h"

#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace spqr {

// MuJoCo error callback - prints errors to stderr
static void mujocoErrorHandler(const char* msg) {
    std::cerr << "\n[MUJOCO ERROR] " << msg << std::endl;
    std::cerr.flush();
}

// MuJoCo warning callback - prints warnings to stderr
static void mujocoWarningHandler(const char* msg) {
    std::cerr << "[MUJOCO WARNING] " << msg << std::endl;
    std::cerr.flush();
}

void MujocoContext::applyHeld() {
    if (held.body < 0)
        return;
    for (int joint = 0; joint < model->njnt; ++joint) {
        if (model->body_rootid[model->jnt_bodyid[joint]] != held.body)
            continue;
        mjtNum* qpos = data->qpos + model->jnt_qposadr[joint];
        mjtNum* qvel = data->qvel + model->jnt_dofadr[joint];
        const mjtNum* picked = held.qpos.data() + model->jnt_qposadr[joint];
        switch (model->jnt_type[joint]) {
            case mjJNT_FREE:  // the root
                mju_copy3(qpos, held.pos);
                mju_copy4(qpos + 3, held.quat);
                mju_zero(qvel, 6);
                break;
            case mjJNT_BALL:
                mju_copy4(qpos, picked);
                mju_zero(qvel, 3);
                break;
            default:
                *qpos = *picked;
                *qvel = 0.0;
        }
    }
    mj_kinematics(model, data);
}

MujocoContext::MujocoContext(const std::string& xmlString) {
    // Set MuJoCo error/warning callbacks
    mju_user_error = mujocoErrorHandler;
    mju_user_warning = mujocoWarningHandler;
    char error[1024] = {0};
    std::filesystem::current_path(PROJECT_ROOT);

    std::unique_ptr<mjSpec, std::function<void(mjSpec*)> > spec(mj_parseXMLString(xmlString.c_str(), nullptr, error, sizeof(error)),
                                                                [](mjSpec* s) { mj_deleteSpec(s); });

    if (!spec) {
        throw std::runtime_error(std::string("Failed to parse the generated XML. ") + error);
    }

    model = mj_compile(spec.get(), nullptr);
    if (!model) {
        throw std::runtime_error(std::string("Failed to compile mujoco specs. ") + mjs_getError(spec.get()));
    }

    // The contacts solved apart for each group of bodies that touch one another (islands), not all in one problem: the
    // robots are mostly independent, and the solver's time grows faster than the size of a problem
    model->opt.enableflags |= mjENBL_ISLAND;

    data = mj_makeData(model);

    mjv_defaultOption(&opt);
    opt.geomgroup[4] = 1;         // Enable group 4 (robot number labels) for main viewport
    opt.flags[mjVIS_ISLAND] = 0;  // on by default: it paints the bodies by island, in the robots' cameras too
    mjv_defaultCamera(&cam);
    mjv_makeScene(model, &scene, 10000);
}

MujocoContext::~MujocoContext() {
    if (data)
        mj_deleteData(data);
    if (model)
        mj_deleteModel(model);
    mjv_freeScene(&scene);
}

MujocoContext& MujocoContext::operator=(MujocoContext&& other) noexcept {
    if (this != &other) {
        if (data)
            mj_deleteData(data);
        if (model)
            mj_deleteModel(model);
        mjv_freeScene(&scene);

        model = other.model;
        data = other.data;
        cam = other.cam;
        opt = other.opt;
        scene = other.scene;
        cameraDepth = other.cameraDepth;

        other.model = nullptr;
        other.data = nullptr;
    }
    return *this;
}
}  // namespace spqr
