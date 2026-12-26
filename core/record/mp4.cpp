// SPDX-License-Identifier: GPL-2.0-only
// MP4 file. Written by FFmpeg, the same on all systems
#include "record/encoder.h"

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
}

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <utility>

#include "log/log.h"
#include "platform/files.h"
#include "record/ffmpeg_log.h"

namespace vrx {
namespace {

struct Free {
    void operator()(AVPacket *p) const { av_packet_free(&p); }
};
using Data = std::unique_ptr<AVPacket, Free>;

// Date for the file header: FFmpeg accepts no numbers instead of ISO 8601
std::string utc_now() {
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const auto day = std::chrono::floor<std::chrono::days>(now);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss time{now - day};
    char text[64];
    std::snprintf(text, sizeof text, "%04d-%02u-%02uT%02d:%02d:%02dZ", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                  static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()));
    return text;
}

// While recording, the file consists of independent seconds, so a crash takes only the last one. At the end FFmpeg
// appends a regular index, and players see a regular MP4.
class Mp4 final : public Movie {
public:
    ~Mp4() override {
        if (!format_) return;
        if (format_->pb) {
            av_freep(&format_->pb->buffer);
            avio_context_free(&format_->pb);
        }
        avformat_free_context(format_);
    }

    bool open(const std::string &path, const Stream &s, bool wide) {
        file_ = platform::File::create(path);
        if (!file_) log::add("record: cannot create the file: %s", platform::error_text(errno).c_str());
        if (!file_ || avformat_alloc_output_context2(&format_, nullptr, "mp4", nullptr) < 0) return false;
        auto *const buffer = static_cast<unsigned char *>(av_malloc(kBuffer));
        if (!buffer) return false;
        format_->pb = avio_alloc_context(buffer, kBuffer, 1, this, nullptr, &Mp4::write_some, &Mp4::seek);
        if (!format_->pb) return av_free(buffer), false;
        format_->flags |= AVFMT_FLAG_CUSTOM_IO;

        AVStream *const track = avformat_new_stream(format_, nullptr);
        if (!track) return false;
        AVCodecParameters *const p = track->codecpar;
        const Ratio shape = pixel_shape(s.width, s.height, wide);
        p->codec_type = AVMEDIA_TYPE_VIDEO, p->codec_id = s.codec == VRX_CODEC_H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
        if (s.codec == VRX_CODEC_H265) p->codec_tag = MKTAG('h', 'v', 'c', '1');  // Apple apps do not open a file with hev1
        p->width = static_cast<int>(s.width), p->height = static_cast<int>(s.height);
        p->sample_aspect_ratio = track->sample_aspect_ratio = {shape.num, shape.den};
        p->color_space = AVCOL_SPC_SMPTE170M, p->color_range = AVCOL_RANGE_MPEG, p->color_trc = AVCOL_TRC_SMPTE170M;
        p->color_primaries = s.pal ? AVCOL_PRI_BT470BG : AVCOL_PRI_SMPTE170M;
        p->extradata = static_cast<uint8_t *>(av_mallocz(s.header.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!p->extradata) return false;
        std::copy(s.header.begin(), s.header.end(), p->extradata);
        p->extradata_size = static_cast<int>(s.header.size());
        track->time_base = {1, static_cast<int>(kTicks)};
        track->avg_frame_rate = s.pal ? AVRational{50, 1} : AVRational{60000, 1001};
        duration_ = kTicks * track->avg_frame_rate.den / track->avg_frame_rate.num;
        av_dict_set(&format_->metadata, "creation_time", utc_now().c_str(), 0);

        AVDictionary *options = nullptr;
        av_dict_set(&options, "movflags", "+frag_keyframe+empty_moov+default_base_moof+hybrid_fragmented", 0);
        av_dict_set_int(&options, "video_track_timescale", kTicks, 0);
        const int begun = avformat_write_header(format_, &options);
        av_dict_free(&options);
        begun_ = begun >= 0;
        data_.reset(av_packet_alloc());
        return begun_ && data_;
    }

    bool created() const { return static_cast<bool>(file_); }
    const std::string &path() const { return file_.path(); }

    bool write(const Packet &packet, int64_t time) override {
        AVPacket *const p = data_.get();
        p->data = const_cast<uint8_t *>(packet.data.data()), p->size = static_cast<int>(packet.data.size());
        p->pts = p->dts = av_rescale_q(time, {1, static_cast<int>(kTicks)}, format_->streams[0]->time_base);
        p->duration = duration_, p->flags = packet.key ? AV_PKT_FLAG_KEY : 0, p->stream_index = 0;
        const int done = av_write_frame(format_, p);
        av_packet_unref(p);
        if (done < 0 || failed_) return false;
        if (!packet.key) return true;
        avio_flush(format_->pb);  // the previous second has just been written
        return !failed_ && file_.sync();
    }
    bool close() override {
        const bool done = begun_ && av_write_trailer(format_) >= 0;
        avio_flush(format_->pb);
        const bool kept = !failed_ && file_.sync();
        return file_.close() && done && kept;
    }
    int64_t bytes() const override { return most_; }

private:
    static constexpr int kBuffer = 1 << 18;

    static int write_some(void *self, const uint8_t *data, int size) {
        Mp4 &m = *static_cast<Mp4 *>(self);
        if (!m.file_.write(data, static_cast<size_t>(size))) {
            const int why = errno;
            if (!std::exchange(m.failed_, true)) log::add("record: cannot write: %s", platform::error_text(why).c_str());
            return AVERROR(EIO);
        }
        m.at_ += size;
        m.most_ = std::max(m.most_, m.at_);
        return size;
    }
    static int64_t seek(void *self, int64_t offset, int whence) {
        Mp4 &m = *static_cast<Mp4 *>(self);
        if (whence & AVSEEK_SIZE) return m.most_;
        const int64_t to = (whence & 3) == SEEK_CUR ? m.at_ + offset : (whence & 3) == SEEK_END ? m.most_ + offset : offset;
        if (!m.file_.seek(to)) return AVERROR(EIO);
        return m.at_ = to;
    }

    platform::File file_;
    AVFormatContext *format_ = nullptr;
    Data data_;
    int64_t at_ = 0, most_ = 0, duration_ = 0;
    bool failed_ = false, begun_ = false;
};

}  // namespace

std::unique_ptr<Movie> create_movie(std::string &path, const Stream &stream, bool wide) {
    listen_to_ffmpeg();
    auto movie = std::make_unique<Mp4>();
    const bool good = movie->open(path, stream, wide), ours = movie->created();
    if (ours) path = movie->path();
    if (good) return movie;
    movie.reset();
    if (ours) platform::remove_file(path);  // nobody needs an empty file
    return nullptr;
}

}  // namespace vrx
