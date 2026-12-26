// SPDX-License-Identifier: GPL-2.0-only
#include "access.h"

#ifdef Q_OS_ANDROID

#include <QGuiApplication>

#include "platform/usb.h"

bool Access::able() { return true; }
void Access::look() {
    // The app is not in front: the system request that appears when the adapter is connected is already above it
    if (QGuiApplication::applicationState() == Qt::ApplicationActive) allow();
}
void Access::allow() { vrx::app::ask_usb(); }  // the core will notice the consent by itself

#else

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#include "platform/system.h"
#include "tools/setup/codes.h"
#include "vrx/core.h"

using namespace vrx::setup;

static QString program() {
#ifdef Q_OS_WIN
    return QCoreApplication::applicationDirPath() + "/vrx-setup.exe";
#else
    return QCoreApplication::applicationDirPath() + "/vrx-setup";
#endif
}

bool Access::able() {
    static const bool found = QFileInfo(program()).isExecutable();
    return found;
}

void Access::look() {
    if (!able()) return;
    auto *const check = new QProcess(this);
    connect(check, &QProcess::finished, this, [this, check](int code, QProcess::ExitStatus status) {
        vrx_log(check->readAllStandardOutput().trimmed().constData());
        if (status != QProcess::NormalExit) vrx_log("setup: the check has crashed");
        const bool network = code == kNeededNetwork;
        if (std::exchange(network_, network) != network) emit changed();
        check->deleteLater();
    });
    connect(check, &QProcess::errorOccurred, check, [check](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        vrx_log(("setup: the check does not start: " + check->errorString()).toUtf8().constData());
        check->deleteLater();
    });
    check->start(program(), {"check"});
}

void Access::allow() {
    if (busy_ || !able()) return;
    busy_ = true;
    emit changed();
    vrx::app::run_as_admin(program(), "install", this, [this](int code) {
        vrx_log(code == vrx::app::kRefused      ? "setup: install refused by the user"
                : code == vrx::app::kNotStarted ? "setup: install does not start"
                                                : QByteArray("setup: install finished with " + QByteArray::number(code)).constData());
        busy_ = false;
        emit changed();
        emit finished(code == kDone ? "done" : code == kReplug ? "replug" : code == vrx::app::kRefused ? "refused" : "failed");
        look();
    });
}

#endif
