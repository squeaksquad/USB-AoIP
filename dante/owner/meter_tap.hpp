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
// Widths (Control Room sources, milestone A5): each tap has its own channel
// count, 1..kMaxMeterChannels (32), 16 by default; the Dante capture tap is as
// wide as the Dante receive side. A TAP line lists as many values as its tap
// has channels, so a file whose taps are all 16 wide is byte for byte the file
// it always was. A tap wider than 16 is two of the bridge core's 16-channel
// LevelMeters side by side, fed the same frames, so their windows close
// together and the reader takes both halves of one window or neither.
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

constexpr std::size_t kMaxMeterChannels = 32;

// One tap: up to kMaxMeterChannels channels on one or two LevelMeters.
class MeterTap {
public:
    static constexpr std::size_t kMaxFrames = 1024;

    struct Snapshot {
        std::uint64_t sequence{};
        std::uint64_t position{};
        std::uint32_t frames{};
        std::size_t channels{kChannels};
        std::array<float, kMaxMeterChannels> peak{};
        std::array<double, kMaxMeterChannels> sum_squares{};
        std::array<std::uint64_t, kMaxMeterChannels> clipped{};
    };

    explicit MeterTap(std::size_t window_frames = LevelMeter::kDefaultWindowFrames, std::size_t channels = kChannels) noexcept
        : low_(window_frames), high_(window_frames) {
        set_channels(channels);
    }

    // Before the loop. False, and nothing changed, outside 1..kMaxMeterChannels.
    bool set_channels(std::size_t channels) noexcept {
        if (channels == 0 || channels > kMaxMeterChannels) return false;
        channels_ = channels;
        return true;
    }
    [[nodiscard]] std::size_t channels() const noexcept { return channels_; }

    // `frames` interleaved frames of channels() floats. At 16 channels the
    // block goes to the LevelMeter as it is, as it always did.
    void observe(const float* interleaved, std::size_t frames) noexcept {
        if (channels_ == kChannels) {
            low_.observe(interleaved, frames);
            return;
        }
        if (frames == 0 || frames > kMaxFrames) return;
        const std::size_t low = std::min(channels_, kChannels);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const float* const row = interleaved + frame * channels_;
            float* const a = low_block_.data() + frame * kChannels;
            float* const b = high_block_.data() + frame * kChannels;
            for (std::size_t c = 0; c < kChannels; ++c) {
                a[c] = c < low ? row[c] : 0.0F;
                b[c] = kChannels + c < channels_ ? row[kChannels + c] : 0.0F;
            }
        }
        low_.observe(low_block_.data(), frames);
        if (channels_ > kChannels) high_.observe(high_block_.data(), frames);
    }

    // The last published window, both halves of the same one. False until one
    // has been published or when a consistent copy could not be taken.
    [[nodiscard]] bool read(Snapshot& out) const noexcept {
        for (int attempt = 0; attempt < 8; ++attempt) {
            LevelMeter::Snapshot a{};
            if (!low_.read(a)) return false;
            LevelMeter::Snapshot b{};
            if (channels_ > kChannels && (!high_.read(b) || b.sequence != a.sequence)) continue;
            out.sequence = a.sequence;
            out.position = a.position;
            out.frames = a.frames;
            out.channels = channels_;
            for (std::size_t c = 0; c < kMaxMeterChannels; ++c) {
                const LevelMeter::Snapshot& half = c < kChannels ? a : b;
                const std::size_t at = c % kChannels;
                const bool used = c < channels_;
                out.peak[c] = used ? half.peak[at] : 0.0F;
                out.sum_squares[c] = used ? half.sum_squares[at] : 0.0;
                out.clipped[c] = used ? half.clipped[at] : 0;
            }
            return true;
        }
        return false;
    }

    [[nodiscard]] std::size_t window_frames() const noexcept { return low_.window_frames(); }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return low_.sequence(); }

private:
    std::size_t channels_{kChannels};
    LevelMeter low_;
    LevelMeter high_;
    // Only for a tap that is not 16 wide: its block split into two 16-wide ones.
    std::array<float, kMaxFrames * kChannels> low_block_{};
    std::array<float, kMaxFrames * kChannels> high_block_{};
};

class OwnerMeters {
public:
    static constexpr std::size_t kMaxFrames = MeterTap::kMaxFrames;

    // A window is 50 ms at whatever rate the owner runs (--rate): 2400 frames
    // at 48 kHz, as the bridge's, 4800 at 96 kHz, 2205 at 44.1 kHz. The page
    // reads window_frames from the file and never assumes it.
    static constexpr std::size_t window_frames_for(unsigned rate) noexcept { return rate / 20; }

    explicit OwnerMeters(unsigned rate = 48000) noexcept
        : usb_capture(window_frames_for(rate)),
          dante_playback(window_frames_for(rate)),
          dante_capture(window_frames_for(rate)),
          monitor_in(window_frames_for(rate)),
          gr_window_frames_(window_frames_for(rate)) {}

