#pragma once

#include <QEvent>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <algorithm>
#include <cmath>
#include <map>

#include "frontend/Floating.h"

namespace spqr {

// Button of the side bar, with its label written vertically.
class SideBarButton : public QToolButton {
    public:
        SideBarButton(const QString& text, QWidget* parent) : QToolButton(parent) {
            setText(text);
            setCheckable(true);
            setCursor(Qt::PointingHandCursor);
            setAttribute(Qt::WA_Hover);
        }

        QSize sizeHint() const override {
            return QSize(fontMetrics().height() + 18, fontMetrics().horizontalAdvance(text()) + 28);
        }

    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            const QRectF button = QRectF(rect()).adjusted(3, 0, -3, 0);
            p.setPen(Qt::NoPen);
            p.setBrush(isChecked() ? QColor("#333748") : underMouse() ? QColor("#2a2d3a") : QColor(Qt::transparent));
            p.drawRoundedRect(button, floating::kButtonRadius, floating::kButtonRadius);
            if (isChecked()) {  // accent on its left side
                p.setBrush(floating::kAccent);
                p.drawRoundedRect(QRectF(button.left() + 2, button.top() + 8, 3, button.height() - 16), 1.5, 1.5);
            }
            p.setPen(isChecked() || underMouse() ? QColor("#e6e6e6") : QColor("#8a8d93"));
            p.translate(width(), 0);
            p.rotate(90);  // reads top to bottom
            p.drawText(QRect(0, 0, height(), width()), Qt::AlignCenter, text());
        }
};

// Panels floating over the right side of the 3D view, without resizing it: a strip of buttons, one
// per panel, and the panel open next to it, with its title on top. A button opens its panel (it
// slides out), clicking it again closes it. Starts closed. Its rounded background and its shadow
// are painted here; the panels and the strip are transparent over it.
class SideBar : public QWidget {
    public:
        /// @param area The widget the side bar floats over, on its right side; it follows its size.
        explicit SideBar(QWidget* area) : QWidget(area) {
            body = new QWidget(this);  // clips the panel sliding out
            panels = new QStackedWidget(body);
            panels->setObjectName("sidePanel");
            strip = new QWidget(body);
            strip->setObjectName("sideBarStrip");
            buttons = new QVBoxLayout(strip);
            buttons->setContentsMargins(0, 8, 0, 8);
            buttons->setSpacing(2);
            buttons->addStretch(1);

            slide = new QVariantAnimation(this);
            slide->setDuration(260);
            slide->setEasingCurve(QEasingCurve::OutCubic);
            connect(slide, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
                openness = value.toDouble();
                place();
            });
            area->installEventFilter(this);
            place();
        }

        /**
         * @brief Adds a panel, with its button below those already there.
         * @param panel The panel, without side margins of its own; the side bar takes ownership of it.
         * @param title Its title, on top of it and on its button.
         */
        void addPanel(QWidget* panel, const QString& title) {
            // The side margins are the page's, so that the title and the panel line up
            QWidget* page = new QWidget(panels);
            QVBoxLayout* layout = new QVBoxLayout(page);
            layout->setContentsMargins(kPageMargin, 0, kPageMargin, 0);
            layout->setSpacing(0);
            QLabel* heading = new QLabel(title, page);
            heading->setObjectName("panelTitle");
            heading->setIndent(0);
            layout->addWidget(heading);
            panel->setParent(page);
            layout->addWidget(panel, 1);
            panels->addWidget(page);

            SideBarButton* button = new SideBarButton(title, strip);
            buttons->insertWidget(buttons->count() - 1, button);
            pages[panel] = {page, button};
            connect(button, &QToolButton::clicked, this, [this, page] { toggle(page); });
            place();
        }

        /// Adds a line below the last button, to set the next ones apart.
        void addSeparator() {
            QFrame* line = new QFrame(strip);
            line->setFixedHeight(1);
            line->setStyleSheet("background: #33364a; margin: 0 8px;");
            buttons->insertWidget(buttons->count() - 1, line);
        }

        /// Smallest size of the 3D view that shows the side bar open with any of its panels whole.
        QSize minimumAreaSize() const {
            int height = 0;
            for (const auto& [panel, entry] : pages)
                height = std::max(height, entry.first->minimumSizeHint().height());
            return {kMargin + kPanelWidth + strip->sizeHint().width() + kMargin, top + height + kMargin};
        }

        /// Sets how far from the top of the 3D view the side bar starts (below the tool bar).
        void setTop(int y) {
            top = y;
            place();
        }

        /// Removes a panel added with addPanel, and deletes it with its button.
        void removePanel(QWidget* panel) {
            auto [page, button] = pages.at(panel);
            if (panels->currentWidget() == page && open)
                toggle(page);
            delete button;
            delete page;
            pages.erase(panel);
        }

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override {
            if (watched == parent() && event->type() == QEvent::Resize)
                place();
            return QWidget::eventFilter(watched, event);
        }

        void paintEvent(QPaintEvent*) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            const QRectF body = QRectF(rect()).adjusted(kShadow, kShadow, -kShadow, -kShadow);
            floating::paint(p, body, [] {});
        }

    private:
        static constexpr int kMargin = floating::kMargin;
        static constexpr int kShadow = floating::kShadow;
        static constexpr int kRadius = floating::kRadius;
        static constexpr int kPanelWidth = 560;
        static constexpr int kPageMargin = 16;  // left and right of the title and of the panel

        // Opens page, or closes the side bar if page is the one open
        void toggle(QWidget* page) {
            const bool wasOpen = open;
            open = !(open && panels->currentWidget() == page);
            panels->setCurrentWidget(page);
            for (auto& [panel, entry] : pages)
                entry.second->setChecked(open && entry.first == page);
            if (open != wasOpen) {
                slide->stop();
                slide->setStartValue(openness);
                slide->setEndValue(open ? 1.0 : 0.0);
                slide->start();
            }
        }

        // Geometry for the parent's size and the opening: the panel slides out from under the strip,
        // clipped by the body, whose left edge moves with it
        void place() {
            const QWidget* area = parentWidget();
            const int stripWidth = strip->sizeHint().width();
            const int bodyWidth = stripWidth + static_cast<int>(std::lround(openness * kPanelWidth));
            const int bodyHeight = std::max(area->height() - top - kMargin, 1);
            const int inset = kMargin - kShadow;
            setGeometry(area->width() - inset - bodyWidth - 2 * kShadow, top - kShadow, bodyWidth + 2 * kShadow, bodyHeight + 2 * kShadow);
            body->setGeometry(kShadow, kShadow, bodyWidth, bodyHeight);
            strip->setGeometry(bodyWidth - stripWidth, 0, stripWidth, bodyHeight);
            panels->setGeometry(bodyWidth - stripWidth - kPanelWidth, 0, kPanelWidth, bodyHeight);
            panels->setVisible(openness > 0.0);
            raise();
            update();
        }

        QWidget* body;
        QStackedWidget* panels;
        QWidget* strip;
        QVBoxLayout* buttons;
        QVariantAnimation* slide;
        double openness = 0.0;  // 0 closed, 1 open
        int top = kMargin;      // of the body, in the 3D view
        bool open = false;
        std::map<QWidget*, std::pair<QWidget*, SideBarButton*>> pages;  // panel -> its page, its button
};

}  // namespace spqr
