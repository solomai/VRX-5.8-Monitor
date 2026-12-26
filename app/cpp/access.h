// SPDX-License-Identifier: GPL-2.0-only
// Access to the adapter. On PC the vrx-setup program next to the app checks and grants it; here we only launch it.
// On Android the system asks for permission.
#pragma once
#include <QObject>
#include <QtQml/qqmlregistration.h>

class Access : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool able READ able CONSTANT)            // there is someone to grant access
    Q_PROPERTY(bool busy READ busy NOTIFY changed)      // installing right now
    Q_PROPERTY(bool network READ network NOTIFY changed)  // the PC is connected to the network through the adapter right now

public:
    using QObject::QObject;
    static bool able();
    bool busy() const { return busy_; }
    bool network() const { return network_; }

    Q_INVOKABLE void look();   // no access. PC: whether the network goes through the adapter. Android: we show the first request ourselves
    Q_INVOKABLE void allow();  // the system will ask for consent, then finished

signals:
    void changed();
    void finished(const QString &result);  // done, replug: needs reconnecting, refused: the user declined, failed

private:
    bool busy_ = false, network_ = false;
};
