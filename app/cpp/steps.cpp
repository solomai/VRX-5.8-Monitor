// SPDX-License-Identifier: GPL-2.0-only
#include "steps.h"

#include <QCoreApplication>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <cstdio>

#include "core_bridge.h"
#include "host.h"

static void measure(QQuickWindow *window, const QString &name) {
    const vrx_state s = qmlEngine(window)->singletonInstance<CoreBridge *>("Vrx", "Core")->read();
    std::printf("%s: latency %.1f ms, 99 %% %.1f ms; draws %.0f/s, fields %.0f/s; age %.1f, largest %.1f ms; lost %llu + %llu + %llu of %llu\n",
                name.toUtf8().constData(), s.delay_ms, s.delay_p99_ms, s.draw_rate, s.field_rate, s.age_ms, s.age_max_ms,
                static_cast<unsigned long long>(s.banks_lost), static_cast<unsigned long long>(s.demod_lost),
                static_cast<unsigned long long>(s.decode_lost), static_cast<unsigned long long>(s.banks));
    std::fflush(stdout);
}

void play(QQuickWindow *window, QStringList steps) {
    if (steps.isEmpty()) return QCoreApplication::exit(0);
    const QString step = steps.takeFirst(), what = step.section(':', 0, 0), value = step.section(':', 1);
    int pause = 60;
    bool ok = true;
    if (what == "wait") {
        pause = value.toInt();
    } else if (what == "measure") {
        QTimer::singleShot(value.section(',', 1).toInt(), window, [=] {
            measure(window, value.section(',', 0, 0));
            play(window, steps);
        });
        return;
#ifdef VRX_DEV
    } else if (what == "sim") {
        auto *const core = qmlEngine(window)->singletonInstance<CoreBridge *>("Vrx", "Core");
        QVariantMap sim = core->property("simulator").toMap();
        sim[value.section('=', 0, 0)] = value.section('=', 1);
        core->setSimulator(sim);
    } else if (what == "state") {
        qmlEngine(window)->singletonInstance<CoreBridge *>("Vrx", "Core")->pretend(value);
    } else if (what == "smooth") {
        QVariantMap all;
        for (const QString &one : value.split('/')) {
            QVariantList numbers;
            for (const QString &n : one.section('=', 1).split(',')) numbers += n.toInt();
            all[one.section('=', 0, 0)] = numbers.size() == 1 ? numbers[0] : QVariant(numbers);
        }
        qmlEngine(window)->singletonInstance<CoreBridge *>("Vrx", "Core")->pretendSmoothness(all);
    } else if (what == "adapters") {
        QVariantList all;
        for (int k = 1; k <= value.toInt(); k++) all += QVariantMap{{"id", QString("1-%1").arg(k)}, {"port", QString("1-%1").arg(k)}, {"usb3", true}, {"used", k == 1}, {"wanted", false}};
        ok = qmlEngine(window)->singletonInstance<CoreBridge *>("Vrx", "Core")->setProperty("adapters", all);
#endif
    } else if (what == "size") {
        window->resize(value.section(',', 0, 0).toInt(), value.section(',', 1).toInt());
    } else if (what == "window") {
        value == "min" ? window->showMinimized() : window->showNormal();
    } else if (what == "block") {
        QThread::msleep(value.toUInt());
    } else if (what == "shot") {
        ok = window->grabWindow().save(value);
    } else if (what == "set") {
        ok = qmlEngine(window)->singletonInstance<QObject *>("Vrx", "Store")->setProperty(value.section('=', 0, 0).toUtf8(), value.section('=', 1));
    } else if (what == "call") {
        ok = QMetaObject::invokeMethod(qmlEngine(window)->singletonInstance<QObject *>("Vrx", "Store"), value.toUtf8().constData());
    } else if (what == "key") {
        const int key = QKeySequence(value)[0].key();
        for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, key, Qt::NoModifier, Host::scanCode(value), Host::scanCode(value), 0);  // the second is for macOS
            QCoreApplication::sendEvent(window, &event);
        }
    } else if (what == "click") {
        const QPointF at(value.section(',', 0, 0).toDouble(), value.section(',', 1).toDouble());
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &event);
        }
    } else if (what == "wheel") {
        const QPointF at(value.section(',', 0, 0).toDouble(), value.section(',', 1, 1).toDouble());
        QWheelEvent event(at, window->mapToGlobal(at), {}, {0, -120 * value.section(',', 2).toInt()}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &event);
    } else {
        ok = false;
    }
    if (!ok) {
        std::fprintf(stderr, "Step failed: %s\n", step.toUtf8().constData());
        return QCoreApplication::exit(2);
    }
    QTimer::singleShot(pause, window, [=] { play(window, steps); });
}
