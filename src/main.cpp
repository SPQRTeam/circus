
#include <QSurfaceFormat>

#include "AppWindow.h"
#include "CircusApplication.h"
#include "Constants.h"

int main(int argc, char** argv) {
    // The cursor library of the pixi environment looks for cursor themes only inside the environment:
    // without the system's, the cursor falls back to the tiny core X one
    if (qEnvironmentVariableIsEmpty("XCURSOR_PATH"))
        qputenv("XCURSOR_PATH", "~/.local/share/icons:~/.icons:/usr/share/icons:/usr/share/pixmaps");
    spqr::CircusApplication app(argc, argv);
    app.setApplicationName(spqr::appName);

    spqr::AppWindow window(argc, argv);
    // Size when it leaves full screen: the smallest one, a little taller
    window.resize(window.minimumSizeHint() + QSize(0, 200));
    window.showMaximized();

    return app.exec();
}
