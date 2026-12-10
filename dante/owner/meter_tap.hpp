// The owner's level meters: the bridge core's LevelMeter on up to four points
// of the path, and the publisher that writes them to a file in the bridge's
// format (METERS v=1, one TAP line per stage), so one reader serves both.
//
//   usb-capture     what the host sent, before the DSP stage
//   dante-playback  what goes to Dante, after the stage and the monitor gains
//                   (the same samples as usb-capture when there is no preset)
//   dante-capture   what Dante returned; it goes to the host unchanged
//   monitor-in      what the stage delivers before the monitor gains (pre-
//                   fader): observed only with a preset that has a monitor
//                   section, and its TAP line, the fourth and last, is written
//                   only once it has closed a window, so every other
//                   configuration's file is the three lines it always was
//
// The outgoing taps see the blocks that go out: nothing while the outgoing
// direction is idle or priming. The clip count on dante-playback is of the
// float samples before the converter saturates them, which is the stage
// driving its output past full scale.
//
// Real-time contract, as LevelMeter's: observe() on the loop thread, fixed
// storage, no allocation, lock or syscall. MeterPublisher is for a thread
// that is never the loop.
//
// No ALSA here, so meter_tap_test.cpp builds and runs on the Mac.
#pragma once

#include "atomic_file.hpp"
#include "usb16x16/bridge_core.hpp"

#include <time.h>

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdarg>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace usb16x16::owner {

class OwnerMeters {
public:
    static constexpr std::size_t kMaxFrames = 1024;

    // A window is 50 ms at whatever rate the owner runs (--rate): 2400 frames
    // at 48 kHz, as the bridge's, 4800 at 96 kHz, 2205 at 44.1 kHz. The page
    // reads window_frames from the file and never assumes it.
    static constexpr std::size_t window_frames_for(unsigned rate) noexcept { return rate / 20; }

    explicit OwnerMeters(unsigned rate = 48000) noexcept
        : usb_capture(window_frames_for(rate)),
          dante_playback(window_frames_for(rate)),
          dante_capture(window_frames_for(rate)),
          monitor_in(window_frames_for(rate)) {}

    LevelMeter usb_capture;
    LevelMeter dante_playback;
    LevelMeter dante_capture;
    LevelMeter monitor_in;

    // A block of the owner's integers into one meter, or two when both see the same samples.
    void observe(const std::int32_t* interleaved, std::size_t frames, LevelMeter& first, LevelMeter* second = nullptr) noexcept {
        if (frames == 0 || frames > kMaxFrames) return;
        const std::size_t samples = frames * kChannels;
        for (std::size_t i = 0; i < samples; ++i) float_[i] = s32_to_float(interleaved[i]);
        first.observe(float_.data(), frames);
        if (second != nullptr) second->observe(float_.data(), frames);
    }

private:
    std::array<float, kMaxFrames * kChannels> float_{};
};

class MeterPublisher {
public:
    MeterPublisher(const OwnerMeters& meters, std::string path) : meters_(meters), path_(std::move(path)) {
        clock_gettime(CLOCK_MONOTONIC, &born_);
        // Four TAP lines of sixteen values three ways fit with room: after the
        // first write the text is built in place, with no allocation.
        text_.reserve(8192);
    }

    // 10 log10 of a mean square in dBFS (the RMS level without the square
    // root), floored as amplitude_to_dbfs floors.
    [[nodiscard]] static double mean_square_to_dbfs(const double mean_square, const double floor_db = -144.0) noexcept {
        if (!(mean_square > 0.0)) return floor_db;
        return std::max(floor_db, 10.0 * std::log10(mean_square));
    }

    // Write the file if any tap has closed a window since the last write. True when it wrote.
    bool poll() {
        const LevelMeter* const taps[kTaps] = {&meters_.usb_capture, &meters_.dante_playback, &meters_.dante_capture,
                                               &meters_.monitor_in};
        // monitor-in only once it has been observed (a monitor-section preset).
        const std::size_t count = meters_.monitor_in.sequence() > 0 ? kTaps : kTaps - 1;
        bool moved = false;
        for (std::size_t tap = 0; tap < count; ++tap) {
            // No window closed since the last read: the published copy is the one
            // already held, so skip the seqlock read altogether.
            if (taps[tap]->sequence() == last_sequence_[tap]) continue;
            if (taps[tap]->read(snapshots_[tap]) && snapshots_[tap].sequence != last_sequence_[tap]) {
                last_sequence_[tap] = snapshots_[tap].sequence;
                moved = true;
            }
        }
        if (!moved) return false;
        ++writes_;
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const long long elapsed_us = (now.tv_sec - born_.tv_sec) * 1000000LL + (now.tv_nsec - born_.tv_nsec) / 1000;
        static constexpr const char* kStages[kTaps] = {"usb-capture", "dante-playback", "dante-capture", "monitor-in"};
        // The text the ostringstream with std::fixed and precision 1 wrote, byte for
        // byte: "%.1f" for the levels, integers as integers.
        text_.clear();
        append("METERS v=1 t_us=%lld window_frames=%zu writes=%" PRIu64 "\n", elapsed_us, taps[0]->window_frames(),
               writes_);
        for (std::size_t tap = 0; tap < count; ++tap) {
            const LevelMeter::Snapshot& snapshot = snapshots_[tap];
            append("TAP stage=%s seq=%" PRIu64 " frames=%" PRIu32 " position=%" PRIu64 " peak_dbfs=", kStages[tap],
                   snapshot.sequence, snapshot.frames, snapshot.position);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                append(channel == 0 ? "%.1f" : ",%.1f", amplitude_to_dbfs(snapshot.peak[channel]));
            }
            text_ += " rms_dbfs=";
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const double mean_square =
                    snapshot.frames == 0 ? 0.0 : snapshot.sum_squares[channel] / static_cast<double>(snapshot.frames);
                append(channel == 0 ? "%.1f" : ",%.1f", mean_square_to_dbfs(mean_square));
            }
            text_ += " clip=";
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                append(channel == 0 ? "%" PRIu64 : ",%" PRIu64, snapshot.clipped[channel]);
            }
            text_ += '\n';
        }
        if (!write_file_atomically(path_, text_)) ++failures_;
        return true;
    }

    [[nodiscard]] std::uint64_t writes() const noexcept { return writes_; }
    [[nodiscard]] std::uint64_t failures() const noexcept { return failures_; }

private:
    static constexpr std::size_t kTaps = 4;

    // printf into the end of text_, through a small buffer on the stack (the
    // format attribute keeps the compiler checking every call's arguments).
    [[gnu::format(printf, 2, 3)]] void append(const char* format, ...) noexcept {
        char buffer[128];
        va_list arguments;
        va_start(arguments, format);
        const int length = std::vsnprintf(buffer, sizeof buffer, format, arguments);
        va_end(arguments);
        if (length > 0) text_.append(buffer, std::min(static_cast<std::size_t>(length), sizeof buffer - 1));
    }

    const OwnerMeters& meters_;
    std::string path_;
    timespec born_{};
    std::array<LevelMeter::Snapshot, kTaps> snapshots_{};
    std::array<std::uint64_t, kTaps> last_sequence_{};
    std::uint64_t writes_{0};
    std::uint64_t failures_{0};
    std::string text_;
};

}  // namespace usb16x16::owner