    struct GrSnapshot {
        std::uint64_t sequence{};
        double gate_db{0.0};
        double comp_db{0.0};
    };

    // Configure gain-reduction meter slots from the loaded artifact's strip
    // specs (off the audio path, before the loop starts).
    void configure_strips(const std::vector<StripSpec>& specs) {
        strip_count_ = std::min(specs.size(), kMaxStrips);
        monitor_gr_count_ = 0;
        print_gr_count_ = 0;
        for (std::size_t i = 0; i < strip_count_; ++i) {
            auto& slot = gr_slots_[i];
            slot.source_id = specs[i].source_id;
            slot.frames_acc = 0;
            slot.min_gate_db = 0.0;
            slot.min_comp_db = 0.0;
            slot.pub_seq.store(0, std::memory_order_relaxed);
            slot.pub_gate_db.store(0.0, std::memory_order_relaxed);
            slot.pub_comp_db.store(0.0, std::memory_order_relaxed);
            slot.version.store(0, std::memory_order_relaxed);
            slot.seq_atomic.store(0, std::memory_order_relaxed);
            if (specs[i].tap == StripTap::monitor) {
                monitor_gr_slot_[monitor_gr_count_++] = i;
            } else {
                print_gr_slot_[print_gr_count_++] = i;
            }
        }
    }

    [[nodiscard]] std::size_t strip_count() const noexcept { return strip_count_; }
    [[nodiscard]] const std::string& strip_source_id(std::size_t i) const noexcept { return gr_slots_[i].source_id; }
    [[nodiscard]] std::uint64_t strip_sequence(std::size_t i) const noexcept {
        return i < strip_count_ ? gr_slots_[i].seq_atomic.load(std::memory_order_acquire) : 0;
    }
    [[nodiscard]] bool read_strip_gr(std::size_t i, GrSnapshot& out) const noexcept {
        if (i >= strip_count_) return false;
        const auto& slot = gr_slots_[i];
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t v1 = slot.version.load(std::memory_order_acquire);
            if ((v1 & 1U) != 0U) continue;
            const GrSnapshot copy{
                slot.pub_seq.load(std::memory_order_relaxed),
                slot.pub_gate_db.load(std::memory_order_relaxed),
                slot.pub_comp_db.load(std::memory_order_relaxed),
            };
            std::atomic_thread_fence(std::memory_order_acquire);
            const std::uint64_t v2 = slot.version.load(std::memory_order_relaxed);
            if (v1 == v2) {
                out = copy;
                return copy.sequence > 0;
            }
        }
        return false;
    }

    // Audio thread: observe one block's min GR for Bank A (monitor) or Bank B (print).
    void observe_monitor_gr(std::size_t bank_idx, StripGr gr, std::size_t frames) noexcept {
        if (bank_idx < monitor_gr_count_) observe_gr_slot(monitor_gr_slot_[bank_idx], gr, frames);
    }
    void observe_print_gr(std::size_t bank_idx, StripGr gr, std::size_t frames) noexcept {
        if (bank_idx < print_gr_count_) observe_gr_slot(print_gr_slot_[bank_idx], gr, frames);
    }

    MeterTap usb_capture;
    MeterTap dante_playback;
    MeterTap dante_capture;
    MeterTap monitor_in;

    // A block of the owner's integers into one tap, or two when both see the
    // same samples (they must be as wide: the first tap's width is the block's).
    void observe(const std::int32_t* interleaved, std::size_t frames, MeterTap& first, MeterTap* second = nullptr) noexcept {
        if (frames == 0 || frames > kMaxFrames) return;
        const std::size_t samples = frames * first.channels();
        for (std::size_t i = 0; i < samples; ++i) float_[i] = s32_to_float(interleaved[i]);
        first.observe(float_.data(), frames);
        if (second != nullptr && second->channels() == first.channels()) second->observe(float_.data(), frames);
    }

