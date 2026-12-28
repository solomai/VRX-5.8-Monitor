// SPDX-License-Identifier: GPL-2.0-only
#include "analog/coupling.h"

#include <algorithm>
#include <array>

#include "analog/front_end.h"
#include "analog/math.h"
#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

using C = std::complex<float>;
constexpr size_t kPart = FrontEnd::kPart, kBlock = FrontEnd::kPiece;

constexpr float kKnown = 0.003f, kMost = 0.03f;  // from here on the share is no guess; no chip has a larger one

// The slow noise of the receiver and the error of the leak are added up too, so the sum forgets: in 64 µs until the share is
// known, then the amplitude holds it and 0.5 ms are enough
constexpr float kForget = 1280, kForgetHeld = 8e5f;  // samples; how many more of them per unit of the share
constexpr float kHold = 30;                          // how strongly the steady amplitude holds the sum in place, within ~20 µs
constexpr float kRest = 0.0025f;                     // ~1 ms

// Of a carrier in the middle of the band only the charge is left, but once per line the sync pulse is heard. After a longer
// silence it is gone, and held at a steady amplitude the charge alone would pass for it
constexpr float kHeard = 0.25f;  // of its power
constexpr size_t kSilence = 24;  // blocks, 77 µs

constexpr size_t kLearn = 4;   // from every fourth part: that is enough
constexpr float kMemory = 40;  // of them, 2 ms: after a change of the gain the share is another one
// Variance of the power from which this is noise, ~7 dB: it would spoil what is already known. Before that anything will do: of
// gray in the very middle of the band the filter leaves almost nothing
constexpr float kRough = 0.4f, kRoughUnknown = 2;
constexpr float kSmooth = 0.02f;  // a part steadier than this does not count for more
constexpr float kDoubt = 2000;    // how much the first parts have to say to be believed

// The middle of the band stands still after a turn by these. From block to block the sum turns instead
struct Turns {
    alignas(32) std::array<float, kBlock> cos, sin;
    C block;
    explicit Turns(double step) : block(rotations(step, cos, sin)) {}
};

// Sums over a part: of the power squared, of what the sum has along the carrier, of its square, of its product with the power
struct Seen {
    V powers{}, along{}, alongs{}, both{};
};

struct Block {
    C sum;               // at its end
    C pull;              // the samples, the louder than usual with a plus, the quieter with a minus
    float heard, power;  // mean power without the charge and with it
};

// sum: at the start of the block. over: 1 / the usual power
template <bool kLearning>
inline Block add_back(float *zi, float *zq, const Turns &turns, float share, C sum, float over, Seen &seen) {
    V sum_i = all(sum.real()), sum_q = all(sum.imag()), heard{}, power{}, pull_i{}, pull_q{};
    for (size_t k = 0; k < kBlock; k += kLanes) {
        const V c = load(&turns.cos[k]), s = load(&turns.sin[k]), x = load(zi + k), y = load(zq + k), i = x * c + y * s, q = y * c - x * s;
        const V upto_i = running_sum(i), upto_q = running_sum(q), at_i = sum_i - 0.5f * i + upto_i, at_q = sum_q - 0.5f * q + upto_q;
        sum_i += last(upto_i), sum_q += last(upto_q);
        const V whole_i = i + share * at_i, whole_q = q + share * at_q, p = whole_i * whole_i + whole_q * whole_q;
        store(zi + k, whole_i * c - whole_q * s), store(zq + k, whole_i * s + whole_q * c);
        const V louder = least(p * over, all(2)) - 1;
        heard += i * i + q * q, power += p, pull_i += whole_i * louder, pull_q += whole_q * louder;
        if constexpr (kLearning) {
            const V a = whole_i * at_i + whole_q * at_q;
            seen.powers += p * p, seen.along += a, seen.alongs += a * a, seen.both += a * p;
        }
    }
    return {{sum_i[0], sum_q[0]}, {sum_of(pull_i), sum_of(pull_q)}, sum_of(heard) / kBlock, sum_of(power) / kBlock};
}

// By how much the share is off, least squares: were it too large by x, the power would go up by 2x per unit of what the sum has
// along the carrier
struct Lesson {
    float off = 0, sure = 0, parts = 0;
    // p: the mean power of the part. usual: of the carrier
    void add(const Seen &seen, float p, float usual, float rough_most) {
        const float along = sum_of(seen.along) / kPart, variance = sum_of(seen.powers) / kPart - p * p, rough = variance / (p * p);
        if (rough >= rough_most) return;
        // Where the carrier is hardly heard, the sum is large next to p and would outweigh all the rest
        const float most = std::max(p, usual), weight = 1 / ((rough + kSmooth) * most * most);
        off += weight * (sum_of(seen.both) / kPart - p * along), sure += weight * (sum_of(seen.alongs) / kPart - along * along), parts++;
    }
};

}  // namespace

// sum: with nothing forgotten yet. turn: from this block to the next
void Coupling::hold(C sum, C pull, C turn) {
    const float forget = 1 - kBlock / (kForget + kForgetHeld * share_);
    sum_ = turn * (forget * (sum + rest_) - kHold * share_ * pull);
    rest_ = turn * (rest_ + kRest * sum);
}

void Coupling::undo(Iq &z, double turns_step) {
    const Turns turns(turns_step);
    Lesson lesson;
    for (size_t part = 0; part + kPart <= z.size(); part += kPart) {
        const bool learning = part / kPart % kLearn == 0;
        const float over = power_ > 0 ? 1 / power_ : 0;
        Seen seen;
        float power = 0, heard = 0;
        for (size_t at = part; at < part + kPart; at += kBlock) {
            float *const i = &z.i[at], *const q = &z.q[at];
            const C sum = sum_ - rest_;
            const Block block = learning ? add_back<true>(i, q, turns, share_, sum, over, seen) : add_back<false>(i, q, turns, share_, sum, over, seen);
            hold(block.sum, block.pull, turns.block);
            power += block.power * kBlock / kPart, heard = block.heard;
            silent_ = heard * over > kHeard ? 0 : silent_ + 1;
        }
        if (silent_ > kSilence) {
            cut(), power_ = heard;
            continue;
        }
        if (power <= 0) continue;
        power_ += (power_ > 0 ? 0.1f : 1) * (power - power_);
        if (learning) lesson.add(seen, power, power_, share_ > kKnown ? kRough : kRoughUnknown);
    }
    sure_ = sure_ * std::max(0.f, 1 - lesson.parts / kMemory) + lesson.sure;
    share_ = std::clamp(share_ - lesson.off / (2 * (sure_ + kDoubt)), 0.f, kMost);
}

}  // namespace vrx::analog
