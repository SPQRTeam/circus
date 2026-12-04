
#include <QSurfaceFormat>

#include "AppWindow.h"
#include "CircusApplication.h"
#include "Constants.h"

int main(int argc, char** argv) {
    spqr::CircusApplication app(argc, argv);
    app.setApplicationName(spqr::appName);

    spqr::AppWindow window(argc, argv);
    // Size when it leaves full screen: the smallest one, a little taller
    window.resize(window.minimumSizeHint() + QSize(0, 200));
    window.showMaximized();

    return app.exec();
}
