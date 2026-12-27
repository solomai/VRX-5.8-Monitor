// SPDX-License-Identifier: GPL-2.0-only
#include "video_item.h"

#include <QFile>
#include <QVarLengthArray>
#include <memory>
#include <rhi/qrhi.h>

#include "about.h"

namespace {

struct Frame {  // as in the shaders, std140
    float correction[16];
    float colour[12];
    float light, unused[3];
};

QShader shader(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

class VideoRenderer final : public QQuickRhiItemRenderer {
public:
    ~VideoRenderer() override { leave(); }

private:
    void initialize(QRhiCommandBuffer *) override {
        if (rhi_ == rhi() && pipeline_ && pipeline_->sampleCount() == renderTarget()->sampleCount()) return;
        rhi_ = rhi();
        about::video(QStringLiteral("%1, %2").arg(QString::fromUtf8(rhi_->driverInfo().deviceName), QLatin1String(rhi_->backendName())));
        texture_.reset();
        bindings_.reset();
        forget();
        frame_.reset(rhi_->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Frame)));
        frame_->create();
        sampler_.reset(rhi_->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                        QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        sampler_->create();
        make_texture(QSize(1, 1));
        pipeline_.reset(rhi_->newGraphicsPipeline());
        pipeline_->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        pipeline_->setSampleCount(renderTarget()->sampleCount());
        pipeline_->setShaderStages({{QRhiShaderStage::Vertex, shader(QStringLiteral(":/shaders/video.vert.qsb"))},
                                    {QRhiShaderStage::Fragment, shader(QStringLiteral(":/shaders/video.frag.qsb"))}});
        pipeline_->setShaderResourceBindings(bindings_.get());
        pipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        pipeline_->create();
    }

    void synchronize(QQuickRhiItem *item) override {
        const auto *video = static_cast<VideoItem *>(item);
        vrx_colour_matrix(float(video->brightness), float(video->contrast), float(video->saturation), frame_data_.colour);
        frame_data_.light = float(video->light);
        if (bridge_ == video->core && window_ == item->window()) return;
        leave();
        bridge_ = video->core;
        window_ = item->window();
        if (!bridge_ || !window_) return;
        high_ = QThread::currentThread() != window_->thread();
        if (high_) vrx_thread_priority(1);
        bridge_->rows.attach(window_, [this] { update(); });
        shown_ = QObject::connect(window_, &QQuickWindow::frameSwapped, window_, [core = bridge_->core()] { vrx_rows_shown(core); },
                                  Qt::DirectConnection);
    }

    void leave() {
        QObject::disconnect(shown_);
        if (bridge_) bridge_->rows.detach();
        bridge_ = nullptr;
        // Then Qt releases the device, and the driver may spin meanwhile waiting for its own background threads
        if (high_) vrx_thread_priority(0);
        high_ = false;
    }

    void render(QRhiCommandBuffer *cb) override {
        QRhiResourceUpdateBatch *updates = rhi_->nextResourceUpdateBatch();
        if (bridge_) read_rows(updates);
        std::copy_n(rhi_->clipSpaceCorrMatrix().constData(), 16, frame_data_.correction);
        updates->updateDynamicBuffer(frame_.get(), 0, sizeof frame_data_, &frame_data_);
        cb->beginPass(renderTarget(), Qt::black, {1.0f, 0}, updates);
        if (rows_.width) {
            const QSize size = renderTarget()->pixelSize();
            cb->setGraphicsPipeline(pipeline_.get());
            cb->setViewport(QRhiViewport(0, 0, float(size.width()), float(size.height())));
            cb->setShaderResources();
            cb->draw(4);
        }
        cb->endPass();
    }

    void read_rows(QRhiResourceUpdateBatch *updates) {
        const auto read = [this] { return vrx_read_rows(bridge_->core(), &seen_, pixels_.data(), rows_.width * 4, &rows_); };
        vrx_rows_result result = read();
        if (result == VRX_ROWS_RESIZED) {
            pixels_ = QByteArray(qsizetype(rows_.width) * rows_.height * 4, '\0');
            make_texture(QSize(int(rows_.width), int(rows_.height)));
            result = read();
            if (result != VRX_ROWS_NEW) return forget();  // a field is being written right now: nothing to put into the new texture yet
        }
        if (result != VRX_ROWS_NEW) return;
        // Lines with nothing new are not sent only when there are many of them: two uploads cost more than a few lines
        const bool two = rows_.old1 - rows_.old0 > rows_.height / 8;
        QVarLengthArray<QRhiTextureUploadEntry, 2> parts;
        const auto add = [&](uint32_t y0, uint32_t y1) {
            const qsizetype stride = qsizetype(rows_.width) * 4;
            // Without a copy: pixels_ does not change until the next frame
            QRhiTextureSubresourceUploadDescription part(QByteArray::fromRawData(pixels_.constData() + y0 * stride, (y1 - y0) * stride));
            part.setDataStride(quint32(stride));
            part.setSourceSize(QSize(int(rows_.width), int(y1 - y0)));
            part.setDestinationTopLeft(QPoint(0, int(y0)));
            parts.append({0, 0, part});
        };
        add(rows_.y0, two ? rows_.old0 : rows_.y1);
        if (two) add(rows_.old1, rows_.y1);
        QRhiTextureUploadDescription all;
        all.setEntries(parts.cbegin(), parts.cend());
        updates->uploadTexture(texture_.get(), all);
    }

    void make_texture(QSize size) {
        texture_.reset(rhi_->newTexture(QRhiTexture::RGBA8, size));
        texture_->create();
        if (!bindings_) bindings_.reset(rhi_->newShaderResourceBindings());
        constexpr auto stages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
        bindings_->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, stages, frame_.get()),
                                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, texture_.get(), sampler_.get())});
        bindings_->create();
    }

    void forget() {  // the texture is gone: next time the core will hand over the whole frame
        seen_ = 0;
        rows_ = {};
        rows_.size = sizeof rows_;
    }

    QRhi *rhi_ = nullptr;
    CoreBridge *bridge_ = nullptr;
    QQuickWindow *window_ = nullptr;
    QMetaObject::Connection shown_;
    bool high_ = false;
    Frame frame_data_{};
    uint64_t seen_ = 0;
    vrx_rows rows_{};
    QByteArray pixels_;
    std::unique_ptr<QRhiBuffer> frame_;
    std::unique_ptr<QRhiSampler> sampler_;
    std::unique_ptr<QRhiTexture> texture_;
    std::unique_ptr<QRhiShaderResourceBindings> bindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;
};

}  // namespace

QQuickRhiItemRenderer *VideoItem::createRenderer() { return new VideoRenderer; }
