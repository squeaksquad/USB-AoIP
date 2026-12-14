// The owner's DSP stage on the outgoing direction (gadget capture to Dante).
//
// The owner carries samples as 24 bits in the top of an S32 and, without a
// preset, never converts them. With one, each block the outgoing direction is
// about to hand to Inferno goes S32 -> float -> DspStage -> 24-bit -> S32 here,
// with the bridge core's converters (inline): s32_to_float is exact for a
// 24-bit value, and float_to_s32_top24 is float_to_s24's rounding to nearest
// and saturation, which is what the bridge's 0 dBFS behaviour was proven with. The low byte is zero on the way out as it
// was on the way in.
//
// No ALSA here, so dsp_path_test.cpp builds and runs on the Mac.
//
// Real-time contract, as DspStage's: load() off the audio path, before the
// loop; process() and reset() allocate nothing, lock nothing, throw nothing.
//
// The monitor block (MonitorGains, phase 3) runs after the stage, on the same
// floats: per-output ramped gains for volume, dim, mute and solo. At its
// default (every gain 1, nothing ramping) it does not touch the block, so an
// owner that never publishes to it is bit-identical to one without it. It
// runs only when a preset is loaded, since without one the owner never
// converts the block to float. Its targets come from monitor_ctl.hpp, and a
// prime starts it from silence (prime_monitor) when the preset has a monitor
// section.
#pragma once

#include "usb16x16/bridge_core.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace usb16x16::owner {

class OutDsp {
public:
    // The owner's scratch: no block is longer.
    static constexpr std::size_t kMaxFrames = 1024;

    // Throws what DspStage::load throws, which includes an artifact compiled
    // for a rate other than `rate`, the owner's --rate. Before the loop only.
    void load(std::string_view artifact, unsigned rate = 48000) {
        stage_ = DspStage::load(artifact, rate);
        std::vector<StripSpec> print_specs;
        std::vector<StripParams> print_params;
        const auto& specs = stage_.strip_specs();
        const auto& params = stage_.strip_params();
        for (std::size_t i = 0; i < specs.size(); ++i) {
            if (specs[i].tap == StripTap::print) {
                print_specs.push_back(specs[i]);
                print_params.push_back(params[i]);
            }
        }
        if (!print_specs.empty()) {
            print_strips_.configure(std::move(print_specs), print_params, stage_.rate());
        } else {
            print_strips_ = StripBank{};
        }
    }

    [[nodiscard]] bool enabled() const noexcept { return stage_.loaded(); }
    [[nodiscard]] DspStage& stage() noexcept { return stage_; }
    [[nodiscard]] const DspStage& stage() const noexcept { return stage_; }
    [[nodiscard]] MonitorGains& monitor() noexcept { return monitor_; }
    [[nodiscard]] const MonitorGains& monitor() const noexcept { return monitor_; }
    [[nodiscard]] TalkbackMix& talkback() noexcept { return talkback_; }
    [[nodiscard]] const TalkbackMix& talkback() const noexcept { return talkback_; }
    [[nodiscard]] bool has_headphones() const noexcept {
        if (!stage_.loaded() || !stage_.has_monitor()) return false;
        for (const auto& set : stage_.monitor().sets) {
            if (set.kind == MonitorTopology::Kind::headphones) return true;
        }
        return false;
    }
    // Bank B: Dante RX print-tap input strips. Runs in place on Dante RX
    // before NetSourceRing and service_rx so monitoring and DAW hear the print.
    [[nodiscard]] bool has_print_strips() const noexcept { return !print_strips_.empty(); }
    [[nodiscard]] StripBank& print_strips() noexcept { return print_strips_; }
    [[nodiscard]] const StripBank& print_strips() const noexcept { return print_strips_; }
    bool process_print(std::int32_t* interleaved, std::size_t stride, std::size_t frames) noexcept {
        return print_strips_.process_interleaved_s32(interleaved, stride, frames);
    }
    void take_print() noexcept { print_strips_.take_params(); }

