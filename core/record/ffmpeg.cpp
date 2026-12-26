// SPDX-License-Identifier: GPL-2.0-only
// PC encoders: hardware and software, all through FFmpeg
#include "record/encoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <thread>

#include "record/ffmpeg_log.h"

namespace vrx {
namespace {

template <auto release>
struct Release {
    template <class T>
    void operator()(T *p) const { release(&p); }
};
using Context = std::unique_ptr<AVCodecContext, Release<avcodec_free_context>>;
using Picture = std::unique_ptr<AVFrame, Release<av_frame_free>>;
using Data = std::unique_ptr<AVPacket, Release<av_packet_free>>;
using Reference = std::unique_ptr<AVBufferRef, Release<av_buffer_unref>>;

const char *name_of(vrx_encoder kind, vrx_codec codec) {
    const bool hevc = codec == VRX_CODEC_H265;
    switch (kind) {
    case VRX_ENCODER_NVENC: return hevc ? "hevc_nvenc" : "h264_nvenc";
    case VRX_ENCODER_QSV: return hevc ? "hevc_qsv" : "h264_qsv";
    case VRX_ENCODER_AMF: return hevc ? "hevc_amf" : "h264_amf";
    case VRX_ENCODER_VAAPI: return hevc ? "hevc_vaapi" : "h264_vaapi";
    default: return hevc ? "libx265" : "libx264";
    }
}

// Every encoder is set to hand out a packet right after the frame: otherwise after a signal loss the last frames, that is
// the crash itself, would stay inside it. So there are no B-frames.
void options_of(vrx_encoder kind, vrx_codec codec, int threads, AVDictionary **o) {
    const auto set = [o](const char *key, const char *value) { av_dict_set(o, key, value, 0); };
    switch (kind) {
    case VRX_ENCODER_NVENC: set("preset", "p4"), set("rc", "vbr"), set("delay", "0"), set("zerolatency", "1"), set("spatial-aq", "1"), set("forced-idr", "1"); break;
    case VRX_ENCODER_QSV: set("preset", "medium"), set("async_depth", "1"), set("look_ahead", "0"), set("forced_idr", "1"); break;
    case VRX_ENCODER_AMF: set("usage", "transcoding"), set("quality", "balanced"), set("rc", "vbr_peak"), set("async_depth", "1"), set("forced_idr", "1"); break;
    case VRX_ENCODER_VAAPI: set("rc_mode", "VBR"), set("async_depth", "1"); break;
    default:
        if (codec == VRX_CODEC_H264) {
            set("preset", "veryfast"), set("tune", "zerolatency"), set("forced-idr", "1");
        } else {
            set("preset", "ultrafast"), set("tune", "zerolatency"), set("forced-idr", "1");
            // psy-rd and rd: half the work, almost no difference in quality (SSIM 0.904 vs 0.907)
            av_dict_set(o, "x265-params", ("log-level=none:open-gop=0:frame-threads=1:psy-rd=0:rd=1:pools=" + std::to_string(threads)).c_str(), 0);
        }
    }
}

class Ffmpeg final : public Encoder {
public:
    bool open(vrx_encoder kind, const Job &job) {
        const AVCodec *const codec = avcodec_find_encoder_by_name(name_of(kind, job.codec));
        if (!codec) return false;
        // VAAPI on some Intel GPUs works only in low-power mode, on the rest only in the normal one
        for (const char *low_power : {"0", "1"}) {
            if (start(kind, job, codec, kind == VRX_ENCODER_VAAPI ? low_power : nullptr)) return true;
            if (kind != VRX_ENCODER_VAAPI) break;
        }
        return false;
    }

