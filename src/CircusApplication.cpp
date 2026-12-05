#include "CircusApplication.h"

#include <QSurfaceFormat>
#include <clocale>

#include "curl/curl.h"

namespace spqr {
CircusApplication::CircusApplication(int& argc, char** argv) : QApplication(argc, argv) {
    // QApplication takes the machine's locale, numbers included: on an Italian one printf, std::to_string and
    // strtod would write and read 0,5 for 0.5, and the scene XML (pugixml writes it, MuJoCo parses it) would break.
    // Numbers are always written with a dot; Qt's own widgets keep the machine's language.
    std::setlocale(LC_NUMERIC, "C");
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSamples(4);
    format.setSwapInterval(1);
    format.setVersion(2, 0);
    format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    format.setRenderableType(QSurfaceFormat::RenderableType::OpenGL);
    format.setProfile(QSurfaceFormat::CompatibilityProfile);
    QSurfaceFormat::setDefaultFormat(format);
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

CircusApplication::~CircusApplication() {
    curl_global_cleanup();
}
}  // namespace spqr
