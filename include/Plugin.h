#pragma once

#include <QWidget>
#include <memory>
#include <string>

#include "MujocoContext.h"
#include "SceneParser.h"

namespace spqr {

// A feature that is not part of the simulator itself, such as the rules of a competition. Plugins
// live in plugins/<name>/ and are enabled per simulation in simulation.yaml (plugins.<name>).
// Each scene opened gets new instances of the enabled plugins.
class Plugin {
    public:
        virtual ~Plugin() = default;

        /**
         * @brief Starts the plugin on the scene just opened, before the simulation runs (GUI thread).
         * @param config Settings of the simulation; config.settings is the whole simulation.yaml,
         *        for the plugin's own settings.
         * @param mujContext The MuJoCo model and data of the scene.
         */
        virtual void start(const SimulationConfig& config, MujocoContext* mujContext) = 0;

        /// Called after every physics step, on the simulation thread with the MuJoCo data locked.
        virtual void step() {}

        /**
         * @brief Creates the plugin's panel for the side bar (GUI thread).
         * @param parent Parent of the panel.
         * @return The panel, whose windowTitle labels its button, or nullptr if the plugin has none.
         */
        virtual QWidget* createPanel(QWidget* parent) {
            (void)parent;
            return nullptr;
        }
};

/**
 * @brief Creates a plugin by name (see plugins/Plugins.cpp).
 * @param name Name of the plugin, that of its folder in plugins/.
 * @return The plugin.
 * @throws std::runtime_error if there is no plugin with this name.
 */
std::unique_ptr<Plugin> createPlugin(const std::string& name);

}  // namespace spqr
