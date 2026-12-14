// The anchored start under --prime-anchor (experiment, 2026-12-12; handoff,
// the late opens of 2026-12-12: the return start and the outgoing prime on
// different ticks of the 1 ms idle grid).
//
// Each direction's starting depth followed the grid's phase against the host,
// and a late open is the two terms failing to cancel. The return's first flowing
// wake wrote the whole Dante block up to target + slack, so its queue ended at
// target + block - pulled; the constant drop committed the prime at the pointer
// as it stood, so the depth followed how late the armed wake read the block.
// With the option each direction lands on its own figure instead:
//   - return: on the wake that first sees the host pull, the limit stays the
//     target, so only what the host pulled is written (newest frames kept);
//   - outgoing: the prime lands exactly at the lead (skip, then the block's
//     newest frames), the rule the owner used before --prime-drop, moved by the
//     return's remainder (anchor_return_correction).
// Apart from ALSA, so prime_anchor_test.cpp builds and runs on the Mac.
#pragma once

#include <algorithm>
#include <cstdint>

namespace usb16x16::owner {

// The return queue's limit on one wake. `first_pull_wake`: --prime-anchor is on and
// this is the wake flow was detected on (not flowing -> flowing).
[[nodiscard]] constexpr std::int64_t anchor_return_limit(bool first_pull_wake, bool flowing, std::int64_t target,
                                                         std::int64_t slack) noexcept {
    if (first_pull_wake || !flowing) return target;
    return target + slack;
}

struct AnchorLanding {
    std::int64_t take{0};   // the block's newest frames committed
    std::int64_t skip{0};   // silence ahead of them
};

// Land a block of `frames` so the pointer ends `lead` ahead of the clock. A depth at or
// over the lead (the caller waits there) commits nothing rather than a negative count.
[[nodiscard]] constexpr AnchorLanding anchor_land(std::int64_t frames, std::int64_t depth, std::int64_t lead) noexcept {
    if (depth >= lead || frames < 0) return {};
    const std::int64_t room = lead - depth;
    const std::int64_t take = std::min(frames, room);
    return {take, room - take};
}

// The return's anchor is short of the target by the host's unseen fraction: the first-pull
// wake writes what the gadget's pointer shows pulled, and the pointer moves in whole
// microframes. At the outgoing prime (a capture wake, on the host's microframes) the
// return stands at D = queue_now + rate * since_write / 1e9; land the outgoing side
// target - D frames deeper (negative: shallower), rounded to the nearest frame, so the
// sum of the two depths is the one chosen. 0 (no correction) for a time not of this
// open (negative, or more than two periods since the last write), and for a figure over
// half a period, which is not a sub-microframe remainder.
[[nodiscard]] constexpr std::int64_t anchor_return_correction(std::int64_t queue_now, std::int64_t since_write_ns,
                                                              std::int64_t rate, std::int64_t target,
                                                              std::int64_t period) noexcept {
    constexpr std::int64_t kNs = 1000000000;
    if (rate <= 0 || period <= 0 || since_write_ns < 0) return 0;
    if (since_write_ns > 2 * period * kNs / rate) return 0;
    // (target - D) in nanoframes; at most a few hundred frames times 1e9, well inside 64 bits.
    const std::int64_t num = (target - queue_now) * kNs - rate * since_write_ns;
    const std::int64_t rounded = num >= 0 ? (num + kNs / 2) / kNs : -((-num + kNs / 2) / kNs);
    const std::int64_t magnitude = rounded < 0 ? -rounded : rounded;
    if (2 * magnitude > period) return 0;
    return rounded;
}

}  // namespace usb16x16::owner
