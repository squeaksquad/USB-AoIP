// Experimental 88.2 kHz direct path. Match the return position from the
// previous wake, not the time between the two capture blocks.
#pragma once

#include <algorithm>
#include <cstdint>

namespace usb16x16::owner {
struct ReturnPrime {
    // Measured short path: return prefill plus 26 ms of Dante capture.
    static constexpr std::int64_t target = 192 + (88200 * 26 + 500) / 1000;
    static constexpr std::int64_t period = 96;
    bool armed{false};
    std::int64_t held{0};

    // Called after service_rx. The regular top-up replaces any earlier
    // deficit, so this is the total held back, not an increment.
    void top_up(std::int64_t written, std::int64_t room) noexcept {
        held = 0;
        if (!armed || written <= target || written > target + period) return;
        held = std::min(written - target, room);
    }

    // Two 99-frame blocks with the first discarded and 72 dropped from
    // the second. Keep the remaining correction within one USB packet.
    // The caller still enforces its usual minimum lead.
    [[nodiscard]] std::int64_t drop(std::int64_t written) const noexcept {
        if (!armed || written < target - 12 || written > target + period) return 72;
        const auto remaining = written - target - held;
        return remaining >= -12 && remaining <= 12 ? 72 + remaining : 72;
    }
};
} // namespace usb16x16::owner
