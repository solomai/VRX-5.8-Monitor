// SPDX-License-Identifier: GPL-2.0-only
#include "record/recorder.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "log/log.h"
#include "platform/files.h"
#include "platform/threads.h"

namespace vrx {
namespace {

using namespace std::chrono_literals;

constexpr Clock::duration kPause = 100ms;  // a longer break between frames is a pause, not a loss of frames
constexpr Clock::duration kIdle = 200ms;   // no frames for this long: take from the encoder everything it holds
constexpr double kSamePlaceHz = 1e6;

Clock::duration period(bool pal) { return pal ? 20'000us : 16'683us; }
int64_t ticks(Clock::duration d) { return std::llround(std::chrono::duration<double>(d).count() * kTicks); }

Frame trial(const Encoder::Job &job) {
    Frame frame;
    frame.width = job.width, frame.height = job.height, frame.pal = job.pal;
    frame.pixels.resize(size_t{job.width} * job.height * 4);
    for (size_t k = 0; k < frame.pixels.size(); k++) frame.pixels[k] = static_cast<uint8_t>(k / 64 * 37 + k % 251);
    return frame;
}

}  // namespace

struct Recorder::Output {
    std::unique_ptr<Movie> movie;
    std::shared_ptr<const Stream> stream;
    std::string path;     // the last file of this recording
    std::time_t time = 0;  // shared by all parts
    int64_t from = 0;
    int files = 0;
    int64_t begin = 0, last = 0, bytes = 0;  // first and last frame written; size of the files already closed

