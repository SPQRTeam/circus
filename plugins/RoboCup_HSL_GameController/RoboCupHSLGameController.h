#pragma once

#include "GameControllerBridge.h"
#include "GameControllerTool.h"
#include "Plugin.h"

namespace spqr {

// RoboCup Humanoid League: the official GameController (external/GameController) with its automatic
// referee, and its operator panel. The timings of the games are the GameController's params.
class RoboCupHSLGameController : public Plugin {
    public:
        ~RoboCupHSLGameController() override {
            GameControllerBridge::instance().unbind();
        }

        void start(const SimulationConfig& config, MujocoContext* mujContext) override {
            soccer_ = config.soccer;
            if (!soccer_) {
                GameControllerBridge::instance().unbind();  // general environments have no game
                return;
            }
            GameControllerBridge::instance().configure(config);
            GameControllerBridge::instance().bindMujoco(mujContext);
        }

        void step() override {
            GameControllerBridge::instance().update();
        }

        QWidget* createPanel(QWidget* parent) override {
            if (!soccer_)
                return nullptr;
            QWidget* panel = new GameControllerTool(parent);
            panel->setWindowTitle("GameController");  // label of its button in the side bar
            return panel;
        }

    private:
        bool soccer_ = true;
};

}  // namespace spqr
