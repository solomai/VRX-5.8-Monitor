// SPDX-License-Identifier: GPL-2.0-only
#include "scan/air.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vrx::scan {
namespace {

constexpr double kSame = 6;       // MHz: closer measurements in different steps or passes are the same transmitter
constexpr double kFold = 40;      // at 40 MS/s a strong signal from this distance folds onto the step
constexpr float kFoldBelow = 15;  // and is at least this many dB weaker than the real one
constexpr double kReach = 45;     // MHz: within this range a signal this much weaker is a trace of a strong one inside the receiver itself
constexpr float kTrace = 30;      // dB. Measured: 38 dB at 22 MHz from a transmitter standing nearby

double point_mhz(size_t p) { return kLowMhz + kGridMhz * static_cast<double>(p); }

// A Wi-Fi channel that hears not a network but the trace of a very strong neighboring one: much weaker than it and falling
// off away from it. Measured: a network at 42 dB gives a frame at 31 dB next to it with a slope of 6–7 dB, while the
// network itself has a slope of up to 1 dB
bool is_trace(float power, float lean_db, float below, float above) {
    constexpr float kWeaker = 6, kLean = 4;
    return (below > kWeaker * power && lean_db < -kLean) || (above > kWeaker * power && lean_db > kLean);
}

float flatter(float a, float b) { return std::fabs(a) < std::fabs(b) ? a : b; }

}  // namespace

void Air::clear(int favourite) {
    Air fresh;
    fresh.favourite_ = favourite;
    fresh.wifi_ = wifi_, fresh.networks_ = std::move(networks_), fresh.parts_ = parts_, fresh.burst_ = burst_;
    *this = std::move(fresh);
}

int Air::channel_for(double mhz, int previous) const {
    constexpr double kEqual = 2;  // cheap VTXs deviate by 1–2 MHz, while channels of different bands can be just 1 MHz apart
    const auto away = [&](int c) { return c < 0 ? 1e9 : std::fabs(channels_mhz(c) - mhz); };
    int best = 0;
    for (int c = 1; c < static_cast<int>(kChannels); c++)
        if (away(c) < away(best)) best = c;
    for (const int c : {previous, favourite_})
        if (away(c) < away(best) + kEqual) return c;
    return best;
}

void Air::hear(const Signal &signal, double off_centre) {
    const auto shadow = [](const Signal &weak, const Signal &strong) {
        const double away = std::fabs(weak.mhz - strong.mhz);
        const float below = strong.level_db - weak.level_db;
        return away > kSame && ((std::fabs(away - kFold) < 2 && below > kFoldBelow) || (away < kReach && below > kTrace));
    };
    for (const Heard &h : heard_)
        if (shadow(signal, h.signal)) return;
    std::erase_if(heard_, [&](const Heard &h) { return shadow(h.signal, signal); });

    const auto same = std::find_if(heard_.begin(), heard_.end(), [&](const Heard &h) { return std::fabs(h.signal.mhz - signal.mhz) < kSame; });
    if (same == heard_.end()) {
        heard_.push_back({signal, channel_for(signal.mhz, -1), passes_, off_centre, 0});
        return;
    }
    if (same->pass == passes_ && (same->off_centre <= off_centre || signal.kind == VRX_CHANNEL_DIGITAL)) return;  // this pass already has a better measurement
    *same = {signal, channel_for(signal.mhz, same->channel), passes_, off_centre, 0};
}

