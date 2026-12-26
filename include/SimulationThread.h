#pragma once

#include <mujoco/mujoco.h>

#include <QThread>
#include <memory>
#include <vector>

#include "MujocoContext.h"
#include "Plugin.h"

namespace spqr {

class SimulationThread : public QThread {
        Q_OBJECT
    public:
        /**
         * @brief Prepares the simulation of a scene.
         * @param mujContext The MuJoCo model and data of the scene.
         * @param plugins The plugins of the scene, stepped with the physics; they must outlive the thread.
         */
        SimulationThread(MujocoContext& mujContext, const std::vector<std::unique_ptr<Plugin>>& plugins);

        void run() override;
        void stop();
        void pause();
        void play();
        bool isPaused();
        void setPublishImages(bool enabled);
        /// The robots compute their torques while the physics runs, and they apply one step later (see run()). Before start().
        void setPipelined(bool pipelined);
        /// Frames a second of simulation time of each robot camera. Before start().
        void setCameraFps(double fps);

    signals:
        void stepCompleted();
        void allRobotsReadySignal();

    private:
        MujocoContext& mujContext_;
        const mjModel* model_;
        mjData* data_;
        std::mutex& dataMutex_;  // MujocoContext::mutex
        const std::vector<std::unique_ptr<Plugin>>& plugins_;
        std::atomic<bool> running_;
        std::atomic<bool> paused_;
        std::atomic<bool> publishImagesEnabled_{true};
        bool pipelined_ = false;

        static constexpr int kControlDecimation = 10;
        static constexpr double kTimestepPolicy = 0.02;
        double cameraFps_ = 30.0;
};

}  // namespace spqr
