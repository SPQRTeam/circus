#pragma once

#include "GameControllerBridge.h"
#include "GameControllerTool.h"
#include "Plugin.h"

namespace spqr {

// RoboCup Humanoid League: the official GameController (external/GameController) with its automatic
// referee, and its operator panel. Settings: the game section of simulation.yaml.
class RoboCupHSLGameController : public Plugin {
    public:
        ~RoboCupHSLGameController() override {
            GameControllerBridge::instance().unbind();
        }

        void start(const SimulationConfig& config, MujocoContext* mujContext) override {
            GameControllerBridge::instance().configure(config, GameConfig::load(config.settings["game"]));
            GameControllerBridge::instance().bindMujoco(mujContext);
        }

        void step() override {
            GameControllerBridge::instance().update();
        }

        QWidget* createPanel(QWidget* parent) override {
            QWidget* panel = new GameControllerTool(parent);
            panel->setWindowTitle("GameController");  // label of its button in the side bar
            return panel;
        }
};

}  // namespace spqr
