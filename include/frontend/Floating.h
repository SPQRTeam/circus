#pragma once

#include <QEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

namespace spqr::floating {

// Look of the panels floating over the 3D view (tool bar, side bar)
constexpr int kMargin = 10;  // between the edges of the 3D view and the body of a panel
constexpr int kShadow = 8;   // room for the shadow, around the body
constexpr int kRadius = 10;
constexpr int kButtonRadius = 6;  // of the buttons on the panels (also in the style sheet of AppWindow)
inline const QColor kAccent{"#93b7be"};  // marks what is selected or has the focus
inline const QColor kBackground{"#1e2029"};
inline const QColor kBorder{"#33364a"};

/**
 * @brief Paints the shadow and the rounded background of a floating panel.
 * @param p Painter of the panel, antialiased.
 * @param body Rectangle of the body, kShadow inside the panel's rectangle.
 * @param fill Optional: paints over the background, clipped to its rounded shape, before the border.
 */
template <typename Fill>
void paint(QPainter& p, const QRectF& body, Fill fill) {
    // Soft shadow: rings growing out of the body, fading
    p.setPen(Qt::NoPen);
    for (int i = kShadow; i > 0; --i) {
        p.setBrush(QColor(0, 0, 0, 4 + 3 * (kShadow - i) / 2));
        p.drawRoundedRect(body.adjusted(-i, -i + 2, i, i + 2), kRadius + i, kRadius + i);
    }
    QPainterPath shape;
    shape.addRoundedRect(body, kRadius, kRadius);
    p.fillPath(shape, kBackground);
    p.save();
    p.setClipPath(shape);
    fill();
    p.restore();
    p.setPen(QPen(kBorder, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
}

}  // namespace spqr::floating

namespace spqr {

// A bar floating over the top of the 3D view, across its whole width.
class FloatingBar : public QWidget {
    public:
        /// @param area The widget the bar floats over; it follows its size.
        explicit FloatingBar(QWidget* area) : QWidget(area) {
            row = new QHBoxLayout(this);
            row->setContentsMargins(floating::kShadow + 10, floating::kShadow + 6, floating::kShadow + 10, floating::kShadow + 6);
            row->setSpacing(8);
            area->installEventFilter(this);
        }

        /// The row the controls go in.
        QHBoxLayout* layout() const {
            return row;
        }

        /// Bottom edge of the bar's body, in the 3D view.
        int bottom() const {
            return floating::kMargin + sizeHint().height() - 2 * floating::kShadow;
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
            floating::paint(p, QRectF(rect()).adjusted(floating::kShadow, floating::kShadow, -floating::kShadow, -floating::kShadow), [] {});
        }

    private:
        void place() {
            const int inset = floating::kMargin - floating::kShadow;
            setGeometry(inset, inset, parentWidget()->width() - 2 * inset, sizeHint().height());
            raise();
        }

        QHBoxLayout* row;
};

}  // namespace spqr
