#!/usr/bin/env python3
"""Would the tests notice a mistake? Changes the core in one place at a time and runs the tests on it.

  python tests/mutants.py           all changes, three minutes or more
  python tests/mutants.py specks    only those with this word in the name

Run it after changing the decoder, the queues, the recording colors or the tests. The project files stay as they are: a
changed file is compiled in .build/<system>-dev/mutants. BROKEN changes must fail a test. BETTER ones make the result better
or just as good and must pass: the tests check quality, they do not record what comes out today. When the text to change is
no longer in the code, the script stops: rewrite the change for the new code. Exit code: 0 all good, 1 not.
"""
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import dev  # noqa: E402

# Which tests judge a file, the fastest first. After a program: only the cases with this word in the name
SIGNAL = (("signal_test",), ("picture_test",), ("analog_test",))
PICTURE, COLOUR, DECODER, FRONT, SPECKS = "analog/picture", "analog/colour", "analog/decoder", "analog/front_end", "analog/sparkles"
WEAK, SYNC, SPECTRUM, COUPLING = "analog/carrier", "analog/sync", "scan/spectrum", "analog/coupling"
PIPELINE, FEED, LOOK, RECORDER = "pipeline/pipeline", "pipeline/video_feed", "record/look", "record/recorder"
STUTTER, JOURNAL, SESSION, LOG = "session/stutter", "session/journal", "session/session", "log/log"
TESTS = {
    WEAK: (*SIGNAL, ("decode_test", "holds video")),
    DECODER: (*SIGNAL, ("decode_test", "fields/s")),
    SPECTRUM: (("signal_test", "spectrum"), ("scan_test", "spectrum"), ("scan_test", "level:")),
    PIPELINE: (("pipeline_test",), ("decode_test",)),
    FEED: (("feed_test",), ("pipeline_test",)),
    LOOK: (("record_test", "pixel"), ("record_test", "BT.601")),
    RECORDER: (("record_test", "opens slowly"),),
    STUTTER: (("journal_test", "cause"),),
    JOURNAL: (("journal_test", "log"), ("journal_test", "user")),
    SESSION: (("adapter_source_test", "auto search"), ("adapter_source_test", "not a stutter")),
    LOG: (("log_test", "details"), ("log_test", "losses")),
}

