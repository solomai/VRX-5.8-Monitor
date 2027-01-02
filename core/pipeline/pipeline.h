// SPDX-License-Identifier: GPL-2.0-only
// From an IQ bank to frame lines: queue, demod thread, VideoFeed. When it has too much work, a second queue and the decode thread help.
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "pipeline/aged_queue.h"
#include "pipeline/frame_keeper.h"
#include "pipeline/metrics.h"
#include "pipeline/video_feed.h"
#include "source/bank.h"
#include "vrx/core.h"

namespace vrx {

struct PipelineStats {
    bool signal = false;
    vrx_standard standard = VRX_STANDARD_UNKNOWN;
    uint32_t width = 0, height = 0;
    double sample_rate = 0, centre_hz = 0;
    float gain_db = -1;
    float snr_db = 0, sync_snr = 0, field_rate = 0, age_ms = 0, age_max_ms = 0;
    uint64_t banks = 0, banks_lost = 0, demod_lost = 0, decode_lost = 0, fields = 0;
    bool weak_rests = false;  // the weak signal mode is chosen, but the CPU has no time for it
    Time turned{};            // when `signal` changed last
};

class Pipeline {
public:
    struct Options {
        // A file without pacing and tests: push() waits for room in the queue, nothing is dropped
        bool lossless = false;
        // Automatic gain asks for a different one. Called from the demod thread.
        std::function<void(float gain_db)> gain;
        // A full frame after every field while there is a signal. Called from the decode thread and must not wait.
        std::function<void(FramePtr frame)> frame;
    };
    // changed: a strip of lines is ready or the signal state changed. Called from the decode thread.
    Pipeline(VideoFeed &feed, std::function<void()> changed, Options options);
    ~Pipeline();
    Pipeline(const Pipeline &) = delete;
    Pipeline &operator=(const Pipeline &) = delete;

    void push(const uint64_t *words, size_t count, const BankInfo &info);  // source thread
    void set_picture(const vrx_picture &picture);
    void reset_counters();  // new source
    PipelineStats stats() const;
    Metrics &metrics() { return metrics_; }
    const Metrics &metrics() const { return metrics_; }
    // Since the start, whatever the source: what went stale in front of each stage
    uint64_t demod_lost() const { return banks_.lost(); }
    uint64_t decode_lost() const;

private:
    struct Tuning;  // one tuning per transmitter: the demodulator and the decoder exchange hints through it
    struct Bank {
        std::vector<uint64_t> words;
        BankInfo info;
        Time captured{};
        void follow(const Bank &gone) { info.lost += gone.info.lost + 1; }
    };
    struct Block;  // video after demodulation
    struct Output;

    void demod();
    void decode();

    Metrics metrics_;
    VideoFeed &feed_;
    const std::function<void()> changed_;
    const Options options_;
    std::atomic<bool> stop_{false};
    AgedQueue<Bank> banks_;
    std::unique_ptr<AgedQueue<Block>> blocks_;
    std::unique_ptr<Output> output_;
    std::atomic<uint64_t> decoded_{0};    // the last block the decode thread has finished
    std::atomic<float> decode_load_{0};   // what part of a bank's time decoding takes
    std::atomic<uint32_t> picture_changes_{0};

    mutable std::mutex mutex_;  // picture_, stats_
    vrx_picture picture_{};
    PipelineStats stats_;
    uint64_t banks_lost_before_ = 0, blocks_lost_before_ = 0;

    std::thread demod_thread_, decode_thread_;
};

}  // namespace vrx
