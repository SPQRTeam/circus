#pragma once

#include <QElapsedTimer>
#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "RobotManager.h"
#include "frontend/SystemMonitor.h"
#include "sensors/Camera.h"

namespace spqr {

// The Statistics panel: refreshed every second, rates are over the last second.
class StatisticsPanel : public QWidget {
    public:
        /**
         * @param steps Physics steps taken so far, counted by the plugin on the simulation thread.
         * @param timestep [s] The physics timestep: 1 / timestep steps a second keep up with real time.
         * @param parent Parent of the panel.
         */
        StatisticsPanel(std::shared_ptr<const std::atomic<uint64_t>> steps, double timestep, QWidget* parent)
            : QWidget(parent), steps_(std::move(steps)), timestep_(timestep) {
            QVBoxLayout* layout = new QVBoxLayout(this);
            layout->setContentsMargins(0, 4, 0, 16);
            label_ = new QLabel(this);
            label_->setTextFormat(Qt::RichText);
            label_->setWordWrap(true);  // the label takes the width of the panel, not that of its text
            layout->addWidget(label_);
            layout->addStretch(1);

            QTimer* timer = new QTimer(this);
            connect(timer, &QTimer::timeout, this, &StatisticsPanel::refresh);
            timer->start(1000);
            wall_.start();
            refresh();
        }

    private:
        static constexpr const char* kText = "#e6e6e6";
        static constexpr const char* kTextDim = "#8a8d93";

        static QString section(const QString& title) {
            return QString("<tr><td colspan='2' style='padding: 10px 0 2px 0; color: %1;'>%2</td></tr>").arg(kTextDim, title.toHtmlEscaped());
        }

        static QString row(const QString& name, const QString& value) {
            return QString("<tr><td style='padding: 2px 14px 2px 0; color: %1; white-space: nowrap;'>%2</td><td style='padding: 2px 0; color: "
                           "%3;'>%4</td></tr>")
                .arg(kTextDim, name.toHtmlEscaped(), kText, value);
        }

        void refresh() {
            const double elapsed = std::max(1e-3, wall_.restart() / 1000.0);
            QString html = "<table cellspacing='0' cellpadding='0'>";

            // Physics: steps a second against those that keep up with real time; yellow below 90%, red below 50%
            const uint64_t steps = steps_->load(std::memory_order_relaxed);
            const double rate = static_cast<double>(steps - lastSteps_) / elapsed;
            const double expected = 1.0 / timestep_;
            lastSteps_ = steps;
            const char* color = rate == 0.0 || rate >= 0.9 * expected ? kText : rate >= 0.5 * expected ? "#facc15" : "#ef4444";
            html += section("Simulation");
            html += row("Physics", QString("<span style='color:%1'>%2</span> / %3 Hz").arg(color).arg(rate, 0, 'f', 0).arg(expected, 0, 'f', 0));
            html += row("Real-time factor", rate == 0.0 ? "paused" : QString::number(rate / expected, 'f', 2));

            // Load of circus and of the robots' containers
            const std::vector<std::shared_ptr<Robot>> robots = RobotManager::instance().getRobots();
            std::vector<std::string> containers;
            for (const std::shared_ptr<Robot>& robot : robots)
                if (robot->container)
                    containers.push_back(robot->container->getId());
            const SystemMonitor::Usage usage = monitor_.sample(containers);
            const bool gpu = usage.gpuPercent >= 0;
            html += section("Load of circus and its robots");
            html += row("CPU", QString("%1%").arg(usage.cpuPercent, 0, 'f', 0));
            html += row("GPU", gpu ? QString("%1%").arg(usage.gpuPercent) : "--");
            html += row("RAM", QString("%1 / %2 GB").arg(usage.ramGiB, 0, 'f', 1).arg(usage.ramTotalGiB, 0, 'f', 1));
            html += row("VRAM", gpu ? QString("%1 / %2 GB").arg(usage.vramGiB, 0, 'f', 1).arg(usage.vramTotalGiB, 0, 'f', 1) : "--");

            // Frames each camera sent to its robot
            html += section("Cameras (frames sent)");
            for (const std::shared_ptr<Robot>& robot : robots) {
                const auto* camera = dynamic_cast<const Camera*>(robot->getSensors()["camera"]);
                if (!camera)
                    continue;
                const uint64_t frames = camera->framesPublished();
                const auto last = lastFrames_.find(robot->name);
                const double fps = last == lastFrames_.end() ? 0.0 : static_cast<double>(frames - last->second) / elapsed;
                lastFrames_[robot->name] = frames;
                html += row(QString::fromStdString(robot->name), QString("%1 fps").arg(fps, 0, 'f', 1));
            }

            label_->setText(html + "</table>");
        }

        std::shared_ptr<const std::atomic<uint64_t>> steps_;
        const double timestep_;
        uint64_t lastSteps_ = 0;
        std::map<std::string, uint64_t> lastFrames_;  // frames each robot's camera had sent at the last refresh
        SystemMonitor monitor_;
        QElapsedTimer wall_;
        QLabel* label_;
};

}  // namespace spqr
