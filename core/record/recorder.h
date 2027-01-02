// SPDX-License-Identifier: GPL-2.0-only
// Video recording, pre-record and screenshots. Frames come from the decode thread and never delay it: the encode thread
// encodes them into a ring of packets, the writer thread moves packets to the file.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "record/encoder.h"
#include "record/look.h"

namespace vrx {

struct RecordSettings {
    uint32_t kbps = 8000;
    int before_s = 0;
    std::string video_dir, shot_dir;
};

// What is substituted in tests
struct RecordParts {
    std::function<std::vector<vrx_encoder>()> encoders = vrx::encoders;
    std::function<std::unique_ptr<Encoder>(vrx_encoder, const Encoder::Job &)> encoder = open_encoder;
    std::function<std::unique_ptr<Movie>(std::string &, const Stream &, bool)> movie = create_movie;
    std::function<std::optional<uint64_t>(const std::string &)> free_bytes;
    int64_t most_bytes = 4'000'000'000;  // FAT32 does not accept larger files: the limit is 4 GiB, and room for the index is needed too
};

class Recorder {
public:
    struct Told {
        vrx_event_type type;
        vrx_stop reason = VRX_STOP_USER;
        std::string path;
        // For the log. For video, all of its files together
        uint32_t width = 0, height = 0;
        int64_t bytes = 0;
        double seconds = 0;
        uint64_t lost = 0;  // frames
        int files = 0;
        double encoding_ms = 0, slowest_ms = 0;  // one frame: on average and at most
    };
    // told is called from the recording threads
    explicit Recorder(std::function<void(Told)> told, RecordParts parts = {});
    ~Recorder();  // finishes the file
    Recorder(const Recorder &) = delete;
    Recorder &operator=(const Recorder &) = delete;

    void frame(FramePtr frame);  // decode thread
    // The rest is called by control. No call waits for the encoder or the disk
    void set(RecordSettings settings);
    void set(Look look);
    void place(double freq_hz);  // another frequency: the pre-record starts over, frames from the previous one are not needed. 0: any
    void start(const std::string &label);  // label: the channel, for the file name
    void stop(vrx_stop reason);
    void shot(const std::string &label);
    void clear();  // the source is closed

    struct Status {
        bool recording = false, ready = false;
        float seconds = 0;
        vrx_encoder encoder = VRX_ENCODER_NONE;
        uint64_t lost = 0, disk_free = 0;
        float disk_left_s = -1;
    };
    Status status() const;

private:
    static constexpr int kLeastRing = 5;       // s: this long we can wait for the disk
    static constexpr size_t kFrames = 4;       // frames waiting for the encoder
    static constexpr size_t kOpening = 40;     // ... while it is opening
    static constexpr int kTries = 3;           // this many frames in a row failed to encode: recording stops
    static constexpr uint64_t kReserve = 50'000'000;  // bytes kept free

    struct Shot {
        FramePtr frame;
        Look look;
        std::string path, label;
    };
    struct Take {  // one recording from start to end
        std::string folder, label;
        Time pressed{};
        float lead_s = 0;   // pre-record before the press
        uint32_t kbps = 0;
        uint64_t next = 0;  // number of the packet to write
        bool ending = false;
        uint64_t last = 0;  // ending: up to this packet, excluding it
        uint64_t lost = 0, encoded = 0;
        Clock::duration encoding{}, slowest{};  // all encoded frames together, one
        vrx_stop reason = VRX_STOP_USER;
    };
    struct Output;  // the file the writer writes to

    // Everything up to the blank line is under mutex_
    bool recording() const { return !takes_.empty() && !takes_.back().ending; }
    bool want_packets() const { return settings_.before_s > 0 || recording(); }
    uint64_t end() const { return first_ + ring_.size(); }
    void fresh();  // the next frame is a key frame, earlier packets will not get into a new recording
    void apply();  // quality takes effect only when there is no recording
    void finish(vrx_stop reason);
    void trim();

    void encode();
    bool open(const Encoder::Job &job, std::unique_ptr<Encoder> &encoder);  // find what works and open it
    void add(std::vector<Packet> &packets, uint32_t cut, Clock::duration took = {});  // took: to encode a frame
    void write();
    std::string new_path(const std::string &folder, const std::string &label, std::time_t time, const std::string &extension);
    bool put(Output &out, const Take &take, const Packet &packet);
    void save(const Shot &shot);
    void look_at_disk();

    const std::function<void(Told)> told_;
    const RecordParts parts_;

    mutable std::mutex mutex_;
    std::condition_variable encode_wake_, write_wake_;
    bool stop_ = false, encoded_ = false;
    RecordSettings settings_;
    uint32_t kbps_ = 8000;              // in effect now
    bool ready_ = false;                // the settings are already there: encoders can be checked
    std::optional<vrx_encoder> found_;  // nullopt: not checked yet
    Look look_;
    double place_ = 0;

    FramePtr last_;
    std::deque<FramePtr> frames_;
    size_t room_ = kFrames;             // how many frames may wait now
    uint32_t cut_ = 0;                  // grows with every fresh()

    std::deque<std::shared_ptr<const Packet>> ring_;  // time in it only grows
    uint64_t first_ = 0;                // number of the packet ring_.front()
    uint64_t fresh_from_ = 0;
    std::deque<Take> takes_;            // the writer writes the first, the last may still be running
    std::deque<Shot> shots_;
    uint64_t lost_ = 0, disk_free_ = 0;
    bool disk_known_ = false, disk_asked_ = false;

    std::map<std::string, std::pair<std::string, int>> named_;  // writer only: the last name with this extension and its number

    std::thread encode_thread_, write_thread_;
};

}  // namespace vrx
