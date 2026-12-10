/**
 * @file main.cpp
 * @brief Application entry point for WhiskerToolbox.
 */

#include "Main_Window/mainwindow.hpp"

#include "Spike2LoaderRegistration.hpp"
#include "StateManagement/StartupTrace.hpp"
#include "color_scheme.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QPalette>
#include <QSurfaceFormat>
#include <QWindow>
#include <qstylefactory.h>

#include <spdlog/spdlog.h>

#include <algorithm>

#ifndef NDEBUG
#include "LayoutTesting/LayoutSanityChecker.hpp"
#endif

#if defined(__linux__)
// Defined unconditionally on Linux so it overrides libclang_rt.asan's weak
// default even in RelWithDebInfo presets where CMAKE_EXE_LINKER_FLAGS links
// the ASan runtime without per-TU -fsanitize=address compile flags.
// Without protect_shadow_gap=0, ASan's shadow-memory gap collides with NVIDIA
// CUDA Unified Virtual Memory (cudaGetDeviceCount -> Error 2: out of memory).
// In non-ASan builds this function is simply unused.
extern "C" __attribute__((visibility("default"), used)) char const *
__asan_default_options() {
    return "protect_shadow_gap=0:detect_leaks=0";
}
#endif

// Event filter to disable mouse wheel scrolling on combo boxes
class ComboBoxWheelFilter : public QObject {
public:
    explicit ComboBoxWheelFilter(QObject * parent = nullptr)
        : QObject(parent) {}

protected:
    bool eventFilter(QObject * obj, QEvent * event) override {
        if (event->type() == QEvent::Wheel) {
            // Check if the object is a QComboBox or its descendant
            if (qobject_cast<QComboBox *>(obj)) {
                auto * combo = qobject_cast<QComboBox *>(obj);
                // Only block wheel events if the combo box doesn't have focus
                // This allows intentional scrolling when the user has clicked into it
                if (!combo->hasFocus()) {
                    return true;// Filter out the event
                }
            }
        }
        return QObject::eventFilter(obj, event);
    }
};


int main(int argc, char * argv[]) {
    // Parse --debug flag before QApplication to enable verbose logging.
    // Usage: WhiskerToolbox --debug
    bool const debug_logging = std::any_of(argv, argv + argc, [](char const * arg) {
        return std::string_view(arg) == "--debug";
    });
    if (debug_logging) {
        spdlog::set_level(spdlog::level::debug);
        spdlog::debug("Debug logging enabled");
    }

    // https://githubuser0xffff.github.io/Qt-Advanced-Docking-System/doc/user-guide.html#opengl--ads
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    // Register optional Python-backed loader support before JSON-driven data loading.
    registerJsonPythonEnvironmentConfigurator();
    registerSpike2PythonLoaderIfAvailable();

#ifdef Q_OS_LINUX
    // WhiskerToolbox requires OpenGL 4.3 Core Profile (direct rendering).
    // Legacy WSL1 setups often export LIBGL_ALWAYS_INDIRECT=1, which restricts
    // GLX to OpenGL 1.4 and triggers a null-dereference SEGV in Mesa 26.x
    // dri2GalliumConfigQueryb() during QApplication GLX screen initialization.
    if (!qEnvironmentVariableIsEmpty("LIBGL_ALWAYS_INDIRECT") &&
        qgetenv("LIBGL_ALWAYS_INDIRECT") != "0") {
        spdlog::warn(
                "Unsetting LIBGL_ALWAYS_INDIRECT={} (OpenGL 4.3 Core requires direct rendering)",
                qgetenv("LIBGL_ALWAYS_INDIRECT").constData());
        qunsetenv("LIBGL_ALWAYS_INDIRECT");
    }

    // Force X11 backend on Linux for proper Qt Advanced Docking System support.
    // Wayland has issues with translucent overlay widgets and frameless window repositioning
    // used for dock drop indicators. This must be set BEFORE creating QApplication.
    //
    // See these issues for Wayland fix progress:
    //   https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/issues/714
    //   https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/pull/789
    //
    // Users can override by setting WHISKER_USE_WAYLAND=1 environment variable.
    if (qEnvironmentVariableIsEmpty("WHISKER_USE_WAYLAND")) {
        qputenv("QT_QPA_PLATFORM", "xcb");
    } else {
        // On WSLg, WAYLAND_DISPLAY is often set to "wayland-0" while XDG_RUNTIME_DIR
        // is unset and the socket resides in /mnt/wslg/runtime-dir/wayland-0.
        QString const wayland_display = qEnvironmentVariable("WAYLAND_DISPLAY", QStringLiteral("wayland-0"));
        if (!QFileInfo(wayland_display).isAbsolute()) {
            QString const xdg_dir = qEnvironmentVariable("XDG_RUNTIME_DIR");
            bool const xdg_has_socket =
                    !xdg_dir.isEmpty() &&
                    QFileInfo::exists(QDir(xdg_dir).filePath(wayland_display));
            if (!xdg_has_socket) {
                QString const wslg_dir = QStringLiteral("/mnt/wslg/runtime-dir");
                if (QFileInfo::exists(QDir(wslg_dir).filePath(wayland_display))) {
                    spdlog::debug("Using WSLg Wayland runtime directory: {}", wslg_dir.toStdString());
                    qputenv("XDG_RUNTIME_DIR", wslg_dir.toUtf8());
                }
            }
        }
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
            qputenv("QT_QPA_PLATFORM", "wayland;xcb");
        }
    }
#endif

    // Set global OpenGL format for the application
    QSurfaceFormat format;
    format.setOption(QSurfaceFormat::DebugContext);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(4, 3);// Use 4.3 for SpatialOverlayOpenGLWidget compatibility
    format.setSamples(4);
    format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication a(argc, argv);

    // Install global event filter to disable accidental mouse wheel scrolling on combo boxes
    auto * wheelFilter = new ComboBoxWheelFilter(&a);
    a.installEventFilter(wheelFilter);

#ifndef NDEBUG
    // Layout sanity checker — logs warnings when widgets are squished below minimumSizeHint
    LayoutSanityChecker layoutChecker(&a);
#endif

    //a.setStyle("Fusion");

#ifdef __linux__
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
#endif

    //QFile file(":/my_stylesheet.qss");
    //file.open(QFile::ReadOnly);
    //QString styleSheet { QLatin1String(file.readAll()) };
    //a.setStyleSheet(styleSheet);

    QApplication::setStyle(QStyleFactory::create("fusion"));

    QPalette const palette = create_palette();

    QApplication::setPalette(palette);

    StateManagement::logStartupPhase("before MainWindow construction");
    MainWindow w;
    StateManagement::logStartupPhase("after MainWindow construction");

    // This should prevent window from closing and reopening with first
    // OpenGL widget initialization.
    // alone on WSL this didn't work, but adding dummy OpenGL
    // widget to main window did

    // Force the MainWindow to create its native OS window handle immediately.
    //w.winId();

    // Explicitly tell the native window it will be hosting OpenGL content.
    // This prevents Qt from destroying and recreating the window later
    // when the first QOpenGLWidget is dynamically docked.
    //if (auto* handle = w.windowHandle()) {
    //    handle->setSurfaceType(QSurface::OpenGLSurface);
    //    handle->setFormat(QSurfaceFormat::defaultFormat());
    //}

    w.show();
    StateManagement::logStartupPhase("after w.show()");
    StateManagement::logWindowState("after w.show()", &w);

    StateManagement::logStartupPhase("before QApplication::exec()");
    return QApplication::exec();
}
