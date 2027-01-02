// SPDX-License-Identifier: GPL-2.0-only
// Android encoder: MediaCodec. Which one, hardware or software, the system chooses
#include "record/encoder.h"

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <algorithm>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

#include "log/log.h"

namespace vrx {
namespace {

struct Release {
    void operator()(AMediaCodec *p) const { AMediaCodec_delete(p); }
    void operator()(AMediaFormat *p) const { AMediaFormat_delete(p); }
};
using Codec = std::unique_ptr<AMediaCodec, Release>;
using Format = std::unique_ptr<AMediaFormat, Release>;

constexpr const char *kType = "video/avc";
constexpr int32_t kPlanar = 19, kNv12 = 21;  // MediaCodecInfo.CodecCapabilities
constexpr uint32_t kConfig = AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG, kEnd = AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM, kKey = 1;
// µs: how long we wait for a free buffer and for the last packet. Right after start the phone is busy, and even half a second is not enough for the encoder
constexpr int64_t kRoom = 3'000'000, kLast = 3'000'000;

int64_t micros(int64_t ticks) { return ticks * 1'000'000 / kTicks; }

class MediaCodec final : public Encoder {
public:
    ~MediaCodec() override {
        if (started_) AMediaCodec_stop(codec_.get());
    }

    bool open(const Job &job) {
        job_ = job;
        // Some encoders accept only a height that is a multiple of 16. Then 480 of the 484 NTSC lines remain, without two at the top and bottom
        for (cut_ = 0; cut_ <= job.height % 16 / 2; cut_ += std::max(1u, job.height % 16 / 2))
            for (const int32_t colour : {kNv12, kPlanar})
                if (start(colour)) return true;
        return false;
    }

    bool push(const Frame &frame, const ColourMatrix &colour, int64_t time, bool key, std::vector<Packet> &out) override {
        if (key && !first_) {
            const Format now(AMediaFormat_new());
            AMediaFormat_setInt32(now.get(), "request-sync", 0);
            AMediaCodec_setParameters(codec_.get(), now.get());
        }
        first_ = false;
        const ssize_t at = AMediaCodec_dequeueInputBuffer(codec_.get(), kRoom);
        if (at < 0) return log::add("encoder: no room for a frame: %d", static_cast<int>(at)), false;
        size_t room = 0;
        uint8_t *const to = AMediaCodec_getInputBuffer(codec_.get(), static_cast<size_t>(at), &room);
        const size_t luma = static_cast<size_t>(stride_) * static_cast<size_t>(rows_);
        // On Pixel lines are longer than the picture, and the buffer ends right at the last pixel
        const size_t least = yuv_bytes(job_.width, height(), static_cast<size_t>(stride_), static_cast<size_t>(rows_), nv12_);
        if (!to || room < least) return log::add("encoder: a frame takes %zu bytes, the buffer has %zu", least, to ? room : 0), false;
        if (nv12_) to_yuv(frame, colour, {to, to + luma, nullptr, stride_, stride_, true, cut_});
        else to_yuv(frame, colour, {to, to + luma, to + luma + luma / 4, stride_, stride_ / 2, false, cut_});
        if (const media_status_t error = AMediaCodec_queueInputBuffer(codec_.get(), static_cast<size_t>(at), 0, std::min(room, luma * 3 / 2), static_cast<uint64_t>(micros(time)), 0); error != AMEDIA_OK)
            return log::add("encoder: does not take a frame: error %d", error), false;
        waiting_.push_back(time);
        return take(out, 0);
    }

    void drain(std::vector<Packet> &out) override {
        const ssize_t at = AMediaCodec_dequeueInputBuffer(codec_.get(), kRoom);
        if (at >= 0 && AMediaCodec_queueInputBuffer(codec_.get(), static_cast<size_t>(at), 0, 0, 0, kEnd) == AMEDIA_OK) take(out, kLast);
        waiting_.clear();
    }
    bool holds() const override { return !waiting_.empty(); }

private:
    uint32_t height() const { return job_.height - 2 * cut_; }

