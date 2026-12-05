#pragma once

#include <mujoco/mujoco.h>
#include <qpoint.h>

#include <QOpenGLWidget>
#include <QTimer>
#include <QWheelEvent>

#include "Constants.h"
#include "MujocoContext.h"
namespace spqr {

// The 3D view. A widget, not a native window, so that other widgets (the side bar) can float over it
// with transparency.
class SimulationViewport : public QOpenGLWidget {
    public:
        SimulationViewport(MujocoContext& mujContext);

        void setCamerasEnabled(bool enabled) {
            camerasEnabled_ = enabled;
        }

    protected:
        void initializeGL() override;
        void resizeGL(int w, int h) override;
        void paintGL() override;

        void wheelEvent(QWheelEvent* event) override;
        void mousePressEvent(QMouseEvent* event) override;
        void mouseReleaseEvent(QMouseEvent* event) override;
        void mouseMoveEvent(QMouseEvent* event) override;
        void keyPressEvent(QKeyEvent* event) override;

    private:
        /**
         * @brief Called every frame: repaints the view when it is on screen, otherwise renders only
         * the robot cameras, which the robots need even when the 3D view is hidden.
         */
        void tick();

        /// Renders every robot camera offscreen, if the simulation asked for new frames. Needs the GL context current.
        void renderCameras();

        /// Computes fieldDistance, the distance of the camera that shows the whole field, and moves the camera
        /// there if the user has not moved it.
        void fitField();

        /**
         * Moves the view with the current mouse action, from lastMousePosition to position:
         * mjMOUSE_MOVE_H pans it along the ground, any other turns it around its centre.
         * @param position Position of the mouse, in logical pixels
         */
        void moveCamera(const QPointF& position);

        /// Ends the drag of a body, if any: the next mouse move acts on the view again.
        void releasePerturbation();

        /// Holds the dragged body at the pose of the perturbation (see MujocoContext::held). Needs dataMutex.
        void applyPerturbation();

        int camerasWidth = 0, camerasHeight = 0;  // offscreen size the robot cameras need
        bool camerasEnabled_ = true;
        bool cameraMoved = false;      // by the user: the view is not fitted to the field anymore
        mjtNum fieldDistance = 100.0;  // set by fitField
        QPointF lastMousePosition;
        mjtMouse mouseAction = mjMOUSE_NONE;

        MujocoContext& mujoco;
        mjModel* model;
        mjData* data;
        std::mutex& dataMutex;  // MujocoContext::mutex
        mjvCamera* cam;
        mjvOption* opt;
        mjvScene* scene;
        mjrContext* context;
        QTimer* timer;
        mjvPerturb pert;

        /**
         * @brief Selects a body in the simulation based on relative x and y coordinates.
         *
         * This function determines which body in the simulation is located at the given
         * relative screen coordinates (relx, rely). The coordinates are typically normalized
         * between 0 and 1, representing the position within the viewport.
         *
         * @param relx The relative x-coordinate within the viewport (0.0 to 1.0).
         * @param rely The relative y-coordinate within the viewport (0.0 to 1.0).
         * @return The index of the selected body (0 for the field), or -1 if no body is selected.
         */
        int selectBody(float relx, float rely) const;
        int findBodyRoot(int bodyId) const;
        bool screenToWorldPlane(float relx, float rely, mjtNum planeZ, mjtNum worldPos[3]) const;
        int selectedRobot = -1;
        mjtNum dragPlaneZ = 0.0;            // Z height of the plane for dragging
        mjtNum dragOffset[2] = {0.0, 0.0};  // Offset from object center to click point

        int width = initialWindowWidth, height = initialWindowHeight;
        int logicalWidth = initialWindowWidth, logicalHeight = initialWindowHeight;
};

}  // namespace spqr
