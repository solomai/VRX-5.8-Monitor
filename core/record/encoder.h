// SPDX-License-Identifier: GPL-2.0-only
// Video encoder and MP4 file. Encoding is done by FFmpeg on PC (ffmpeg.cpp) and by the system itself on Android (mediacodec.cpp), the file is written by FFmpeg (mp4.cpp).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "record/look.h"
#include "vrx/core.h"

namespace vrx {

constexpr int64_t kTicks = 90000;  // frame time, ticks per second

struct Stream {  // what packets cannot be read without
    vrx_codec codec = VRX_CODEC_H264;
    uint32_t width = 0, height = 0;
    bool pal = false;
    std::vector<uint8_t> header;  // SPS, PPS, and VPS for H.265
    bool operator==(const Stream &) const = default;
};
struct Packet {
    std::shared_ptr<const Stream> stream;
    std::vector<uint8_t> data;
    int64_t time = 0;  // kTicks
    bool key = false;
};

class Encoder {
public:
    struct Job {
        vrx_codec codec = VRX_CODEC_H264;
        uint32_t kbps = 8000, width = 0, height = 0;
        bool pal = false;
        bool operator==(const Job &) const = default;
    };
    virtual ~Encoder() = default;
    // key: a key frame out of turn. Adds ready packets to out: usually the packet of this very frame. false: stops working
    virtual bool push(const Frame &frame, const ColourMatrix &colour, int64_t time, bool key, std::vector<Packet> &out) = 0;
    // Hands over everything it still holds. After this the encoder must be opened again
    virtual void drain(std::vector<Packet> &out) = 0;
    virtual bool holds() const = 0;  // there are frames without packets
};

constexpr const char *encoder_name(vrx_encoder kind) {
    constexpr const char *kNames[] = {"none", "software", "NVENC", "QSV", "AMF", "VAAPI", "MediaCodec"};
    static_assert(sizeof kNames / sizeof *kNames == VRX_ENCODER_MEDIACODEC + 1);
    return kNames[kind];
}
std::vector<vrx_encoder> encoders(vrx_codec codec);  // in which order to try, software last
std::unique_ptr<Encoder> open_encoder(vrx_encoder kind, const Encoder::Job &job);  // nullptr: does not work on this PC

class Movie {
public:
    virtual ~Movie() = default;  // without close() the file stays as after a crash: readable up to the last second
    virtual bool write(const Packet &packet, int64_t time) = 0;  // time from the start of the file
    virtual bool close() = 0;
    virtual int64_t bytes() const = 0;
};
// nullptr: the file is not created. path: where it was requested, then where it really is, see File::path()
std::unique_ptr<Movie> create_movie(std::string &path, const Stream &stream, bool wide);

}  // namespace vrx
