// Mac-side test of the Dante source ring (net_mix.hpp).
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I ../../dsp-core/include
//       -o /tmp/net_mix_test net_mix_test.cpp && /tmp/net_mix_test
// (one line)
#include "net_mix.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

using usb16x16::owner::NetSourceRing;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

// A sample that names its capture position and channel, never zero.
std::int32_t mark(std::uint64_t capture_pos, std::size_t channel) {
    return static_cast<std::int32_t>(((capture_pos % 1000000) + 1) * 64 + channel) << 8;
}

std::vector<std::int32_t> captured(std::uint64_t first, std::size_t frames, std::size_t channels) {
    std::vector<std::int32_t> block(frames * channels);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t c = 0; c < channels; ++c) block[frame * channels + c] = mark(first + frame, c);
    }
    return block;
}

// Does `block` (read at playback position `first`) hold exactly the capture marks for
// positions first - D.., channel by channel? Positions before D (nothing was captured
// for them: the start-up gap) must be silence.
bool holds(const std::vector<std::int32_t>& block, std::uint64_t first, std::int64_t offset, std::size_t channels) {
    for (std::size_t frame = 0; frame < block.size() / channels; ++frame) {
        const std::uint64_t position = first + frame;
        const bool gap = position < static_cast<std::uint64_t>(offset);
        for (std::size_t c = 0; c < channels; ++c) {
            const std::int32_t want = gap ? 0 : mark(position - static_cast<std::uint64_t>(offset), c);
            if (block[frame * channels + c] != want) return false;
        }
    }
    return true;
}

bool silent(const std::vector<std::int32_t>& block) {
    for (const std::int32_t v : block) {
        if (v != 0) return false;
    }
    return true;
}

void test_offset_and_calibration() {
    auto ring = std::make_unique<NetSourceRing>();
    check(ring->channels() == 16, "the default width is 16");
    check(!ring->calibrated(), "not calibrated at construction");
    check(ring->calibrate(100, 40, 128, 80) && ring->offset_frames() == 40 - 100 + 128 + 80, "D = playback - capture + lead + margin");
    check(!ring->calibrate(0, 0, 900, 200), "a lead and margin over half the ring are refused");
    check(ring->calibrated() && ring->offset_frames() == 148, "and the refusal leaves the calibration as it was");
    check(!ring->set_channels(0) && !ring->set_channels(33), "widths outside 1..32 are refused");
    check(ring->set_channels(32) && ring->channels() == 32 && !ring->calibrated(), "a width change forgets the calibration");

    // Nothing is stored before calibration.
    auto other = std::make_unique<NetSourceRing>();
    const auto block = captured(0, 32, 16);
    other->write(0, block.data(), 32);
    std::vector<std::int32_t> out(32 * 16, 7);
    other->read(0, out.data(), 32);
    check(silent(out) && other->underruns() == 0, "uncalibrated: silence, and no underrun counted");
}

// Dante delivers 32 or 64 frames at a time; USB blocks are 48; the idle grid reads any length.
void test_chunk_mismatch(std::size_t channels, std::size_t dante_chunk) {
    auto ring = std::make_unique<NetSourceRing>();
    check(ring->set_channels(channels), "the width is accepted");
    const std::uint64_t lead = 128;
    const std::uint64_t margin = dante_chunk + 96 + 16;
    check(ring->calibrate(0, 0, lead, margin), "calibrated");
    const std::int64_t d = ring->offset_frames();
    std::uint64_t captured_to = 0;   // capture position after the newest frame written
    std::uint64_t played_to = 0;     // playback position after the newest frame read
    std::uint64_t clock = 0;
    const std::size_t reads[] = {48, 48, 17, 48, 1, 63, 48, 48, 30};
    bool all = true;
    bool any_audio = false;
    std::size_t r = 0;
    while (clock < 20000) {
        ++clock;
        // The capture delivers whole chunks when the clock passes them.
        while (captured_to + dante_chunk <= clock) {
            const auto block = captured(captured_to, dante_chunk, channels);
            ring->write(captured_to, block.data(), dante_chunk);
            captured_to += dante_chunk;
        }
        // The reader keeps up to clock + lead, in blocks of varying size.
        while (played_to + reads[r % std::size(reads)] <= clock + lead) {
            const std::size_t n = reads[r++ % std::size(reads)];
            std::vector<std::int32_t> out(n * channels);
            ring->read(played_to, out.data(), n);
            all = all && holds(out, played_to, d, channels);
            any_audio = any_audio || played_to >= static_cast<std::uint64_t>(d);
            played_to += n;
        }
    }
    check(any_audio && all, "every frame read is the frame captured at position - D, channel for channel");
    check(ring->underruns() == 0 && ring->overruns() == 0 && ring->late() == 0,
          "with D covering the chunk and the read jitter: no underrun, overrun or late frame");
    check(played_to > NetSourceRing::kCapacityFrames * 4, "and the run wrapped the ring several times");
}