BROKEN = [
    ("noise filter: does nothing", PICTURE, "noise > 0.7f) {", "noise > 1e9f) {"),
    ("noise filter: blurs edges", PICTURE, "    return t * t;\n", "    return t * 0 + 1;\n"),
    ("noise filter: also on a clean picture", PICTURE, "noise > 0.7f) {\n", "true) {\n        noise = colour_noise = 20;\n"),
    ("noise filter: threshold 9 -> 5", PICTURE, "1 / (9 * noise * noise)", "1 / (5 * noise * noise)"),
    ("noise filter: without the line above", PICTURE, "if (above) floats(above->now, up);", ""),
    ("noise filter: without the previous frame", PICTURE, "rows_[at].filled ? &rows_[at] : nullptr", "nullptr"),
    ("noise filter: motion leaves a trace", PICTURE, "n * n * near_zero(three, 3, 1.7f * noise)", "all(1) + 0 * n * three"),
    ("noise filter: the old color stays for a while", PICTURE, "* near_zero(u, 1, 1.5f * colour_noise + 1) * near_zero(v, 1, 1.5f * colour_noise + 1)", "+ 0 * (u + v)"),
    ("smooth lines: no search for the direction", PICTURE, "sum = here < best ? load<S>(&directions[n].sum[kWhole + k]) : sum;", ""),
    ("smooth lines: the direction by three points", PICTURE, "add_within(add_within(apart(0), apart(1)), add_within(apart(2), apart(3)))", "add_within(apart(1), add_within(apart(2), apart(3)))"),
    ("smooth lines: dots out of a wrong direction", PICTURE, "all16(5 * kUnit)", "all16(100 * kUnit)"),
    ("smooth lines: a trembling edge taken for motion", PICTURE, "0.4f * 32768", "0 * 32768"),
    ("smooth lines: motion taken for trembling", PICTURE, "<< 1) - trembles", "<< 1) - (trembles << 2)"),
    ("smooth lines: still areas lose sharpness", PICTURE, "S(part_of(S(stays << shift), to_share) << 1);", "all16(0); (void)stays, (void)to_share;"),
    ("smooth lines: combing on motion", PICTURE, "S(part_of(S(stays << shift), to_share) << 1);", "all16(32766); (void)stays, (void)to_share;"),
    ("smooth lines: motion noticed four times later", PICTURE, "(2.5f + noise) * kUnit", "(10 + 4 * noise) * kUnit"),
    ("smooth lines: noise taken for motion", PICTURE, "(3 + 1.2f * noise) * kUnit", "(3 + 0 * noise) * kUnit"),
    ("smooth lines: motion lost in noise", PICTURE, "(most(distance(three, S{}), distance(five, S{})) << 1)", "((distance(three, S{}) >> 1) + (distance(five, S{}) >> 1))"),
    ("smooth lines: a trace of what was only in the previous field", PICTURE, "most(load<S>(&still.moved.by[k]), most(load<S>(&above.moved.by[k]), load<S>(&here.moved.by[k])))", "most(load<S>(&above.moved.by[k]), load<S>(&here.moved.by[k]))"),
    ("smooth lines: gray in-between lines", PICTURE, "convert(middle, out_.data());", "middle.y.fill(50 * kUnit), middle.u.fill(0), middle.v.fill(0), convert(middle, out_.data());"),
    ("auto levels: do nothing", PICTURE, "options_.auto_levels ? black_ : standard_->setup_ire, white = options_.auto_levels ? white_ : 100", "standard_->setup_ire, white = 100"),
    ("auto levels: white always at 75", PICTURE, "white_ += 0.05f * (white - white_);", "white_ += 0.05f * (75 - white_) + 0 * white;"),
    ("auto levels: white by the median", PICTURE, "level(0.995)", "level(0.4)"),
    ("auto levels: a dark scene becomes bright", PICTURE, "75.f, 115.f", "20.f, 115.f"),
    ("brightness: 5 levels up", PICTURE, "zero = times(black * kUnit);", "zero = times((black - 2) * kUnit);"),
    ("levels: overflow far outside the scale", PICTURE, "least(most(load(x) * float{kUnit}, all(-limit)), all(limit))", "load(x) * float{kUnit} + 0 * limit"),
    ("comb: does nothing", COLOUR, "if (comb && (above || below)) {", "if (false) {"),
    ("comb: removes 90 %", COLOUR, "0.5f * (load(b + k) - neighbour)", "0.5f * (load(b + k) - 0.9f * neighbour)"),
    ("color: PAL lines not averaged", COLOUR, "const bool follows = last_number_ == line.number - 1;", "const bool follows = false;"),
    ("color: band 1.1 -> 0.4 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 0.4 /"),
    ("color: band 1.1 -> 0.9 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 0.9 /"),
    ("picture: 6 pixels to the right", COLOUR, "kPad + standard_->active;\n    if (!on_)", "kPad + standard_->active - 6;\n    if (!on_)"),
    ("picture: band 6 -> 2.5 MHz", DECODER, "low_pass(kFine + 1, 6 / kVideoMhz", "low_pass(kFine + 1, 2.5 / kVideoMhz"),
    ("hide glitches: does nothing", DECODER, "if (line.torn && (options_.hold_torn || line.missing)) return;", "if (line.torn && line.missing) return;"),
    ("channel filter: 9 -> 6 MHz", FRONT, "kHalfBandMhz = 9;", "kHalfBandMhz = 6;"),
    ("weak signal: does nothing", FRONT, "weak_ = mode.weak_signal && ", "weak_ = false && "),
    ("specks: not removed", SPECKS, "if (found) repair(n, f);", ""),
    ("specks: filled with the average", SPECKS, "v += gap.video[g][s] * known[s];", "v += 0 * gap.video[g][s] * known[s];"),
    ("specks: only the deepest are found", SPECKS, "kNear = 0.2f", "kNear = 0.1f"),
    ("specks: the spurious turn stays", SPECKS, "kSlip = 0.6f", "kSlip = 60.f"),
    ("specks: letters taken for them", SPECKS, "kNear = 0.2f", "kNear = 0.9f"),
    ("channel filter: forgets the previous bank", FRONT, "std::copy_n(i_.begin() + n, kKeep, i_.begin());", "if (at + n < count) std::copy_n(i_.begin() + n, kKeep, i_.begin()); else i_.fill(0);"),
    ("channel filter: last of every 512 samples, 40 MS/s", FRONT, "kTaps / 2 + 1, 2, out, n);", "kTaps / 2 + 1, 2, out, n - 1);"),
    ("channel filter: last of every 512 samples, 20 MS/s", FRONT, "kTaps, 1, out, n);", "kTaps, 1, out, n - 1);"),
    ("channel filter: 9 -> 4.5 MHz at 20 MS/s", FRONT, "kHalfBandMhz * 1e6 / sample_rate, 3.5)", "(sample_rate > 30e6 ? 1 : 0.5) * kHalfBandMhz * 1e6 / sample_rate, 3.5)"),
    ("channel filter: odd samples one later", FRONT, "store(&odd_[m], odds(a, b));", "store(&odd_[m], odds(load(in + 2 * m + 2), load(in + 2 * m + kLanes + 2)));"),
    ("frequency shift: starts over in every bank", FRONT, "turns_ = std::fmod(turns_ + step * static_cast<double>(count), 1.0);", "turns_ = 0;"),
    ("frequency shift: drifts between parts of 64", FRONT, "next_ = rotations(step_, cos_, sin_);", "next_ = rotations(step_, cos_, sin_) * phasor(-0.001 * kTurn * step_);"),
    ("two receivers: B is the same as A", FRONT, "br * r.bi - bx * r.bq, im += br * r.bq + bx * r.bi;", "br * r.ai - bx * r.aq, im += br * r.aq + bx * r.ai;"),
    ("two receivers: only the stronger one", FRONT, "if (length > 0) wa /= length, wb /= length;", "if (length > 0) wa = half >= 0 ? 1 : 0, wb = half >= 0 ? 0 : 1;"),
    ("two receivers: the phase of the sum jumps", FRONT, "if (size > 1e-6f) wa *=", "if (false) wa *="),
    ("two receivers: follow ten times slower", FRONT, "kFollow = 0.25f;", "kFollow = 0.025f;"),
    ("two receivers: added for the strongest transmitter around", FRONT, "filter(in[k].data(), rails[k].data(), kListen);", "std::copy_n(in[k].begin(), kListen, rails[k].begin());"),
    ("leak of the receiver: stays", FRONT, "    filter_.remove(leak_);\n", ""),
    ("leak of the receiver: a gray picture is taken for it", FRONT, "centre = C(static_cast<float>((ip * qq - qp * iq) / (2 * size)), static_cast<float>((qp * ii - ip * iq) / (2 * size)));", "centre = C(static_cast<float>(i), static_cast<float>(q)); (void)ip, (void)qp;"),
    ("filter of the receiver: not undone", FRONT, "    coupling_.undo(z_, step * sample_rate_ / (kVideoMhz * 1e6));\n", ""),
    ("filter of the receiver: the first gain for good", COUPLING, "sure_ * std::max(0.f, 1 - lesson.parts / kMemory) + lesson.sure;", "sure_ + lesson.sure;"),
    ("filter of the receiver: the sum does not turn with the band", COUPLING, "sum_ = turn * (forget", "sum_ = (forget"),
    ("filter of the receiver: goes on without a carrier", COUPLING, "if (silent_ > kSilence) {", "if (false) {"),
    ("filter of the receiver: the sum is not held", COUPLING, "kHold = 30;", "kHold = 0;"),
    ("transmitter off the channel: not followed", FRONT, "centre_mhz_ += std::clamp(static_cast<double>(hints.centre_mhz) - centre_mhz_, -0.02, 0.02);", ""),
    ("fading: never noticed", FRONT, "? kBroken : low ? kLow : kHere", "? kHere : kHere"),
    ("fading: a hole of 6 µs not noticed", FRONT, "steady_[piece] < least_steady", "steady_[piece] < 0 * least_steady"),
    ("fading: only a full hole noticed, not Wi-Fi", FRONT, "kSteady = 0.65f", "kSteady = 0.35f"),
    ("fading: not noticed on a weak signal", FRONT, "low ? kLow : kHere", "low && !weak_ ? kLow : kHere"),
    ("fading: noise taken for a weak signal", FRONT, "mode.weak_signal && here &&", "mode.weak_signal &&"),
    ("fading: a weak signal taken for noise", FRONT, "kNothingDb = -7;", "kNothingDb = -4;"),
    ("fading: levels and phase learned from noise", DECODER, "fade && dark_ <= kFadedLines ? tracker_.coast(samples_, plain) : tracker_", "tracker_"),
    ("fading: a picture on the edge of reception freezes", DECODER, "faded_ < kFadedLines * kFadedRest", "(faded_ < kFadedLines * kFadedRest || dark_ > kFadedLines)"),
    ("fading: snow when the transmitter is gone", SYNC, "if (plain) judge(now.blank - now.tip);", "(void)now, (void)plain;"),
    ("fading: the reserve is soon spent", DECODER, "kFadedRest = 2", "kFadedRest = 8"),
    ("lost lines: stay from the previous frame", PICTURE, "const bool gap = last_ >= 0", "const bool gap = false && last_ >= 0"),
    ("lost lines: still detail is lost too", PICTURE, "if (lost.filled) lost.moved = moved;", "lost.moved.by.fill(kAll), (void)moved;"),
    ("SNR: 2 dB too high", FRONT, "snr_db_ = 10 *", "snr_db_ = 2 + 10 *"),
    ("weak signal: not traced back along the path", WEAK, "f += down >= up ? -1 : 1;", "f += 0;"),
    ("weak signal: the path is cut between banks", WEAK, "std::copy(scores_.end() - kKeep / kStep, scores_.end(), scores_.begin());", ""),
    ("weak signal: the path is not smoothed", WEAK, "{{3, 1, 0, 0}, {6, 8, 8, 6}, {0, 0, 1, 3}}", "{{0, 0, 0, 0}, {9, 9, 9, 9}, {0, 0, 0, 0}}"),
    ("weak signal: the path is 4 samples late", WEAK, "&mhz[kDelay - kStart];", "&mhz[kDelay - kStart - 4];"),
    ("weak signal: half of the window", WEAK, "j < kStep; j++) {\n                const V si", "j < kStep / 2; j++) {\n                const V si"),
    ("weak signal: no color", WEAK, " + kMhzPerRadian * (chroma[k + 1] - chroma[k])", ""),
    ("weak signal: luma band up to 4 MHz", WEAK, "std::clamp(1.1f + (snr + 1) * 0.13f, 1.1f, 2.2f)", "std::clamp(4.f + 0 * snr, 1.1f, 4.f)"),
    ("weak signal: a break after every 512 samples", WEAK, "fi[0] = fi[part], fq[0] = fq[part], chroma[0] = chroma[part];", "chroma[0] = chroma[part];"),
    ("line search: loses the tail of a bank", SYNC, "    if (data_.size() > 2 * kKeep) {", "    sum_ = 0, part_ = 0;\n    if (data_.size() > 2 * kKeep) {"),
    ("line search: does not count a gap", SYNC, "begin_ += end - (begin_ + static_cast<int64_t>(data_.size()) * kStep);", ""),
    ("line search: waits for 200 lines", SYNC, "{48, 200}", "{200}"),
    ("line search: five times rarer", DECODER, "kSearchEvery = 40000;", "kSearchEvery = 200000;"),
    ("lines: jump after every measurement", SYNC, "at_ += gain * used;", "at_ += std::min(1.0, 6 * gain) * used;"),
    ("lines: only in whole samples", SYNC, "static_cast<double>(p - half) - 0.5 + area - at_;", "std::round(static_cast<double>(p - half) - 0.5 + area) - at_;"),
    ("lines: the camera's period is not followed", SYNC, "period_ + gain_period * used,", "period_,"),
    ("lines: the period is followed without end", SYNC, "std::clamp(period_ + gain_period * used, 0.98 * usual_, 1.02 * usual_)", "period_ + gain_period * used"),
    ("lines: levels follow ten times slower", SYNC, "snr_ > 300 ? 0.15f : 0.04f;", "0.004f;"),
    ("lines: torn ones not noticed", SYNC, "torn_ = plain && snr_ > 20 &&", "torn_ = false && snr_ > 20 &&"),
    ("fields: lost after two without sync", SYNC, "if (++missed_ > 50)", "if (++missed_ > 1)"),
    ("fields: interlace not noticed", SYNC, "expected ? (length % 2 == 0 ?", "expected ? (true ?"),
    ("grid: no shift by a part of a sample", DECODER, "kernel_[(at & 0xFFFFFFFF) * kPhases >> 32]", "kernel_[0]"),
    ("grid: 4 shifts instead of 128", DECODER, "kernel_[(at & 0xFFFFFFFF) * kPhases >> 32]", "kernel_[((at & 0xFFFFFFFF) * kPhases >> 32) / 32 * 32]"),
    ("gaps: samples not moved", DECODER, "samples_.jump(static_cast<int64_t>(lost));", ""),
    ("fields: each counted twice", DECODER, "if (in_field_) fields_++,", "if (in_field_) fields_ += 2,"),
    ("noise: measured twice too low", DECODER, "std::min(std::sqrt(square / 42), 60.f)", "std::min(0.5f * std::sqrt(square / 42), 60.f)"),
    ("spectrum: a wrong turn", SPECTRUM, "t3 = 3 * t1 % kFft", "t3 = 2 * t1 % kFft"),
    ("spectrum: the edge of the band in the middle", SPECTRUM, "cos_[k] = static_cast<float>(std::cos(turn)), sin_[k] = static_cast<float>(-std::sin(turn));", "cos_[k] = static_cast<float>(std::cos(turn)), sin_[k] = static_cast<float>(-std::sin(turn)), window_[k] *= k % 2 ? -1.f : 1.f;"),
    ("spectrum: one frequency lower", SPECTRUM, "from->re[k + l] * from->re[k + l] + from->im[k + l] * from->im[k + l]", "from->re[(k + l + 1) % kFft] * from->re[(k + l + 1) % kFft] + from->im[(k + l + 1) % kFft] * from->im[(k + l + 1) % kFft]"),
    ("spectrum: a megahertz lower", SPECTRUM, "power[p][cells[c].bin] * cells[c].here", "power[p][(cells[c].bin + 6) % kFft] * cells[c].here"),
    ("spectrum: receiver A instead of B", SPECTRUM, "p < static_cast<size_t>(paths); p++) transform(in_[p], power[p]);", "p < static_cast<size_t>(paths); p++) transform(in_[0], power[p]);"),
    ("spectrum: no window", SPECTRUM, "0.5 - 0.5 * std::cos(turn)", "1.0"),
    ("spectrum: level 1 dB off", SPECTRUM, "static_cast<float>(1 / (std::sqrt(energy", "static_cast<float>(1.12 / (std::sqrt(energy"),
    ("spectrum: a constant offset looks like a signal", SPECTRUM, "offset = mean(w, std::min(kBankSamples, count - s * kSlice));", "offset = {};"),
    ("pipeline: gaps not passed to the decoder", PIPELINE, "block->gone, block->lost, block->restart, ", "block->gone, 0, block->restart, "),
    ("pipeline: age counted from the queue", PIPELINE, "block.captured = bank.captured;", "block.captured = Clock::now();"),
    ("pipeline: the last lines not announced", PIPELINE, "untold && (!block || now - told >= kStrip)", "untold && block && now - told >= kStrip"),
    ("pipeline: old data lives for half a second", PIPELINE, "kDecodeAge{26}, kDecodeStanding{8};", "kDecodeAge{500}, kDecodeStanding{500};"),
    ("pipeline: old banks live for half a second", PIPELINE, "kDemodAge{20}, kDemodStanding{4};", "kDemodAge{500}, kDemodStanding{500};"),
    ("pipeline: both threads decode at once", PIPELINE, "< kAlone && ours() && banks_.size() < kFew", "< kAlone && banks_.size() < kFew"),
    ("pipeline: the weak signal mode always off", PIPELINE, "&& picture.weak_signal != 0;", "&& false;"),
    ("pipeline: the weak signal mode despite the CPU", PIPELINE, "spare.enough(began, banks_.behind()) &&", ""),
    ("pipeline: recording without the last lines", PIPELINE, "if (pipeline.options_.frame) keeper", "if (pipeline.options_.frame && r.y1 < r.height) keeper"),
    ("metrics: lines not counted", PIPELINE, "metrics.lines.add(seen.lines - before.lines)", "metrics.lines.add(0)"),
    ("metrics: the decoder's share not measured", PIPELINE, "add(pipeline.metrics_, parts, kDemodParts, analog::kParts)", "(void)kDemodParts"),
    ("cause: what comes later on the way is as guilty", STUTTER, "4 * sums[c].took > 5 * v.took", "sums[c].took > v.took"),
    ("cause: overlapping troubles count twice", STUTTER, "b - std::max(a, end)", "b - a"),
    ("cause: the screen without lines waiting for it", STUTTER, "waited > kScreen", "waited > Clock::duration::zero()"),
    ("cause: a consequence like any other", STUTTER, "return e.how != Evidence::Dropped;", "return e.how == e.how;"),
    ("cause: what was long before", STUTTER, "kBefore{20}", "kBefore{500}"),
    ("cause: a long time multiplied in whole numbers", STUTTER, "std::chrono::round<Clock::duration>(e.part * (std::chrono::duration<double>(b - a) / e.took));", "Clock::duration(static_cast<int64_t>(static_cast<uint64_t>(e.part.count()) * static_cast<uint64_t>((b - a).count())) / e.took.count());"),
    ("stutter: another adapter is one too", SESSION, "journal_.moved(now, nullptr);", ""),
    ("stutter: another channel is one too", JOURNAL, "if (switched) return;", ""),
    ("stutter: lost before auto search and forgotten", JOURNAL, "if (lost) broke();", ""),
    ("stutter: no signal on another channel is a lost one", JOURNAL, "now - moves_.back().time > kSwitched", "true"),
    ("stutter: silent USB is a lost signal", JOURNAL, "now_.banks > was.banks && ", ""),
    ("stutter: a lost signal is one too", JOURNAL, "v.took > SignalWatch::kHold", "v.took > 1000 * SignalWatch::kHold"),
    ("stutter: a resized window is the screen's fault", JOURNAL, "if (!resized) {", "if (resized || !resized) {"),
    ("log: every stutter in it", JOURNAL, "if (told_.size() >= kMostLines) return false;", ""),
    ("log: losses share the limit of stutters", JOURNAL, "        from = {looked_, now_, {}};\n", "        if (!may_tell(looked_)) return;\n        from = {looked_, now_, {}};\n"),
    ("log: a stutter right before the end is not told", JOURNAL, "    now_ = totals(dropped), take_traces();  // since the last look\n", "    now_ = totals(dropped);\n"),
    ("log: what was lost at the very end is in the next source", JOURNAL, "    now_ = totals(dropped), take_traces();  // since the last look\n", "    take_traces();\n"),
    ("log: what the queues drop after the end is in the next source", JOURNAL, "    now_ = totals(dropped);\n    from_ = now_", "    from_ = now_"),
    ("log: the next source gets what was left", JOURNAL, "    stops_.clear(), evidence_.clear(), moves_.clear();\n", ""),
    ("log: a minute is counted from the start", JOURNAL, "    interval_.next();\n    from_ = now_, part_ = {};\n", "    interval_.next();\n    part_ = {};\n"),
    ("log: every scan of auto search in it", SESSION, "if (rules_.routine() && Clock::now() - scan_began_ < kLongScan) return;", ""),
    ("log: the scan the user asked for is only counted", SESSION, "told_scan_ |= rules_.scan() != VRX_SCAN_NONE;", ""),
    ("log: the signal that is not back after a scan", SESSION, "if (!there && now - *returns_from_ < kSoon) return;", "return;"),
    ("log: losses once a second", LOG, "l.ticks_until.load() == Time{} ? soon : std::max(soon, l.losses_told + kLosses)", "soon"),
    ("log: losses a minute after the end", LOG, "l.ticks_until.load() == Time{} ? soon : ", ""),
    ("log: what the driver says every time", LOG, "return one.find(usual) != std::string_view::npos;", "return one == usual;"),
    ("log: pieces of the firmware", LOG, "if (one.starts_with(kSent) && one.find(\" OK \") != std::string_view::npos) return;", ""),
    ("screen: half-written lines", FEED, "if (rows_[y].load(memory_order_relaxed) != before) continue;", ""),
    ("screen: the whole frame every time", FEED, "if (before <= 2 * seen || before % 2) continue;", "if (before % 2) continue;"),
    ("screen: age of the oldest line", FEED, "latest = std::max(latest, time);", "latest = latest ? std::min(latest, time) : time;"),
    ("screen: new lines at the bottom hidden", FEED, "rows.old1 = y;", "rows.old1 = height;"),
    ("screen: a line lower", FEED, "put(n, y, rows + size_t{y - y0} * width * 4, width, captured);", "put(n, std::min(y + 1, height - 1), rows + size_t{y - y0} * width * 4, width, captured);"),
    ("whole fields: half of one is read", FEED, "    if (field_.load(memory_order_relaxed) > newest) return VRX_ROWS_NONE;\n", ""),
    ("whole fields: lines that have not come are black", FEED, "if (have || resized) put(", "if (true) put("),
    ("whole fields: not whole", PIPELINE, "if (whole && field_height && finished)", "if (whole && field_height && rows)"),
    ("whole fields: old lines count as new", PIPELINE, "            field_times.assign(field_height, {});\n", ""),
    ("recording: color from one line of two", LOOK, "            for (uint32_t line = y; line < y + 2; line++) {\n", "            for (uint32_t line = y; line < y + 2; line++) {\n                four = {};\n"),
    ("recording: color a pixel to the right", LOOK, "S(evens(a, b) + odds(a, b)); };", "S(odds(a, b) + next(evens(a, b), evens(a, b))); };"),
    ("recording: U and V swapped", LOOK, "to_bytes(u, v)", "to_bytes(v, u)"),
    ("recording: luma not rounded", LOOK, "base * 128 + 64", "base * 128"),
    ("recording: neighboring pieces swapped", LOOK, "to_bytes(bright[0], bright[1])", "to_bytes(bright[1], bright[0])"),
    ("recording: lines of a pair swapped", LOOK, "((line + out.cut) * width", "(((line ^ 1) + out.cut) * width"),
    ("recording: the last pixels not converted", LOOK, "for (size_t x = 0; x < width; x += kGroup) {", "for (size_t x = 0; x + kGroup <= width; x += kGroup) {"),
    ("recording: no room for frames while the encoder opens", RECORDER, "        room_ = kOpening;\n", ""),
    ("recording: frames gathered while it opened are dropped", RECORDER, "room_ = std::min(room_, frames_.size() + kFrames);", "room_ = kFrames;"),
    ("screenshot: the nearest pixel", LOOK, "        const auto t = static_cast<float>(centre - whole);", "        const auto t = std::round(static_cast<float>(centre - whole));"),
    ("screenshot: half a pixel off", LOOK, "(static_cast<double>(x) + 0.5) * step - 0.5,", "static_cast<double>(x) * step,"),
]
BETTER = [
    ("noise filter: threshold 9 -> 12", PICTURE, "1 / (9 * noise * noise)", "1 / (12 * noise * noise)"),
    ("noise filter: threshold 9 -> 16", PICTURE, "1 / (9 * noise * noise)", "1 / (16 * noise * noise)"),
    ("noise filter: threshold for color 9 -> 12", PICTURE, "1 / (9 * colour_noise * colour_noise + 1)", "1 / (12 * colour_noise * colour_noise + 1)"),
    ("noise filter: the previous frame counts twice as much", PICTURE, "load(&same[k]) * weight", "2 * load(&same[k]) * weight"),
    ("smooth lines: motion noticed earlier", PICTURE, "(2.5f + noise) * kUnit", "(2.2f + 0.9f * noise) * kUnit"),
    ("smooth lines: an edge may tremble a little more", PICTURE, "0.4f * 32768", "0.5f * 32768"),
    ("auto levels: settle four times faster", PICTURE, "white_ += 0.05f", "white_ += 0.2f"),
    ("color: band 1.1 -> 1.3 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 1.3 /"),
    ("fading: noticed a little earlier", FRONT, "kSteady = 0.65f", "kSteady = 0.7f"),
    ("fading: noise told from a signal half a decibel lower", FRONT, "kNothingDb = -7;", "kNothingDb = -7.5f;"),
    ("lines: the period is held closer to the standard", SYNC, "0.98 * usual_, 1.02 * usual_", "0.99 * usual_, 1.01 * usual_"),
    ("lost lines: motion looked at closer", PICTURE, "kAround = 16", "kAround = 8"),
    ("specks: found a little further", SPECKS, "kNear = 0.2f", "kNear = 0.25f"),
    ("leak of the receiver: averaged four times longer", FRONT, "std::min(heard_ + 1, kMost)", "std::min(heard_ + 1, 4 * kMost)"),
    ("filter of the receiver: learned twice slower", COUPLING, "kMemory = 40;", "kMemory = 80;"),
    ("filter of the receiver: waits half a line longer for the carrier", COUPLING, "kSilence = 24;", "kSilence = 34;"),
    ("filter of the receiver: the sum is held more firmly", COUPLING, "kHold = 30;", "kHold = 45;"),
    ("two receivers: weights in steps", FRONT, "{a, (to.a - a) * scale}, {b, (to.b - b) * scale}", "{to.a}, {to.b}"),
    ("two receivers: weights from four times more samples", FRONT, "kListen = 64;", "kListen = 256;"),
    ("weak signal: without the previous lines", WEAK, "known.line > 1200 && known.line < 1350;", "false;"),
    ("weak signal: jumps cost less", WEAK, "kJump = 9 * kUnit;", "kJump = 6 * kUnit;"),
    ("weak signal: a softer picture, fewer specks", WEAK, "0.13f, 1.1f, 2.2f)", "0.13f, 0.9f, 1.8f)"),
    ("pipeline: lines announced every 4 ms", PIPELINE, "kStrip{2}", "kStrip{4}"),
    ("pipeline: always two threads", PIPELINE, "kAlone = 0.6f", "kAlone = 0.f"),
    ("pipeline: always one thread", PIPELINE, "load + decode_load_ < kAlone && ours() && banks_.size() < kFew", "ours()"),
    ("pipeline: old data dropped sooner", PIPELINE, "kDecodeAge{26}", "kDecodeAge{15}"),
    ("recording: color points on the left pixel", LOOK, "S(evens(a, b) + odds(a, b)); };", "S(evens(a, b) << 1); };"),
]