private:
    struct GrSlot {
        std::string source_id;
        std::size_t frames_acc{0};
        double min_gate_db{0.0};
        double min_comp_db{0.0};
        alignas(64) std::atomic<std::uint64_t> version{0};
        std::atomic<std::uint64_t> pub_seq{0};
        std::atomic<double> pub_gate_db{0.0};
        std::atomic<double> pub_comp_db{0.0};
        std::atomic<std::uint64_t> seq_atomic{0};
    };

    void observe_gr_slot(std::size_t slot_idx, StripGr gr, std::size_t frames) noexcept {
        if (frames == 0 || slot_idx >= strip_count_) return;
        auto& slot = gr_slots_[slot_idx];
        if (gr.gate_db < slot.min_gate_db) slot.min_gate_db = gr.gate_db;
        if (gr.comp_db < slot.min_comp_db) slot.min_comp_db = gr.comp_db;
        slot.frames_acc += frames;
        if (slot.frames_acc >= gr_window_frames_) {
            const std::uint64_t v = slot.version.load(std::memory_order_relaxed);
            slot.version.store(v + 1U, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            const std::uint64_t next_seq = slot.pub_seq.load(std::memory_order_relaxed) + 1U;
            slot.pub_seq.store(next_seq, std::memory_order_relaxed);
            slot.pub_gate_db.store(slot.min_gate_db, std::memory_order_relaxed);
            slot.pub_comp_db.store(slot.min_comp_db, std::memory_order_relaxed);
            slot.version.store(v + 2U, std::memory_order_release);
            slot.seq_atomic.store(next_seq, std::memory_order_release);
            slot.frames_acc = 0;
            slot.min_gate_db = 0.0;
            slot.min_comp_db = 0.0;
        }
    }

    std::size_t gr_window_frames_{2400};
    std::size_t strip_count_{0};
    std::size_t monitor_gr_count_{0};
    std::size_t print_gr_count_{0};
    std::array<GrSlot, kMaxStrips> gr_slots_{};
    std::array<std::size_t, kMaxStrips> monitor_gr_slot_{};
    std::array<std::size_t, kMaxStrips> print_gr_slot_{};
    std::array<float, kMaxFrames * kMaxMeterChannels> float_{};
};

class MeterPublisher {
public:
    MeterPublisher(const OwnerMeters& meters, std::string path) : meters_(meters), path_(std::move(path)) {
        clock_gettime(CLOCK_MONOTONIC, &born_);
        // Four TAP lines of up to 32 values three ways fit with room: after
        // the first write the text is built in place, with no allocation.
        text_.reserve(16384);
    }

    // 10 log10 of a mean square in dBFS (the RMS level without the square
    // root), floored as amplitude_to_dbfs floors.
    [[nodiscard]] static double mean_square_to_dbfs(const double mean_square, const double floor_db = -144.0) noexcept {
        if (!(mean_square > 0.0)) return floor_db;
        return std::max(floor_db, 10.0 * std::log10(mean_square));
    }

    // Write the file if any tap has closed a window since the last write. True when it wrote.
    bool poll() {
        const MeterTap* const taps[kTaps] = {&meters_.usb_capture, &meters_.dante_playback, &meters_.dante_capture,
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
        const std::size_t strips = meters_.strip_count();
        for (std::size_t i = 0; i < strips; ++i) {
            if (meters_.strip_sequence(i) == last_gr_sequence_[i]) continue;
            if (meters_.read_strip_gr(i, gr_snapshots_[i]) && gr_snapshots_[i].sequence != last_gr_sequence_[i]) {
                last_gr_sequence_[i] = gr_snapshots_[i].sequence;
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
            const MeterTap::Snapshot& snapshot = snapshots_[tap];
            // The tap's own width, also for a tap that has published nothing yet.
            const std::size_t channels = taps[tap]->channels();
            append("TAP stage=%s seq=%" PRIu64 " frames=%" PRIu32 " position=%" PRIu64 " peak_dbfs=", kStages[tap],
                   snapshot.sequence, snapshot.frames, snapshot.position);
            for (std::size_t channel = 0; channel < channels; ++channel) {
                append(channel == 0 ? "%.1f" : ",%.1f", amplitude_to_dbfs(snapshot.peak[channel]));
            }
            text_ += " rms_dbfs=";
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const double mean_square =
                    snapshot.frames == 0 ? 0.0 : snapshot.sum_squares[channel] / static_cast<double>(snapshot.frames);
                append(channel == 0 ? "%.1f" : ",%.1f", mean_square_to_dbfs(mean_square));
            }
            text_ += " clip=";
            for (std::size_t channel = 0; channel < channels; ++channel) {
                append(channel == 0 ? "%" PRIu64 : ",%" PRIu64, snapshot.clipped[channel]);
            }
            text_ += '\n';
        }
        for (std::size_t i = 0; i < strips; ++i) {
            const auto& snap = gr_snapshots_[i];
            const double g = snap.gate_db == 0.0 ? 0.0 : snap.gate_db;
            const double c = snap.comp_db == 0.0 ? 0.0 : snap.comp_db;
            append("GR source=%s seq=%" PRIu64 " gate_db=%.1f comp_db=%.1f\n",
                   meters_.strip_source_id(i).c_str(), snap.sequence, g, c);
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
    std::array<MeterTap::Snapshot, kTaps> snapshots_{};
    std::array<std::uint64_t, kTaps> last_sequence_{};
    std::array<OwnerMeters::GrSnapshot, kMaxStrips> gr_snapshots_{};
    std::array<std::uint64_t, kMaxStrips> last_gr_sequence_{};
    std::uint64_t writes_{0};
    std::uint64_t failures_{0};
    std::string text_;
};

}  // namespace usb16x16::owner
