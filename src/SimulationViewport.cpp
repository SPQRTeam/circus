#include "SimulationViewport.h"

#include <mujoco/mjvisualize.h>
#include <qevent.h>
#include <qnamespace.h>
#include <qpoint.h>

#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QWindow>
#include <algorithm>
#include <cmath>

#include "RobotManager.h"
#include "sensors/Camera.h"

namespace spqr {

SimulationViewport::SimulationViewport(MujocoContext& mujContext)
    : mujoco(mujContext),
      model(mujContext.model),
      data(mujContext.data),
      dataMutex(mujContext.mutex),
      cam(&mujContext.cam),
      opt(&mujContext.opt),
      scene(&mujContext.scene),
      context(&mujContext.ctx) {
    setFocusPolicy(Qt::ClickFocus);  // keys reach the view once clicked, as they did its window

    timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &SimulationViewport::tick);
    timer->start(16);
    mjv_defaultPerturb(&pert);

    // From behind a touchline, looking at the centre; the distance is set by fitField
    cam->azimuth = 90.f;
    cam->elevation = -40.f;
    cam->lookat[0] = 0.f;
    cam->lookat[1] = 0.f;
    cam->lookat[2] = 0.f;
}

void SimulationViewport::fitField() {
    // Half sizes of the field (the largest of the planes)
    mjtNum halfX = 0.0, halfY = 0.0;
    for (int i = 0; i < model->ngeom; ++i)
        if (model->geom_type[i] == mjGEOM_PLANE && model->geom_bodyid[i] == 0 && model->geom_size[3 * i] > halfX) {
            halfX = model->geom_size[3 * i];
            halfY = model->geom_size[3 * i + 1];
        }
    if (halfX <= 0.0 || height == 0)
        return;
    // The near edge must fit the width of the view; the depth of the field, seen at the
    // elevation of the camera, its height.
    const mjtNum tanHalfFovY = std::tan(model->vis.global.fovy * M_PI / 360.0);
    const mjtNum tanHalfFovX = tanHalfFovY * width / height;
    const mjtNum elevation = std::abs(cam->elevation) * M_PI / 180.0;
    const mjtNum forWidth = halfX / tanHalfFovX + halfY * std::cos(elevation);
    const mjtNum forHeight = halfY * std::sin(elevation) / tanHalfFovY + halfY * std::cos(elevation);
    fieldDistance = 1.02 * std::max(forWidth, forHeight);
    if (!cameraMoved)
        cam->distance = fieldDistance;  // until the user moves the camera, the whole field stays in view
}

void SimulationViewport::initializeGL() {
    // The robot cameras render offscreen at their own resolution: make the buffer large enough
    for (int i = 0; i < model->ncam; ++i) {
        model->vis.global.offwidth = std::max(model->vis.global.offwidth, model->cam_resolution[2 * i]);
        model->vis.global.offheight = std::max(model->vis.global.offheight, model->cam_resolution[2 * i + 1]);
    }
    mjr_defaultContext(context);
    mjr_makeContext(model, context, mjFONTSCALE_100);
    camerasWidth = model->vis.global.offwidth;
    camerasHeight = model->vis.global.offheight;
}

void SimulationViewport::resizeGL(int w, int h) {
    const float frameBufferFactor = devicePixelRatioF();
    logicalWidth = w;
    logicalHeight = h;
    width = int(w * frameBufferFactor);
    height = int(h * frameBufferFactor);
    // The view renders offscreen too (see paintGL): the buffer fits it and the robot cameras
    mjr_resizeOffscreen(std::max(width, camerasWidth), std::max(height, camerasHeight), context);
    fitField();
}

