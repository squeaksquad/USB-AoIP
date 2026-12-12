// Mac-side test of the owner's --prime-anchor rules (prime_anchor.hpp).
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/prime_anchor_test prime_anchor_test.cpp && /tmp/prime_anchor_test
// (one line)
#include "prime_anchor.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

using usb16x16::owner::anchor_land;
using usb16x16::owner::anchor_return_limit;
using usb16x16::owner::AnchorLanding;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

// service_rx's arithmetic after the limit: frames written and the queue it ends at.
struct ReturnWake {
    std::int64_t take;
    std::int64_t after;
};

constexpr ReturnWake return_wake(std::int64_t limit, std::int64_t queue, std::int64_t frames) {
    const std::int64_t room = std::max<std::int64_t>(0, limit - queue);
    const std::int64_t take = std::min(frames, room);
    return {take, queue + take};
}

void test_return_limit() {
    check(anchor_return_limit(true, true, 96, 48) == 96, "the detection wake: the target");
    check(anchor_return_limit(false, true, 96, 48) == 144, "a later flowing wake: target + slack");
    check(anchor_return_limit(false, false, 96, 48) == 96, "not flowing: the target, as before");
    check(anchor_return_limit(true, false, 96, 48) == 96, "never above the target when not flowing");
}

void test_return_measured() {
    // 44.1 kHz, target 96: the queue held at 96, the host pulls, a 49-frame Dante block.
    const ReturnWake a = return_wake(anchor_return_limit(true, true, 96, 48), 91, 49);
    check(a.take == 5 && a.after == 96, "queue 91 after 5 pulled: writes 5, ends at 96");
    const ReturnWake b = return_wake(anchor_return_limit(true, true, 96, 48), 52, 49);
    check(b.take == 44 && b.after == 96, "queue 52 after 44 pulled: writes 44, ends at 96");
    // Without the option the same wakes end at target + block - pulled.
    const ReturnWake c = return_wake(anchor_return_limit(false, true, 96, 48), 91, 49);
    check(c.take == 49 && c.after == 140, "unanchored, 5 pulled: 140");
    const ReturnWake d = return_wake(anchor_return_limit(false, true, 96, 48), 52, 49);
    check(d.take == 49 && d.after == 101, "unanchored, 44 pulled: 101");
    // A block smaller than the pull: all of it, the queue under the target.
    const ReturnWake e = return_wake(anchor_return_limit(true, true, 96, 48), 40, 49);
    check(e.take == 49 && e.after == 89, "56 pulled, 49-frame block: all written, ends at 89");
}

void test_land() {
    AnchorLanding l = anchor_land(49, 100, 128);
    check(l.take == 28 && l.skip == 0, "room < frames: the newest 28, no skip");
    l = anchor_land(49, 79, 128);
    check(l.take == 49 && l.skip == 0, "room == frames: the whole block");
    l = anchor_land(49, 60, 128);
    check(l.take == 49 && l.skip == 19, "room > frames: the whole block after 19 of silence");
    check(60 + l.skip + l.take == 128, "room > frames: ends at the lead");
    l = anchor_land(49, 128, 128);
    check(l.take == 0 && l.skip == 0, "depth at the lead: nothing");
    l = anchor_land(49, 140, 128);
    check(l.take == 0 && l.skip == 0, "depth over the lead: nothing");
    l = anchor_land(0, 100, 128);
    check(l.take == 0 && l.skip == 28, "an empty block: silence to the lead");
}

void test_land_measured() {
    // 44.1 kHz, lead 128, 49-frame blocks: the two found depths both end at the lead.
    for (const std::int64_t depth : {118, 112}) {
        const AnchorLanding l = anchor_land(49, depth, 128);
        check(l.skip == 0 && depth + l.take == 128, "prime depth 118 / 112: ends at 128");
        check(l.take == 128 - depth, "prime depth 118 / 112: takes the room");
    }
}

}  // namespace

int main() {
    test_return_limit();
    test_return_measured();
    test_land();
    test_land_measured();
    if (failures != 0) {
        std::printf("prime_anchor_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("prime_anchor_test: ok\n");
    return 0;
}
