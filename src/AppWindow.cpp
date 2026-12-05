#include "AppWindow.h"

#include <qaction.h>
#include <unistd.h>

#include <QElapsedTimer>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QTimer>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#ifdef __GNUC__
#include <cxxabi.h>
#include <execinfo.h>
#endif

#include "CircusNetwork.h"
#include "CommandConsole.h"
#include "Constants.h"
#include "MujocoContext.h"
#include "RobotManager.h"
#include "SceneParser.h"
#include "Team.h"

namespace spqr {

namespace {

// Dark theme of the window.
constexpr const char* kStyle = R"(
QMainWindow { background: #1e2029; }
QWidget#sidePanel { background: transparent; }
QWidget#sidePanel QScrollBar:vertical { background: transparent; width: 8px; margin: 0; }
QWidget#sidePanel QScrollBar::handle:vertical { background: #3a3e4f; border-radius: 4px; min-height: 24px; }
QWidget#sidePanel QScrollBar::add-line:vertical, QWidget#sidePanel QScrollBar::sub-line:vertical { height: 0; }
QWidget#sidePanel QScrollBar::add-page:vertical, QWidget#sidePanel QScrollBar::sub-page:vertical { background: none; }
QWidget#sideBarStrip { background: transparent; }
QWidget#sideBarStrip QToolButton { font-size: 12px; }
QWidget#toolBar QPushButton { background: #2a2d3a; color: #e6e6e6; border: 1px solid #3a3e4f; border-radius: 6px; padding: 5px 18px; font-size: 12px; }
QWidget#toolBar QPushButton:hover { background: #333748; }
QWidget#toolBar QPushButton:disabled { background: #23252f; color: #6b6e7d; }
QLabel#simTime { color: #c8cbd0; font-family: monospace; font-size: 12px; padding-left: 10px; }
QLabel#stats { color: #c8cbd0; font-family: monospace; font-size: 12px; }
QLabel#placeholder { background: #141517; color: #5c5f64; font-size: 20px; }
QWidget#console QPlainTextEdit { background: #15161d; color: #d0d3d8; border: 1px solid #33364a; border-radius: 4px; font-family: monospace; font-size: 11px; }
QWidget#console QLineEdit { background: #15161d; color: #ffffff; border: 1px solid #3a3e4f; border-radius: 4px; padding: 6px; font-family: monospace; font-size: 11px; }
QWidget#console QLineEdit:focus { border-color: #93b7be; }
QLabel#panelTitle { color: #e6e6e6; font-size: 17px; font-weight: 600; padding: 14px 0 6px 0; }
QLabel#consoleCommands { font-size: 12px; }
)";

}  // namespace

AppWindow::AppWindow(int& argc, char** argv) : QMainWindow() {
    std::signal(SIGTERM, signalHandler);
    std::signal(SIGINT, signalHandler);
    std::signal(SIGSEGV, signalHandler);
    std::signal(SIGABRT, signalHandler);

    std::optional<std::string> scenePath;
    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--scene" && i + 1 < argc)
            scenePath = argv[++i];
        else if (arg == "--config" && i + 1 < argc)
            configDir_ = std::filesystem::absolute(argv[++i]).string();
        else if (arg == "--paths" && i + 1 < argc)
            pathsConfigPath_ = argv[++i];
        else if (arg == "--connect-mode" && i + 1 < argc)
            connectMode_ = argv[++i];  // TODO: forse si può aggiungere come variabile d'ambiente??
        else if (arg == "--no-images")
            publishImages_ = false;
    }

    setStyleSheet(kStyle);
    QWidget* central = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setCentralWidget(central);

    simulationArea = new QWidget(central);
    simulationLayout = new QHBoxLayout(simulationArea);
    simulationLayout->setContentsMargins(0, 0, 0, 0);
    simulationLayout->setSpacing(0);
    viewportPlaceholder = new QLabel("Open a scene to start", central);
    viewportPlaceholder->setObjectName("placeholder");
    viewportPlaceholder->setAlignment(Qt::AlignCenter);
    simulationLayout->addWidget(viewportPlaceholder, 1);
    layout->addWidget(simulationArea, 1);

