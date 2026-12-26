// SPDX-License-Identifier: GPL-2.0-only
// Live video. The render thread itself takes from the core the lines it has not seen and updates only them in the texture.
#pragma once
#include <QQuickRhiItem>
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
    }
    QQuickRhiItemRenderer *createRenderer() override;

    CoreBridge *core = nullptr;
    double light = 1, brightness = 0, contrast = 0, saturation = 0;

signals:
    void changed();
};