void test_missing_frames_are_silence() {
    auto ring = std::make_unique<NetSourceRing>();
    ring->calibrate(0, 0, 128, 112);   // D = 240
    const auto first = captured(0, 64, 16);
    ring->write(0, first.data(), 64);
    // Capture positions 64..127 never arrive (a lost packet run); 128..191 do.
    const auto third = captured(128, 64, 16);
    ring->write(128, third.data(), 64);
    std::vector<std::int32_t> out(192 * 16);
    ring->read(240, out.data(), 192);
    const std::vector<std::int32_t> a(out.begin(), out.begin() + 64 * 16);
    const std::vector<std::int32_t> gap(out.begin() + 64 * 16, out.begin() + 128 * 16);
    const std::vector<std::int32_t> c(out.begin() + 128 * 16, out.end());
    check(holds(a, 240, 240, 16) && holds(c, 240 + 128, 240, 16), "the frames that arrived are in place");
    check(silent(gap), "the frames that did not are zero");
    check(ring->underruns() == 64, "and each missing frame is one underrun");

    // Reading the same positions again: consumed, so silence (and more underruns).
    std::vector<std::int32_t> again(64 * 16, 5);
    ring->read(240, again.data(), 64);
    check(silent(again), "a frame is played once: a second read of it is silence");
    check(ring->late() == 0, "nothing late so far");
    // A frame written behind the reader is dropped and counted late.
    ring->write(0, first.data(), 1);
    check(ring->late() == 1, "a write behind the reader is late");
}

void test_start_gap_is_not_underrun() {
    auto ring = std::make_unique<NetSourceRing>();
    ring->calibrate(0, 0, 128, 80);   // D = 208
    std::vector<std::int32_t> out(208 * 16);
    ring->read(0, out.data(), 208);
    check(silent(out) && ring->underruns() == 0, "positions before anything was written are not underruns");
    const auto block = captured(0, 64, 16);
    ring->write(0, block.data(), 64);
    std::vector<std::int32_t> early(10 * 16);
    ring->read(208, early.data(), 10);
    check(holds(early, 208, 208, 16) && ring->underruns() == 0, "the first written frames read in place");
}

void test_overrun_and_lap() {
    auto ring = std::make_unique<NetSourceRing>();
    ring->calibrate(0, 0, 128, 112);   // D = 240
    // The reader stalls: the writer laps unread frames.
    for (std::uint64_t q = 0; q < NetSourceRing::kCapacityFrames + 64; q += 64) {
        const auto block = captured(q, 64, 16);
        ring->write(q, block.data(), 64);
    }
    check(ring->overruns() == 64, "frames overwritten before the reader reached them are overruns");
    // The lapped positions read as silence, never as the newer frame in their slot.
    std::vector<std::int32_t> out(64 * 16, 3);
    ring->read(240, out.data(), 64);
    check(silent(out), "a lapped slot never leaks the frame that replaced it");
    // advance(): frames another path played past are not overruns when overwritten.
    auto quiet = std::make_unique<NetSourceRing>();
    quiet->calibrate(0, 0, 128, 112);
    for (std::uint64_t q = 0; q < 3 * NetSourceRing::kCapacityFrames; q += 64) {
        const auto block = captured(q, 64, 16);
        quiet->write(q, block.data(), 64);
        quiet->advance(q + 64 + 240 - 128);   // the playback pointer, behind what was written
    }
    check(quiet->overruns() == 0 && quiet->late() == 0, "with the pointer advanced by another path nothing is counted");
}

