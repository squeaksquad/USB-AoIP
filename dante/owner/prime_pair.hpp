// The outgoing prime's paired-block rule under --prime-pair (experiment,
// 2026-12-12; handoff, MEASURED 2026-12-12 03:59-04:21 UTC, open item (1)).
//
// At 96 kHz on 16 and 32 channels five opens were one gadget period late (726 / 728
// / 762 against 630 / 632 / 666). Each prime found the Inferno depth at 251
// to 254 with the session's first two blocks under 50 us apart: the block
// after the discarded first one arrived together with it, so the prime was
// taken a period early on the host's timeline. Depth alone does not tell such
// a prime from a good one near the lead. Test whether the previous
// wake’s queue separates them. Later RX means were about 280 on the
// late opens against 187 on a good open at 249 (target 192).
//
// With the option, on that one configuration, the prime is deferred once:
// the second block is discarded like the first, the direction stays armed,
// the end-of-wake idle top-up is skipped on that wake only (the pointer is
// left where the wake found it), and the next block primes by the ordinary
// rule (the wait at the lead, the oversized check, the constant drop and its
// floor). Apart from ALSA, so prime_pair_test.cpp builds and runs on the Mac.
#pragma once

#include <cstdint>

namespace usb16x16::owner {

// The one configuration the rule was written for; the owner refuses the option otherwise.
inline constexpr unsigned kPrimePairRate = 96000;
inline constexpr std::int64_t kPrimePairPeriod = 96;   // the gadget period, and the constant drop
inline constexpr std::int64_t kPrimePairLead = 256;    // --tx-lead
inline constexpr std::int64_t kPrimePairTarget = 192;  // --rx-queue
// A depth this close under the lead (or closer) is a close pair.
inline constexpr std::int64_t kPrimePairWindow = 8;

[[nodiscard]] constexpr bool prime_pair_config_ok(unsigned rate, std::int64_t usb_period, long prime_drop,
                                                  std::int64_t tx_lead, std::int64_t rx_queue, bool capture_drain,
                                                  bool tie_pitch) noexcept {
    return rate == kPrimePairRate && usb_period == kPrimePairPeriod && prime_drop == kPrimePairPeriod &&
           tx_lead == kPrimePairLead && rx_queue == kPrimePairTarget && capture_drain && tie_pitch;
}

// One armed wake with a block, after the existing wait-at-the-lead and oversized checks.
struct PrimePairWake {
    bool first_after_idle{false};   // the first block since idle -> armed (never after a re-prime)
    std::int64_t idle_block{0};     // the frames of the block idle -> armed discarded
    std::int64_t frames{0};         // this block
    std::int64_t period{0};         // the gadget period
    std::int64_t depth{0};          // the Inferno depth found this wake
    std::int64_t lead{0};
    bool rx_primed{false};
    bool rx_flowing{false};
    std::int64_t rx_last_after{0};  // the gadget playback queue the previous wake left
    std::int64_t rx_target{0};
};

enum class PrimePairVerdict : int {
    none = 0,   // not a close pair: prime as usual, nothing to report
    pass,       // a close pair by depth, but the return queue does not say late: prime as usual
    defer,      // a close pair and a high return queue: discard this block, prime on the next
};

[[nodiscard]] constexpr PrimePairVerdict prime_pair_decide(const PrimePairWake& w) noexcept {
    if (!w.first_after_idle || w.period <= 0 || w.idle_block != w.period || w.frames != w.period) {
        return PrimePairVerdict::none;
    }
    if (w.depth < w.lead - kPrimePairWindow || w.depth >= w.lead) return PrimePairVerdict::none;
    if (!w.rx_primed || !w.rx_flowing) return PrimePairVerdict::pass;
    if (w.rx_last_after < w.rx_target + w.period / 2) return PrimePairVerdict::pass;
    return PrimePairVerdict::defer;
}

}  // namespace usb16x16::owner