void Air::add(const StepResult &step, Time now) {
    const double top = step.mhz + kStepMhz / 2;
    steps_++;
    // A step gives the graph its middle 20 MHz
    for (size_t p = 0; p < kPoints; p++) {
        const double off = point_mhz(p) - step.mhz;
        if (off < -kStepMhz / 2 || off > kStepMhz / 2) continue;
        const auto cell = static_cast<size_t>(std::lround(off / kGridMhz)) + kCells / 2;
        steady_[p] = step.steady[cell], low_[p] = step.low[cell];
        constexpr size_t kNear = 8, kFar = 20;  // 2–5 MHz each way
        float below = 0, above = 0;
        for (size_t k = kNear; k < kFar; k++) below += step.steady[cell - k - 1], above += step.steady[cell + k];
        rise_[p] = above / std::max(below, 1e-3f);
    }
    hear_wifi(step, now);
    // A Wi-Fi channel is fully visible only in the step where its middle is. A wide interference alone does not lower the height of a known network
    for (size_t c = 0; c < kCells; c++) {
        const auto p = std::lround((step.mhz + cell_mhz(static_cast<int>(c)) - kLowMhz) / kGridMhz);
        if (step.burst[c] <= 0 || p < 0 || p >= static_cast<long>(kPoints)) continue;
        float &level = burst_[static_cast<size_t>(p)];
        const Part *const known = part_at(point_mhz(static_cast<size_t>(p)));
        level = known && known->heard < now ? std::max(level, step.burst[c]) : step.burst[c];
    }
    if (!step.wifi) {
        done_[step_of(step.mhz)] = passes_ + 1;
        for (const Signal &s : step.videos) hear(s, std::fabs(s.mhz - step.mhz));
        if (top <= settled_) settled_ = 0;  // the previous pass was cut short
        settle(top);
    }
    refresh(now);
}

void Air::end_pass(Time now) {
    settle(1e9);
    settled_ = 0, passes_++;
    refresh(now);
}

void Air::settle(double to_mhz) {
    find_digital(settled_, to_mhz);
    for (Heard &h : heard_) {
        // A signal on the boundary could be heard by both steps, and a digital one is visible only once the whole block is passed
        constexpr double kDrift = 3;
        const bool video = h.signal.kind == VRX_CHANNEL_VIDEO;
        const double edge = h.signal.mhz + (video ? 0 : static_cast<double>(h.signal.half_mhz)) + kDrift;
        if (edge <= settled_ || edge > to_mhz || h.pass == passes_) continue;
        // A lost step does not prove that the signal is gone
        const double low = h.signal.mhz - (video ? kDrift / 2 : static_cast<double>(h.signal.half_mhz)), high = 2 * h.signal.mhz - low;
        bool whole = true;
        for (size_t s = step_of(low); s <= step_of(high); s++) whole &= done_[s] == passes_ + 1;
        h.missed += whole;
    }
    std::erase_if(heard_, [](const Heard &h) { return h.missed >= kMissed; });
    settled_ = to_mhz;
}

// A flat, steady block with no analog video lines: HDZero takes 27 MHz, 17 in narrow mode. We take only blocks that end
// within these limits: the rest has already been checked or is not fully measured yet.
void Air::find_digital(double from_mhz, double to_mhz) {
    constexpr size_t kPart = 4;  // 1 MHz each
    constexpr double kLeastMhz = 14, kMostMhz = 45;
    std::vector<float> level, low;
    for (size_t p = 0; p + kPart <= kPoints; p += kPart) {
        float a = 0, b = 0;
        for (size_t k = 0; k < kPart; k++) a += steady_[p + k] / kPart, b += low_[p + k] / kPart;
        level.push_back(a), low.push_back(b);
    }
    // A wide interference raises the whole step, and between quiet neighbors it looks like a block. A real edge is visible within the step itself
    const auto edge = [&](size_t part, bool up) {
        constexpr size_t kSlack = 2 * kPart;
        constexpr float kStep = 2;
        const size_t at = part * kPart;
        for (size_t p = at > kSlack ? at - kSlack : 0; p <= std::min(at + kSlack, kPoints - 1); p++)
            if (up ? rise_[p] > kStep : rise_[p] * kStep < 1) return true;
        return false;
    };
    for (size_t from = 0; from < level.size(); from++) {
        // The longest stretch where the level differs by no more than 5 dB
        float least = 1e30f, most = 0;
        size_t to = from;
        for (; to < level.size() && level[to] > 3 && low[to] > 0.5f * level[to]; to++) {
            const float a = std::min(least, level[to]), b = std::max(most, level[to]);
            if (b > 3.2f * a) break;
            least = a, most = b;
        }
        const double width = static_cast<double>(to - from), mhz = kLowMhz + static_cast<double>(from) + width / 2;
        // The sides must be noticeably quieter, otherwise this is the foot of something stronger
        const float sides = std::max(from > 1 ? level[from - 2] : 0, to + 1 < level.size() ? level[to + 1] : 0);
        const double end = kLowMhz + static_cast<double>(to) + 2;
        if (width >= kLeastMhz && width <= kMostMhz && sides < least && end > from_mhz && end <= to_mhz &&
            edge(from, true) && edge(to, false) &&
            std::none_of(heard_.begin(), heard_.end(), [&](const Heard &h) { return h.signal.kind == VRX_CHANNEL_VIDEO && std::fabs(h.signal.mhz - mhz) < width / 2 + h.signal.half_mhz; })) {
            float sum = 0;
            for (size_t k = from; k < to; k++) sum += level[k];
            hear({VRX_CHANNEL_DIGITAL, mhz, static_cast<float>(width / 2), static_cast<float>(10 * std::log10(std::max(1e-3, 2.0 * static_cast<double>(sum) / width - 2)))}, 0);
            from = to;
        }
    }
}