// The owner's sequence: idle render, USB prime (skip rendered, then the primed block), USB flow, USB stop.
void test_continuity_across_transitions() {
    auto ring = std::make_unique<NetSourceRing>();
    ring->set_channels(32);
    const std::uint64_t lead = 128;
    ring->calibrate(0, 0, lead, 64 + 96 + 16);
    const std::int64_t d = ring->offset_frames();
    std::uint64_t captured_to = 0;
    std::uint64_t appl = lead;   // the silent lead committed at start
    ring->advance(appl);
    std::uint64_t clock = 0;
    bool continuous = true;
    std::uint64_t audible_from = 0;
    auto deliver = [&] {
        while (captured_to + 64 <= clock) {
            const auto block = captured(captured_to, 64, 32);
            ring->write(captured_to, block.data(), 64);
            captured_to += 64;
        }
    };
    auto take = [&](std::size_t n) {
        std::vector<std::int32_t> out(n * 32);
        ring->read(appl, out.data(), n);
        continuous = continuous && holds(out, appl, d, 32);
        if (audible_from == 0 && appl + n > static_cast<std::uint64_t>(d)) audible_from = std::max<std::uint64_t>(appl, d);
        appl += n;
    };
    // Idle: a 1 ms grid tops up to clock + lead (48 frames a tick, any remainder).
    for (int tick = 0; tick < 200; ++tick) {
        clock += 48;
        deliver();
        if (appl < clock + lead) take(static_cast<std::size_t>(clock + lead - appl));
    }
    // USB prime: depth found under the lead, a skip rendered from the ring, then the 48-frame block.
    clock += 20;
    deliver();
    const std::uint64_t depth = appl - clock;
    const std::uint64_t room = lead - depth;
    const std::uint64_t block_take = std::min<std::uint64_t>(48, room);
    if (room > block_take) take(static_cast<std::size_t>(room - block_take));
    take(static_cast<std::size_t>(block_take));
    check(appl == clock + lead, "the prime lands the pointer exactly the lead ahead");
    // USB flow: 48-frame blocks, the clock wandering a few frames either way.
    for (int block = 0; block < 400; ++block) {
        clock += 48 + (block % 5 == 0 ? 1 : 0) - (block % 7 == 0 ? 1 : 0);
        deliver();
        take(48);
    }
    // USB stop: back to the idle grid, from wherever the pointer is.
    for (int tick = 0; tick < 200; ++tick) {
        clock += 48;
        deliver();
        if (appl < clock + lead) take(static_cast<std::size_t>(clock + lead - appl));
    }
    check(audible_from == static_cast<std::uint64_t>(d), "the Dante side is heard from position D on");
    check(continuous, "every position from idle through prime, flow and stop plays its own captured frame");
    check(ring->underruns() == 0 && ring->overruns() == 0 && ring->late() == 0, "with nothing lost or doubled");
}

}  // namespace

int main() {
    test_offset_and_calibration();
    test_chunk_mismatch(16, 32);
    test_chunk_mismatch(16, 64);
    test_chunk_mismatch(32, 32);
    test_chunk_mismatch(32, 64);
    test_chunk_mismatch(8, 64);
    test_missing_frames_are_silence();
    test_start_gap_is_not_underrun();
    test_overrun_and_lap();
    test_continuity_across_transitions();
    std::printf(failures == 0 ? "net_mix_test: all passed\n" : "net_mix_test: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
