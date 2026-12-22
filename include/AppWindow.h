#pragma once
#include <mujoco/mujoco.h>
#include <qboxlayout.h>
#include <qtmetamacros.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QObject>
#include <QPushButton>
#include <QVBoxLayout>
#include <QVariantList>
#include <QVariantMap>
#include <memory>
#include <string>

#include "CameraRenderer.h"
#include "Constants.h"
#include "MujocoContext.h"
#include "Plugin.h"
#include "SimulationThread.h"
#include "SimulationViewport.h"
#include "frontend/ConsoleWidget.h"
#include "frontend/Floating.h"
#include "frontend/SideBar.h"

namespace spqr {

class AppWindow : public QMainWindow {
        Q_OBJECT

    public:
        AppWindow(int& argc, char** argv);
        ~AppWindow();

    private slots:
        void openScene();
        void playSimulation();
        void pauseSimulation();

    private:
        void loadScene(const QString& yaml_file);
        /// Sets the smallest size of the window at which the bars and the panels show whole.
        void updateMinimumSize();
        /// Shows whether the simulation runs on the play/pause button.
        void setPlaying(bool playing);
        static void signalHandler(int signal);

        static void cleanupSharedMemory();

        // Floating over the 3D view: the tool bar (Open, Play/Pause, sim time) centred on top,
        // and the side bar (the console and the panels of the plugins) on the right.
        QHBoxLayout* simulationLayout = nullptr;  // 3D view (or placeholder) | side bar
        QWidget* simulationArea = nullptr;        // the 3D view, under the floating bars
        SideBar* sideBar = nullptr;
        FloatingBar* toolBar = nullptr;
        QLabel* viewportPlaceholder = nullptr;
        QPushButton* playPauseButton = nullptr;
        QLabel* simTimeLabel = nullptr;
        bool playing = false;

        std::unique_ptr<MujocoContext> mujContext;
        std::unique_ptr<SimulationViewport> viewport;
        std::unique_ptr<CameraRenderer> cameraRenderer;  // from the start of the simulation, unless --no-images
        std::unique_ptr<SimulationThread> sim;
        std::vector<std::unique_ptr<Plugin>> plugins;  // of the scene, enabled in simulation.yaml
        std::vector<QWidget*> pluginPanels;            // their panels in the side bar

        std::string configDir_ = std::string(PROJECT_ROOT) + "/resources/config";  // --config, see README
        std::string pathsConfigPath_ = spqr::pathsConfigPath;
        std::string connectMode_ = "shm";
        bool publishImages_ = true;  // false with --no-images
};

}  // namespace spqr