    bool start(int32_t colour) {
        codec_.reset(AMediaCodec_createEncoderByType(kType));
        if (!codec_) return false;
        const Format format(AMediaFormat_new());
        const auto set = [&](const char *name, int32_t value) { AMediaFormat_setInt32(format.get(), name, value); };
        AMediaFormat_setString(format.get(), "mime", kType);
        set("width", static_cast<int32_t>(job_.width)), set("height", static_cast<int32_t>(height()));
        set("color-format", colour);
        set("bitrate", static_cast<int32_t>(job_.kbps * 1000)), set("bitrate-mode", 1);  // VBR
        set("frame-rate", job_.pal ? 50 : 60);
        set("i-frame-interval", 1);  // every second: each such frame starts a file fragment
        set("max-bframes", 0);
        set("priority", 0), set("latency", 1);  // a packet right after the frame
        set("color-standard", job_.pal ? 2 : 4), set("color-range", 2), set("color-transfer", 3);  // BT.601, limited range
        const char *const layout = colour == kNv12 ? "NV12" : "I420";
        if (const media_status_t error = AMediaCodec_configure(codec_.get(), format.get(), nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE); error != AMEDIA_OK) {
            log::add("encoder: does not take %ux%u, %s: error %d", job_.width, height(), layout, error);
            return false;
        }

        const Format real(AMediaCodec_getInputFormat(codec_.get()));  // lines in the buffer may be longer than the picture
        stride_ = static_cast<int32_t>(job_.width), rows_ = static_cast<int32_t>(height());
        int32_t value = 0;
        if (real && AMediaFormat_getInt32(real.get(), "stride", &value) && value >= stride_) stride_ = value;
        if (real && AMediaFormat_getInt32(real.get(), "slice-height", &value) && value >= rows_) rows_ = value;
        if (real && AMediaFormat_getInt32(real.get(), "color-format", &value) && value != colour) return false;
        nv12_ = colour == kNv12;
        if (const media_status_t error = AMediaCodec_start(codec_.get()); error != AMEDIA_OK) return log::add("encoder: does not start: error %d", error), false;
        started_ = true;

        char *name = nullptr;
        if (AMediaCodec_getName(codec_.get(), &name) == AMEDIA_OK && name) {
            // It starts for the test and for every recording, but only another encoder or picture is news
            static std::mutex mutex;
            static std::string told;
            const std::string now = std::string(name) + ", " + layout + ", stride " + std::to_string(stride_) + ", rows " + std::to_string(rows_);
            const std::lock_guard lock(mutex);
            if (std::exchange(told, now) != now) log::line("encoder: " + now);
            AMediaCodec_releaseName(codec_.get(), name);
        }
        return true;
    }

    // limit: 0 only what is ready, otherwise wait until the end of the stream, no longer than one packet
    bool take(std::vector<Packet> &out, int64_t limit) {
        for (;;) {
            AMediaCodecBufferInfo info{};
            const ssize_t at = AMediaCodec_dequeueOutputBuffer(codec_.get(), &info, limit);
            if (at == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED || at == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (at == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return true;
            if (at < 0) return log::add("encoder: gives no packets: error %d", static_cast<int>(at)), false;
            size_t room = 0;
            const uint8_t *const from = AMediaCodec_getOutputBuffer(codec_.get(), static_cast<size_t>(at), &room);
            const bool end = info.flags & kEnd;
            if (from && info.size > 0) {
                std::vector<uint8_t> data(from + info.offset, from + info.offset + info.size);
                if (info.flags & kConfig) {
                    stream_ = std::make_shared<Stream>(Stream{job_.width, height(), job_.pal, std::move(data)});
                } else if (stream_) {
                    // There are no B-frames, so the order is the same. If the encoder skipped a frame, its time is skipped too
                    while (waiting_.size() > 1 && micros(waiting_.front()) < info.presentationTimeUs) waiting_.pop_front();
                    if (!waiting_.empty()) {
                        out.push_back({stream_, std::move(data), waiting_.front(), (info.flags & kKey) != 0});
                        waiting_.pop_front();
                    }
                }
            }
            AMediaCodec_releaseOutputBuffer(codec_.get(), static_cast<size_t>(at), false);
            if (end) return true;
        }
    }

    Codec codec_;
    Job job_;
    std::shared_ptr<const Stream> stream_;
    std::deque<int64_t> waiting_;  // times of frames whose packets are not there yet
    int32_t stride_ = 0, rows_ = 0;
    uint32_t cut_ = 0;  // lines missing from the video: at the top, and as many at the bottom
    bool nv12_ = true, started_ = false, first_ = true;
};

}  // namespace

std::vector<vrx_encoder> encoders() { return {VRX_ENCODER_MEDIACODEC}; }

std::unique_ptr<Encoder> open_encoder(vrx_encoder kind, const Encoder::Job &job) {
    if (kind != VRX_ENCODER_MEDIACODEC) return nullptr;
    auto encoder = std::make_unique<MediaCodec>();
    return encoder->open(job) ? std::move(encoder) : nullptr;
}

}  // namespace vrx
