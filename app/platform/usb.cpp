// SPDX-License-Identifier: GPL-2.0-only
#include "platform/usb.h"

#include <QByteArray>
#include <QJniEnvironment>
#include <QJniObject>
#include <QList>
#include <QString>
#include <QtCore/qcoreapplication_platform.h>
#include <algorithm>

namespace vrx::app {
namespace {

constexpr const char *kClass = "org/vrx/app/Usb";
auto context() { return QNativeInterface::QAndroidApplication::context(); }

uint32_t list(void *, vrx_usb_device *out, uint32_t n) {
    const QByteArray all = QJniObject::callStaticMethod<jstring>(kClass, "list", "(Landroid/content/Context;)Ljava/lang/String;", context().object()).toString().toLatin1();
    uint32_t count = 0;
    for (const QByteArray &line : all.split('\n')) {
        const QList<QByteArray> parts = line.split(' ');
        if (parts.size() != 4 || count == n || parts[0].size() >= qsizetype(sizeof out->name)) continue;
        vrx_usb_device &d = out[count++];
        d = {.name = {}, .vendor = parts[1].toUInt(), .product = parts[2].toUInt(), .usb3 = parts[3].toUInt()};
        std::copy(parts[0].begin(), parts[0].end(), d.name);
    }
    return count;
}

int32_t open(void *, const char *name) {
    const QJniObject text = QJniObject::fromString(QString::fromLatin1(name));
    return QJniObject::callStaticMethod<jint>(kClass, "open", "(Landroid/content/Context;Ljava/lang/String;)I", context().object(), text.object<jstring>());
}

// Only Java knows how the permission request and the opening ended
void said(JNIEnv *, jclass, jstring text) { vrx_log(("usb: " + QJniObject(text).toString()).toUtf8().constData()); }

void close(void *, int32_t descriptor) { QJniObject::callStaticMethod<void>(kClass, "close", "(I)V", jint(descriptor)); }

}  // namespace

const vrx_usb_host *usb_host() {
    static constexpr vrx_usb_host host{nullptr, list, open, close};
    static const JNINativeMethod methods[] = {{"said", "(Ljava/lang/String;)V", reinterpret_cast<void *>(said)}};
    QJniEnvironment().registerNativeMethods(kClass, methods, 1);
    return &host;
}

bool ask_usb() { return QJniObject::callStaticMethod<jboolean>(kClass, "ask", "(Landroid/content/Context;)Z", context().object()); }

}  // namespace vrx::app