void Air::hear_wifi(const StepResult &step, Time now) {
    for (const auto &b : step.bursts) wifi_[static_cast<size_t>(b.grid)].burst[static_cast<size_t>(b.channel)] = {now + kWifiMark, b.power, b.lean_db};
    for (const auto &e : step.edges) {
        WifiMarks &marks = wifi_[static_cast<size_t>(e.grid)];
        (e.up ? marks.up : marks.down)[static_cast<size_t>(e.edge)] = {now + kWifiMark, e.power};
    }
    const auto hear = [now](Part &part, Time at, float power, float lean_db) {
        const bool known = part.until > now;
        part.heard = std::max(part.heard, at), part.until = std::max(part.until, at + kWifiHold);
        part.power = known ? std::max(part.power, power) : power, part.lean_db = known ? flatter(part.lean_db, lean_db) : lean_db;
    };
    for (size_t g = 0; g < kWifi.size(); g++) {
        const WifiMarks &m = wifi_[g];
        auto &parts = parts_[g];
        const int n = kWifi[g].channels;
        const auto fresh = [&](const Seen &s) { return s.until > now; };
        // Next to a strong network its side lobes are heard: they have an edge too, but behind it stands an even higher one
        const auto edge = [&](const auto &edges, int k, int inner) {
            const Seen &e = edges[static_cast<size_t>(k)];
            if (!fresh(e)) return false;
            return inner < 0 || inner > n || !fresh(edges[static_cast<size_t>(inner)]) || edges[static_cast<size_t>(inner)].power < 6 * e.power;
        };
        const auto at = [&](int c) { return c >= 0 && c < n && fresh(m.burst[static_cast<size_t>(c)]) ? m.burst[static_cast<size_t>(c)] : Seen{}; };
        const auto trace = [&](int k, float power, float lean_db) { return is_trace(power, lean_db, at(k - 1).power, at(k + 1).power); };
        const auto burst = [&](int k) { return at(k).power > 0 && !trace(k, at(k).power, at(k).lean_db); };
        // Which networks the stretch [low, high) is made of. 60 MHz is one of 80 with a part that has not been heard yet. A band
        // whose halves are heard one without the other is two networks
        const auto place = [&](const auto &self, int from, int width, int low, int high, Time last) -> void {
            const int end = from + width, middle = from + width / 2, covered = std::min(end, high) - std::max(from, low);
            if (covered <= 0) return;
            const bool whole = covered == width || (width == 4 && covered == 3);
            if (width > 1 && (!whole || (edge(m.up, middle, middle + 1) && edge(m.down, middle, middle - 1)))) {
                self(self, from, width / 2, low, high, last), self(self, middle, width / 2, low, high, last);
                return;
            }
            for (int k = from; k < end; k++) {
                if (k >= low && k < high) continue;
                Part &silent = parts[static_cast<size_t>(k)];
                if (silent.until <= now) silent = {};
                silent.until = std::max(silent.until, last + kWifiHold);
            }
            add_network({g, from, end});
        };
        for (int from = 0; from < n; from++) {
            if (!edge(m.up, from, from + 1)) continue;
            int end = 0;
            for (int to = from + 1; to <= n && to - from <= 8 && burst(to - 1); to++)
                if (edge(m.down, to, to - 1)) end = to;
            if (!end) continue;
            Time last{};
            for (int k = from; k < end; k++) {
                const Time heard = at(k).until - kWifiMark;
                hear(parts[static_cast<size_t>(k)], heard, at(k).power, end - from == 1 ? at(k).lean_db : 0);
                last = std::max(last, heard);
            }
            for (int k = 0; k < n; k += 8) place(place, k, 8, from, end, last);
            from = end - 1;
        }
        // An edge also makes a known network alive: a wide interference gives even bursts without one
        for (const auto &e : step.edges) {
            const int k = e.up ? e.edge : e.edge - 1;
            if (static_cast<size_t>(e.grid) != g || k < 0 || k >= n) continue;
            if (!(e.up ? edge(m.up, k, k + 1) : edge(m.down, k + 1, k))) continue;
            if (Part &part = parts[static_cast<size_t>(k)]; part.until > now) part.heard = now, part.until = now + kWifiHold;
        }
        // A separate frame: a weak one only confirms a known network, a new one needs twice the strength, otherwise it would keep appearing and disappearing
        constexpr float kNew = 1;
        for (const auto &f : step.frames) {
            if (static_cast<size_t>(f.grid) != g || trace(f.channel, f.power, f.lean_db)) continue;
            Part &part = parts[static_cast<size_t>(f.channel)];
            if (part.until <= now && f.power - 1 < kNew) continue;
            hear(part, now, f.power, f.lean_db);
            add_network({g, f.channel, f.channel + 1});
        }
    }
    // The trace could be heard before the strong network itself
    std::vector<Network> traces;
    for (const Network &known : networks_) {
        float below = 0, above = 0;
        for (const Network &other : networks_) {
            if (other.grid != known.grid) continue;
            if (other.end == known.from) below = loudest(other, now - kWifiActive);
            if (other.from == known.end) above = loudest(other, now - kWifiActive);
        }
        const Part &part = parts_[known.grid][static_cast<size_t>(known.from)];
        if (known.end - known.from == 1 && is_trace(part.power, part.lean_db, below, above)) traces.push_back(known);
    }
    for (const Network &t : traces) {
        parts_[t.grid][static_cast<size_t>(t.from)] = {};
        std::erase_if(networks_, [&](const Network &known) { return known.grid == t.grid && known.from == t.from; });
    }
}