    // Filter state and delay lines to silence: at each prime, so a start never
    // carries the tail of whatever was playing before the gap.
    void reset() noexcept { stage_.reset(); }

    // At a prime, with a preset that has a monitor section (and only then):
    // take the monitor's published targets, then start every output from
    // silence ramping to them over `frames`, so a start or re-prime rises
    // from zero to the monitor's current gains and never plays a block at
    // MonitorGains' default unity first. The folds snap to their requests
    // first, so the rise is already folded rather than crossfading from full
    // for 10 ms. Without the section it does nothing at all: such an artifact
    // keeps today's behaviour exactly, with no fade-in. Loop thread (or
    // before the loop); no allocation.
    void prime_monitor(std::uint32_t frames) noexcept {
        if (!stage_.has_monitor()) return;
        stage_.snap_folds();
        monitor_.process(float_.data(), 0);
        monitor_.start_from_silence(frames);
    }

    // At a prime on the legacy path, with an artifact that has sources: the
    // source gains go straight to where the control thread last asked them to
    // be, with no ramp, so a start does not fade every source in from wherever
    // the gains stood when the last session ended. Takes a pending request
    // first. Reads only the stage's own state, so it is safe on the loop
    // thread (the monitor control's copy of the gains is the control
    // thread's). Without sources it does nothing.
    void snap_sources() noexcept {
        if (!stage_.has_sources()) return;
        stage_.process(nullptr, 0, nullptr, 0);   // takes what was published
        SourceGains targets;
        const std::size_t sets = std::min(stage_.monitor().sets.size(), kMaxMonitorSets);
        const std::size_t sources = std::min(stage_.monitor().sources.size(), kMaxSources);
        for (std::size_t set = 0; set < sets; ++set) {
            for (std::size_t source = 0; source < sources; ++source) {
                targets.gain[set][source] = stage_.source_gain_target(set, source);
            }
        }
        stage_.snap_source_gains(targets);
    }

    // Whether the loaded stage reads the Dante side at all.
    [[nodiscard]] bool has_net_sources() const noexcept { return stage_.loaded() && stage_.has_net_sources(); }

    // Take a published coefficient set, and the monitor's published targets,
    // without filtering anything: for the wakes on which no block goes out, so
    // a live update is not left waiting for audio (dsp_live.hpp). As cheap as
    // the atomic loads it is.
    void take() noexcept {
        stage_.process(float_.data(), 0);
        monitor_.process(float_.data(), 0);
        talkback_.process(nullptr, nullptr, 0, 0);
    }

    // `frames` of 16 interleaved channels, in place. Does nothing unloaded.
    void process(std::int32_t* interleaved, std::size_t frames) noexcept {
        if (!ready(frames)) return;
        to_float(interleaved, frames);
        filter(frames);
        monitor_gains(frames);
        from_float(interleaved, frames);
    }

    // process() in its steps, for a caller that meters the floats between
    // them (meter_tap.hpp) and times the steps apart. Only when ready(frames)
    // is true. A caller that leaves out monitor_gains has no monitor block,
    // which is what the point-of-record owner is.
    [[nodiscard]] bool ready(std::size_t frames) const noexcept {
        return stage_.loaded() && frames != 0 && frames <= kMaxFrames;
    }
    void to_float(const std::int32_t* interleaved, std::size_t frames) noexcept {
        const std::size_t samples = frames * kChannels;
        for (std::size_t i = 0; i < samples; ++i) float_[i] = s32_to_float(interleaved[i]);
    }
    void filter(std::size_t frames) noexcept { stage_.process(float_.data(), frames); }
    void monitor_gains(std::size_t frames) noexcept { monitor_.process(float_.data(), frames); }
    void from_float(std::int32_t* interleaved, std::size_t frames) noexcept {
        const std::size_t samples = frames * kChannels;
        // float_to_s24's value in the top 24 bits, without the three-byte round trip.
        for (std::size_t i = 0; i < samples; ++i) interleaved[i] = float_to_s32_top24(float_[i]);
    }
    // The block between the steps: the input after to_float, the output after
    // filter (the monitor-in tap, pre-fader) and then after monitor_gains.
    [[nodiscard]] const float* floats() const noexcept { return float_.data(); }

