// SPDX-License-Identifier: GPL-2.0-only
#include "platform/system.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <type_traits>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <mmsystem.h>
#include <shlobj.h>

#include <QDir>
#include <QThread>
#include <QThreadPool>
#include <QWindow>
#include <QGuiApplication>
#include <shellapi.h>
#elif defined(__ANDROID__)
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#elif defined(__APPLE__)
#include <AudioToolbox/AudioQueue.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

#include <QProcess>
#include <QThread>
#include <QThreadPool>
#include <utility>
#else
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QFileInfo>
#include <QProcess>
#include <QThreadPool>
#include <QUrl>
#include <dlfcn.h>
#endif

namespace vrx::app {

#ifndef __ANDROID__
namespace {

constexpr uint32_t kRate = 48000;

// 880 Hz, 0.12 s, the edges smoothed so it does not click
std::vector<int16_t> tone() {
    constexpr size_t kLength = kRate * 12 / 100, kEdge = kRate / 200;
    std::vector<int16_t> out(kLength);
    for (size_t k = 0; k < kLength; k++) {
        const double edge = std::min(1.0, static_cast<double>(std::min(k, kLength - 1 - k)) / kEdge);
        out[k] = static_cast<int16_t>(9000 * edge * std::sin(2 * std::numbers::pi * 880 * static_cast<double>(k) / kRate));
    }
    return out;
}

}  // namespace
#endif

QString power() {
#if defined(_WIN32)
    SYSTEM_POWER_STATUS now{};
    if (!GetSystemPowerStatus(&now)) return {};
    // The fourth byte is SystemStatusFlag, in older headers it has another name
    if (reinterpret_cast<const BYTE *>(&now)[3] == 1) return QStringLiteral("power saving");
    return now.ACLineStatus == 0 ? QStringLiteral("on battery") : QString();
#elif defined(__ANDROID__)
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    const QJniObject manager = context.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", QJniObject::fromString("power").object<jstring>());
    return manager.isValid() && manager.callMethod<jboolean>("isPowerSaveMode") ? QStringLiteral("power saving") : QString();
#else
    return {};
#endif
}

#ifndef __ANDROID__
void add_to_gallery(const QString &) {}
void share_file(const QString &) {}
#endif

#if defined(_WIN32)

void keep_awake(bool on) { SetThreadExecutionState(on ? ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : ES_CONTINUOUS); }

bool can_beep() { return true; }

void beep() {
    static const std::vector<uint8_t> wav = [] {  // PlaySound plays from memory, so it has to live on
        const std::vector<int16_t> samples = tone();
        const auto bytes = static_cast<uint32_t>(samples.size() * 2);
        std::vector<uint8_t> file(44 + bytes);
        const auto text = [&](size_t at, const char *s) { std::memcpy(&file[at], s, 4); };
        const auto number = [&](size_t at, uint32_t v, size_t size = 4) { std::memcpy(&file[at], &v, size); };
        text(0, "RIFF"), number(4, 36 + bytes), text(8, "WAVE"), text(12, "fmt "), number(16, 16);
        number(20, 1, 2), number(22, 1, 2), number(24, kRate), number(28, kRate * 2), number(32, 2, 2), number(34, 16, 2);
        text(36, "data"), number(40, bytes);
        std::memcpy(&file[44], samples.data(), bytes);
        return file;
    }();
    PlaySoundW(reinterpret_cast<const wchar_t *>(wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

void show_file(const QString &path) {
    QThreadPool::globalInstance()->start([native = QDir::toNativeSeparators(path).toStdWString()] {  // Explorer does not answer at once
        const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        if (PIDLIST_ABSOLUTE file = ILCreateFromPathW(native.c_str())) {
            SHOpenFolderAndSelectItems(file, 0, nullptr, 0);
            ILFree(file);
        }
        if (ready) CoUninitialize();
    });
}

void run_as_admin(const QString &program, const QString &argument, QObject *context, std::function<void(int)> done) {
    const QWindow *const window = QGuiApplication::focusWindow();
    const HWND owner = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;  // so the Windows request appears in front
    // A separate thread: the system request and the installation take dozens of seconds. The plain QThreadPool for showFile is not occupied
    auto *const thread = QThread::create([=, done = std::move(done), file = QDir::toNativeSeparators(program).toStdWString(), what = argument.toStdWString()] {
        const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        SHELLEXECUTEINFOW run{};
        run.cbSize = sizeof run;
        run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        run.hwnd = owner, run.lpVerb = L"runas", run.lpFile = file.c_str(), run.lpParameters = what.c_str(), run.nShow = SW_HIDE;
        int code = kNotStarted;
        if (ShellExecuteExW(&run) && run.hProcess) {
            DWORD result = 0;
            WaitForSingleObject(run.hProcess, INFINITE);
            if (GetExitCodeProcess(run.hProcess, &result)) code = static_cast<int>(result);
            CloseHandle(run.hProcess);
        } else if (GetLastError() == ERROR_CANCELLED) {
            code = kRefused;
        }
        if (ready) CoUninitialize();
        QMetaObject::invokeMethod(context, [done, code] { done(code); });
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

#elif defined(__ANDROID__)

void keep_awake(bool on) {
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([on] {
        const QJniObject activity = QNativeInterface::QAndroidApplication::context();
        const QJniObject window = activity.callObjectMethod("getWindow", "()Landroid/view/Window;");
        constexpr jint kKeepScreenOn = 0x80;
        if (window.isValid()) window.callMethod<void>(on ? "addFlags" : "clearFlags", "(I)V", kKeepScreenOn);
    });
}

bool can_beep() { return true; }
void beep() {
    constexpr jint kMusic = 3, kVolume = 80, kBeep = 24, kMs = 120;  // STREAM_MUSIC, TONE_PROP_BEEP
    static const QJniObject tone("android/media/ToneGenerator", "(II)V", kMusic, kVolume);
    if (tone.isValid()) tone.callMethod<jboolean>("startTone", "(II)Z", kBeep, kMs);
}

static void with_file(const char *what, const QString &path) {
    QJniObject::callStaticMethod<void>("org/vrx/app/Files", what, "(Landroid/content/Context;Ljava/lang/String;)V",
                                       QNativeInterface::QAndroidApplication::context().object(), QJniObject::fromString(path).object<jstring>());
}
void show_file(const QString &path) { with_file("show", path); }
void add_to_gallery(const QString &path) { with_file("add", path); }
void share_file(const QString &path) { with_file("share", path); }
void run_as_admin(const QString &, const QString &, QObject *, std::function<void(int)> done) { done(kNotStarted); }

#elif defined(__APPLE__)

// While it is held, the system also does not slow down the app when its window is covered. If the app crashes, the system
// lifts it itself
void keep_awake(bool on) {
    static IOPMAssertionID held = kIOPMNullAssertionID;
    if (on == (held != kIOPMNullAssertionID)) return;
    if (on) IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR("VRX 5.8 Monitor: video"), &held);
    else IOPMAssertionRelease(std::exchange(held, IOPMAssertionID{kIOPMNullAssertionID}));
}

bool can_beep() { return true; }

void beep() {
    QThreadPool::globalInstance()->start([] {  // the sound card may take a while to wake up
        static const std::vector<int16_t> samples = tone();
        const auto bytes = static_cast<UInt32>(samples.size() * 2);
        const AudioStreamBasicDescription format{.mSampleRate = kRate, .mFormatID = kAudioFormatLinearPCM,
            .mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked, .mBytesPerPacket = 2, .mFramesPerPacket = 1,
            .mBytesPerFrame = 2, .mChannelsPerFrame = 1, .mBitsPerChannel = 16, .mReserved = 0};
        AudioQueueRef queue = nullptr;
        if (AudioQueueNewOutput(&format, [](void *, AudioQueueRef, AudioQueueBufferRef) {}, nullptr, nullptr, nullptr, 0, &queue) != noErr) return;
        AudioQueueBufferRef buffer = nullptr;
        if (AudioQueueAllocateBuffer(queue, bytes, &buffer) == noErr) {
            std::memcpy(buffer->mAudioData, samples.data(), bytes);
            buffer->mAudioDataByteSize = bytes;
            // Longer than the beep itself: wireless headphones play it later
            if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) == noErr && AudioQueueStart(queue, nullptr) == noErr) QThread::msleep(600);
        }
        AudioQueueDispose(queue, true);
    });
}

void show_file(const QString &path) { QProcess::startDetached("/usr/bin/open", {"-R", path}); }
void run_as_admin(const QString &, const QString &, QObject *, std::function<void(int)> done) { done(kNotStarted); }

#else

// Works the same in GNOME and KDE. If the app crashes, the system lifts the inhibition itself
void keep_awake(bool on) {
    static uint32_t cookie = 0;
    static bool wanted = false;
    if (on == wanted) return;
    wanted = on;
    const auto call = [](const char *method) {
        return QDBusMessage::createMethodCall("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", method);
    };
    const auto release = [call] {
        QDBusMessage message = call("UnInhibit");
        message << cookie;
        QDBusConnection::sessionBus().asyncCall(message);
        cookie = 0;
    };
    if (!on) {
        if (cookie) release();
        return;
    }
    QDBusMessage message = call("Inhibit");
    message << "VRX 5.8 Monitor" << "Video";
    auto *const answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message));
    QObject::connect(answer, &QDBusPendingCallWatcher::finished, answer, [answer, release] {
        const QDBusPendingReply<uint32_t> reply = *answer;
        if (reply.isValid()) {
            if (cookie) release();  // while we waited, it was turned off and on again
            cookie = reply.value();
            if (!wanted) release();
        }
        answer->deleteLater();
    });
}

// The sound library is loaded at run time: the app must start without it, just without the beep
namespace {
struct Format {  // pa_sample_spec
    int format;
    uint32_t rate;
    uint8_t channels;
};
struct Pulse {
    void *(*open)(const char *, const char *, int, const char *, const char *, const Format *, const void *, const void *, int *) = nullptr;
    int (*write)(void *, const void *, size_t, int *) = nullptr;
    int (*drain)(void *, int *) = nullptr;
    void (*close)(void *) = nullptr;
    Pulse() {
        void *const library = dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!library) return;
        const auto load = [library](auto &to, const char *name) { to = reinterpret_cast<std::decay_t<decltype(to)>>(dlsym(library, name)); };
        load(open, "pa_simple_new"), load(write, "pa_simple_write"), load(drain, "pa_simple_drain"), load(close, "pa_simple_free");
    }
    bool ready() const { return open && write && drain && close; }
};
const Pulse &pulse() {
    static const Pulse one;
    return one;
}
}  // namespace

bool can_beep() { return pulse().ready(); }

void beep() {
    if (!can_beep()) return;
    QThreadPool::globalInstance()->start([] {  // playback waits for the sound card
        static const std::vector<int16_t> samples = tone();
        constexpr int kPlayback = 1, kSigned16 = 3;  // PA_STREAM_PLAYBACK, PA_SAMPLE_S16LE
        const Format format{kSigned16, kRate, 1};
        void *const stream = pulse().open(nullptr, "VRX 5.8 Monitor", kPlayback, nullptr, "Warning", &format, nullptr, nullptr, nullptr);
        if (!stream) return;
        pulse().write(stream, samples.data(), samples.size() * 2, nullptr);
        pulse().drain(stream, nullptr);
        pulse().close(stream);
    });
}

void show_file(const QString &path) {
    QDBusMessage message = QDBusMessage::createMethodCall("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems");
    message << QStringList{QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)} << QString();
    auto *const answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message));
    QObject::connect(answer, &QDBusPendingCallWatcher::finished, answer, [answer, path] {
        if (answer->isError()) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path()));  // at least the folder itself
        answer->deleteLater();
    });
}

// polkit shows the password window by the org.vrx.setup.policy rule
void run_as_admin(const QString &program, const QString &argument, QObject *context, std::function<void(int)> done) {
    auto *const run = new QProcess(context);
    const auto finish = [run, done](int code) {
        run->deleteLater();
        done(code == 126 ? kRefused : code == 127 ? kNotStarted : code);  // pkexec's own codes
    };
    QObject::connect(run, &QProcess::finished, run, [finish](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit ? code : kNotStarted); });
    QObject::connect(run, &QProcess::errorOccurred, run, [finish](QProcess::ProcessError error) { if (error == QProcess::FailedToStart) finish(kNotStarted); });
    run->start("pkexec", {program, argument});
}

#endif

}  // namespace vrx::app