    // Floating over the 3D view: the tool bar on top, the side bar on the right
    toolBar = new FloatingBar(simulationArea);
    toolBar->setObjectName("toolBar");
    QHBoxLayout* tools = toolBar->layout();
    QPushButton* openButton = new QPushButton("Open", toolBar);
    playPauseButton = new QPushButton("Play", toolBar);
    playPauseButton->setEnabled(false);
    // Same width for both buttons, that of the longest label ("Pause")
    playPauseButton->setText("Pause");
    playPauseButton->ensurePolished();
    const int buttonWidth = playPauseButton->sizeHint().width();
    playPauseButton->setText("Play");
    openButton->setFixedWidth(buttonWidth);
    playPauseButton->setFixedWidth(buttonWidth);
    simTimeLabel = new QLabel("Sim time  --:--.-", toolBar);
    simTimeLabel->setObjectName("simTime");
    tools->addWidget(openButton);
    tools->addWidget(playPauseButton);
    tools->addStretch(1);  // buttons on the left, sim time and stats on the right
    tools->addWidget(simTimeLabel);
    tools->addSpacing(16);
    QLabel* statsLabel = new QLabel(toolBar);
    statsLabel->setObjectName("stats");
    statsLabel->setTextFormat(Qt::RichText);
    statsLabel->setToolTip("Circus and its robots' containers; RAM and VRAM out of the machine's total");
    tools->addWidget(statsLabel);
    connect(openButton, &QPushButton::clicked, this, &AppWindow::openScene);
    connect(playPauseButton, &QPushButton::clicked, this, [this]() { playing ? pauseSimulation() : playSimulation(); });

    // The console always first, set apart from the panels of the plugins
    sideBar = new SideBar(simulationArea);
    sideBar->setTop(toolBar->bottom() + floating::kMargin);
    sideBar->addPanel(new ConsoleWidget(sideBar), "Console");
    sideBar->addSeparator();
    updateMinimumSize();

    QTimer* clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, [this] {
        if (!mujContext)
            return;
        const double time = mujContext->data->time;
        simTimeLabel->setText(
            QString("Sim time  %1:%2").arg(static_cast<int>(time) / 60, 2, 10, QChar('0')).arg(std::fmod(time, 60.0), 4, 'f', 1, QChar('0')));
    });
    clock->start(100);

    // Once a second: physics steps per second against the expected ones (1 / timestep, in real
    // time), and the load of circus with its robots.
    QTimer* statsTimer = new QTimer(this);
    connect(statsTimer, &QTimer::timeout, this,
            [this, statsLabel, monitor = std::make_shared<SystemMonitor>(), wall = QElapsedTimer(), lastSimTime = 0.0]() mutable {
                QString frequency = "Freq --";
                if (mujContext) {
                    const double timestep = mujContext->model->opt.timestep;
                    const double simTime = mujContext->data->time;
                    const double elapsed = wall.isValid() ? wall.restart() / 1000.0 : 0.0;
                    const double rate = elapsed > 0.0 ? std::max(0.0, simTime - lastSimTime) / timestep / elapsed : 0.0;
                    const double expected = 1.0 / timestep;
                    if (!wall.isValid())
                        wall.start();
                    lastSimTime = simTime;
                    // Yellow below 90% of the expected rate, red below 50%
                    const char* color = !playing || rate >= 0.9 * expected ? "#c8cbd0" : rate >= 0.5 * expected ? "#facc15" : "#ef4444";
                    frequency = QString("Freq <span style='color:%1'>%2</span> / %3 Hz").arg(color).arg(rate, 0, 'f', 0).arg(expected, 0, 'f', 0);
                }
                // Load of circus and of the robots' containers
                std::vector<std::string> containers;
                for (const std::shared_ptr<Robot>& robot : RobotManager::instance().getRobots())
                    if (robot->container)
                        containers.push_back(robot->container->getId());
                const SystemMonitor::Usage usage = monitor->sample(containers);
                const bool gpu = usage.gpuPercent >= 0;
                statsLabel->setText(
                    QString("%1&nbsp;&nbsp;&nbsp;CPU %2%&nbsp;&nbsp;&nbsp;GPU %3&nbsp;&nbsp;&nbsp;RAM %4 / %5 "
                            "GB&nbsp;&nbsp;&nbsp;VRAM %6")
                        .arg(frequency)
                        .arg(usage.cpuPercent, 0, 'f', 0)
                        .arg(gpu ? QString::number(usage.gpuPercent) + "%" : QString("--"))
                        .arg(usage.ramGiB, 0, 'f', 1)
                        .arg(usage.ramTotalGiB, 0, 'f', 1)
                        .arg(gpu ? QString("%1 / %2 GB").arg(usage.vramGiB, 0, 'f', 1).arg(usage.vramTotalGiB, 0, 'f', 1) : QString("--")));
                updateMinimumSize();  // the stats change the width of the tool bar
            });
    statsTimer->start(1000);

    if (scenePath) {
        // A scene name is looked up in <config>/scenes; anything else is a path to the scene file
        if (!std::filesystem::exists(*scenePath))
            scenePath = configDir_ + "/scenes/" + *scenePath + ".yaml";
        QString fileArg = QString::fromLocal8Bit(scenePath->c_str());
        loadScene(fileArg);
    }
}