def source(name):
    return ROOT / "core" / f"{name}.cpp"


def judges(name):
    return TESTS.get(name, SIGNAL)


class Bench:
    def __init__(self, tests):
        self.env = dev.build(dev.HOST, *sorted({test for test, *_ in tests}))
        self.tree = dev.tree(dev.HOST, simulator=True)
        self.folder = self.tree / "mutants"
        self.folder.mkdir(exist_ok=True)
        self.commands = {Path(e["file"]).resolve(): shlex.split(e["command"].replace("\\", "/")) for e in json.loads((self.tree / "compile_commands.json").read_text(encoding="utf-8"))
                         if Path(e["file"]).resolve().is_relative_to(ROOT / "core")}
        self.links = (self.tree / "build.ninja").read_text(encoding="utf-8")

    def call(self, *cmd):
        done = subprocess.run([str(c) for c in cmd], cwd=self.tree, env=self.env, capture_output=True, encoding="utf-8", errors="replace")
        if done.returncode:
            dev.fail(done.stderr.strip() or done.stdout.strip())

    def program(self, test, changed=None):
        """The changed object goes first, so the same one from the library stays out."""
        made = self.folder / f"{changed.stem if changed else 'as-is'}-{test}{dev.EXE}"
        compiler = next(iter(self.commands.values()))[0]
        own, = (self.tree / "tests" / "unit" / "CMakeFiles" / f"{test}.dir").glob(f"{test}.cpp.o*")
        libraries = re.search(rf"^build \S*\b{test}{re.escape(dev.EXE)}: .*?^  LINK_LIBRARIES = (.*?)$", self.links, re.M | re.S)[1]
        self.call(compiler, *(["-static"] if dev.EXE else []), own, *([changed] if changed else []), *libraries.split(), "-o", made)
        return made

    def run(self, judge, changed=None):
        """What the test did not like, empty if it passed."""
        test, *word = judge
        program = self.program(test, changed)
        try:
            done = subprocess.run([str(program), *word], env=self.env, capture_output=True, encoding="utf-8", errors="replace", timeout=120)
        except subprocess.TimeoutExpired:
            return ["no answer in 120 s"]
        finally:
            program.unlink(missing_ok=True)
        if done.returncode == 0:
            return []
        over = [f"{what.strip()} {got} > {most}" for what, got, most in re.findall(r"^  (.+?) +(-?[\d.]+), limit ([\d.]+)$", done.stdout, re.M) if float(got) > float(most)]
        return over or re.findall(r"^FAIL +(.+)$", done.stdout, re.M) or [f"stopped with code {done.returncode}"]

    def change(self, number, name, old, new):
        text = source(name).read_text(encoding="utf-8")
        copy, made = self.folder / f"{number}.cpp", self.folder / f"{number}.o"
        copy.write_text(text.replace(old, new), encoding="utf-8")
        cmd = list(self.commands[source(name)])
        cmd[cmd.index("-c") + 1], cmd[cmd.index("-o") + 1] = copy, made
        self.call(*cmd, "-w")
        return made


