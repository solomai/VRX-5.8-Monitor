// SPDX-License-Identifier: GPL-2.0-only
#include <QCommandLineParser>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTimer>
#include <clocale>
#include <cmath>
#include <memory>
#include <utility>
#ifdef Q_OS_ANDROID
#include <QtCore/qcoreapplication_platform.h>
#include <sys/system_properties.h>
#endif
#ifdef Q_OS_WIN
#include <rhi/qrhi.h>
#include <windows.h>
#endif

#include "core_bridge.h"
#include "host.h"
#include "one_line.h"
#include "platform/system.h"
#include "steps.h"

// Qt and QML messages also go to the log: otherwise an error in QML would go unnoticed
static QtMessageHandler to_console = nullptr;
static void to_log(QtMsgType type, const QMessageLogContext &context, const QString &text) {
    if (type != QtDebugMsg) {
        const std::string line = "qt: " + one_line(text.toStdString());
        vrx_log(line.c_str());
        // Qt ends the process right after this, on Windows so that a crash handler does not see it. The second time: there was no
        // room for the line in the log's queue, and now there may be
        if (type == QtFatalMsg && !vrx_log_flush(200)) vrx_log(line.c_str()), vrx_log_flush(200);
    }
    if (to_console) to_console(type, context, text);
}

static bool cpuFits() {
#if defined(__x86_64__) && !defined(Q_OS_ANDROID)
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#else
    return true;
#endif
}

static QString media_folder(QStandardPaths::StandardLocation kind) {
    QString folder = QStandardPaths::writableLocation(kind);
#ifdef Q_OS_ANDROID
    // Qt offers the app's own folder, but the gallery does not see it. A shared one before Android 11 needs a separate permission
    if (QNativeInterface::QAndroidApplication::sdkVersion() >= 30) {
        const auto name = QJniObject::fromString(kind == QStandardPaths::MoviesLocation ? "Movies" : "Pictures");
        const auto shared = QJniObject::callStaticObjectMethod("android/os/Environment", "getExternalStoragePublicDirectory",
                                                               "(Ljava/lang/String;)Ljava/io/File;", name.object<jstring>());
        if (shared.isValid()) folder = shared.toString();
    }
#endif
    return folder + "/VRX";
}

// The picture cannot go more smoothly than the screen refreshes, and a device that saves power is slower. A screen may change its rate
// by itself every few seconds, so the log is told once a minute at most
static void note_screen(const QQuickWindow *window) {
    static QString told;
    const QScreen *const screen = window->screen();
    if (!screen) return;
    const QString power = vrx::app::power();
    const QString now = QStringLiteral("screen: %1 Hz, %2 x %3").arg(screen->refreshRate(), 0, 'f', 0).arg(std::lround(screen->size().width() * screen->devicePixelRatio())).arg(std::lround(screen->size().height() * screen->devicePixelRatio()))
                        + (power.isEmpty() ? QString() : ", " + power);
    if (now != std::exchange(told, now)) vrx_log(now.toUtf8().constData());
}

