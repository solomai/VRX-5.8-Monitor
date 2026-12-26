// SPDX-License-Identifier: GPL-2.0-only
#include "pipeline/pipeline.h"

#include <cstring>

#include "analog/decoder.h"
#include "analog/front_end.h"
#include "pipeline/gain.h"
#include "pipeline/signal_watch.h"
#include "platform/threads.h"

namespace vrx {
namespace {

using std::chrono::milliseconds;

// Data age limits: the normal one and the one for when the CPU constantly falls behind
constexpr milliseconds kDemodAge{20}, kDemodStanding{4};
constexpr milliseconds kDecodeAge{26}, kDecodeStanding{8};
constexpr milliseconds kIdle{20};
// A strip of lines worth reporting: drawing more often makes no sense. The tail of a strip does not wait longer than kTail.
constexpr milliseconds kStrip{2}, kTail{5};
constexpr size_t kLosslessQueue = 16;

}  // namespace

struct Pipeline::Tuning {
    Tuning(const BankInfo &info) : sample_rate(info.sample_rate), centre_hz(info.centre_hz), shift_hz(info.shift_hz) {}
    bool fits(const BankInfo &i) const {
        return i.sample_rate == sample_rate && i.centre_hz == centre_hz && i.shift_hz == shift_hz;
    }
    const double sample_rate, centre_hz, shift_hz;
    analog::Hints hints;
};

struct Pipeline::Block {
    std::vector<float> video;  // instantaneous frequency, MHz
    std::vector<uint8_t> gone;  // where there was no carrier
    uint64_t lost = 0;         // video samples lost before this block
    bool restart = false;      // the stream started over
    float snr_db = 0;
    vrx_picture picture{};
    std::shared_ptr<Tuning> tuning;
    Time captured{};
    void follow(const Block &gone) { lost += gone.lost + gone.video.size(), restart |= gone.restart; }
};

Pipeline::Pipeline(VideoFeed &feed, std::function<void()> changed, Options options)
    : feed_(feed), changed_(std::move(changed)), options_(std::move(options)), banks_(kDemodAge, kDemodStanding),
      blocks_(std::make_unique<AgedQueue<Block>>(kDecodeAge, kDecodeStanding)) {
    demod_thread_ = std::thread([this] { demod(); });
    decode_thread_ = std::thread([this] { decode(); });
}

Pipeline::~Pipeline() {
    stop_ = true;
    banks_.wake();
    blocks_->wake();
    demod_thread_.join();
    decode_thread_.join();
}

void Pipeline::push(const uint64_t *words, size_t count, const BankInfo &info) {
    Bank bank = banks_.blank();
    bank.words.resize(count);
    std::memcpy(bank.words.data(), words, count * sizeof *words);
    bank.info = info;
    bank.captured = info.captured;
    {
        std::lock_guard lock(mutex_);
        stats_.banks++;
        stats_.banks_lost += info.lost;
        stats_.sample_rate = info.sample_rate;
        stats_.centre_hz = info.centre_hz + info.shift_hz;
        if (info.gain_db >= 0) stats_.gain_db = info.gain_db;
    }
    if (options_.lossless)
        banks_.push_waiting(std::move(bank), kLosslessQueue, stop_);
    else
        banks_.push(std::move(bank));
}

void Pipeline::set_picture(const vrx_picture &picture) {
    std::lock_guard lock(mutex_);
    picture_ = picture;
    picture_changes_++;
}

void Pipeline::reset_counters() {
    std::lock_guard lock(mutex_);
    stats_.banks = stats_.banks_lost = stats_.fields = 0;
    stats_.gain_db = -1;
    banks_lost_before_ = banks_.lost();
    blocks_lost_before_ = blocks_->lost();
}

PipelineStats Pipeline::stats() const {
    std::lock_guard lock(mutex_);
    PipelineStats s = stats_;
    s.demod_lost = banks_.lost() - banks_lost_before_;
    s.decode_lost = blocks_->lost() - blocks_lost_before_;
    return s;
}

void Pipeline::demod() {
    platform::name_thread("vrx-demod", platform::Priority::High);
    std::shared_ptr<Tuning> tuning;
    std::unique_ptr<analog::FrontEnd> front;
    vrx_picture picture{};
    uint32_t run = 0, picture_seen = ~0u;
    SpareCpu spare;
    GainControl gain;
    Bank bank;
    while (!stop_) {
        if (!banks_.pop(bank, kIdle, options_.lossless, stop_)) continue;
        if (picture_seen != picture_changes_) {
            std::lock_guard lock(mutex_);
            picture = picture_;
            picture_seen = picture_changes_;
        }
        const BankInfo &info = bank.info;
        const size_t n = bank.words.size();
        Block block = blocks_->blank();
        block.lost = 0;
        block.restart = !tuning || !tuning->fits(info) || info.run != run;
        if (block.restart) {
            tuning = std::make_shared<Tuning>(info);
            front = std::make_unique<analog::FrontEnd>(info.sample_rate, info.shift_hz);
        } else if (info.lost) {
            block.lost = static_cast<uint64_t>(static_cast<double>(info.lost) * static_cast<double>(n) * analog::kVideoMhz * 1e6 / info.sample_rate);
            front->cut();
        }
        run = info.run;
        if (options_.gain && info.gain_db >= 0)
            if (const auto better = gain.update(Clock::now(), GainControl::level(bank.words.data(), n, info.paths), info.gain_db))
                options_.gain(*better);

        const auto antenna = info.paths > 1 ? static_cast<vrx_antenna>(picture.antenna) : VRX_ANTENNA_A;
        const bool weak = spare.enough(Clock::now(), banks_.behind()) && picture.weak_signal != 0;
        front->process(bank.words.data(), n, {antenna, weak, picture.sparkles != 0}, tuning->hints, block.video);
        block.gone = front->gone();
        block.snr_db = front->snr_db();
        block.picture = picture;
        block.tuning = tuning;
        block.captured = bank.captured;
        if (options_.lossless)
            blocks_->push_waiting(std::move(block), kLosslessQueue, stop_);
        else
            blocks_->push(std::move(block));
        banks_.recycle(std::move(bank));
        bank = {};
    }
}

void Pipeline::decode() {
    platform::name_thread("vrx-decode", platform::Priority::High);
    SignalWatch watch;
    std::shared_ptr<Tuning> tuning;
    std::unique_ptr<analog::Decoder> decoder;
    Block block;
    FrameKeeper keeper;
    bool signal = false, rows = false, untold = false;
    Time told{};
    Time second = Clock::now();
    uint64_t fields = 0, fields_then = 0;
    double age_sum = 0, age_max = 0;
    uint64_t ages = 0;
    const auto show = [&](const analog::Decoder::Rows &r) {
        rows = true;
        if (!signal) return;  // "snow" after the signal is lost is not shown: the last frame stays
        feed_.write(r.data, static_cast<uint32_t>(r.width), static_cast<uint32_t>(r.height), static_cast<uint32_t>(r.y0),
                    static_cast<uint32_t>(r.y1), block.captured);
        if (options_.frame)
            keeper.rows(r.data, static_cast<uint32_t>(r.width), static_cast<uint32_t>(r.height), static_cast<uint32_t>(r.y0), static_cast<uint32_t>(r.y1));
    };
    while (!stop_) {
        const bool any = blocks_->pop(block, untold ? kTail : kIdle, options_.lossless, stop_);
        rows = false;
        analog::Decoder::Stats now_seen;
        uint64_t finished = 0;
        if (any) {
            if (tuning != block.tuning) {
                tuning = block.tuning;
                decoder = std::make_unique<analog::Decoder>(show, tuning->hints);
            }
            const uint64_t before = decoder->stats().fields;
            decoder->set_picture(block.picture);
            decoder->decode(block.video.data(), block.video.size(), block.gone, block.lost, block.restart);
            now_seen = decoder->stats();
            finished = now_seen.fields - before;
            if (finished && signal && options_.frame && now_seen.standard)
                if (FramePtr frame = keeper.field(now_seen.standard->pal, tuning->centre_hz + tuning->shift_hz, block.captured)) options_.frame(std::move(frame));
        }
        const Time now = Clock::now();
        const bool was = signal;
        if (any) {
            const double age = vrx::milliseconds(now - block.captured);
            age_sum += age, age_max = std::max(age_max, age), ages++;
        }
        if (signal) fields += finished;
        signal = watch.update(now, now_seen.sync_snr, rows);
        {
            std::lock_guard lock(mutex_);
            stats_.signal = signal;
            if (any) stats_.sync_snr = now_seen.sync_snr, stats_.snr_db += 0.02f * (block.snr_db - stats_.snr_db);
            if (!signal)
                stats_.standard = VRX_STANDARD_UNKNOWN;
            else if (now_seen.standard) {
                stats_.standard = now_seen.standard->pal ? VRX_STANDARD_PAL : VRX_STANDARD_NTSC;
                stats_.width = analog::kWidth, stats_.height = static_cast<uint32_t>(now_seen.standard->height);
            }
            stats_.fields += was ? finished : 0;
            if (const double passed = std::chrono::duration<double>(now - second).count(); passed >= 1) {
                stats_.field_rate = static_cast<float>(static_cast<double>(fields - fields_then) / passed);
                stats_.age_ms = ages ? static_cast<float>(age_sum / static_cast<double>(ages)) : 0;
                stats_.age_max_ms = static_cast<float>(age_max);
                fields_then = fields;
                age_sum = age_max = 0, ages = 0;
                second = now;
            }
        }
        if (any) {
            block.tuning.reset();
            blocks_->recycle(std::move(block));
            block = {};
        }
        untold |= rows && signal;
        if (was != signal || (untold && (!any || now - told >= kStrip))) {
            untold = false, told = now;
            if (changed_) changed_();
        }
    }
}

}  // namespace vrx
