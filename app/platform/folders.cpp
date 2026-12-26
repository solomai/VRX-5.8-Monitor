// SPDX-License-Identifier: GPL-2.0-only
#include "platform/folders.h"

#include <QByteArray>
#include <QJniObject>
#include <QtCore/private/qandroidextras_p.h>
#include <QtCore/qcoreapplication_platform.h>
#include <algorithm>
#include <cerrno>

namespace vrx::app {
namespace {

constexpr const char *kClass = "org/vrx/app/Folders";
constexpr int kPick = 0x5658;  // so as not to clash with Qt's own requests
auto context() { return QNativeInterface::QAndroidApplication::context(); }
QJniObject text(const char *utf8) { return QJniObject::fromString(QString::fromUtf8(utf8)); }

int32_t create(void *, const char *folder, const char *name, char *made, uint32_t n) {
    const QByteArray answer = QJniObject::callStaticMethod<jstring>(kClass, "create", "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                                                                    context().object(), text(folder).object<jstring>(), text(name).object<jstring>()).toString().toUtf8();
    const qsizetype space = answer.indexOf(' ');
    const int code = answer.left(space).toInt();  // no space: the whole line
    if (space < 0) return code < 0 ? code : -EIO;
    const QByteArray file = answer.mid(space + 1);
    if (file.size() >= qsizetype(n)) {  // an address the core will not fit
        QJniObject::callStaticMethod<void>(kClass, "close", "(I)V", jint(code));
        QJniObject::callStaticMethod<void>(kClass, "remove", "(Landroid/content/Context;Ljava/lang/String;)V", context().object(), text(file.constData()).object<jstring>());
        return -ENAMETOOLONG;
    }
    std::copy_n(file.constData(), file.size() + 1, made);
    return code;
}

void close(void *, int32_t descriptor) { QJniObject::callStaticMethod<void>(kClass, "close", "(I)V", jint(descriptor)); }

void remove(void *, const char *file) {
    QJniObject::callStaticMethod<void>(kClass, "remove", "(Landroid/content/Context;Ljava/lang/String;)V", context().object(), text(file).object<jstring>());
}

int64_t free_bytes(void *, const char *folder) {
    return QJniObject::callStaticMethod<jlong>(kClass, "free", "(Landroid/content/Context;Ljava/lang/String;)J", context().object(), text(folder).object<jstring>());
}

}  // namespace

const vrx_folder_host *folder_host() {
    static constexpr vrx_folder_host host{nullptr, create, close, remove, free_bytes};
    return &host;
}

bool can_pick_folder() { return QJniObject::callStaticMethod<jboolean>(kClass, "available", "(Landroid/content/Context;)Z", context().object()); }

void pick_folder(const QString &now, QObject *owner, std::function<void(const QString &)> done) {
    const QJniObject intent = QJniObject::callStaticObjectMethod(kClass, "picker", "(Ljava/lang/String;)Landroid/content/Intent;", QJniObject::fromString(now).object<jstring>());
    if (!intent.isValid()) return;
    QtAndroidPrivate::startActivity(intent, kPick, [owner, done = std::move(done)](int, int result, const QJniObject &answer) {
        constexpr int kOk = -1;  // Activity.RESULT_OK
        if (result != kOk) return;
        const QString folder = QJniObject::callStaticMethod<jstring>(kClass, "take", "(Landroid/content/Context;Landroid/content/Intent;)Ljava/lang/String;",
                                                                    context().object(), answer.object()).toString();
        if (folder.isEmpty()) return vrx_log("folders: the system gave no lasting access to the chosen folder");
        QMetaObject::invokeMethod(owner, [done, folder] { done(folder); }, Qt::QueuedConnection);
    });
}

QString folder_name(const QString &folder) {
    return QJniObject::callStaticMethod<jstring>(kClass, "name", "(Landroid/content/Context;Ljava/lang/String;)Ljava/lang/String;",
                                                 context().object(), QJniObject::fromString(folder).object<jstring>()).toString();
}

}  // namespace vrx::app
