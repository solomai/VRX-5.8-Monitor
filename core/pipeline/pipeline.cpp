// SPDX-License-Identifier: GPL-2.0-only
#include "pipeline/pipeline.h"

#include <algorithm>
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
// One thread demodulates and decodes while both fit into this part of a bank's time and few banks wait, otherwise the second
// one helps. Banks come in twos and threes when the system wakes threads by a coarse timer.
constexpr float kAlone = 0.6f, kFollow = 0.05f;
constexpr size_t kFew = 4;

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
    double ms = 0;        // how much signal is in it
    uint64_t number = 0;  // for the decode thread
    void follow(const Block &gone) { lost += gone.lost + gone.video.size(), restart |= gone.restart; }
};

// Everything after demodulation. The two threads use it in turn, see demod()
struct Pipeline::Output {
    explicit Output(Pipeline &p) : pipeline(p) {}
    void step(Block *block);  // nullptr: nothing has arrived for a while
    void show(const analog::Decoder::Rows &r);

    Pipeline &pipeline;
    SignalWatch watch;
    std::shared_ptr<Tuning> tuning;
    std::unique_ptr<analog::Decoder> decoder;
    FrameKeeper keeper;
    bool signal = false, rows = false, untold = false;
    // Whole fields: the lines wait here for the end of their field
    bool whole = false;
    std::vector<uint8_t> field;
    std::vector<Time> field_times;  // {}: this line has not come yet
    uint32_t field_height = 0;
    Time captured{}, told{}, second = Clock::now();
    uint64_t fields = 0, fields_then = 0, ages = 0;
    double age_sum = 0, age_max = 0;
};

Pipeline::Pipeline(VideoFeed &feed, std::function<void()> changed, Options options)
    : feed_(feed), changed_(std::move(changed)), options_(std::move(options)), banks_(kDemodAge, kDemodStanding),
      blocks_(std::make_unique<AgedQueue<Block>>(kDecodeAge, kDecodeStanding)), output_(std::make_unique<Output>(*this)) {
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
    Block block;
    uint64_t sent = 0;  // to the decode thread
    float load = 0;     // what part of a bank's time demodulation takes
    while (!stop_) {
        // The decode thread has nothing to do and waits, so output_ is ours
        const auto ours = [&] { return decoded_.load(std::memory_order_acquire) == sent; };
        if (!banks_.pop(bank, ours() && !output_->untold ? kIdle : kTail, options_.lossless, stop_)) {
            if (!stop_ && ours()) output_->step(nullptr);
            continue;
        }
        const Time began = Clock::now();
        if (picture_seen != picture_changes_) {
            std::lock_guard lock(mutex_);
            picture = picture_;
            picture_seen = picture_changes_;
        }
        const BankInfo &info = bank.info;
        const size_t n = bank.words.size();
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
            if (const auto better = gain.update(began, GainControl::level(bank.words.data(), n, info.paths), info.gain_db))
                options_.gain(*better);

        const auto antenna = info.paths > 1 ? static_cast<vrx_antenna>(picture.antenna) : VRX_ANTENNA_A;
        const bool weak = spare.enough(began, banks_.behind()) && picture.weak_signal != 0;
        front->process(bank.words.data(), n, {antenna, weak, picture.sparkles != 0}, tuning->hints, block.video);
        block.gone = front->gone();
        block.snr_db = front->snr_db();
        block.picture = picture;
        block.tuning = tuning;
        block.captured = bank.captured;
        block.ms = 1e3 * static_cast<double>(n) / info.sample_rate;
        banks_.recycle(std::move(bank));
        bank = {};
        load += kFollow * (static_cast<float>(vrx::milliseconds(Clock::now() - began) / block.ms) - load);
        // A second thread for every bank would mean one more wake-up and the data moving to another core
        if (!options_.lossless && load + decode_load_ < kAlone && ours() && banks_.size() < kFew) {
            output_->step(&block);
            continue;
        }
        block.number = ++sent;
        if (options_.lossless)
            blocks_->push_waiting(std::move(block), kLosslessQueue, stop_);
        else
            blocks_->push(std::move(block));
        block = blocks_->blank();
    }
}