void AppWindow::openScene() {
    QString fileName
        = QFileDialog::getOpenFileName(this, tr("Open Scene File"), QString::fromStdString(configDir_ + "/scenes/"), tr("YAML Files (*.yaml)"));
    if (!fileName.isEmpty()) {
        loadScene(fileName);
    }
}

void AppWindow::cleanupSharedMemory() {
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(sharedMemoryPath), ec);
    if (ec) {
        std::cerr << "Failed to clean " << sharedMemoryPath << ": " << ec.message() << std::endl;
    }
}

void AppWindow::updateMinimumSize() {
    // The tool bar whole, and the side bar open with any panel whole, next to a strip of the 3D view
    constexpr int kViewWidth = 240;
    const QSize side = sideBar->minimumAreaSize();
    const int toolsWidth = toolBar->sizeHint().width() + 2 * (floating::kMargin - floating::kShadow);
    simulationArea->setMinimumSize(std::max(side.width() + kViewWidth, toolsWidth), side.height());
}

void AppWindow::loadScene(const QString& yaml_file) {
    try {
        TeamManager::instance().clear();

        if (sim) {
            sim->stop();
            sim.reset();
        }

        viewport.reset();  // before the MuJoCo context it renders

        viewportPlaceholder->hide();

        SceneParser parser(yaml_file.toStdString(), configDir_);
        std::string xmlScene = parser.buildMuJoCoXml();

        mujContext = std::make_unique<MujocoContext>(xmlScene);
        viewport = std::make_unique<SimulationViewport>(*mujContext);
        viewport->setCamerasEnabled(publishImages_);

        // The plugins of the new scene, each with its panel in the side bar
        for (QWidget* panel : pluginPanels)
            sideBar->removePanel(panel);
        pluginPanels.clear();
        plugins.clear();
        const SimulationConfig& simulationConfig = parser.getSceneInfo().simulationConfig;
        for (const std::string& name : simulationConfig.plugins) {
            plugins.push_back(createPlugin(name));
            plugins.back()->start(simulationConfig, mujContext.get());
            if (QWidget* panel = plugins.back()->createPanel(sideBar)) {
                sideBar->addPanel(panel, panel->windowTitle());
                pluginPanels.push_back(panel);
            }
        }
        updateMinimumSize();

        CommandConsole::instance().configure(parser.getSceneInfo().simulationConfig);
        CommandConsole::instance().bindMujoco(mujContext.get());

        simulationLayout->insertWidget(0, viewport.get(), 1);
        sideBar->raise();  // above the new 3D view
        toolBar->raise();

        sim = std::make_unique<SimulationThread>(*mujContext, plugins);
        sim->setPublishImages(publishImages_);

        connect(
            sim.get(), &SimulationThread::allRobotsReadySignal, this,
            [this]() {
                if (sim) {
                    std::cout << "Starting simulation!" << std::endl;
                    sim->start();
                }
            },
            Qt::QueuedConnection);

        // Ensure the shared memory directory exists and is writable by the current user.
        // Docker bind mounts create missing host dirs as root, so remove and recreate if needed.
        if (connectMode_ == "shm") {
            const std::filesystem::path shmDir(sharedMemoryPath);
            cleanupSharedMemory();

            std::error_code ec;
            std::filesystem::create_directories(shmDir, ec);
            if (ec || access(shmDir.c_str(), W_OK) != 0) {
                throw std::runtime_error(shmDir.string() + " is not writable by the current user. Remove it (sudo rm -rf " + shmDir.string()
                                         + ") and load the scene again.");
            }

            CircusNetwork::instance().init();
            RobotManager::instance().bindMujoco(mujContext.get(), connectMode_);  // memo: this must be run before starting the communications server

        } else {  // socket mode

            CircusNetwork::instance().init();
            RobotManager::instance().bindMujoco(mujContext.get(), connectMode_);  // memo: this must be run before starting the communications server
            RobotManager::instance().initializeSocket(frameworkCommunicationPort);
        }

        std::cout << "Starting containers..." << std::endl;
        RobotManager::instance().startContainers(configDir_ + "/framework.yaml", pathsConfigPath_, connectMode_);

        std::cout << "Simulation starting with " << connectMode_ << " connection mode..." << std::endl;
        std::cout << "Camera images: " << (publishImages_ ? "ENABLED" : "DISABLED (--no-images)") << std::endl;
        std::cout << "Connecting Robots..." << std::endl;
        RobotManager::instance().waitRobotConnections();

        std::cout << "Waiting Robots are Ready..." << std::endl;
        RobotManager::instance().receiveCommandMessages();

        // Set initial simulation state (playing when scene is loaded)
        setPlaying(true);

    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Error", QString("Error loading scene: %1").arg(e.what()));
    } catch (...) {
        QMessageBox::critical(this, "Error", "Unknown error loading scene");
    }
}