void SimulationViewport::paintGL() {
    // MuJoCo renders to its window buffer, framebuffer 0, while the widget paints into its own: the
    // view renders offscreen (multisampled: antialiasing) and is copied into the widget.
    mjrRect viewport = {0, 0, width, height};
    mjr_setBuffer(mjFB_OFFSCREEN, context);
    {
        // The scene copies what it draws from data: the render itself runs without the lock
        std::lock_guard<std::mutex> lock(dataMutex);
        mjv_updateScene(model, data, opt, nullptr, cam, mjCAT_ALL, scene);
    }
    mjr_render(viewport, scene, context);
    QOpenGLExtraFunctions* gl = QOpenGLContext::currentContext()->extraFunctions();
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, context->offFBO);
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, defaultFramebufferObject());
    gl->glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    if (camerasEnabled_)
        renderCameras();  // each camera renders its own scene, the main one is left untouched
    gl->glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
}

void SimulationViewport::tick() {
    if (isVisible() && window()->windowHandle() && window()->windowHandle()->isExposed()) {
        update();
    } else if (camerasEnabled_ && isValid() && Camera::frameRequested) {
        makeCurrent();
        renderCameras();
        doneCurrent();
    }
}

void SimulationViewport::renderCameras() {
    if (!Camera::frameRequested.exchange(false))
        return;
    for (const auto& robot : RobotManager::instance().getRobots())
        if (auto* camera = dynamic_cast<Camera*>(robot->getSensors()["camera"]))
            camera->render();
}

void SimulationViewport::wheelEvent(QWheelEvent* event) {
    // Each notch (120) brings the camera 15% closer, or takes it 15% farther
    cameraMoved = true;
    // Out to kMaxZoomOut times the distance that shows the whole field
    constexpr mjtNum kMaxZoomOut = 1.5;
    cam->distance = std::clamp(cam->distance * std::pow(0.85, event->angleDelta().y() / 120.0), 0.3, kMaxZoomOut * fieldDistance);
}

void SimulationViewport::mousePressEvent(QMouseEvent* event) {
    lastMousePosition = event->position();
    releasePerturbation();

    if (event->button() == Qt::LeftButton) {
        float relx = event->position().x() / logicalWidth;
        float rely = 1.0 - event->position().y() / logicalHeight;  // Flip Y for MuJoCo
        std::lock_guard<std::mutex> lock(dataMutex);
        // Nothing (-1) or the world (0, i.e. the field) selects no object: the mouse moves the view
        const int selectedBody = selectBody(relx, rely);
        selectedRobot = selectedBody > 0 ? findBodyRoot(selectedBody) : -1;

        if (selectedRobot > 0) {
            pert.select = selectedRobot;
            mjv_initPerturb(model, data, scene, &pert);

            // Held still, whatever its motors do (a robot keeps walking), and lifted a little above the
            // height it rests at: a robot the one it spawned at, standing, the ball its radius (it spawns in
            // the air). It falls back down when released.
            constexpr mjtNum kRobotLift = 0.10, kBallLift = 0.01;
            const bool ball = selectedRobot == mj_name2id(model, mjOBJ_BODY, "ball");
            mujoco.held.body = selectedRobot;
            mujoco.held.qpos.assign(data->qpos, data->qpos + model->nq);
            // The ball rests on its collision sphere: its radius
            const int ballGeom = mj_name2id(model, mjOBJ_GEOM, "ball_geom");
            const mjtNum rest = ball ? model->geom_size[3 * ballGeom] : model->body_pos[selectedRobot * 3 + 2];
            dragPlaneZ = rest + (ball ? kBallLift : kRobotLift);
            pert.refpos[2] = dragPlaneZ;
            applyPerturbation();

            if (event->modifiers() & Qt::ShiftModifier) {
                pert.active = mjPERT_ROTATE;
                mouseAction = mjMOUSE_ROTATE_V;  // use rotate mouse action when moving
            } else {
                pert.active = mjPERT_TRANSLATE;
                mouseAction = mjMOUSE_MOVE_H;  // use horizontal-plane move when moving

                // Compute the offset from click point to object center
                mjtNum clickPos[3];
                if (screenToWorldPlane(relx, rely, dragPlaneZ, clickPos)) {
                    dragOffset[0] = data->xpos[selectedRobot * 3 + 0] - clickPos[0];
                    dragOffset[1] = data->xpos[selectedRobot * 3 + 1] - clickPos[1];
                } else {
                    dragOffset[0] = 0.0;
                    dragOffset[1] = 0.0;
                }
            }
        } else {
            // On the field or the sky: turn around the view, or (shift) pan it
            mouseAction = event->modifiers() & Qt::ShiftModifier ? mjMOUSE_MOVE_H : mjMOUSE_ROTATE_V;
        }
    } else if (event->button() == Qt::RightButton || event->button() == Qt::MiddleButton) {
        mouseAction = mjMOUSE_MOVE_H;
    }
}

