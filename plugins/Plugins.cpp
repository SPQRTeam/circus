#include <stdexcept>

#include "Plugin.h"
#include "RoboCup_HSL_GameController/RoboCupHSLGameController.h"

namespace spqr {

// Every plugin of circus, by the name simulation.yaml enables it with
std::unique_ptr<Plugin> createPlugin(const std::string& name) {
    if (name == "RoboCup_HSL_GameController")
        return std::make_unique<RoboCupHSLGameController>();
    throw std::runtime_error("Unknown circus plugin: " + name);
}

}  // namespace spqr
