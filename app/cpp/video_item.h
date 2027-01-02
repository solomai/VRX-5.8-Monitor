// SPDX-License-Identifier: GPL-2.0-only
// Live video. The render thread itself takes from the core the lines it has not seen and updates only them in the texture.
#pragma once
#include <QQuickRhiItem>
#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>

#include "core_bridge.h"

class VideoItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(CoreBridge *core MEMBER core NOTIFY changed)
    Q_PROPERTY(double light MEMBER light NOTIFY changed)  // 1: normal brightness, less: a frozen frame
    Q_PROPERTY(double brightness MEMBER brightness NOTIFY changed)
    Q_PROPERTY(double contrast MEMBER contrast NOTIFY changed)
    Q_PROPERTY(double saturation MEMBER saturation NOTIFY changed)

public:
    explicit VideoItem(QQuickItem *parent = nullptr) : QQuickRhiItem(parent) {
        connect(this, &VideoItem::changed, this, &QQuickItem::update);
        connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow *window) {
            if (!window) return;
            connect(window, &QWindow::visibilityChanged, this, &VideoItem::moved);
            window->installEventFilter(this);
            exposed_ = window->isExposed();
        });
    }
    QQuickRhiItemRenderer *createRenderer() override;

    CoreBridge *core = nullptr;
    double light = 1, brightness = 0, contrast = 0, saturation = 0;

signals:
    void changed();

protected:
    void geometryChange(const QRectF &now, const QRectF &was) override {
        QQuickRhiItem::geometryChange(now, was);
        if (now.size() != was.size()) moved();
    }
    // On another workspace the window is still "visible", only the system no longer asks for frames
    bool eventFilter(QObject *from, QEvent *event) override {
        if (from == window() && event->type() == QEvent::Expose && window()->isExposed() != exposed_) exposed_ = !exposed_, moved();
        return QQuickRhiItem::eventFilter(from, event);
    }

private:
    // Everything for drawing is made anew. If the picture stands meanwhile, that is not because the screen cannot keep up
    void moved() {
        if (core) vrx_view_changed(core->core());
    }
    bool exposed_ = false;
};
