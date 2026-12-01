#pragma once
#include <mujoco/mujoco.h>
#include <qboxlayout.h>
#include <qqmlapplicationengine.h>
#include <qtmetamacros.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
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
#include "frontend/tools_panel/ToolsPanel.h"

namespace spqr {

class GameControllerPanelHeaderContainer;  // only built with the GameController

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
        void setupGameControllerHeader(bool enabled);
        void attachToolsPanel();
        void placeToolsPanel();
        bool eventFilter(QObject* watched, QEvent* event) override;
        static void signalHandler(int signal);

        static void cleanupSharedMemory();

        QVBoxLayout* mainLayout = nullptr;
        QHBoxLayout* contentLayout = nullptr;
        QWidget* viewportContainer = nullptr;
        QLabel* viewportPlaceholder = nullptr;

        GameControllerPanelColumnContainer* gameControllerPanelColumnContainer = nullptr;
        GameControllerPanelHeaderContainer* gameControllerPanelHeaderContainer = nullptr;

        ToolsPanel* toolsPanel = nullptr;
        QWidget* toolsPanelSpace = nullptr;  // room kept in the layout for the collapsed tools panel

        std::unique_ptr<MujocoContext> mujContext;
        std::unique_ptr<SimulationViewport> viewport;
        std::unique_ptr<SimulationThread> sim;

        std::string frameworkConfigPath_ = spqr::frameworkConfigPath;
        std::string pathsConfigPath_ = spqr::pathsConfigPath;
        std::string connectMode_ = "shm";
        bool publishImages_ = true;  // false with --no-images
};

}  // namespace spqr