    bool close() {
        const bool good = movie->close();
        return leave(), good;
    }
    void leave() {  // without close(): nowhere to write
        if (movie) bytes += movie->bytes();
        movie.reset();
    }
};

Recorder::Recorder(std::function<void(Told)> told, RecordParts parts) : told_(std::move(told)), parts_([&] {
    if (!parts.free_bytes) parts.free_bytes = platform::free_bytes;
    return std::move(parts);
}()) {
    encode_thread_ = std::thread([this] { encode(); });
    write_thread_ = std::thread([this] { write(); });
}

Recorder::~Recorder() {
    {
        std::lock_guard lock(mutex_);
        finish(VRX_STOP_CHANNEL);
        stop_ = true;
    }
    encode_wake_.notify_all();
    encode_thread_.join();
    {
        std::lock_guard lock(mutex_);
        encoded_ = true;
    }
    write_wake_.notify_all();
    write_thread_.join();
}

// ---- commands

void Recorder::set(RecordSettings settings) {
    {
        std::lock_guard lock(mutex_);
        const bool was = settings_.before_s > 0;
        settings_ = std::move(settings);
        ready_ = disk_asked_ = true;
        if (was && settings_.before_s <= 0) fresh();
        apply();
        trim();
    }
    encode_wake_.notify_one();
    write_wake_.notify_one();
}

void Recorder::set(Look look) {
    std::lock_guard lock(mutex_);
    look_ = look;
}

void Recorder::place(double freq_hz) {
    std::lock_guard lock(mutex_);
    if (freq_hz == place_) return;
    place_ = freq_hz;
    frames_.clear(), last_.reset();
    fresh();
}

void Recorder::clear() {
    std::lock_guard lock(mutex_);
    finish(VRX_STOP_CHANNEL);
    place_ = 0;
    frames_.clear(), last_.reset();
    fresh();
}

void Recorder::start(const std::string &label) {
    {
        std::lock_guard lock(mutex_);
        if (recording()) return;
        Take take{.folder = settings_.video_dir, .label = label, .pressed = Clock::now(), .kbps = kbps_, .next = end()};
        if (settings_.before_s > 0 && !ring_.empty()) {
            // The last key frame for which the whole pre-record exists. If there is none that old yet, the first one available
            const int64_t newest = ring_.back()->time;
            for (uint64_t k = std::max(fresh_from_, first_); k < end(); k++) {
                const Packet &p = *ring_[k - first_];
                if (!p.key || (take.next != end() && p.time > newest - settings_.before_s * kTicks)) continue;
                take.next = k;
                take.lead_s = static_cast<float>(newest - p.time) / kTicks;
            }
        }
        if (take.next == end()) cut_++;  // the encoder may have been in the middle of a second
        lost_ = 0;
        disk_asked_ = true;
        log::add("record: started, %u kb/s, %s, %.1f s pre-recorded", kbps_, encoder_name(found_.value_or(VRX_ENCODER_NONE)), take.lead_s);
        takes_.push_back(std::move(take));
    }
    encode_wake_.notify_one();
    write_wake_.notify_one();
}

void Recorder::stop(vrx_stop reason) {
    std::lock_guard lock(mutex_);
    finish(reason);
}

void Recorder::shot(const std::string &label) {
    std::lock_guard lock(mutex_);
    if (!last_) return;
    shots_.push_back({last_, look_, settings_.shot_dir, label});
    write_wake_.notify_one();
}

Recorder::Status Recorder::status() const {
    std::lock_guard lock(mutex_);
    Status s;
    s.recording = recording();
    if (s.recording) s.seconds = takes_.back().lead_s + std::chrono::duration<float>(Clock::now() - takes_.back().pressed).count();
    for (uint64_t k = std::max(fresh_from_, first_); k < end() && settings_.before_s > 0 && !s.ready; k++) s.ready = ring_[k - first_]->key;
    s.encoder = found_.value_or(VRX_ENCODER_NONE);
    s.lost = lost_;
    if (disk_known_) {
        s.disk_free = disk_free_;
        const uint32_t kbps = s.recording ? takes_.back().kbps : settings_.kbps;
        s.disk_left_s = disk_free_ > kReserve ? static_cast<float>(static_cast<double>(disk_free_ - kReserve) / (kbps * 125.0)) : 0;
    }
    return s;
}

// ---- under mutex_

void Recorder::fresh() {
    fresh_from_ = end();
    cut_++;
    trim();
}

void Recorder::apply() {
    if (recording() || kbps_ == settings_.kbps) return;
    kbps_ = settings_.kbps;
    fresh();
}

void Recorder::finish(vrx_stop reason) {
    if (!recording()) return;
    Take &take = takes_.back();
    take.ending = true, take.reason = reason, take.last = std::max(end(), take.next);
    apply();
    encode_wake_.notify_one();
    write_wake_.notify_one();
}

// Packets are dropped only up to a key frame: otherwise the rest cannot be shown
void Recorder::trim() {
    while (!ring_.empty()) {
        size_t key = 1;
        while (key < ring_.size() && !ring_[key]->key) key++;
        const uint64_t to = first_ + key;
        // How many of these packets still wait for the disk: the previous recording may still be finishing while a new one runs
        const auto waiting = [&](const Take &take) {
            const uint64_t until = take.ending ? std::min(to, take.last) : to, from = std::max(take.next, first_);
            return until > from ? until - from : 0;
        };
        const bool taken = std::any_of(takes_.begin(), takes_.end(), waiting);
        const bool useful = to > fresh_from_ && want_packets();
        // Unwritten data waits, but no longer than length: after that it is better to skip a second than to take all the memory
        const int64_t length = settings_.before_s + (taken ? kLeastRing : 0);
        const bool old = key < ring_.size() && ring_[key]->time <= ring_.back()->time - length * kTicks;
        if (!old && (taken || useful)) return;
        for (Take &take : takes_) lost_ += waiting(take), take.lost += waiting(take), take.next = std::max(take.next, take.ending ? std::min(to, take.last) : to);
        ring_.erase(ring_.begin(), ring_.begin() + static_cast<ptrdiff_t>(key));
        first_ = to;
    }
}

// ---- encode

void Recorder::frame(FramePtr frame) {
    {
        std::lock_guard lock(mutex_);
        if (place_ > 0 && std::fabs(frame->freq_hz - place_) > kSamePlaceHz) return;  // still from the previous channel
        last_ = frame;
        if (!want_packets()) return;
        frames_.push_back(std::move(frame));
        if (frames_.size() > room_) {
            frames_.pop_front();
            if (recording()) lost_++, takes_.back().lost++;
        }
    }
    encode_wake_.notify_one();
}

bool Recorder::open(const Encoder::Job &job, std::unique_ptr<Encoder> &encoder) {
    std::optional<vrx_encoder> known;
    {
        std::lock_guard lock(mutex_);
        known = found_;
        room_ = kOpening;
    }
    encoder.reset();
    vrx_encoder works = VRX_ENCODER_NONE;
    if (known && *known != VRX_ENCODER_NONE && (encoder = parts_.encoder(*known, job))) works = *known;
    for (const vrx_encoder kind : works == VRX_ENCODER_NONE ? parts_.encoders() : std::vector<vrx_encoder>{}) {
        // A driver may accept the settings and not work, so the encoder has to actually encode a few frames
        auto test = parts_.encoder(kind, job);
        const Frame picture = trial(job);
        std::vector<Packet> packets;
        bool good = test != nullptr;
        for (int k = 0; k < 5 && good; k++) good = test->push(picture, colour_matrix(0, 0, 0), k * ticks(period(job.pal)), k == 0, packets);
        if (good) test->drain(packets);
        if (!good || packets.size() != 5 || !packets[0].key) {
            log::add("encoder: %s %s", encoder_name(kind), !test ? "does not open" : good ? "gives wrong packets" : "opens but does not encode");
            continue;
        }
        test.reset();
        if ((encoder = parts_.encoder(kind, job))) {
            works = kind;
            break;
        }
    }
    std::lock_guard lock(mutex_);
    found_ = works;
    return encoder != nullptr;
}

void Recorder::add(std::vector<Packet> &packets, uint32_t cut, Clock::duration took) {
    {
        std::lock_guard lock(mutex_);
        if (recording() && took > Clock::duration::zero()) {
            Take &now = takes_.back();
            now.encoded++, now.encoding += took, now.slowest = std::max(now.slowest, took);
        }
        if (cut == cut_)
            for (Packet &p : packets) ring_.push_back(std::make_shared<const Packet>(std::move(p)));
        trim();
    }
    packets.clear();
    write_wake_.notify_one();
}

void Recorder::encode() {
    platform::name_thread("vrx-encode", platform::Priority::Low);
    std::unique_ptr<Encoder> encoder;
    Encoder::Job job;
    std::vector<Packet> packets;
    uint32_t cut = 0;
    int64_t time = 0;
    Time last{};
    int failures = 0;  // in a row
    for (;;) {
        FramePtr frame;
        ColourMatrix colour{};
        Encoder::Job wanted;
        uint32_t now_cut = 0;
        bool check = false, close = false, recorded = false, leave = false;
        Time pressed{};
        {
            std::unique_lock lock(mutex_);
            const auto ready = [&] {
                return stop_ || !frames_.empty() || (ready_ && !found_) || (encoder && !want_packets());
            };
            if (encoder && encoder->holds()) encode_wake_.wait_for(lock, kIdle, ready);
            else encode_wake_.wait(lock, ready);
            now_cut = cut_;
            leave = stop_;
            check = !leave && ready_ && !found_;
            close = leave || !want_packets();
            recorded = recording();
            if (recorded) pressed = takes_.back().pressed;
            colour = look_.colour;
            wanted.kbps = kbps_;
            if (close) frames_.clear();
            if (!check && !frames_.empty()) {
                frame = std::move(frames_.front()), frames_.pop_front();
                room_ = std::min(room_, frames_.size() + kFrames);  // what has gathered while opening still needs to be encoded
            }
            // No encoder: try again only for a new recording, not for every pre-record frame
            if (frame && !recorded && found_ == VRX_ENCODER_NONE) continue;
        }
        if (check) {  // in the background, as soon as the settings are known: checking hardware encoders takes up to a second
            wanted.width = 720, wanted.height = 576, wanted.pal = true;
            std::unique_ptr<Encoder> unused;
            open(wanted, unused);
            continue;
        }
        if (!frame) {  // a pause, or the encoder is no longer needed
            if (encoder) encoder->drain(packets), add(packets, cut), encoder.reset();
            if (leave) return;
            continue;
        }
        wanted.width = frame->width, wanted.height = frame->height, wanted.pal = frame->pal;
        // After another channel or between recordings the standard may be anything
        const bool resized = cut == now_cut && job.width && (job.width != wanted.width || job.height != wanted.height || job.pal != wanted.pal);
        if (resized) {  // another standard: cannot be joined into one file with the previous one
            std::lock_guard lock(mutex_);
            const bool ours = now_cut == cut_;
            finish(VRX_STOP_STANDARD);
            fresh();
            if (ours) now_cut = cut_;
            recorded = false;
            job.width = 0;
            if (!want_packets()) continue;
        }
        const Clock::duration one = period(frame->pal);
        Clock::duration passed = last == Time{} || cut != now_cut || frame->captured <= last ? one : frame->captured - last;
        // A pause is in the file only if it happened during recording: the pre-record has only the picture
        if (passed > kPause) passed = recorded ? std::max(one, frame->captured - std::max(last, pressed)) : one;
        time += ticks(passed);
        last = frame->captured;
        if (!encoder || wanted != job) {
            if (!open(wanted, encoder)) {
                std::lock_guard lock(mutex_);
                finish(VRX_STOP_FAILED);
                job.width = 0;
                continue;
            }
            job = wanted;
        }
        const Time began = Clock::now();
        if (!encoder->push(*frame, colour, time, cut != now_cut, packets)) {  // the driver restarted or does not give another session
            packets.clear(), encoder.reset();
            const std::vector<vrx_encoder> all = parts_.encoders();
            vrx_encoder failed = VRX_ENCODER_NONE;
            bool software = false;
            {
                std::lock_guard lock(mutex_);
                failed = found_.value_or(VRX_ENCODER_NONE);
                software = failed != VRX_ENCODER_SOFTWARE && std::ranges::count(all, VRX_ENCODER_SOFTWARE);  // Android does not have it
                if (software) found_ = VRX_ENCODER_SOFTWARE;
                if (++failures >= kTries) finish(VRX_STOP_FAILED);
            }
            // Without mutex_: the disk may hang, and the decode thread waits on mutex_
            if (failures == 1) log::add("encoder: %s has stopped working, %s", encoder_name(failed), software ? "going on in software" : "starting it again");
        } else {
            failures = 0;
        }
        cut = now_cut;
        add(packets, cut, Clock::now() - began);
    }
}

// ---- writer

void Recorder::write() {
    platform::name_thread("vrx-writer", platform::Priority::Low);
    Output out;
    for (Time checked{};;) {
        std::optional<Shot> shot;
        std::vector<std::shared_ptr<const Packet>> packets;
        Take take;
        bool have = false, done = false, disk = false;
        {
            std::unique_lock lock(mutex_);
            const auto work = [&] {
                return !shots_.empty() || disk_asked_ || encoded_ || (!takes_.empty() && (takes_.front().next < end() || takes_.front().ending));
            };
            if (recording()) write_wake_.wait_for(lock, 1s, work);
            else write_wake_.wait(lock, work);
            disk = disk_asked_ || (recording() && Clock::now() - checked >= 1s);
            disk_asked_ = false;
            if (!shots_.empty()) shot = std::move(shots_.front()), shots_.pop_front();
            if (!takes_.empty()) {
                Take &now = takes_.front();
                const uint64_t to = now.ending ? std::min(now.last, end()) : end();
                now.next = std::max(now.next, first_);
                if (now.next < to) packets.assign(ring_.begin() + static_cast<ptrdiff_t>(now.next - first_), ring_.begin() + static_cast<ptrdiff_t>(to - first_));
                now.next = std::max(now.next, to);
                done = now.ending;
                take = now, have = true;
                if (done) takes_.pop_front();
                trim();
            } else if (encoded_ && !shot) {
                return;
            }
        }
        if (disk) look_at_disk(), checked = Clock::now();
        if (shot) save(*shot);
        if (!have) continue;

        bool good = true;
        for (const auto &packet : packets)
            if (!(good = put(out, take, *packet))) break;
        if (good && !done) continue;
        if (out.movie && good) good = out.close();
        out.leave();
        Told told{.type = VRX_EVENT_VIDEO_SAVED, .reason = take.reason, .path = out.path};
        told.bytes = out.bytes, told.files = out.files, told.lost = take.lost;
        if (take.encoded) told.encoding_ms = vrx::milliseconds(take.encoding) / static_cast<double>(take.encoded), told.slowest_ms = vrx::milliseconds(take.slowest);
        if (out.stream) {
            told.width = out.stream->width, told.height = out.stream->height;
            told.seconds = static_cast<double>(out.last - out.begin + ticks(period(out.stream->pal))) / kTicks;
        }
        if (!good) {
            const auto left = parts_.free_bytes(take.folder);
            told.reason = left && *left < kReserve ? VRX_STOP_DISK_FULL : VRX_STOP_FAILED;
            if (!done) {  // the recording is still running, but there is nowhere to write it
                std::lock_guard lock(mutex_);
                if (!takes_.empty()) {
                    if (!takes_.front().ending) finish(told.reason);
                    takes_.pop_front();
                }
                trim();
            }
        }
        if (out.path.empty()) told.type = VRX_EVENT_VIDEO_FAILED;
        out = {};
        told_(std::move(told));
    }
}

// VRX_2026-12-25_17-05-33_R8.mp4, and if one already exists, with _2 at the end
std::string Recorder::new_path(const std::string &folder, const std::string &label, std::time_t time, const std::string &extension) {
    const std::tm t = platform::local_time(time);
    char stamp[64];
    std::snprintf(stamp, sizeof stamp, "VRX_%04d-%02d-%02d_%02d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    // A drive root already has a slash: D:/
    const std::string base = folder + (folder.ends_with('/') ? "" : "/") + stamp + (label.empty() ? "" : "_" + label);
    const auto path = [&](int n) { return base + (n > 1 ? "_" + std::to_string(n) : "") + extension; };
    if (platform::by_address(folder)) {  // asking about existing files there takes long, and names with the same second are given only by us
        auto &[last, n] = named_[extension];
        n = last == base ? n + 1 : 1, last = base;
        return path(n);
    }
    for (int n = 1;; n++) {
        const std::string one = path(n);
        std::error_code error;
        if (!std::filesystem::exists(std::u8string(one.begin(), one.end()), error) || n >= 1000) return one;
    }
}

bool Recorder::put(Output &out, const Take &take, const Packet &packet) {
    const bool other = out.stream && out.stream != packet.stream && *out.stream != *packet.stream;
    // The index at the end of the file takes up to 20 bytes per frame: a few megabytes for 4 GB
    const bool full = out.movie && packet.key && out.movie->bytes() + static_cast<int64_t>(packet.data.size()) * 60 + 20'000'000 > parts_.most_bytes;
    if (out.movie && (other || full)) {
        if (!packet.key) return true;  // cannot be shown without a key frame
        if (!out.close()) return false;
    }
    if (!out.movie) {
        if (!packet.key) return true;
        if (!platform::make_folder(take.folder)) return log::line("record: cannot create the folder"), false;
        bool wide = false;
        {
            std::lock_guard lock(mutex_);
            wide = look_.wide;
        }
        if (!out.time) out.time = std::time(nullptr);
        std::string path = new_path(take.folder, take.label, out.time, ".mp4");
        out.movie = parts_.movie(path, *packet.stream, wide);
        if (!out.movie) return false;
        if (!out.files++) out.begin = out.last = packet.time;
        out.path = path, out.stream = packet.stream, out.from = packet.time;
    }
    if (!out.movie->write(packet, packet.time - out.from)) return false;
    out.last = packet.time;
    return true;
}

void Recorder::save(const Shot &shot) {
    const Still still = to_still(*shot.frame, shot.look);
    const std::vector<uint8_t> png = to_png(still);
    std::string path;
    bool good = !png.empty() && platform::make_folder(shot.path);
    if (!good) {
        log::line(png.empty() ? "shot: no memory" : "shot: cannot create the folder");
    } else {
        platform::File file = platform::File::create(new_path(shot.path, shot.label, std::time(nullptr), ".png"));
        path = file.path();
        good = file && file.write(png.data(), png.size());
        if (!good) log::add("shot: cannot write: %s", log::Error{errno});
        const bool created = static_cast<bool>(file);
        if (!(file.close() && good)) {
            good = false;
            if (created) platform::remove_file(path);
        }
    }
    told_({.type = good ? VRX_EVENT_SHOT_SAVED : VRX_EVENT_SHOT_FAILED, .path = good ? path : "", .width = still.width, .height = still.height,
           .bytes = static_cast<int64_t>(png.size())});
}

void Recorder::look_at_disk() {
    std::string folder;
    {
        std::lock_guard lock(mutex_);
        folder = recording() ? takes_.back().folder : settings_.video_dir;
    }
    if (folder.empty()) return;
    const auto left = parts_.free_bytes(folder);  // a network folder may take long to answer
    std::lock_guard lock(mutex_);
    disk_known_ = left.has_value();
    disk_free_ = left.value_or(0);
    if (left && *left < kReserve) finish(VRX_STOP_DISK_FULL);
}

}  // namespace vrx
