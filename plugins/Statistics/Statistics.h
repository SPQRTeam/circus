#pragma once

#include <atomic>
#include <memory>

#include "Plugin.h"
#include "StatisticsPanel.h"

namespace spqr {

// How the simulation is doing: physics steps a second against real time, load of circus and of its robots'
// containers (CPU, GPU, RAM, VRAM), frames a second each camera sends. In its panel.
class Statistics : public Plugin {
    public:
        void start(const SimulationConfig& config, MujocoContext* mujContext) override {
            (void)config;
            timestep_ = mujContext->model->opt.timestep;
        }

        void step() override {
            steps_->fetch_add(1, std::memory_order_relaxed);
        }

        QWidget* createPanel(QWidget* parent) override {
            QWidget* panel = new StatisticsPanel(steps_, timestep_, parent);
            panel->setWindowTitle("Statistics");  // label of its button in the side bar
            return panel;
        }

    private:
        // Shared with the panel, which the side bar may keep a moment longer than the plugin
        std::shared_ptr<std::atomic<uint64_t>> steps_ = std::make_shared<std::atomic<uint64_t>>(0);
        double timestep_ = 0.0;
};

}  // namespace spqr
