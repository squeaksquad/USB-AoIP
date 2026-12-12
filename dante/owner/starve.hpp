// The outgoing direction's starved rule under --starve-floor (experiment,
// 2026-12-11; handoff, FOUND 2026-12-11 22:05-22:20 UTC).
//
// Without the option the owner calls a flowing host that sends nothing on a
// wake "stopped" when the Inferno playback depth is under one gadget period
// plus the resync margin. At 96 kHz the depth before a commit is about 70
// after an ordinary prime against 96 + 16 = 112, so one block a little late
// (the host's two-microframe stall, or the ppoll timeout winning the race by
// a few microseconds) sends the direction idle and primes the open a second
// time at a depth nobody chose.
//
// With a floor N the decision is the depth's alone: under N the host has
// stopped (today's path from there on); at N or over, the direction stays in
// flow and the loop looks again no later than the Dante clock takes to bring
// the depth down to N, so a late block is committed as usual and a stopped
// host is still caught before the transmit thread's read-ahead (32 frames)
// runs out. Apart from ALSA, so starve_test.cpp builds and runs on the Mac.
#pragma once

#include <cstdint>

namespace usb16x16::owner {

// --starve-floor's bounds. The lowest is the transmit thread's read-ahead
// (kPacketFrames): under it a stopped host is a hole on the wire, not a lead.
// The highest is not the running rate's period + margin, which the parser
// cannot know, but the scratch size: a floor that high is off in all but name.
inline constexpr std::int64_t kStarveFloorMin = 32;
inline constexpr std::int64_t kStarveFloorMax = 1024;
// The shortest wait after a ride-through: below this the wait is mostly the
// wake's own latency, and a loop that polls faster gains nothing.
inline constexpr std::int64_t kStarveMinWaitNs = 50000;

struct StarveDecision {
    bool starved{false};
    std::int64_t timeout_ns{0};   // the next wait's limit when not starved; 0 when starved
};

// `depth` the Inferno playback depth found on this wake (frames), `floor`
// the option's N, `rate` the owner's rate, `max_ns` the loop's ordinary wait
// (kTickNs). The wait is the time (depth - floor) frames take at `rate`,
// rounded down to the nanosecond, clamped to [kStarveMinWaitNs, max_ns].
[[nodiscard]] constexpr StarveDecision starve_decide(std::int64_t depth, std::int64_t floor, unsigned rate,
                                                     std::int64_t max_ns) noexcept {
    if (depth < floor || rate == 0) return {true, 0};
    std::int64_t ns = (depth - floor) * 1000000000LL / static_cast<std::int64_t>(rate);
    if (ns < kStarveMinWaitNs) ns = kStarveMinWaitNs;
    if (ns > max_ns) ns = max_ns;
    return {false, ns};
}

// --starve-wait38 (experiment, 2026-12-12; handoff, FOUND 2026-12-12 05:06-05:08 UTC and
// outputs/latency/usb32-pair-20261212T044244Z/floor41-model.txt). Only at 96 kHz with
// --starve-floor 41. The stop test is starve_decide's (under 41 the host has stopped), but the
// wait after a ride-through is aimed at 38 frames, not at the floor, and has no 50 us minimum:
// aimed at the floor, a frame of ALSA's rounding or of wake latency decided whether there was one
// more wait (open 5 at 61 rode through, open 11 at 62 went idle). A block arriving before this deadline
// can still be committed below 41 if the 32-frame read-ahead holds. In the stopped-host model, the wake before saw 41 (the true depth over 40), waited 3
// frames (31.25 us) and woke up to 30 us late, about 34.1 frames.
inline constexpr unsigned kStarveWait38Rate = 96000;
inline constexpr std::int64_t kStarveWait38Floor = 41;
inline constexpr std::int64_t kStarveWait38Target = 38;

[[nodiscard]] constexpr bool starve_wait38_config_ok(unsigned rate, std::int64_t floor) noexcept {
    return rate == kStarveWait38Rate && floor == kStarveWait38Floor;
}

// The wait is the time (depth - 38) frames take at `rate`, rounded down to the nanosecond, at
// most max_ns; starved under kStarveWait38Floor (or with no rate).
[[nodiscard]] constexpr StarveDecision starve_decide_wait38(std::int64_t depth, unsigned rate,
                                                            std::int64_t max_ns) noexcept {
    if (depth < kStarveWait38Floor || rate == 0) return {true, 0};
    std::int64_t ns = (depth - kStarveWait38Target) * 1000000000LL / static_cast<std::int64_t>(rate);
    if (ns > max_ns) ns = max_ns;
    return {false, ns};
}

}  // namespace usb16x16::owner