void Air::add_network(const Network &fresh) {
    const auto inside = [](const Network &a, const Network &b) { return a.grid == b.grid && a.from >= b.from && a.end <= b.end; };
    if (std::any_of(networks_.begin(), networks_.end(), [&](const Network &known) { return inside(fresh, known); })) return;
    std::erase_if(networks_, [&](const Network &known) { return inside(known, fresh); });
    networks_.push_back(fresh);
}

float Air::loudest(const Network &network, Time after) const {
    float power = 0;
    for (int k = network.from; k < network.end; k++)
        if (const Part &part = parts_[network.grid][static_cast<size_t>(k)]; part.heard >= after) power = std::max(power, part.power);
    return power;
}

const Air::Part *Air::part_at(double mhz) const {
    for (const Network &n : networks_)
        if (mhz >= kWifi[n.grid].edge_mhz(n.from) && mhz <= kWifi[n.grid].edge_mhz(n.end))
            return &parts_[n.grid][static_cast<size_t>(std::min(static_cast<int>((mhz - kWifi[n.grid].first_edge) / 20), n.end - 1))];
    return nullptr;
}

void Air::refresh(Time now) {
    signals_.clear();
    for (const Heard &h : heard_) {
        SignalView view;
        static_cast<Signal &>(view) = h.signal;
        view.channel = h.channel;
        signals_.push_back(view);
    }
    // A part that has not been heard for long leaves the network, the rest stays
    std::vector<Network> left;
    const auto keep = [&](const auto &self, const Network &n) -> void {
        const auto parts = parts_[n.grid].begin();
        const auto alive = std::count_if(parts + n.from, parts + n.end, [&](const Part &p) { return p.until > now; });
        if (alive == n.end - n.from) left.push_back(n);
        else if (alive) self(self, {n.grid, n.from, (n.from + n.end) / 2}), self(self, {n.grid, (n.from + n.end) / 2, n.end});
    };
    for (const Network &known : networks_) keep(keep, known);
    networks_ = std::move(left);
    for (const Network &known : networks_) {
        const double low = kWifi[known.grid].edge_mhz(known.from), high = kWifi[known.grid].edge_mhz(known.end);
        SignalView view;
        view.kind = VRX_CHANNEL_WIFI, view.mhz = (low + high) / 2, view.half_mhz = static_cast<float>((high - low) / 2);
        view.level_db = 10 * std::log10(std::max(1e-3f, 2 * (loudest(known) - 1)));
        for (int k = known.from; k < known.end; k++)
            if (parts_[known.grid][static_cast<size_t>(k)].heard < now - kWifiActive) view.idle |= 1u << (k - known.from);
        signals_.push_back(view);
    }
    std::sort(signals_.begin(), signals_.end(), [](const SignalView &a, const SignalView &b) { return a.level_db > b.level_db; });
}