int main(int argc, char *argv[]) {
    if (!cpuFits()) {  // before the first core call: otherwise it would simply crash
#ifdef Q_OS_WIN
        MessageBoxW(nullptr, L"A processor with AVX2 is required: 4th generation Intel Core, AMD Ryzen or newer.", L"VRX 5.8 Monitor", MB_ICONERROR);
#else
        qCritical("A processor with AVX2 is required: 4th generation Intel Core, AMD Ryzen or newer.");
#endif
        return 2;
    }
    // Output without waiting for vsync: a strip goes to the screen at once, not with the next monitor refresh
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setSwapInterval(0);
#ifdef VRX_DEV
    // OpenGL ES, as on a phone: another branch of Qt builds the shaders for it. On Linux together with QT_XCB_GL_INTEGRATION=xcb_egl
    if (qEnvironmentVariableIsSet("VRX_GLES")) format.setRenderableType(QSurfaceFormat::OpenGLES);
#endif
    QSurfaceFormat::setDefaultFormat(format);

    // Destroyed after the engine and Qt itself, which still write while they close
    const struct LastLines {
        ~LastLines() { vrx_log_flush(200); }
    } last_lines;
    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");  // on Ubuntu Qt takes the system locale, while numbers in the log and the metrics must use a dot
    QGuiApplication::setApplicationName("VRX");
    QGuiApplication::setApplicationVersion(VRX_VERSION);
    QGuiApplication::setDesktopFileName("vrx");  // Wayland finds the icon by it
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#ifndef Q_OS_MACOS  // there the icon comes from the app itself, and this one would replace it with a smaller one
    QIcon logo;  // sizes up to 48 px are drawn simpler, so we take the ready ones instead of shrinking the large one
    for (const int side : {16, 24, 32, 48, 64, 128, 256}) logo.addFile(QString(":/logo/%1.png").arg(side));
    QGuiApplication::setWindowIcon(logo);
#endif
    QQuickStyle::setStyle("Basic");
    QFontDatabase::addApplicationFont(":/fonts/Inter-Regular.ttf");
    QFontDatabase::addApplicationFont(":/fonts/Inter-SemiBold.ttf");
    Host::options.settings = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/settings.ini";
    Host::options.videos = media_folder(QStandardPaths::MoviesLocation);
    Host::options.shots = media_folder(QStandardPaths::PicturesLocation);
    Host::options.documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    Host::options.log = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/log";
    Host::options.shared = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/vrx-log.txt";
    std::unique_ptr<QTemporaryDir> scratch;
    QString language;

    QStringList steps;
#ifdef Q_OS_ANDROID
    Host::options.mobile = true;
    // The Android emulator's OpenGL ES loses some elements, Vulkan draws correctly there
    char emulator[PROP_VALUE_MAX] = {};
    if (__system_property_get("ro.boot.qemu", emulator) > 0 && emulator[0] == '1')
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
#else
    QCommandLineParser args;
    args.addHelpOption();
    args.addVersionOption();
    args.addOptions({{"lang", "Language, dictionary code: en, uk, de", "lang"}, {"size", "Window size", "WxH", "1280x800"}, {"mobile", "Android look"},
                     {"shot", "Save a window snapshot and exit", "png"}, {"wait", "Pause before the snapshot, ms", "ms", "2500"},
                     {"do", "Check steps: app/cpp/steps.h", "steps"}, {"settings", "Settings file", "ini"}, {"log", "Log folder", "folder"}, {"aside", "Window beyond the screen edge, out of the way"}});
#ifdef VRX_DEV
    args.addOption({"sim", "Start with the simulator instead of the adapter"});
#endif
    args.process(app);
#ifdef VRX_DEV
    Host::options.simulator = args.isSet("sim");
#endif
    const QStringList size = args.value("size").split('x');
    Host::options.size = QSize(size.value(0).toInt(), size.value(1).toInt());
    Host::options.mobile = args.isSet("mobile");
    if (args.isSet("lang")) language = args.value("lang");
    if (args.isSet("shot")) steps = QStringList{"wait:" + args.value("wait"), "shot:" + args.value("shot")};
    if (args.isSet("do")) steps = args.value("do").split(';', Qt::SkipEmptyParts);
    Host::options.quiet = !steps.isEmpty();
    if (args.isSet("settings")) {
        Host::options.settings = args.value("settings");
    } else if (Host::options.quiet) {  // a check does not read or change the user's settings
        scratch = std::make_unique<QTemporaryDir>();
        Host::options.settings = scratch->filePath("settings.ini");
        Host::options.videos = Host::options.shots = scratch->filePath("files");
    }
    if (args.isSet("log")) Host::options.log = args.value("log");
    else if (Host::options.quiet) Host::options.log.clear();
    Host::options.aside = args.isSet("aside");
#endif
    if (language.isEmpty()) language = QSettings(Host::options.settings, QSettings::IniFormat).value("language").toString();
    if (!QFile::exists(Host::dictionary(language))) language = Host::systemLanguage();  // not chosen yet, or there is no such dictionary
    Host::options.language = language;

    to_console = qInstallMessageHandler(to_log);
    // Android: in the background reception stops, and the system may end the app itself at any time
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &app, [away = false](Qt::ApplicationState state) mutable {
        const bool now = state == Qt::ApplicationSuspended || (away && state != Qt::ApplicationActive);
        if (std::exchange(away, now) == now) return;
        vrx_log(now ? "app: in the background" : "app: back on the screen");
        if (now) vrx_log_flush(50);
    });
#ifdef Q_OS_WIN
    // Hundreds of drawings per second take a third less CPU time through Direct3D 12 than through 11, which Qt prefers.
    // A graphics card or a driver without it stays with 11.
    if (QRhiD3D12InitParams with; !qEnvironmentVariableIsSet("QSG_RHI_BACKEND") && QRhi::probe(QRhi::D3D12, &with))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D12);
#endif
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Vrx", "Main");
    auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (window && !steps.isEmpty()) QTimer::singleShot(0, window, [=] { play(window, steps); });
    if (window) {
        auto *const often = new QTimer(window);
        QObject::connect(often, &QTimer::timeout, window, [=] { note_screen(window); });
        often->start(60000), note_screen(window);
    }
    const int code = app.exec();
    // The core is stopped first, so the adapter and the files are released at once. Then the graphics driver may hold the
    // process for a few seconds: its background threads have the lowest priority and wait long for their turn under full
    // CPU load
    if (window) {
        window->hide();
        engine.singletonInstance<CoreBridge *>("Vrx", "Core")->shutdown();
    }
    return code;
}
