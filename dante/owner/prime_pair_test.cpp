// Mac-side test of the owner's --prime-pair rule (prime_pair.hpp).
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/prime_pair_test prime_pair_test.cpp && /tmp/prime_pair_test
// (one line)
#include "prime_pair.hpp"

#include <cstdint>
#include <cstdio>
#include <initializer_list>

using usb16x16::owner::prime_pair_config_ok;
using usb16x16::owner::prime_pair_decide;
using usb16x16::owner::PrimePairVerdict;
using usb16x16::owner::PrimePairWake;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

// Model a measured lead of 252 with a hypothetical prior queue of 280.
constexpr PrimePairWake late_open() {
    PrimePairWake w;
    w.first_after_idle = true;
    w.idle_block = 96;
    w.frames = 96;
    w.period = 96;
    w.depth = 252;
    w.lead = 256;
    w.rx_primed = true;
    w.rx_flowing = true;
    w.rx_last_after = 280;
    w.rx_target = 192;
    return w;
}

void test_config() {
    check(prime_pair_config_ok(96000, 96, 96, 256, 192, true, true), "the measured configuration");
    check(!prime_pair_config_ok(48000, 96, 96, 256, 192, true, true), "48 kHz: refused");
    check(!prime_pair_config_ok(96000, 48, 96, 256, 192, true, true), "another gadget period: refused");
    check(!prime_pair_config_ok(96000, 96, -1, 256, 192, true, true), "no constant drop: refused");
    check(!prime_pair_config_ok(96000, 96, 48, 256, 192, true, true), "a drop not of a period: refused");
    check(!prime_pair_config_ok(96000, 96, 96, 255, 192, true, true), "another lead: refused");
    check(!prime_pair_config_ok(96000, 96, 96, 256, 144, true, true), "another return target: refused");
    check(!prime_pair_config_ok(96000, 96, 96, 256, 192, false, true), "no capture drain: refused");
    check(!prime_pair_config_ok(96000, 96, 96, 256, 192, true, false), "not tied: refused");
}

void test_measured() {
    check(prime_pair_decide(late_open()) == PrimePairVerdict::defer, "a late open (252, queue 280): deferred");
    for (std::int64_t found : {251, 252, 253, 254}) {
        PrimePairWake w = late_open();
        w.depth = found;
        check(prime_pair_decide(w) == PrimePairVerdict::defer, "each late found depth 251-254: deferred");
    }
    // A good open near the lead: queue 184 -> primed as usual, but reported.
    PrimePairWake good = late_open();
    good.rx_last_after = 184;
    check(prime_pair_decide(good) == PrimePairVerdict::pass, "close by depth, queue 184: pass");
    // The good opens' found depths, 170 to 241: not a close pair at all.
    for (std::int64_t found : {170, 200, 241, 247}) {
        PrimePairWake w = late_open();
        w.depth = found;
        check(prime_pair_decide(w) == PrimePairVerdict::none, "found 170-247: none");
    }
}

void test_boundaries() {
    PrimePairWake w = late_open();
    w.depth = 248;
    check(prime_pair_decide(w) == PrimePairVerdict::defer, "lead - 8: inside the window");
    w.depth = 247;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "lead - 9: outside");
    w.depth = 256;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "at the lead: not this rule's (the wait takes it)");
    w = late_open();
    w.rx_last_after = 240;
    check(prime_pair_decide(w) == PrimePairVerdict::defer, "queue target + half period: deferred");
    w.rx_last_after = 239;
    check(prime_pair_decide(w) == PrimePairVerdict::pass, "queue one under: pass");
}

void test_gates() {
    PrimePairWake w = late_open();
    w.first_after_idle = false;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "not the first block after idle (a re-prime, or after a deferral)");
    w = late_open();
    w.idle_block = 112;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "idle's block not a period: none");
    w = late_open();
    w.frames = 100;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "this block not a period: none");
    w = late_open();
    w.rx_flowing = false;
    check(prime_pair_decide(w) == PrimePairVerdict::pass, "return not flowing: pass");
    w = late_open();
    w.rx_primed = false;
    check(prime_pair_decide(w) == PrimePairVerdict::pass, "return not primed: pass");
    w = late_open();
    w.period = 0;
    check(prime_pair_decide(w) == PrimePairVerdict::none, "no period: none");
}

// The owner's sequence over one open: idle's block, the pair's second (deferred), the next (primes).
void test_once() {
    bool first_after_idle = true;
    PrimePairWake w = late_open();
    w.first_after_idle = first_after_idle;
    const PrimePairVerdict v1 = prime_pair_decide(w);
    first_after_idle = false;   // consumed by any block on the first armed wake
    w = late_open();
    w.first_after_idle = first_after_idle;
    w.depth = 156;   // a period later with the pointer left where it was
    const PrimePairVerdict v2 = prime_pair_decide(w);
    w.depth = 252;   // even a second close pair
    const PrimePairVerdict v3 = prime_pair_decide(w);
    check(v1 == PrimePairVerdict::defer && v2 == PrimePairVerdict::none && v3 == PrimePairVerdict::none,
          "deferred once per arming");
}

}  // namespace

int main() {
    test_config();
    test_measured();
    test_boundaries();
    test_gates();
    test_once();
    if (failures != 0) {
        std::printf("prime_pair_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("prime_pair_test: ok\n");
    return 0;
}