int Air::checked() const {
    int n = 0;
    for (const Channel &c : scan::channels()) n += done_[step_of(c.mhz)] > 0;
    return n;
}

std::array<ChannelView, kChannels> Air::channels() const {
    std::array<ChannelView, kChannels> all;
    // A larger number matters more: Wi-Fi does not hide video
    const auto rank = [](vrx_channel_state s) {
        switch (s) {
        case VRX_CHANNEL_VIDEO: return 5;
        case VRX_CHANNEL_DIGITAL: return 4;
        case VRX_CHANNEL_NEAR: return 3;
        case VRX_CHANNEL_DIGITAL_NEAR: return 2;
        case VRX_CHANNEL_WIFI: return 1;
        default: return 0;
        }
    };
    for (size_t c = 0; c < kChannels; c++) {
        const double mhz = scan::channels()[c].mhz;
        if (done_[step_of(mhz)]) all[c].state = VRX_CHANNEL_QUIET;
        for (const SignalView &s : signals_) {
            vrx_channel_state state = s.kind;
            bool idle = false;
            if (s.kind == VRX_CHANNEL_WIFI) {
                const double above = mhz - s.mhz + static_cast<double>(s.half_mhz);  // the bottom of the network
                if (above < 0 || above > 2 * static_cast<double>(s.half_mhz)) continue;
                idle = true;  // on the boundary of two parts one that is heard is enough
                for (int k = 0; 20 * k < 2 * s.half_mhz; k++)
                    if (above >= 20 * k && above <= 20 * (k + 1)) idle &= s.idle >> k & 1;
                if (all[c].state == VRX_CHANNEL_WIFI) all[c].idle &= idle;
            } else if (s.channel != static_cast<int>(c)) {
                // The channel band is 18 MHz: a transmitter 9 MHz away still interferes, even if it is narrow itself
                if (std::fabs(mhz - s.mhz) > std::max(9., static_cast<double>(s.half_mhz))) continue;
                state = s.kind == VRX_CHANNEL_VIDEO ? VRX_CHANNEL_NEAR : VRX_CHANNEL_DIGITAL_NEAR;
            }
            if (rank(state) > rank(all[c].state)) all[c] = {state, s.level_db, idle};
        }
    }
    return all;
}

std::array<float, kPoints> Air::spectrum() const {
    std::array<float, kPoints> db;
    for (size_t p = 0; p < kPoints; p++) {
        const double mhz = point_mhz(p);
        const bool done = done_[step_of(mhz)] > 0;
        float v = done ? steady_[p] : 0;
        // A network stays on the graph as long as its mark, also after a new scan starts
        if (part_at(mhz)) v = std::max(v, burst_[p]);
        if (!done && v <= 0) {
            db[p] = std::numeric_limits<float>::quiet_NaN();
            continue;
        }
        db[p] = 10 * std::log10(std::max(v, 0.1f));
    }
    return db;
}

int Air::videos() const {
    return static_cast<int>(std::count_if(signals_.begin(), signals_.end(), [](const SignalView &s) { return s.kind == VRX_CHANNEL_VIDEO; }));
}

std::optional<int> Air::strongest(int current) const {
    const SignalView *best = nullptr, *ours = nullptr;
    for (const SignalView &s : signals_) {
        if (s.kind != VRX_CHANNEL_VIDEO) continue;
        if (!best || s.level_db > best->level_db) best = &s;
        if (current >= 0 && std::fabs(channels_mhz(current) - s.mhz) < kSame && (!ours || s.level_db > ours->level_db)) ours = &s;
    }
    if (!best || best == ours || (ours && best->level_db < ours->level_db + kStronger)) return {};
    return best->channel;
}

}  // namespace vrx::scan
