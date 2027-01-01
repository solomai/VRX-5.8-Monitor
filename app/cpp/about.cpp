// SPDX-License-Identifier: GPL-2.0-only
#include "about.h"

#include <QMutex>
#include <QSysInfo>
#include <cstring>
#include <thread>
#if defined(__x86_64__)
#include <cpuid.h>
#endif

#ifdef Q_OS_ANDROID
#include <sys/system_properties.h>
#endif
#ifdef Q_OS_MACOS
#include <sys/sysctl.h>
#endif

#include "vrx/core.h"

static QMutex mutex;
static QString renderer_name;

static QString cpu() {
    QString name = QSysInfo::currentCpuArchitecture();
#if defined(__x86_64__)
    unsigned int words[12] = {};
    bool good = true;
    for (unsigned int k = 0; k < 3; k++) good &= __get_cpuid(0x80000002 + k, &words[4 * k], &words[4 * k + 1], &words[4 * k + 2], &words[4 * k + 3]) != 0;
    char text[sizeof words + 1] = {};
    std::memcpy(text, words, sizeof words);
    if (good) name = QString::fromLatin1(text).simplified();
#endif
#ifdef Q_OS_MACOS
    char brand[128] = {};
    size_t size = sizeof brand - 1;
    if (sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0) == 0) name = QString::fromUtf8(brand);
#endif
    return name + ", " + QString::number(std::thread::hardware_concurrency()) + " threads";
}

static QString os() {
#ifdef Q_OS_ANDROID  // prettyProductName() does not tell the model
    const auto property = [](const char *name) {
        char value[PROP_VALUE_MAX] = {};
        __system_property_get(name, value);
        return QString::fromUtf8(value);
    };
    return property("ro.product.manufacturer") + " " + property("ro.product.model") + ", Android " + QSysInfo::productVersion();
#else
    return QSysInfo::prettyProductName();
#endif
}

QString about::text() {
    QMutexLocker lock(&mutex);
    const QString core = qstrcmp(VRX_VERSION, vrx_version()) ? QStringLiteral(", core ") + vrx_version() : QString();  // usually the same
    QString all = QStringLiteral("VRX " VRX_FULL_VERSION ", built " VRX_BUILT "%1, Qt %2\nSystem: %3, kernel %4\nProcessor: %5").arg(core, qVersion(), os(), QSysInfo::kernelVersion(), cpu());
    if (!renderer_name.isEmpty()) all += "\nGraphics: " + renderer_name;  // unknown until the first frame
    return all;
}

void about::video(const QString &renderer) {
    {
        QMutexLocker lock(&mutex);
        if (renderer == renderer_name) return;
        renderer_name = renderer;
    }
    vrx_log(("graphics: " + renderer).toUtf8().constData());
}