void SimulationViewport::moveCamera(const QPointF& position) {
    cameraMoved = true;
    if (mouseAction == mjMOUSE_MOVE_H) {
        // Pan: the point of the ground under the cursor stays under it
        mjtNum before[3], after[3];
        if (screenToWorldPlane(lastMousePosition.x() / logicalWidth, 1.0 - lastMousePosition.y() / logicalHeight, 0.0, before)
            && screenToWorldPlane(position.x() / logicalWidth, 1.0 - position.y() / logicalHeight, 0.0, after)) {
            cam->lookat[0] += before[0] - after[0];
            cam->lookat[1] += before[1] - after[1];
        }
        return;
    }
    // Turn: a drag across the height of the view is half a turn; the camera stays above the ground
    const QPointF delta = position - lastMousePosition;
    cam->azimuth -= 180.0 * delta.x() / logicalHeight;
    cam->elevation = std::clamp(cam->elevation - 180.0 * delta.y() / logicalHeight, -89.0, -2.0);
}

void SimulationViewport::mouseReleaseEvent(QMouseEvent* event) {
    Q_UNUSED(event);
    releasePerturbation();
}

void SimulationViewport::releasePerturbation() {
    {
        std::lock_guard<std::mutex> lock(dataMutex);
        mujoco.held.body = -1;
    }
    mouseAction = mjMOUSE_NONE;
    selectedRobot = -1;
    pert.select = 0;
    pert.active = 0;
}

void SimulationViewport::applyPerturbation() {
    mju_copy3(mujoco.held.pos, pert.refpos);
    mju_copy4(mujoco.held.quat, pert.refquat);
    mujoco.applyHeld();
}

void SimulationViewport::mouseMoveEvent(QMouseEvent* event) {
    if (mouseAction == mjMOUSE_NONE)
        return;

    const QPointF delta = event->position() - lastMousePosition;

    if (pert.select > 0 && pert.active) {
        std::lock_guard<std::mutex> lock(dataMutex);
        mjtNum reldx = (mjtNum)(delta.x() / (float)logicalHeight);
        mjtNum reldy = (mjtNum)(delta.y() / (float)logicalHeight);

        if (mouseAction == mjMOUSE_ROTATE_V) {
            mjtNum qz[4];
            mjtNum axis[3] = {0, 0, 1};

            mjtNum amp = mju_sqrt(reldx * reldx + reldy * reldy);
            mjtNum sgn = mju_max(mju_abs(reldx), mju_abs(reldy)) == mju_abs(reldx) ? mju_sign(reldx) : -mju_sign(reldy);

            mjtNum totalRotation = amp * sgn;
            mju_axisAngle2Quat(qz, axis, totalRotation);
            mju_mulQuat(pert.refquat, qz, pert.refquat);
            applyPerturbation();
        } else if (mouseAction == mjMOUSE_MOVE_H) {
            // Compute world position under cursor on the drag plane
            float relx = event->position().x() / logicalWidth;
            float rely = 1.0 - event->position().y() / logicalHeight;
            mjtNum worldPos[3];
            if (screenToWorldPlane(relx, rely, dragPlaneZ, worldPos)) {
                // Set the object position directly (with offset to maintain grab point)
                pert.refpos[0] = worldPos[0] + dragOffset[0];
                pert.refpos[1] = worldPos[1] + dragOffset[1];
                // Keep Z at the drag plane height
                pert.refpos[2] = dragPlaneZ;
                applyPerturbation();
            }
        } else if (mouseAction == mjMOUSE_MOVE_V || mouseAction == mjMOUSE_ROTATE_H) {
            mjv_movePerturb(model, data, mouseAction, reldx, reldy, scene, &pert);
            applyPerturbation();
        }
    } else {
        moveCamera(event->position());
    }

    lastMousePosition = event->position();
}

