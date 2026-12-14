// The Dante source ring (Control Room sources, milestone A5): what the Inferno
// capture delivers, held by the Inferno playback position it is to be played
// at, so the outgoing direction can mix the Dante side into what it renders
// whatever its own block size (USB blocks of 48, the idle grid's top-ups of
// any length) and whether or not the computer is streaming.
//
// Both Inferno PCMs run on one PTP clock, so a capture position and a playback
// position are one timeline with a fixed offset between them. calibrate() fixes
// that offset D once: the frame captured at position q is played at playback
// position q + D. D is chosen so that a frame is in the ring before any reader
// can ask for it: at calibration the reader can reach `playback_pos + tx_lead`
// (the clock plus the lead), and the newest frame captured is `capture_pos`, so
//
//     D = (playback_pos - capture_pos) + tx_lead + margin
//
// where the margin covers the capture's delivery granularity (a period) and the
// reader's block jitter. D is the Dante-source monitoring latency on top of
// Inferno's own; it adds nothing to the computer's round trip, which never
// passes through here.
//
// Each slot carries a stamp, the position it holds plus one (0 empty). A read
// takes a slot only when its stamp is the position asked for, and empties it,
// so a frame is played at most once and a slot the writer has not reached, or
// has lapped, reads as silence: old audio can never leak. Counters:
//   underruns  frames a reader asked for that were not there (after the first
//              frame written since calibration: the start-up gap is not one)
//   overruns   frames overwritten before the reader reached them
//   late       frames written behind the reader (already played past; dropped)
//
// Real-time contract: set_channels() and calibrate() before the loop or on the
// loop thread; write(), read() and advance() on the loop thread only. Fixed
// storage, no allocation, no lock, no syscall. One thread owns it: the owner's
// loop writes and reads in the same wake.
//
// No ALSA here, so net_mix_test.cpp builds and runs on the Mac.
#pragma once

#include "usb16x16/bridge_core.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace usb16x16::owner {

class NetSourceRing {
public:
    static constexpr std::size_t kCapacityFrames = 2048;
    static_assert((kCapacityFrames & (kCapacityFrames - 1)) == 0, "the capacity is a power of two");
    static constexpr std::size_t kMaxChannels = kMaxDanteRx;
    static constexpr std::size_t kDefaultChannels = 16;

    // The width of what is written and read (1..kMaxChannels). Empties the
    // ring and forgets the calibration. Before the loop.
    bool set_channels(std::size_t channels) noexcept {
        if (channels == 0 || channels > kMaxChannels) return false;
        channels_ = channels;
        clear();
        return true;
    }
    [[nodiscard]] std::size_t channels() const noexcept { return channels_; }

    // Fix D (see the header). False, and nothing changed, when the lead and the
    // margin leave the ring too little room to hold a frame from when it is
    // written to when it is read: they must be under half the capacity.
    bool calibrate(std::uint64_t capture_pos, std::uint64_t playback_pos, std::uint64_t tx_lead,
                   std::uint64_t margin) noexcept {
        const std::uint64_t ahead = tx_lead + margin;
        if (ahead >= kCapacityFrames / 2) return false;
        clear();
        offset_ = static_cast<std::int64_t>(playback_pos - capture_pos) + static_cast<std::int64_t>(ahead);
        calibrated_ = true;
        return true;
    }
    [[nodiscard]] bool calibrated() const noexcept { return calibrated_; }
    [[nodiscard]] std::int64_t offset_frames() const noexcept { return offset_; }

    // `frames` interleaved frames of channels() channels, the first captured at
    // capture position `capture_pos`. Nothing before calibration.
    void write(std::uint64_t capture_pos, const std::int32_t* interleaved, std::size_t frames) noexcept {
        if (!calibrated_ || frames == 0) return;
        const std::uint64_t first = capture_pos + static_cast<std::uint64_t>(offset_);
        if (!armed_) {
            armed_ = true;
            armed_from_ = first;
        }
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const std::uint64_t position = first + frame;
            if (position < read_until_) {
                ++late_;
                continue;
            }
            const std::size_t slot = static_cast<std::size_t>(position) & kMask;
            const std::uint64_t held = stamp_[slot];
            // An unread frame the reader has not passed yet is lost.
            if (held != 0 && held != position + 1 && held - 1 >= read_until_) ++overruns_;
            stamp_[slot] = position + 1;
            std::memcpy(&samples_[slot * channels_], interleaved + frame * channels_, channels_ * sizeof(std::int32_t));
        }
    }

    // The frames for playback positions [playback_pos, playback_pos + frames),
    // interleaved at channels() channels into `out`; a position not in the
    // ring is silence. Each position read is emptied.
    void read(std::uint64_t playback_pos, std::int32_t* out, std::size_t frames) noexcept {
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const std::uint64_t position = playback_pos + frame;
            const std::size_t slot = static_cast<std::size_t>(position) & kMask;
            std::int32_t* const row = out + frame * channels_;
            if (stamp_[slot] == position + 1) {
                std::memcpy(row, &samples_[slot * channels_], channels_ * sizeof(std::int32_t));
                stamp_[slot] = 0;
            } else {
                std::memset(row, 0, channels_ * sizeof(std::int32_t));
                if (armed_ && position >= armed_from_) ++underruns_;
            }
        }
        advance(playback_pos + frames);
    }

    // Every position below `playback_pos` has been played by some other path
    // (silence, or a block rendered without the Dante side): the reader has
    // passed it, so a frame there is not an overrun when it is overwritten,
    // and one written there later is late.
    void advance(std::uint64_t playback_pos) noexcept {
        if (playback_pos > read_until_) read_until_ = playback_pos;
    }

    [[nodiscard]] std::uint64_t underruns() const noexcept { return underruns_; }
    [[nodiscard]] std::uint64_t overruns() const noexcept { return overruns_; }
    [[nodiscard]] std::uint64_t late() const noexcept { return late_; }

private:
    static constexpr std::size_t kMask = kCapacityFrames - 1;

    void clear() noexcept {
        stamp_.fill(0);
        offset_ = 0;
        calibrated_ = false;
        armed_ = false;
        armed_from_ = 0;
        read_until_ = 0;
    }

    std::size_t channels_{kDefaultChannels};
    std::int64_t offset_{0};
    bool calibrated_{false};
    bool armed_{false};
    std::uint64_t armed_from_{0};
    std::uint64_t read_until_{0};
    std::uint64_t underruns_{0};
    std::uint64_t overruns_{0};
    std::uint64_t late_{0};
    std::array<std::uint64_t, kCapacityFrames> stamp_{};
    std::array<std::int32_t, kCapacityFrames * kMaxChannels> samples_{};
};

}  // namespace usb16x16::owner
