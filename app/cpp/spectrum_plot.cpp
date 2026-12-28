// SPDX-License-Identifier: GPL-2.0-only
#include "spectrum_plot.h"

#include <QPainter>
#include <QPolygonF>
#include <algorithm>
#include <cmath>

SpectrumPlot::SpectrumPlot(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    connect(this, &SpectrumPlot::changed, this, [this] { update(); });
}

void SpectrumPlot::setCore(CoreBridge *core) {
    if (core == core_) return;
    if (core_) disconnect(core_, nullptr, this, nullptr);
    core_ = core;
    if (core_) connect(core_, &CoreBridge::scanned, this, [this] { update(); });
    emit changed();
}

// The render thread draws, but gui stands still meanwhile, so reading the bridge is safe
void SpectrumPlot::paint(QPainter *painter) {
    if (!core_ || width() < 2 || hi_ <= lo_) return;
    const QList<float> &db = core_->spectrum();
    const int count = int(width());
    // A bar takes the highest point: a narrow signal does not vanish, however small the window
    std::vector<double> top(size_t(count), std::nan(""));
    for (qsizetype p = 0; p < db.size(); p++) {
        const double x = (VRX_SPECTRUM_LOW_MHZ + VRX_SPECTRUM_STEP_MHZ * double(p) - lo_) / (hi_ - lo_) * (count - 1);
        if (x < -0.5 || x > count - 0.5 || std::isnan(db[p])) continue;
        double &t = top[size_t(std::clamp(int(std::lround(x)), 0, count - 1))];
        t = std::isnan(t) ? double(db[p]) : std::max(t, double(db[p]));
    }
    // When there are fewer points than bars, the space between adjacent points is not a break
    const double per_point = VRX_SPECTRUM_STEP_MHZ / (hi_ - lo_) * (count - 1);
    const auto pieces = [&](int from, int to) {
        QList<QPolygonF> out{{}};
        int last = -1;
        for (int x = std::max(0, from); x <= std::min(count - 1, to); x++) {
            if (std::isnan(top[size_t(x)])) continue;
            if (last >= 0 && x - last > per_point + 1.5) out.append(QPolygonF());
            out.last().append({double(x), height() * (1 - std::clamp(top[size_t(x)], 0., span_) / span_)});
            last = x;
        }
        return out;
    };
    painter->setPen(QPen(line_, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    for (const QPolygonF &piece : pieces(0, count - 1)) painter->drawPolyline(piece);
    const auto column = [&](double mhz) { return int(std::lround((mhz - lo_) / (hi_ - lo_) * (count - 1))); };
    for (const Heard &s : core_->heard()) {
        const QColor tone = s.kind == VRX_CHANNEL_VIDEO ? video_ : s.kind == VRX_CHANNEL_DIGITAL ? digital_ : wifi_;
        constexpr double kSkirt = 2.5;  // MHz: the slopes on the sides belong to the signal too
        const QList<Heard::Span> spans = s.spans();
        for (const Heard::Span &span : spans) {
            const double before = &span == &spans.first() ? kSkirt : 0, after = &span == &spans.last() ? kSkirt : 0;
            const QColor line = span.idle ? tone.darker(170) : tone;
            const QColor fill(tone.red(), tone.green(), tone.blue(), span.idle ? 25 : 80);
            for (const QPolygonF &piece : pieces(column(span.from - before), column(span.to + after))) {
                if (piece.size() < 2) continue;
                QPolygonF area = piece;
                area << QPointF(piece.last().x(), height()) << QPointF(piece.first().x(), height());
                painter->setPen(Qt::NoPen);
                painter->setBrush(fill);
                painter->drawPolygon(area);
                painter->setPen(QPen(line, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->drawPolyline(piece);
            }
        }
    }
}