void Pipeline::decode() {
    platform::name_thread("vrx-decode", platform::Priority::High);
    Block block;
    while (!stop_) {
        if (!blocks_->pop(block, std::chrono::seconds(1), options_.lossless, stop_)) continue;
        output_->step(&block);
        decoded_.store(block.number, std::memory_order_release);
        blocks_->recycle(std::move(block));
        block = {};
    }
}

void Pipeline::Output::show(const analog::Decoder::Rows &r) {
    rows = true;
    if (!signal) return;  // "snow" after the signal is lost is not shown: the last frame stays
    const auto width = static_cast<uint32_t>(r.width), height = static_cast<uint32_t>(r.height), y0 = static_cast<uint32_t>(r.y0), y1 = static_cast<uint32_t>(r.y1);
    if (whole) {
        if (field_height != height) field.assign(size_t{width} * height * 4, 0), field_times.assign(height, {}), field_height = height;
        std::copy_n(r.data, size_t{y1 - y0} * width * 4, &field[size_t{y0} * width * 4]);
        std::fill(field_times.begin() + y0, field_times.begin() + y1, captured);
    } else {
        pipeline.feed_.write(r.data, width, height, y0, y1, captured);
    }
    if (pipeline.options_.frame) keeper.rows(r.data, width, height, y0, y1);
}

void Pipeline::Output::step(Block *block) {
    const Options &options = pipeline.options_;
    const Time began = Clock::now();
    rows = false;
    bool ready = false;  // there is something new for the screen
    analog::Decoder::Stats seen;
    uint64_t finished = 0;
    if (block) {
        captured = block->captured;
        if (tuning != block->tuning) {
            tuning = block->tuning;
            decoder = std::make_unique<analog::Decoder>([this](const analog::Decoder::Rows &r) { show(r); }, tuning->hints);
        }
        if (whole != (block->picture.whole_fields != 0)) whole = !whole, field_height = 0;
        const uint64_t before = decoder->stats().fields;
        decoder->set_picture(block->picture);
        decoder->decode(block->video.data(), block->video.size(), block->gone, block->lost, block->restart);
        seen = decoder->stats();
        finished = seen.fields - before;
        ready = rows && !whole;
        if (whole && field_height && finished) {
            pipeline.feed_.write_field(field.data(), analog::kWidth, field_height, field_times);
            field_times.assign(field_height, {});
            ready = true;
        }
        if (finished && signal && options.frame && seen.standard)
            if (FramePtr frame = keeper.field(seen.standard->pal, tuning->centre_hz + tuning->shift_hz, captured)) options.frame(std::move(frame));
    }
    const Time now = Clock::now();
    const bool was = signal;
    if (block) {
        const double age = vrx::milliseconds(now - captured);
        age_sum += age, age_max = std::max(age_max, age), ages++;
    }
    if (signal) fields += finished;
    signal = watch.update(now, seen.sync_snr, rows);
    {
        std::lock_guard lock(pipeline.mutex_);
        PipelineStats &stats = pipeline.stats_;
        stats.signal = signal;
        if (block) stats.sync_snr = seen.sync_snr, stats.snr_db += 0.02f * (block->snr_db - stats.snr_db);
        if (!signal)
            stats.standard = VRX_STANDARD_UNKNOWN;
        else if (seen.standard) {
            stats.standard = seen.standard->pal ? VRX_STANDARD_PAL : VRX_STANDARD_NTSC;
            stats.width = analog::kWidth, stats.height = static_cast<uint32_t>(seen.standard->height);
        }
        stats.fields += was ? finished : 0;
        if (const double passed = std::chrono::duration<double>(now - second).count(); passed >= 1) {
            stats.field_rate = static_cast<float>(static_cast<double>(fields - fields_then) / passed);
            stats.age_ms = ages ? static_cast<float>(age_sum / static_cast<double>(ages)) : 0;
            stats.age_max_ms = static_cast<float>(age_max);
            fields_then = fields;
            age_sum = age_max = 0, ages = 0;
            second = now;
        }
    }
    untold |= ready && signal;
    if (was != signal || (untold && (!block || now - told >= kStrip))) {
        untold = false, told = now;
        if (pipeline.changed_) pipeline.changed_();
    }
    if (block) {
        block->tuning.reset();
        const float load = pipeline.decode_load_;
        pipeline.decode_load_ = load + kFollow * (static_cast<float>(vrx::milliseconds(Clock::now() - began) / block->ms) - load);
    }
}

}  // namespace vrx