    // The wide path: `frames` of the 16 USB channels (`usb`, or silence when
    // null) and of `net_channels` Dante channels (`net`, or silence when null)
    // through the stage and the monitor gains into 16 interleaved channels at
    // `out`. Dante channels past the stage's declared width are ignored; the
    // stage's inputs the caller has none for read as silence. Does nothing
    // unloaded or over kMaxFrames. Same contract as process().
    void process_wide(const std::int32_t* usb, const std::int32_t* net, std::size_t net_channels, std::int32_t* out,
                      std::size_t frames) noexcept {
        if (!ready(frames)) return;
        to_float_wide(usb, net, net_channels, frames);
        filter_wide(frames);
        monitor_gains_wide(frames);
        from_float_wide(out, frames);
    }

    // process_wide() in its steps, as process()'s, for the owner's taps.
    void to_float_wide(const std::int32_t* usb, const std::int32_t* net, std::size_t net_channels,
                       std::size_t frames) noexcept {
        const std::size_t width = wide_inputs();
        const std::size_t net_width = std::min(width - kUsbChannels, net == nullptr ? std::size_t{0} : net_channels);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            float* const row = in_float_.data() + frame * width;
            if (usb != nullptr) {
                const std::int32_t* const source = usb + frame * kUsbChannels;
                for (std::size_t c = 0; c < kUsbChannels; ++c) row[c] = s32_to_float(source[c]);
            } else {
                for (std::size_t c = 0; c < kUsbChannels; ++c) row[c] = 0.0F;
            }
            std::size_t c = kUsbChannels;
            if (net_width != 0) {
                const std::int32_t* const source = net + frame * net_channels;
                for (std::size_t n = 0; n < net_width; ++n, ++c) row[c] = s32_to_float(source[n]);
            }
            for (; c < width; ++c) row[c] = 0.0F;
        }
    }
    void filter_wide(std::size_t frames) noexcept {
        stage_.process(in_float_.data(), wide_inputs(), out_float_.data(), frames);
    }
    void talkback_wide(const std::int32_t* net, std::size_t net_channels, std::size_t frames) noexcept {
        talkback_.process(out_float_.data(), net, net_channels, frames);
    }
    void monitor_gains_wide(std::size_t frames) noexcept { monitor_.process(out_float_.data(), frames); }
    void from_float_wide(std::int32_t* out, std::size_t frames) noexcept {
        const std::size_t samples = frames * kProgrammeChannels;
        for (std::size_t i = 0; i < samples; ++i) out[i] = float_to_s32_top24(out_float_[i]);
    }
    // The 16-wide programme block of the wide path: after filter_wide (pre-
    // fader) and then after monitor_gains_wide.
    [[nodiscard]] const float* wide_floats() const noexcept { return out_float_.data(); }

private:
    // The stage's physical input width (USB + Dante net; excludes internal ext
    // slots populated by Bank A monitor strips inside DspStage::process).
    [[nodiscard]] std::size_t wide_inputs() const noexcept {
        return std::clamp(stage_.physical_in_channels(), kUsbChannels, kUsbChannels + kMaxDanteRx);
    }

    DspStage stage_;
    StripBank print_strips_;
    MonitorGains monitor_;
    TalkbackMix talkback_;
    std::array<float, kMaxFrames * kChannels> float_{};
    // The wide path's scratch, sized once: no allocation in process_wide().
    std::array<float, kMaxFrames * (kUsbChannels + kMaxDanteRx)> in_float_{};
    std::array<float, kMaxFrames * kProgrammeChannels> out_float_{};
};

}  // namespace usb16x16::owner
