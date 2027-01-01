// SPDX-License-Identifier: GPL-2.0-only
#include "session/session.h"

#include <filesystem>
#include <iterator>

#include "log/log.h"
#include "platform/device.h"
#include "platform/threads.h"
#include "source/adapter_source.h"
#include "source/file_source.h"
#ifdef VRX_DEV
#include "source/sim_source.h"
#endif

namespace vrx {

namespace {
// Instead of the adapter, when USB support itself is missing: shows a failure, and the rest of the app works
class BrokenSource final : public BankSource {
public:
    void start(BankSink, std::function<void()>) override {}
    void stop() override {}
    SourceStatus status() const override { return {.link = VRX_LINK_FAILED, .error = VRX_ERROR_INTERNAL}; }
};

const char *why(vrx_stop reason) {
    static constexpr const char *kReasons[] = {"stopped by the user", "channel map opened", "channel changed or source closed", "video standard changed",
                                               "no signal", "disk full", "failed"};
    static_assert(std::size(kReasons) == VRX_STOP_FAILED + 1);
    return kReasons[reason];
}

std::string number(const char *format, double value) {
    char text[40];
    std::snprintf(text, sizeof text, format, value);
    return text;
}

// Only the file name: the folder path may tell more about the owner than needed
void note_file(const Recorder::Told &told) {
    const bool shot = told.type == VRX_EVENT_SHOT_SAVED || told.type == VRX_EVENT_SHOT_FAILED;
    const size_t at = told.path.rfind("VRX_");  // every file name starts like this, also in a content:// address
    const std::string file = at == std::string::npos ? "" : told.path.substr(at);
    const double mb = static_cast<double>(told.bytes) / 1e6;
    if (shot && file.empty()) return log::line("shot: not saved");
    if (shot) return log::add("shot: %s, %ux%u, %.1f MB", file.c_str(), told.width, told.height, mb);
    if (file.empty()) return log::add("record: nothing saved, %s", why(told.reason));
    const std::string more = told.files > 1 ? ", the last of " + std::to_string(told.files) + " files" : "";
    log::add("record: %s, %.1f s, %.1f MB, %ux%u%s, missed frames %llu, encoding %.1f / %.1f ms a frame, %s", file.c_str(), told.seconds, mb, told.width, told.height,
             more.c_str(), static_cast<unsigned long long>(told.lost), told.encoding_ms, told.slowest_ms, why(told.reason));
}
}  // namespace

Session::Session(Hardware hardware)
    : hardware_(std::move(hardware)), recorder_([this](Recorder::Told told) {
          {
              std::lock_guard lock(mutex_);
              vrx_event event{.size = sizeof(vrx_event), .type = static_cast<uint32_t>(told.type), .channel = -1, .reason = told.reason, .path = {}};
              told.path.copy(event.path, sizeof event.path - 1);
              add(event);
          }
          note_file(told);
          changed();
      }), pipeline_(feed_, [this] { changed(); }, {.gain = [this](float gain) {
          {
              std::lock_guard lock(mutex_);
              gain_asked_ = gain;
          }
          wake_.notify_one();
      }, .frame = [this](FramePtr frame) { recorder_.frame(std::move(frame)); }}), scanner_([this] {
          {
              std::lock_guard lock(mutex_);
              scanned_ = true;
          }
          wake_.notify_one();
      }), journal_(pipeline_.metrics(), delay_, log::time_of_day) {
    told_files_ = log::files();
    thread_ = std::thread([this] { control(); });
}

Session::~Session() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void Session::on_change(vrx_notify notify, void *user) {
    user_ = user;
    notify_ = notify;
}

void Session::changed() const {
    if (const vrx_notify notify = notify_) notify(user_);
}

void Session::send(Command command) {
    {
        std::lock_guard lock(mutex_);
        commands_.push_back(std::move(command));
    }
    wake_.notify_one();
}

std::optional<vrx_event> Session::next_event() {
    std::lock_guard lock(mutex_);
    if (events_.empty()) return {};
    const vrx_event event = events_.front();
    events_.pop_front();
    return event;
}

vrx_rows_result Session::read_rows(uint64_t &seen, uint8_t *dst, uint32_t stride, vrx_rows &rows) {
    thread_local std::vector<Time> captured;
    const vrx_rows_result result = feed_.read(seen, dst, stride, rows, &captured);
    if (result == VRX_ROWS_NEW) delay_.taken(captured, pipeline_.metrics().taken());
    return result;
}

void Session::control() {
    platform::name_thread("vrx-control");
    for (;;) {
        std::optional<Command> command;
        std::optional<float> gain;
        {
            std::unique_lock lock(mutex_);
            const auto ready = [this] { return stop_ || !commands_.empty() || gain_asked_ || scanned_; };
            if (source_ || !writer_prefix_.empty() || processing_.waiting() || settings_.waiting() || overlooked_) wake_.wait_for(lock, kTick, ready);
            else log::tick(true), wake_.wait(lock, ready);
            if (stop_) break;
            scanned_ = false;
            gain.swap(gain_asked_);
            if (!commands_.empty()) command = std::move(commands_.front()), commands_.pop_front();
        }
        if (gain) gain_ = *gain;
        if (command) execute(*command);
        if (source_) watch();
        tune();
        if (!writer_prefix_.empty()) begin_iq();
        note();
        if (command) changed();
    }
    close();
    note_settings(true);
    log::finish();
}

void Session::execute(const Command &c) {
    switch (c.type) {
    case VRX_COMMAND_OPEN:
        close();  // a new source starts with viewing, even if the previous one was scanning
        if (c.source == VRX_SOURCE_ADAPTER || c.source == VRX_SOURCE_AIR) {
            radio_ = c.radio, radio_on_ = true;
            note_radio(false);
            const bool exact = c.radio.freq_hz > 0;
            const int channel = exact ? at(c.radio.freq_hz) : c.channel;
            rule([&](Rules &r) {
                const Rules::Do todo = r.open(exact ? 0 : channel);
                return exact ? r.pick(channel) : todo;
            });
        }
        note_settings(true);  // before the source: if it brings the program down, the log already has them
#ifdef VRX_DEV
        if (c.source == VRX_SOURCE_SIM || c.source == VRX_SOURCE_AIR) {
            auto sim = c.source == VRX_SOURCE_AIR ? std::make_unique<SimSource>(c.sim, wanted()) : std::make_unique<SimSource>(c.sim);
            SimSource *const ours = sim.get();
            open(std::move(sim), c.source);
            sim_ = ours;
            break;
        }
#endif
        if (c.source == VRX_SOURCE_FILE) {
            const std::u8string path(c.path.begin(), c.path.end());
            open(std::make_unique<FileSource>(path, FileSource::Options{.loop = c.loop}), c.source);
        } else if (c.source == VRX_SOURCE_ADAPTER && hardware_.radio) {
            fast_again("source opened"), moves_ = 0;
            std::unique_ptr<Radio> radio;
            try {
                radio = hardware_.radio();
            } catch (const std::exception &e) {
                log::add("adapter: %s", e.what());
                open(std::make_unique<BrokenSource>(), c.source);
                break;
            }
            auto adapter = std::make_unique<AdapterSource>(std::move(radio), wanted());
            AdapterSource *const ours = adapter.get();
            ours->choose(wanted_adapter_);
            open(std::move(adapter), c.source);
            std::lock_guard lock(mutex_);
            adapter_ = ours;
        } else {
            close();
        }
        break;
    case VRX_COMMAND_CLOSE: close(); break;
    case VRX_COMMAND_PICTURE:
        note_picture(c.picture);
        pipeline_.set_picture(c.picture);
        recorder_.set(Look{c.picture.wide != 0, colour_matrix(c.picture.brightness, c.picture.contrast, c.picture.saturation)});
        break;
    case VRX_COMMAND_SIM:
#ifdef VRX_DEV
        if (sim_) sim_->set(c.sim);
#endif
        break;
    case VRX_COMMAND_RADIO:
        if (c.radio.rate != radio_.rate) rate_.reset();
        note_radio(std::exchange(radio_, c.radio).manual_gain && c.radio.manual_gain);  // tune() right after the command
        if (radio_on_ && c.radio.freq_hz > 0) {
            const int channel = at(c.radio.freq_hz);
            rule([&](Rules &r) { return r.pick(channel); });
        }
        break;
    case VRX_COMMAND_USB_CHECK: {
        std::lock_guard lock(mutex_);
        if (adapter_ && rules_.scan() == VRX_SCAN_NONE) check_.start(Clock::now());
        break;
    }
    case VRX_COMMAND_MAP:
        if (radio_on_) rule([&](Rules &r) { return r.map(c.map); });
        break;
    case VRX_COMMAND_CHANNEL:
        if (radio_on_) rule([&](Rules &r) { return r.pick(c.channel); });
        break;
    case VRX_COMMAND_SEARCH:
        if (radio_on_) rule([&](Rules &r) { return r.search(c.search); });
        break;
    case VRX_COMMAND_INTERVAL:
        settings_.put("search every", std::to_string(c.interval_s) + " s", Clock::now());
        note_settings(false);
        rule([&](Rules &r) { return r.every(std::chrono::seconds(c.interval_s)), Rules::Do{}; });
        break;
    case VRX_COMMAND_RECORD_IQ: record_iq(c.path); break;
    case VRX_COMMAND_RECORDING: {
        const Time now = Clock::now();
        settings_.put("quality", std::to_string(c.recording.kbps) + " kb/s", now);
        settings_.put("pre-record", std::to_string(c.recording.before_s) + " s", now);
        note_settings(false);
        recorder_.set(c.recording);
        break;
    }
    case VRX_COMMAND_ADAPTER:
        wanted_adapter_ = c.adapter;
        settings_.put("adapter", c.adapter.empty() ? "any" : "at " + c.adapter, Clock::now());
        note_settings(false);
        if (adapter_) adapter_->choose(c.adapter);
        break;
    case VRX_COMMAND_RECORD: {
        if (source_) watch();  // the picture may have just appeared
        const bool was = rules_.recording();
        rule([&](Rules &r) { return r.record(c.record, recorder_.status().ready); });
        if (!was && rules_.recording()) log::line(summary());
        break;
    }
    case VRX_COMMAND_SHOT: {
        if (source_) watch();
        std::lock_guard lock(mutex_);
        if (rules_.picture()) recorder_.shot(label());
        break;
    }
    }
}

template <class Event>
void Session::rule(Event &&event) {
    std::lock_guard lock(mutex_);
    const int was = rules_.channel();
    const Rules::Do todo = event(rules_);
    if (todo.scan) scan_began_ = Clock::now(), told_scan_ = false;
    note_mode(rules_.why());
    if (rules_.channel() != was) weak_.reset();
    if (rules_.scan() != VRX_SCAN_NONE) check_.stop();
    if (todo.scan) {
        scanner_.begin(rules_.channel(), rules_.scan() == VRX_SCAN_MAP);  // auto search does not need Wi-Fi
        passes_ = 0;
    }
    if (todo.stronger >= 0) add({.size = sizeof(vrx_event), .type = VRX_EVENT_STRONGER, .channel = todo.stronger, .reason = 0, .path = {}});
    if (todo.stop) recorder_.stop(*todo.stop);
    if (todo.record) recorder_.start(label());
}

void Session::add(vrx_event event) {
    events_.push_back(event);
    if (events_.size() > kEvents) events_.pop_front();
}

std::string Session::label() const {
    if (rules_.channel() >= 0) return scan::channels()[static_cast<size_t>(rules_.channel())].name();
    return radio_on_ ? std::to_string(std::lround(elsewhere_hz_ / 1e6)) + "MHz" : "";
}

int Session::at(double freq_hz) {
    elsewhere_hz_ = freq_hz;
    for (int c = 0; c < static_cast<int>(scan::kChannels); c++)
        if (scan::channels_mhz(c) == freq_hz / 1e6) return c;
    return -1;
}

void Session::fast_again(const char *why) {
    if (!rate_.fast()) log::add("pipeline: rate 20 -> 40 MS/s, %s", why);
    rate_.reset();
}

void Session::watch() {
    const Time now = Clock::now();
    const SourceStatus status = source_->status();
    const PipelineStats p = pipeline_.stats();
    const bool running = status.link == VRX_LINK_RUNNING;
    const auto link = running ? Rules::Link::Running : status.link == VRX_LINK_RESTARTING ? Rules::Link::Paused : Rules::Link::Down;
    rule([&](Rules &r) { return r.tick(now, link, p.signal, check_.running()); });
    if (rules_.recording() && !recorder_.status().recording) rule([](Rules &r) { return r.recorded(); });
    if (radio_on_) {
        const scan::Scanner::Progress seen = scanner_.progress();
        if (seen.passes > passes_) {
            passes_ = seen.passes;
            note_air();
            rule([&](Rules &r) { return r.pass({seen.videos, scanner_.strongest(r.channel()).value_or(-1), seen.loud}); });
        }
    }
    if (adapter_ && status.moves != moves_) {  // another adapter or port, or it was pulled out for a while: USB is not to blame for the pause
        std::lock_guard lock(journal_mutex_);
        journal_.moved(now, nullptr);
    }
    keep_journal(p, running);
    std::lock_guard lock(mutex_);
    weak_.update(now, running && p.signal && rules_.scan() == VRX_SCAN_NONE, p.snr_db);
    usb_loss_.update(now, p.banks, p.banks_lost);
    cpu_loss_.update(now, p.banks, p.demod_lost + p.decode_lost);
    if (!adapter_) return;
    // That was another port. Loss counters without banks stand still, so the old "falls behind" sign would cancel 40 MS/s at once
    if (std::exchange(moves_, status.moves) != status.moves) fast_again("another port"), check_.reset(), usb_loss_.reset(), cpu_loss_.reset();
    const UsbCount count{p.banks, p.banks_lost, status.restarts};
    const bool checking = check_.running();
    check_.update(now, running && p.sample_rate == 40e6, count);
    if (checking && (check_.result() == VRX_USB_GOOD || check_.result() == VRX_USB_FAIR)) fast_again("the port passed the check");
    if (radio_.rate != VRX_RATE_AUTO || check_.running()) return;
    const bool fast = rate_.fast();
    rate_.update(now, running, count);
    if (cpu_loss_.losing() > 0) rate_.slow();
    if (fast && !rate_.fast()) log::add("pipeline: rate 40 -> 20 MS/s, %s", rate_.why());
}

void Session::note_picture(const vrx_picture &p) {
    const Time now = Clock::now();
    static constexpr const char *kReceivers[] = {"A", "B", "both"};
    static constexpr const char *kFilters = "filters", *kEnhancements = "enhancements";  // as in the app
    processing_.put("receivers", std::string(kReceivers[std::min<uint32_t>(p.antenna, VRX_ANTENNA_COMBINED)]), now);
    processing_.toggle("comb", p.comb != 0, now, kFilters);
    processing_.toggle("noise filter", p.noise_filter != 0 && p.comb != 0, now, kFilters);  // it does nothing without comb
    processing_.toggle("sparkles", p.sparkles != 0, now, kFilters);
    processing_.toggle("weak signal", p.weak_signal != 0, now, kFilters);
    processing_.toggle("hold torn", p.hold_torn != 0, now, kFilters);
    processing_.toggle("smooth lines", p.smooth_lines != 0, now, kEnhancements);
    processing_.toggle("whole fields", p.whole_fields != 0, now, kEnhancements);
    processing_.toggle("auto levels", p.auto_levels != 0, now, kEnhancements);
    processing_.put("shape", std::string(p.wide ? "16:9" : "4:3"), now);
    processing_.slide("brightness", number("%.2f", static_cast<double>(p.brightness)), now);
    processing_.slide("contrast", number("%.2f", static_cast<double>(p.contrast)), now);
    processing_.slide("saturation", number("%.2f", static_cast<double>(p.saturation)), now);
    weak_chosen_ = p.weak_signal != 0;
    note_settings(false);
}

void Session::note_radio(bool slides) {
    const Time now = Clock::now();
    processing_.put("rate", std::string(radio_.rate == VRX_RATE_40 ? "40 MS/s" : radio_.rate == VRX_RATE_20 ? "20 MS/s" : "auto"), now);
    const std::string gain = radio_.manual_gain ? number("%.0f dB", static_cast<double>(radio_.gain_db)) : "auto";
    if (slides) processing_.slide("gain", gain, now);
    else processing_.put("gain", gain, now);
    note_settings(false);
}

void Session::note_settings(bool at_once) {
    const Time now = Clock::now();
    if (const std::string fresh = processing_.tell(now, at_once); !fresh.empty()) {
        log::line("pipeline: " + fresh);
        std::lock_guard lock(journal_mutex_);
        journal_.settings_changed();
    }
    if (const std::string fresh = settings_.tell(now, at_once); !fresh.empty()) log::line("settings: " + fresh);
    std::string all = processing_.all();
    if (const std::string rest = settings_.all(); !rest.empty()) all += (all.empty() ? "" : ", ") + rest;
    std::lock_guard lock(mutex_);
    chosen_ = std::move(all);
}

void Session::note_mode(const char *why) {
    std::string now = "closed";
    if (radio_on_) {
        now = rules_.scan() == VRX_SCAN_MAP ? "map" : rules_.scan() == VRX_SCAN_SEARCH ? "searching"
              : rules_.channel() >= 0 ? "viewing " + label() : number("viewing %.0f MHz", elsewhere_hz_ / 1e6);
        if (rules_.searching()) now += " (auto search)";
    } else if (kind_ != VRX_SOURCE_NONE) {
        now = kind_ == VRX_SOURCE_FILE ? "viewing a file" : "viewing the simulator";
    }
    if (now == mode_) return;
    // Auto search looks around every half a minute, and usually nothing changes. Such a scan is counted in the metrics (note_signal),
    // while the log hears about one that takes long. One that ends on another channel is a single change, from channel to channel
    if (rules_.routine() && Clock::now() - scan_began_ < kLongScan) return;
    told_scan_ |= rules_.scan() != VRX_SCAN_NONE;  // until note_signal() has seen its end
    log::add("mode: %s -> %s, %s", mode_.c_str(), now.c_str(), why);
    mode_ = now;
}

// Transmitters appearing and disappearing in the log. The level is for reference only: it changes every pass. Wi-Fi networks are not
// here: on the edge of hearing they come and go all the time, and how many there are is in the line about the scan
void Session::note_air() {
    std::set<std::string> now;
    for (const scan::SignalView &s : scanner_.signals()) {
        if (s.kind == VRX_CHANNEL_WIFI) continue;
        char name[64];
        std::snprintf(name, sizeof name, "%s on %s", s.kind == VRX_CHANNEL_VIDEO ? "video" : "digital", s.channel >= 0 ? scan::channels()[static_cast<size_t>(s.channel)].name().c_str() : "?");
        if (now.insert(name).second && !on_air_.contains(name)) log::add("scan: pass %u: + %s, %.1f MHz, %.0f dB", passes_, name, s.mhz, static_cast<double>(s.level_db));
    }
    for (const std::string &name : on_air_)
        if (!now.contains(name)) log::add("scan: pass %u: - %s", passes_, name.c_str());
    on_air_ = std::move(now);
}

RadioSettings Session::wanted() const {
    // A scan step is designed for 40 MS/s: at 20 it would see half the band
    const double freq_hz = rules_.channel() >= 0 ? scan::channels_mhz(rules_.channel()) * 1e6 : elsewhere_hz_;
    if (rules_.scan() != VRX_SCAN_NONE) {
        const scan::Plan plan = scanner_.plan();
        return {freq_hz, true, plan.steps.front().gain_db, plan.steps, plan.step_s, plan.id};
    }
    // While the port check runs, the stream is always 40 MS/s
    const bool fast = check_.running() || radio_.rate == VRX_RATE_40 || (radio_.rate == VRX_RATE_AUTO && rate_.fast());
    return {freq_hz, fast, radio_.manual_gain ? static_cast<float>(radio_.gain_db) : gain_, {}, 0, 0};
}

void Session::tune() {
    if (!source_ || !radio_on_) return;
    const RadioSettings now = wanted();
    recorder_.place(now.freq_hz);
    source_->tune(now);
    // The picture stops here, but not because something falls behind
    const char *const moved = !tuned_ ? nullptr : now.steps.empty() != tuned_->steps.empty() ? (now.steps.empty() ? "the scan" : "the scan began")
                              : now.freq_hz != tuned_->freq_hz ? "the channel changed" : now.fast != tuned_->fast ? "the rate changed" : nullptr;
    tuned_ = now;
    if (!moved) return;
    std::lock_guard lock(journal_mutex_);
    journal_.moved(Clock::now(), moved);
}

void Session::record_iq(const std::string &prefix) {
    writer_prefix_ = hardware_.writer ? prefix : "";
    writing_iq_ = !writer_prefix_.empty();
    std::unique_ptr<IqWriter> old;
    {
        std::lock_guard lock(writer_mutex_);
        old = std::move(writer_);
    }
}  // old finishes the file without the lock

void Session::begin_iq() {
    std::optional<BankInfo> info;
    {
        std::lock_guard lock(writer_mutex_);
        info = last_info_;
    }
    if (!info) return;
    std::unique_ptr<IqWriter> fresh;
    try {
        fresh = hardware_.writer(writer_prefix_, *info);
    } catch (const std::exception &e) {  // no folder or no permission
        log::add("IQ record: %s", e.what());
        writing_iq_ = false;
    }
    writer_prefix_.clear();
    std::lock_guard lock(writer_mutex_);
    writer_ = std::move(fresh);
}

void Session::open(std::unique_ptr<BankSource> source, vrx_source kind) {
    pipeline_.reset_counters();
    const std::shared_ptr<BankSource> shared = std::move(source);
    {
        std::lock_guard lock(mutex_);
        source_ = shared;
        kind_ = kind;
        note_mode("source opened");
    }
    {
        std::lock_guard lock(journal_mutex_);
        journal_.opened({pipeline_.demod_lost(), pipeline_.decode_lost()}), journal_.moved(Clock::now(), "the source opened");
    }
    // Stream numbers of different sources must not coincide: the decoder sees a break by a change of number
    const uint32_t first_run = ++opened_ << 16;
    shared->start(
        [this, first_run](const uint64_t *words, size_t count, const BankInfo &info) {
            BankInfo ours = info;
            ours.run += first_run;
            if (info.step >= 0) return scanner_.push(words, count, ours);
            {
                std::lock_guard lock(writer_mutex_);
                last_info_ = ours;
                if (writer_) writer_->push(words, count, ours);
            }
            pipeline_.push(words, count, ours);
        },
        [this] { changed(); });
}

void Session::close() {
    sim_ = nullptr;
    std::shared_ptr<BankSource> old;
    {
        std::lock_guard lock(mutex_);
        adapter_ = nullptr;
        old = std::move(source_);
        source_.reset();
        kind_ = VRX_SOURCE_NONE;
        check_.stop();
        rules_.close();
        weak_.reset(), usb_loss_.reset(), cpu_loss_.reset();
        radio_on_ = false;
        note_mode("source closed");
    }
    if (old) {
        old->stop();  // without mutex_: the last banks are still going into the pipeline
        std::lock_guard lock(journal_mutex_);
        for (const std::string &one : journal_.closed(Clock::now(), {pipeline_.demod_lost(), pipeline_.decode_lost()})) log::line(one);
    }
    tuned_.reset();
    recorder_.clear();
    record_iq({});
    last_info_.reset();
}

std::vector<AdapterSource::Listed> Session::adapters() const {
    std::lock_guard lock(mutex_);  // while we read, the source will not disappear
    return adapter_ ? adapter_->adapters() : std::vector<AdapterSource::Listed>{};
}

std::string Session::facts() const {
    std::string text;
    {
        std::lock_guard lock(journal_mutex_);
        for (const std::string &one : journal_.report(Clock::now())) text += one + "\n";
    }
    if (const std::string device = platform::device(); !device.empty()) text += "device: " + device + "\n";
    return text + summary();
}

vrx_smoothness Session::smoothness() const {
    std::lock_guard lock(journal_mutex_);
    return journal_.smoothness(Clock::now());
}

void Session::keep_journal(const PipelineStats &p, bool running) {
    Journal::Seen seen{.sample_rate = p.sample_rate, .centre_hz = p.centre_hz, .snr_db = p.snr_db, .gain_db = p.gain_db,
                       .demod_lost = pipeline_.demod_lost(), .decode_lost = pipeline_.decode_lost(), .view_changed = view_changed_};
    {
        std::lock_guard lock(mutex_);
        seen.viewing = running && rules_.scan() == VRX_SCAN_NONE, seen.signal = seen.viewing && p.signal;
        seen.usb_losing = usb_loss_.losing(), seen.cpu_losing = cpu_loss_.losing();
        seen.relieved = p.weak_rests || (radio_.rate == VRX_RATE_AUTO && rate_.processor());
    }
    seen.restarts = source_->status().restarts;
    const Time now = Clock::now();
    if (now >= device_at_) device_at_ = now + std::chrono::minutes(1), note_device();
    Journal::Lines lines;
    {
        std::lock_guard lock(journal_mutex_);
        lines = journal_.look(now, seen);
    }
    const bool numbers = std::any_of(lines.begin(), lines.end(), [](const std::string &one) { return one.starts_with("perf: "); });
    for (const std::string &one : lines) log::line(one);
    // All settings: from time to time, and in every file, since the older one will be gone
    if (!numbers || (now - told_state_ < kState && log::files() == told_files_)) return;
    told_state_ = now, told_files_ = log::files();
    log::line(summary());
    if (!told_device_.empty()) log::line("device: " + told_device_);
}

void Session::note_device() {
    std::string now = platform::device();
    if (now == told_device_) return;
    told_device_ = std::move(now);
    if (!told_device_.empty()) log::line("device: " + told_device_);
}

std::string Session::summary() const {
    const vrx_state s = state();
    const bool rests = pipeline_.stats().weak_rests;
    std::string text;
    {
        std::lock_guard lock(mutex_);
        text = "state: " + mode_ + ", recording " + (rules_.recording() ? "on" : "off");
        if (s.sample_rate > 0 && kind_ != VRX_SOURCE_NONE) text += number(", stream %.0f MS/s", s.sample_rate / 1e6);
        if (!chosen_.empty()) text += ", " + chosen_;
        if (rests && kind_ != VRX_SOURCE_NONE) text += ", weak signal paused";
    }
    if (s.encoder != VRX_ENCODER_NONE) text += std::string(", encoder ") + encoder_name(static_cast<vrx_encoder>(s.encoder));
    if (s.disk_left_s >= 0) text += number(", disk free %.1f GB", static_cast<double>(s.disk_free) / 1e9);
    return text;
}

void Session::note() {
    constexpr std::chrono::milliseconds kLook{200};
    const Time now = Clock::now();
    log::tick();
    overlooked_ = now - looked_ < kLook;
    if (overlooked_) return;
    looked_ = now;
    if (processing_.waiting() || settings_.waiting()) note_settings(false);
    const vrx_state s = state(), was = std::exchange(noted_, s);
    note_signal(s, was, now);
    if (s.weak != was.weak && s.weak) log::add("weak reception: %.1f dB", s.snr_db);
    else if (s.weak != was.weak && s.signal) log::add("weak reception: over, %.1f dB", s.snr_db);
    else if (s.weak != was.weak) log::add("weak reception: over");
    if (const bool rests = pipeline_.stats().weak_rests; rests != std::exchange(told_rest_, rests)) {
        if (rests) log::line("pipeline: weak signal paused, the processor falls behind");
        else if (weak_chosen_) log::line("pipeline: weak signal resumed");  // otherwise it was turned off
    }
    if (s.usb != was.usb && s.usb == VRX_USB_CHECKING) log::line("usb check: started");
    else if (s.usb == VRX_USB_UNKNOWN && was.usb == VRX_USB_CHECKING) log::line("usb check: cancelled");
    else if (s.usb != was.usb && s.usb != VRX_USB_UNKNOWN) log::add("usb check: %s, lost %.2f %%", s.usb == VRX_USB_GOOD ? "good" : s.usb == VRX_USB_FAIR ? "fair" : "poor", 100 * s.usb_loss);
    if (s.encoder != was.encoder) log::add("encoder: %s", encoder_name(static_cast<vrx_encoder>(s.encoder)));
}

void Session::note_signal(const vrx_state &s, const vrx_state &was, Time now) {
    const bool elsewhere = !s.source || s.channel != was.channel;
    if (was.scanning && !s.scanning) {
        if (told_scan_ || (elsewhere && s.source && s.scan_passes)) {
            const scan::Scanner::Progress seen = scanner_.progress();
            log::add("scan: %u %s, transmitters %d, Wi-Fi networks %d", s.scan_passes, s.scan_passes == 1 ? "pass" : "passes", seen.videos, seen.networks);
        }
        if (!told_scan_) returns_from_ = now;
    }
    if (s.scanning || elsewhere) returns_from_.reset();
    // The viewing is interrupted, the signal is not lost
    if (!s.source || told_scan_ || (was.scanning && elsewhere)) told_signal_ = false;
    if (s.scanning || !s.source) return;
    told_scan_ = false;
    const bool there = s.signal && s.standard != VRX_STANDARD_UNKNOWN;
    const Time turned = pipeline_.stats().turned;
    std::string more;
    if (returns_from_) {
        constexpr std::chrono::seconds kSoon{1};  // the decoder needs a few fields
        if (!there && now - *returns_from_ < kSoon) return;
        returns_from_.reset();
        if (!there) more = ", not back after the scan";
        std::lock_guard lock(journal_mutex_);
        if (there) journal_.scanned(turned - scan_began_);
    }
    const bool before = std::exchange(told_signal_, there);
    const bool other = there && std::exchange(told_standard_, s.standard) != s.standard;
    if (there == before && !other) return;
    if (!there) {
        told_lost_ = turned;
    } else if (!before) {
        std::lock_guard lock(journal_mutex_);
        more = journal_.waited(turned, std::exchange(told_lost_, {}));
    }
    log::add("signal: %s%s", !there ? "lost" : s.standard == VRX_STANDARD_PAL ? "PAL" : "NTSC", more.c_str());
}

vrx_state Session::state() const {
    const PipelineStats p = pipeline_.stats();
    vrx_state s{};
    s.size = sizeof s;
    s.gain_db = p.gain_db;
    {
        std::lock_guard lock(mutex_);
        s.source = kind_;
        if (source_) {
            const SourceStatus status = source_->status();
            s.link = status.link;
            s.error = status.error;
            s.restarts = status.restarts;
        }
        s.adapters = adapter_ ? adapter_->connected() : 0;
        const scan::Scanner::Progress progress = scanner_.progress();
        s.scanning = rules_.scan();
        if (s.scanning) s.gain_db = progress.gain_db;
        s.scan_steps = progress.steps, s.scan_passes = progress.passes, s.scan_checked = static_cast<uint32_t>(progress.checked);
        s.scan_done = progress.done, s.scan_mhz = static_cast<float>(progress.mhz);
        s.channel = rules_.channel(), s.channel_keep = rules_.keep();
        s.search = rules_.searching(), s.search_in_s = static_cast<float>(rules_.left());
        s.search_alive = rules_.alive(), s.search_empty = rules_.empty();
        s.weak = weak_.warning(), s.usb_losing = usb_loss_.losing(), s.cpu_losing = cpu_loss_.losing();
        s.usb = check_.result();
        s.usb_done = static_cast<float>(check_.done()), s.usb_loss = static_cast<float>(check_.loss());
    }
    s.signal = p.signal;
    s.standard = p.standard;
    s.width = p.width, s.height = p.height;
    s.sample_rate = p.sample_rate, s.centre_hz = p.centre_hz;
    s.sync_snr = p.sync_snr, s.field_rate = p.field_rate;
    s.age_ms = p.age_ms, s.age_max_ms = p.age_max_ms;
    s.banks = p.banks, s.banks_lost = p.banks_lost;
    s.demod_lost = p.demod_lost, s.decode_lost = p.decode_lost;
    s.fields = p.fields;
    const DelayMeter::Result delay = delay_.result(Clock::now());
    s.snr_db = p.snr_db;
    s.recording_iq = writing_iq_;
    const Recorder::Status r = recorder_.status();
    s.recording = r.recording, s.record_s = r.seconds, s.record_ready = r.ready, s.encoder = r.encoder, s.record_lost = r.lost;
    s.disk_free = r.disk_free, s.disk_left_s = r.disk_left_s;
    s.delay_ms = delay.median_ms, s.delay_p99_ms = delay.p99_ms, s.draw_rate = delay.draws;
    return s;
}

}  // namespace vrx
