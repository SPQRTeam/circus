#pragma once

#include <QOffscreenSurface>
#include <atomic>
#include <thread>

#include "MujocoContext.h"

namespace spqr {

/**
 * Renders the robot cameras whenever the simulation asks for frames (Camera::frameRequested), on its own thread
 * with its own OpenGL context, on an offscreen surface. A camera's frames are read back while the next one is drawn.
 *
 * Not on the GUI thread: there every repaint of the window waits for the compositor, which lets a window that is
 * not on screen (minimized, covered, on another workspace) draw about once a second, and the cameras with it.
 */
class CameraRenderer {
    public:
        /**
         * @brief Creates the surface (on the GUI thread, as Qt requires) and starts rendering.
         * @param mujContext The scene: its robots must exist already, and outlive the renderer.
         */
        explicit CameraRenderer(MujocoContext& mujContext);

        /// Stops rendering and waits for the thread.
        ~CameraRenderer();

        CameraRenderer(const CameraRenderer&) = delete;
        CameraRenderer& operator=(const CameraRenderer&) = delete;

    private:
        /// The thread: makes the context, then renders every camera at each request until stopping.
        void run();

        MujocoContext& mujoco;
        QOffscreenSurface surface;
        std::atomic<bool> stopping{false};
        std::thread thread;
};

}  // namespace spqr
