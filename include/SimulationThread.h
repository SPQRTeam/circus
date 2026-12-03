#pragma once

#include <mujoco/mujoco.h>

#include <QThread>

#include "MujocoContext.h"

namespace spqr {

class SimulationThread : public QThread {
        Q_OBJECT
    public:
        SimulationThread(MujocoContext& mujContext);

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
        std::atomic<bool> running_;
        std::atomic<bool> paused_;
        int maxSimulationTime_ = -1;  // -1 means no limit
        std::atomic<bool> publishImagesEnabled_{true};

        static constexpr int kControlDecimation = 10;
        static constexpr double kTimestepPolicy = 0.02;
};

}  // namespace spqr