void SimulationViewport::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_G) {
        if (selectedRobot >= 0) {
            pert.active = mjPERT_TRANSLATE;
            mouseAction = mjMOUSE_MOVE_H;
        }
    }
    if (event->key() == Qt::Key_R) {
        if (selectedRobot >= 0) {
            pert.active = mjPERT_ROTATE;
            mouseAction = mjMOUSE_ROTATE_V;
        }
    }
    if (event->key() == Qt::Key_H) {
        if (mouseAction == mjMOUSE_MOVE_V)
            mouseAction = mjMOUSE_MOVE_H;
        if (mouseAction == mjMOUSE_ROTATE_V)
            mouseAction = mjMOUSE_ROTATE_H;
    }
    if (event->key() == Qt::Key_V) {
        if (mouseAction == mjMOUSE_MOVE_H)
            mouseAction = mjMOUSE_MOVE_V;
        if (mouseAction == mjMOUSE_ROTATE_H)
            mouseAction = mjMOUSE_ROTATE_V;
    }
}

int SimulationViewport::findBodyRoot(int bodyId) const {
    int root = bodyId;
    while (model->body_parentid[root] != 0)
        root = model->body_parentid[root];
    return root;
}

int SimulationViewport::selectBody(float relx, float rely) const {
    if (!model || !data || !opt || !scene || !cam || height == 0)
        return -1;

    mjtNum selpnt[3];
    int geomid = -1, flexid = -1, skinid = -1;
    mjtNum aspect = (mjtNum)width / (mjtNum)height;
    int bodyid = mjv_select(model, data, opt, aspect, (mjtNum)relx, (mjtNum)rely, scene, selpnt, &geomid, &flexid, &skinid);

    return bodyid;
}

bool SimulationViewport::screenToWorldPlane(float relx, float rely, mjtNum planeZ, mjtNum worldPos[3]) const {
    if (!model || !scene || !cam || height == 0)
        return false;

    // Get camera position and orientation from the scene (convert float to mjtNum)
    mjtNum camPos[3], camForward[3], camUp[3], camRight[3];
    for (int i = 0; i < 3; i++) {
        camPos[i] = scene->camera[0].pos[i];
        camForward[i] = scene->camera[0].forward[i];
        camUp[i] = scene->camera[0].up[i];
    }
    mju_cross(camRight, camForward, camUp);

    // Compute the field of view
    mjtNum fovy = model->vis.global.fovy * (M_PI / 180.0);
    mjtNum aspect = (mjtNum)width / (mjtNum)height;
    mjtNum tanFovY = mju_tan(fovy / 2.0);
    mjtNum tanFovX = tanFovY * aspect;

    // Convert relative screen coords to normalized device coords (-1 to 1)
    mjtNum ndcX = 2.0 * relx - 1.0;
    mjtNum ndcY = 2.0 * rely - 1.0;

    // Compute ray direction in world space
    mjtNum rayDir[3];
    for (int i = 0; i < 3; i++) {
        rayDir[i] = camForward[i] + ndcX * tanFovX * camRight[i] + ndcY * tanFovY * camUp[i];
    }
    mju_normalize3(rayDir);

    // Intersect ray with horizontal plane at z = planeZ
    // Ray: P = camPos + t * rayDir
    // Plane: z = planeZ
    // Solve: camPos[2] + t * rayDir[2] = planeZ
    if (mju_abs(rayDir[2]) < 1e-9)
        return false;  // Ray is parallel to the plane

    mjtNum t = (planeZ - camPos[2]) / rayDir[2];
    if (t < 0)
        return false;  // Intersection is behind the camera

    worldPos[0] = camPos[0] + t * rayDir[0];
    worldPos[1] = camPos[1] + t * rayDir[1];
    worldPos[2] = planeZ;

    return true;
}

}  // namespace spqr
