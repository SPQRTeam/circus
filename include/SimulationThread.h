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
        void setMaxSimulationTime(int maxTime);
        void setPublishImages(bool enabled);

    signals:
        void stepCompleted();
        void maxSimulationTimeReached();
        void allRobotsReadySignal();

    private:
        const mjModel* model_;
        mjData* data_;
        std::mutex& dataMutex_;  // MujocoContext::mutex
        const std::vector<std::unique_ptr<Plugin>>& plugins_;
        std::atomic<bool> running_;
        std::atomic<bool> paused_;
        int maxSimulationTime_ = -1;  // -1 means no limit
        std::atomic<bool> publishImagesEnabled_{true};

        static constexpr int kControlDecimation = 10;
        static constexpr double kTimestepPolicy = 0.02;
};

}  // namespace spqr
