#include "CameraRenderer.h"

#include <QOpenGLContext>
#include <algorithm>
#include <iostream>
#include <vector>

#include "RobotManager.h"
#include "sensors/Camera.h"

namespace spqr {

CameraRenderer::CameraRenderer(MujocoContext& mujContext) : mujoco(mujContext) {
    // The offscreen buffer must hold the largest camera
    mjModel* model = mujoco.model;
    for (int i = 0; i < model->ncam; ++i) {
        model->vis.global.offwidth = std::max(model->vis.global.offwidth, model->cam_resolution[2 * i]);
        model->vis.global.offheight = std::max(model->vis.global.offheight, model->cam_resolution[2 * i + 1]);
    }
    surface.setFormat(QSurfaceFormat::defaultFormat());
    surface.create();
    thread = std::thread(&CameraRenderer::run, this);
}

CameraRenderer::~CameraRenderer() {
    stopping = true;
    Camera::frameRequested = true;  // wakes the thread
    Camera::frameRequested.notify_all();
    thread.join();
}

void CameraRenderer::run() {
    QOpenGLContext gl;
    gl.setFormat(surface.format());
    if (!gl.create() || !gl.makeCurrent(&surface)) {
        std::cerr << "[CameraRenderer] no OpenGL context: the robots get no camera frames" << std::endl;
        return;
    }
    mjrContext context;
    mjr_defaultContext(&context);
    mjr_makeContext(mujoco.model, &context, mjFONTSCALE_100);

    while (true) {
        Camera::frameRequested.wait(false);
        if (stopping)
            break;
        Camera::frameRequested = false;
        std::vector<Camera*> cameras;
        for (const auto& robot : RobotManager::instance().getRobots())
            if (auto* camera = dynamic_cast<Camera*>(robot->getSensors()["camera"]))
                cameras.push_back(camera);
        {
            std::lock_guard<std::mutex> lock(mujoco.mutex);
            for (Camera* camera : cameras)
                camera->look();
        }
        // All drawn before the first is waited for: the GPU draws while the CPU converts
        for (Camera* camera : cameras)
            camera->draw(context);
        for (Camera* camera : cameras)
            camera->collect();
    }

    mjr_freeContext(&context);
    gl.doneCurrent();
}

}  // namespace spqr