void AppWindow::playSimulation() {
    if (sim && sim->isRunning()) {
        sim->play();
        setPlaying(true);
    }
}

void AppWindow::pauseSimulation() {
    if (sim && sim->isRunning()) {
        sim->pause();
        setPlaying(false);
    }
}

void AppWindow::setPlaying(bool isPlaying) {
    playing = isPlaying;
    playPauseButton->setEnabled(true);
    playPauseButton->setText(playing ? "Pause" : "Play");
}

void AppWindow::signalHandler(int signal) {
    // Get signal name
    const char* signalName = "UNKNOWN";
    switch (signal) {
        case SIGSEGV:
            signalName = "SIGSEGV (Segmentation fault)";
            break;
        case SIGABRT:
            signalName = "SIGABRT (Abort)";
            break;
        case SIGTERM:
            signalName = "SIGTERM (Terminated)";
            break;
        case SIGINT:
            signalName = "SIGINT (Interrupt)";
            break;
        case SIGFPE:
            signalName = "SIGFPE (Floating point exception)";
            break;
        case SIGILL:
            signalName = "SIGILL (Illegal instruction)";
            break;
        case SIGBUS:
            signalName = "SIGBUS (Bus error)";
            break;
    }

    std::cerr << "\n========================================" << std::endl;
    std::cerr << "[CRASH] Signal received: " << signalName << std::endl;
    std::cerr << "========================================" << std::endl;

#ifdef __GNUC__
    // Print backtrace
    std::cerr << "\nBacktrace:" << std::endl;
    void* callstack[128];
    int frames = backtrace(callstack, 128);
    char** symbols = backtrace_symbols(callstack, frames);

    if (symbols) {
        for (int i = 0; i < frames; ++i) {
            // Try to demangle C++ symbols
            char* mangled = nullptr;
            char* offset_begin = nullptr;
            char* offset_end = nullptr;

            // Find parentheses and +address offset surrounding mangled name
            for (char* p = symbols[i]; *p; ++p) {
                if (*p == '(') {
                    mangled = p + 1;
                } else if (*p == '+') {
                    offset_begin = p;
                } else if (*p == ')' && offset_begin) {
                    offset_end = p;
                    break;
                }
            }

            if (mangled && offset_begin && offset_end && mangled < offset_begin) {
                *offset_begin = '\0';
                int status;
                char* demangled = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
                if (status == 0 && demangled) {
                    std::cerr << "  [" << i << "] " << demangled << " +" << (offset_begin + 1) << std::endl;
                    std::free(demangled);
                } else {
                    std::cerr << "  [" << i << "] " << symbols[i] << std::endl;
                }
            } else {
                std::cerr << "  [" << i << "] " << symbols[i] << std::endl;
            }
        }
        std::free(symbols);
    }
    std::cerr << std::endl;
#endif

    std::cerr << "Cleaning up resources..." << std::endl;
    std::cerr.flush();

    TeamManager::instance().clear();
    cleanupSharedMemory();

    std::cerr << "Cleanup complete. Re-raising signal." << std::endl;
    std::cerr.flush();

    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

AppWindow::~AppWindow() {
    if (sim != nullptr && sim->isRunning())
        sim->stop();
    TeamManager::instance().clear();
    cleanupSharedMemory();
}

}  // namespace spqr