def main():
    if dev.HOST == "windows":
        sys.stdout.reconfigure(encoding="utf-8")
    word = sys.argv[1] if len(sys.argv) == 2 else ""
    if len(sys.argv) > 2 or word.startswith("-"):
        sys.exit(__doc__)
    changes = [(broken, *c) for broken, group in ((True, BROKEN), (False, BETTER)) for c in group if word in c[0]]
    if not changes:
        dev.fail(f"no change with '{word}' in the name")
    gone = [what for _, what, name, old, _ in changes if source(name).read_text(encoding="utf-8").count(old) != 1]
    if gone:
        dev.fail("the code has changed, rewrite these changes in tests/mutants.py: " + "; ".join(gone))
    tests = {test: None for _, _, name, *_ in changes for test in judges(name)}  # in order, without repeats
    bench = Bench(tests)

    def judge(number):
        _, _, name, old, new = changes[number]
        made = bench.change(number, name, old, new)
        return next((found for found in (bench.run(test, made) for test in judges(name)) if found), [])

    cores = os.cpu_count() or 1
    wrong = 0
    with concurrent.futures.ThreadPoolExecutor(min(5, max(1, cores // 3))) as pool:  # as many as dev.py test runs at once
        untouched = [found for test in tests for found in bench.run(test)]
        if untouched:
            dev.fail("the tests fail without any changes: " + "; ".join(untouched))
        for (broken, what, *_), found in zip(changes, pool.map(judge, range(len(changes)))):
            fine = bool(found) == broken
            wrong += not fine
            verdict = ("caught" if found else "NOT CAUGHT") if broken else ("REJECTED" if found else "passes")
            print(f"  {'broken' if broken else 'better'}  {what:52} {verdict:11} {'; '.join(found[:2])}", flush=True)
    print(f"\n{len(changes) - wrong} of {len(changes)} as they should be")
    sys.exit(1 if wrong else 0)


if __name__ == "__main__":
    main()