    bool push(const Frame &frame, const ColourMatrix &colour, int64_t time, bool key, std::vector<Packet> &out) override {
        if (av_frame_make_writable(picture_.get()) < 0) return false;
        const bool nv12 = picture_->format == AV_PIX_FMT_NV12;
        to_yuv(frame, colour, {picture_->data[0], picture_->data[1], nv12 ? nullptr : picture_->data[2], picture_->linesize[0], picture_->linesize[1], nv12});
        AVFrame *ready = picture_.get();
        Picture surface;
        if (surfaces_) {
            surface.reset(av_frame_alloc());
            if (!surface || av_hwframe_get_buffer(surfaces_.get(), surface.get(), 0) < 0 || av_hwframe_transfer_data(surface.get(), ready, 0) < 0) return false;
            surface->colorspace = ready->colorspace, surface->color_range = ready->color_range;
            ready = surface.get();
        }
        ready->pts = time, ready->pict_type = key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        if (avcodec_send_frame(context_.get(), ready) < 0) return false;
        held_++;
        return take(out);
    }
    void drain(std::vector<Packet> &out) override {
        if (avcodec_send_frame(context_.get(), nullptr) >= 0) take(out);
        held_ = 0;
    }
    bool holds() const override { return held_ > 0; }

private:
    bool start(vrx_encoder kind, const Job &job, const AVCodec *codec, const char *low_power) {
        context_.reset(avcodec_alloc_context3(codec)), picture_.reset(av_frame_alloc()), data_.reset(av_packet_alloc());
        if (!context_ || !picture_ || !data_) return false;
        const AVPixelFormat format = kind == VRX_ENCODER_SOFTWARE && job.codec == VRX_CODEC_H265 ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_NV12;
        AVCodecContext *const c = context_.get();
        c->width = static_cast<int>(job.width), c->height = static_cast<int>(job.height);
        c->pix_fmt = format;
        c->time_base = c->pkt_timebase = {1, static_cast<int>(kTicks)};
        c->framerate = job.pal ? AVRational{50, 1} : AVRational{60000, 1001};
        c->bit_rate = int64_t{job.kbps} * 1000;
        c->rc_max_rate = c->bit_rate * 3 / 2;
        c->rc_buffer_size = static_cast<int>(c->bit_rate * 2);
        c->gop_size = job.pal ? 50 : 60;  // every second: each such frame starts a file fragment
        c->max_b_frames = 0;
        c->colorspace = AVCOL_SPC_SMPTE170M, c->color_range = AVCOL_RANGE_MPEG, c->color_trc = AVCOL_TRC_SMPTE170M;
        c->color_primaries = job.pal ? AVCOL_PRI_BT470BG : AVCOL_PRI_SMPTE170M;
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        c->thread_count = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 4);
        c->thread_type = FF_THREAD_SLICE;
        if (kind == VRX_ENCODER_VAAPI) {
            AVBufferRef *device = nullptr;
            if (av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0) < 0) return false;
            const Reference ours(device);
            surfaces_.reset(av_hwframe_ctx_alloc(device));
            if (!surfaces_) return false;
            auto *const pool = reinterpret_cast<AVHWFramesContext *>(surfaces_->data);
            pool->format = AV_PIX_FMT_VAAPI, pool->sw_format = format, pool->width = c->width, pool->height = c->height, pool->initial_pool_size = 8;
            if (av_hwframe_ctx_init(surfaces_.get()) < 0 || !(c->hw_frames_ctx = av_buffer_ref(surfaces_.get()))) return false;
            c->pix_fmt = AV_PIX_FMT_VAAPI;
        }
        AVDictionary *options = nullptr;
        options_of(kind, job.codec, c->thread_count, &options);
        if (low_power) av_dict_set(&options, "low_power", low_power, 0);
        const int opened = avcodec_open2(c, codec, &options);
        av_dict_free(&options);
        if (opened < 0) return false;

        picture_->format = format, picture_->width = c->width, picture_->height = c->height;
        picture_->colorspace = c->colorspace, picture_->color_range = c->color_range;
        if (av_frame_get_buffer(picture_.get(), 0) < 0) return false;
        const size_t header = static_cast<size_t>(std::max(c->extradata_size, 0));
        stream_ = std::make_shared<Stream>(Stream{job.codec, job.width, job.height, job.pal, {c->extradata, c->extradata + header}});
        return header > 0;
    }

    bool take(std::vector<Packet> &out) {
        for (;;) {
            const int got = avcodec_receive_packet(context_.get(), data_.get());
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return true;
            if (got < 0) return false;
            out.push_back({stream_, {data_->data, data_->data + data_->size}, data_->pts, (data_->flags & AV_PKT_FLAG_KEY) != 0});
            held_--;
            av_packet_unref(data_.get());
        }
    }

    Reference surfaces_;  // VAAPI only: frames in video memory
    Context context_;
    Picture picture_;
    Data data_;
    std::shared_ptr<const Stream> stream_;
    int held_ = 0;
};

}  // namespace

std::vector<vrx_encoder> encoders(vrx_codec codec) {
    std::vector<vrx_encoder> all;  // each OS has its own: codecs/build.sh selects them
    for (const vrx_encoder kind : {VRX_ENCODER_NVENC, VRX_ENCODER_QSV, VRX_ENCODER_AMF, VRX_ENCODER_VAAPI, VRX_ENCODER_SOFTWARE})
        if (avcodec_find_encoder_by_name(name_of(kind, codec))) all.push_back(kind);
    return all;
}

std::unique_ptr<Encoder> open_encoder(vrx_encoder kind, const Encoder::Job &job) {
    listen_to_ffmpeg();
    auto encoder = std::make_unique<Ffmpeg>();
    return encoder->open(kind, job) ? std::move(encoder) : nullptr;
}

}  // namespace vrx
