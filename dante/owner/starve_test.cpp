// Mac-side test of the owner's --starve-floor rule (starve.hpp).
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/starve_test starve_test.cpp && /tmp/starve_test
// (one line)
#include "starve.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

using usb16x16::owner::kStarveMinWaitNs;
using usb16x16::owner::starve_decide;

namespace {

constexpr std::int64_t kTickNs = 1000000;   // main.cpp's
constexpr std::int64_t kPacketFrames = 32;  // main.cpp's

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

void test_boundary() {
    check(starve_decide(47, 48, 96000, kTickNs).starved, "one under the floor: starved");
    check(starve_decide(47, 48, 96000, kTickNs).timeout_ns == 0, "starved: no wait");
    check(!starve_decide(48, 48, 96000, kTickNs).starved, "at the floor: rides through");
    check(starve_decide(48, 48, 96000, kTickNs).timeout_ns == kStarveMinWaitNs, "at the floor: the shortest wait");
    check(starve_decide(-5, 48, 96000, kTickNs).starved, "a negative depth (the clock passed): starved");
    check(starve_decide(100, 48, 0, kTickNs).starved, "no rate: starved, never a division by zero");
}

void test_figures() {
    // 96 kHz, floor 48.
    check(starve_decide(72, 48, 96000, kTickNs).timeout_ns == 250000, "96 kHz, 72 over 48: 24 frames, 250 us");
    check(starve_decide(62, 48, 96000, kTickNs).timeout_ns == 145833, "96 kHz, 62 over 48: 14 frames, 145.833 us");
    check(starve_decide(52, 48, 96000, kTickNs).timeout_ns == kStarveMinWaitNs, "96 kHz, 4 frames (41.7 us): the 50 us clamp");
    check(starve_decide(53, 48, 96000, kTickNs).timeout_ns == 52083, "96 kHz, 5 frames: 52.083 us, over the clamp");
    check(starve_decide(144, 48, 96000, kTickNs).timeout_ns == kTickNs, "96 kHz, 96 frames: exactly one tick");
    check(starve_decide(300, 48, 96000, kTickNs).timeout_ns == kTickNs, "96 kHz, far over: the tick clamp");
    // 48 kHz, floor 48.
    check(starve_decide(72, 48, 48000, kTickNs).timeout_ns == 500000, "48 kHz, 24 frames: 500 us");
    check(starve_decide(62, 48, 48000, kTickNs).timeout_ns == 291666, "48 kHz, 14 frames: 291.666 us");
    check(starve_decide(50, 48, 48000, kTickNs).timeout_ns == kStarveMinWaitNs, "48 kHz, 2 frames (41.7 us): the 50 us clamp");
    check(starve_decide(96, 48, 48000, kTickNs).timeout_ns == kTickNs, "48 kHz, 48 frames: exactly one tick");
    check(starve_decide(97, 48, 48000, kTickNs).timeout_ns == kTickNs, "48 kHz, 49 frames: the tick clamp");
}

// The host has stopped. The first empty wake finds the depth at `found`; the
// Dante clock takes `rate` frames a second from then on and nothing is
// committed. Each wait ends at its limit (no block comes) and the wake runs
// `latency_ns` after that. Returns the depth on the wake the rule says
// starved, and counts the wakes to it; -1000 if it never does in a second.
struct Run {
    double depth{-1000.0};
    int wakes{0};
    std::int64_t elapsed_ns{0};
};
Run stopped_host(std::int64_t found, std::int64_t floor, unsigned rate, std::int64_t latency_ns) {
    Run run;
    std::int64_t t = 0;
    while (t < 1000000000LL) {
        const double exact = static_cast<double>(found) - static_cast<double>(t) * rate / 1e9;
        // ALSA reports whole frames, the clock's position rounded down, so the depth rounded up.
        const auto seen = static_cast<std::int64_t>(exact + 0.999999);
        ++run.wakes;
        const auto decision = starve_decide(seen, floor, rate, kTickNs);
        if (decision.starved) {
            run.depth = exact;
            run.elapsed_ns = t;
            return run;
        }
        t += decision.timeout_ns + latency_ns;
    }
    return run;
}

// The lowest depth a stopped host can be caught at: the wake before saw the
// floor (the true depth up to a frame under it, ALSA rounding the depth up),
// waited the shortest wait and woke `latency_ns` late.
double catch_bound(std::int64_t floor, unsigned rate, std::int64_t latency_ns) {
    return static_cast<double>(floor) - 1.0 - static_cast<double>(kStarveMinWaitNs + latency_ns) * rate / 1e9;
}

void test_stopped_host() {
    int unsafe_96k_floor40_30us = 0;
    for (const unsigned rate : {48000U, 96000U}) {
        for (const std::int64_t floor : {40, 41, 48}) {
            for (std::int64_t found = floor; found <= 300; ++found) {
                for (const std::int64_t latency : {0, 5000, 10000, 20000, 30000}) {
                    const Run run = stopped_host(found, floor, rate, latency);
                    const double bound = catch_bound(floor, rate, latency);
                    if (run.depth < bound) {
                        std::printf("FAIL: rate %u floor %lld found %lld latency %lld: starved at %.2f, under the bound %.2f\n",
                                    rate, static_cast<long long>(floor), static_cast<long long>(found),
                                    static_cast<long long>(latency), run.depth, bound);
                        ++failures;
                    }
                    if (run.depth < static_cast<double>(kPacketFrames)) {
                        // Only where the bound says it can: floor 40 at 96 kHz with a 30 us wake.
                        if (rate == 96000 && floor == 40 && latency == 30000) {
                            ++unsafe_96k_floor40_30us;
                        } else {
                            std::printf("FAIL: rate %u floor %lld found %lld latency %lld: starved at %.2f (%d wakes)\n",
                                        rate, static_cast<long long>(floor), static_cast<long long>(found),
                                        static_cast<long long>(latency), run.depth, run.wakes);
                            ++failures;
                        }
                    }
                    // Bounded in time: no later than the depth takes to reach the floor, plus
                    // the shortest wait and two wakes' latency (the last ride-through's and the catch's).
                    const std::int64_t to_floor = (found - floor + 1) * 1000000000LL / rate;
                    if (run.elapsed_ns > to_floor + kStarveMinWaitNs + 2 * latency) {
                        std::printf("FAIL: rate %u floor %lld found %lld latency %lld: %lld ns to starved\n", rate,
                                    static_cast<long long>(floor), static_cast<long long>(found),
                                    static_cast<long long>(latency), static_cast<long long>(run.elapsed_ns));
                        ++failures;
                    }
                }
            }
        }
    }
    // Floor 48 keeps a packet at both rates with any wake up to 30 us; floor 40 does at 48 kHz,
    // and at 96 kHz up to 20 us (bound 32.28) but not at 30 us (bound 31.32): 41 is the lowest
    // floor that holds at 96 kHz with a 30 us wake.
    check(catch_bound(48, 96000, 30000) >= 32.0 && catch_bound(40, 48000, 30000) >= 32.0, "floor 48, and 40 at 48 kHz: safe");
    check(catch_bound(40, 96000, 20000) >= 32.0, "floor 40 at 96 kHz, 20 us wake: safe");
    check(catch_bound(40, 96000, 30000) < 32.0 && catch_bound(41, 96000, 30000) >= 32.0, "96 kHz, 30 us wake: 41 is the lowest safe floor");
    check(unsafe_96k_floor40_30us > 0, "the simulation finds what the bound predicts at floor 40, 96 kHz, 30 us");
}

// A late block: the empty wake found `found` and the block comes `block_ns` after it. True if the
// direction is still in flow when it comes (a wait in progress is woken by the block).
bool rides_through(std::int64_t found, std::int64_t floor, unsigned rate, std::int64_t latency_ns, std::int64_t block_ns) {
    std::int64_t t = 0;
    while (t < block_ns) {
        const double exact = static_cast<double>(found) - static_cast<double>(t) * rate / 1e9;
        const auto seen = static_cast<std::int64_t>(exact + 0.999999);
        const auto decision = starve_decide(seen, floor, rate, kTickNs);
        if (decision.starved) return false;
        if (t + decision.timeout_ns >= block_ns) return true;
        t += decision.timeout_ns + latency_ns;
    }
    return true;
}

// The 2026-12-11 case: at 96 kHz the empty wake found 62, 72 or 99 (each went idle under today's
// rule, limit 112) and the block came 233 us after it, 22.4 frames of the clock.
void test_found_cases() {
    for (const std::int64_t depth : {62, 72, 99}) {
        check(!starve_decide(depth, 48, 96000, kTickNs).starved, "2026-12-11's empty wakes are not starved at floor 48");
    }
    check(starve_decide(72, 48, 96000, kTickNs).timeout_ns > 233000, "72 at floor 48: 250 us, the block comes within the wait");
    for (const std::int64_t latency : {0, 10000, 30000}) {
        check(rides_through(72, 48, 96000, latency, 233000), "72, floor 48: rides through");
        check(rides_through(99, 48, 96000, latency, 233000), "99, floor 48: rides through");
        // 62 at floor 48: 145.8 us, then 50 us, then the depth is under 48 before the block: idle as today.
        check(!rides_through(62, 48, 96000, latency, 233000), "62, floor 48: still starved before the block");
        check(rides_through(62, 40, 96000, latency, 233000), "62, floor 40: rides through");
    }
}

}  // namespace

int main() {
    test_boundary();
    test_figures();
    test_stopped_host();
    test_found_cases();
    if (failures != 0) {
        std::printf("starve_test: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    std::printf("starve_test: all passed\n");
    return EXIT_SUCCESS;
}
