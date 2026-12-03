#pragma once
#include <mujoco/mujoco.h>
#include <qboxlayout.h>
#include <qtmetamacros.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QTabWidget>
#include <QObject>
#include <QVBoxLayout>
#include <QVariantList>
#include <QVariantMap>
#include <memory>
#include <string>

#include "Constants.h"
#include "MujocoContext.h"
#include "SimulationThread.h"
#include "SimulationViewport.h"
#include "frontend/game_controller_panel_column/GameControllerPanelColumnContainer.h"
#include "frontend/game_controller_panel_header/GameControllerPanelHeaderContainer.h"
#include "frontend/GameControllerTool.h"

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
        /// Shows whether the simulation runs on the play/pause button.
        void setPlaying(bool playing);
        static void signalHandler(int signal);

        static void cleanupSharedMemory();

        QVBoxLayout* mainLayout = nullptr;
        QHBoxLayout* contentLayout = nullptr;
        QWidget* viewportContainer = nullptr;
        QLabel* viewportPlaceholder = nullptr;

        GameControllerPanelColumnContainer* gameControllerPanelColumnContainer = nullptr;
        GameControllerPanelHeaderContainer* gameControllerPanelHeaderContainer = nullptr;

        QTabWidget* tabs = nullptr;  // "Simulation": 3D view; "Game Controller": the operator panel
        QPushButton* playPauseButton = nullptr;
        bool playing = false;

        std::unique_ptr<MujocoContext> mujContext;
        std::unique_ptr<SimulationViewport> viewport;
        std::unique_ptr<SimulationThread> sim;

        std::string configDir_ = std::string(PROJECT_ROOT) + "/resources/config";  // --config, see README
        std::string pathsConfigPath_ = spqr::pathsConfigPath;
        std::string connectMode_ = "shm";
        bool publishImages_ = true;  // false with --no-images
};

}  // namespace spqr
