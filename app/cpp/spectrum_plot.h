// SPDX-License-Identifier: GPL-2.0-only
// The spectrum graph line. Graph.qml draws the grid, the labels and the channels.
#pragma once
#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>

#include "core_bridge.h"

class SpectrumPlot : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(CoreBridge *core READ core WRITE setCore NOTIFY changed)
    Q_PROPERTY(double lo MEMBER lo_ NOTIFY changed)      // MHz
    Q_PROPERTY(double hi MEMBER hi_ NOTIFY changed)
    Q_PROPERTY(double span MEMBER span_ NOTIFY changed)  // dB at the top edge
    Q_PROPERTY(QColor line MEMBER line_ NOTIFY changed)
    Q_PROPERTY(QColor video MEMBER video_ NOTIFY changed)
    Q_PROPERTY(QColor digital MEMBER digital_ NOTIFY changed)
    Q_PROPERTY(QColor wifi MEMBER wifi_ NOTIFY changed)

public:
    explicit SpectrumPlot(QQuickItem *parent = nullptr);
    CoreBridge *core() const { return core_; }
    void setCore(CoreBridge *core);
    void paint(QPainter *painter) override;

signals:
    void changed();

private:
    QPointer<CoreBridge> core_;
    double lo_ = VRX_SPECTRUM_LOW_MHZ, hi_ = 5960, span_ = 40;
    QColor line_, video_, digital_, wifi_;
};
