// Mac-side test of the owner's DSP adapter: the integer boundary around
// DspStage, not the filters (those are the bridge core's tests and the
// work/dsp-compiler harnesses).
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I ../../dsp-core/include
//       -o /tmp/dsp_path_test dsp_path_test.cpp ../../dsp-core/src/bridge_core.cpp && /tmp/dsp_path_test [ARTIFACT.dsp...]
// (one line)
// Each artifact named is loaded and run for a second of noise as well: it
// must load, keep the low byte zero and never wrap.
#include "dsp_path.hpp"

#include <cstdio>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using usb16x16::owner::OutDsp;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

constexpr std::size_t kChannels = usb16x16::kChannels;

// Every input to the output of the same number at `gain`, no filters, no delay.
std::string straight(double gain, unsigned rate = 48000) {
    std::string text = "usb16x16-dsp 1\npreset straight\nrate " + std::to_string(rate) +
                       "\nchannels 16\ninternal 16\nmaxdelay " + std::to_string(rate / 100) + "\nexpand 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " " + std::to_string(gain) + "\n";
    text += "branch 0\nassign 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "output 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " 0 1 0\n";
    return text + "end\n";
}

std::int32_t top24(std::int32_t value24) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(value24) << 8); }

std::vector<std::int32_t> noise(std::size_t frames, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<std::int32_t> any(-8388608, 8388607);
    std::vector<std::int32_t> block(frames * kChannels);
    for (auto& sample : block) sample = top24(any(rng));
    return block;
}

void test_unloaded_is_inert() {
    auto dsp = std::make_unique<OutDsp>();
    check(!dsp->enabled(), "an adapter with no preset is not enabled");
    auto block = noise(48, 1);
    const auto before = block;
    dsp->process(block.data(), 48);
    check(block == before, "an adapter with no preset leaves the block untouched");
}

void test_unity_is_bit_exact() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(1.0));
    check(dsp->enabled(), "a valid artifact enables the adapter");
    // Every code the format has at the extremes, then noise, in blocks of the sizes the owner sees.
    std::vector<std::int32_t> edges;
    for (const std::int32_t v : {0, 1, -1, 2, -2, 8388607, 8388606, -8388608, -8388607, 4194304, -4194304, 255, -256}) {
        for (std::size_t c = 0; c < kChannels; ++c) edges.push_back(top24(v));
    }
    auto block = edges;
    dsp->process(block.data(), block.size() / kChannels);
    check(block == edges, "unity carries the extreme 24-bit codes unchanged");
    for (const std::size_t frames : {std::size_t{1}, std::size_t{47}, std::size_t{48}, std::size_t{49}, std::size_t{96}, OutDsp::kMaxFrames}) {
        auto sent = noise(frames, static_cast<unsigned>(frames));
        const auto kept = sent;
        dsp->process(sent.data(), frames);
        check(sent == kept, "unity carries 24-bit noise unchanged at every block size");
    }
}

void test_gain_rounds_and_saturates() {
    auto half = std::make_unique<OutDsp>();
    half->load(straight(0.5));
    std::vector<std::int32_t> block(kChannels, top24(8388607));
    block[1] = top24(-8388608);
    block[2] = top24(3);
    half->process(block.data(), 1);
    check(block[0] == top24(4194304), "half of +full scale rounds to nearest (4194303.5 -> 4194304)");
    check(block[1] == top24(-4194304), "half of -full scale is exact");
    check(block[2] == top24(2), "1.5 rounds to even, as lrint does");
    bool low_byte_zero = true;
    auto sent = noise(480, 9);
    half->process(sent.data(), 480);
    for (const auto sample : sent) low_byte_zero = low_byte_zero && (sample & 0xFF) == 0;
    check(low_byte_zero, "the low byte is zero after a gain");

    auto twice = std::make_unique<OutDsp>();
    twice->load(straight(2.0));
    std::vector<std::int32_t> hot(kChannels, top24(8388607));
    hot[1] = top24(-8388608);
    hot[2] = top24(4194304);
    hot[3] = top24(-4194305);
    twice->process(hot.data(), 1);
    check(hot[0] == top24(8388607), "+6 dB on +full scale saturates, never wraps");
    check(hot[1] == top24(-8388608), "+6 dB on -full scale saturates, never wraps");
    check(hot[2] == top24(8388607), "exactly +1.0 saturates to the top code");
    check(hot[3] == top24(-8388608), "just past -1.0 saturates to the bottom code");
}

void test_reset_clears_state() {
    // One-sample delay on every output: the second block starts with the first's last frame unless reset.
    std::string text = straight(1.0);
    for (std::size_t at = text.find(" 0 1 0\n"); at != std::string::npos; at = text.find(" 0 1 0\n", at + 1)) text.replace(at, 7, " 1 1 0\n");
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(text);
    check(dsp->stage().delay_samples() == 1, "the delayed fixture reports its delay");
    std::vector<std::int32_t> first(kChannels, top24(1000));
    dsp->process(first.data(), 1);
    check(first[0] == 0, "a delayed output starts with silence");
    std::vector<std::int32_t> carried(kChannels, 0);
    dsp->process(carried.data(), 1);
    check(carried[0] == top24(1000), "the delay line carries from block to block");
    dsp->process(first.data(), 1);
    dsp->reset();
    std::vector<std::int32_t> after(kChannels, 0);
    dsp->process(after.data(), 1);
    check(after[0] == 0, "reset empties the delay line");
}

void test_oversized_block_is_refused() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(0.5));
    auto block = noise(OutDsp::kMaxFrames + 1, 3);
    const auto before = block;
    dsp->process(block.data(), OutDsp::kMaxFrames + 1);
    check(block == before, "a block longer than the scratch is left alone, not overrun");
}

void run_artifact(const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    auto dsp = std::make_unique<OutDsp>();
    try {
        dsp->load(text.str());
    } catch (const std::exception& error) {
        std::printf("FAIL: %s: %s\n", path, error.what());
        ++failures;
        return;
    }
    bool low_byte_zero = true;
    for (unsigned block = 0; block < 1000; ++block) {
        auto sent = noise(48, block);
        dsp->process(sent.data(), 48);
        for (const auto sample : sent) low_byte_zero = low_byte_zero && (sample & 0xFF) == 0;
    }
    check(low_byte_zero, "an artifact from the compiler keeps the low byte zero");
    std::printf("artifact %s: preset=\"%s\" internal=%zu biquads=%zu delay=%zu\n", path, dsp->stage().preset().c_str(),
                dsp->stage().internal_channels(), dsp->stage().biquad_count(), dsp->stage().delay_samples());
}

}  // namespace

// SAMPLE_RATE_DESIGN.md, step 3: the owner loads its preset at --rate. 48 kHz
// is the default; an artifact compiled for any other rate is refused before
// anything is opened, and the adapter stays off.
void test_rate_must_match() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(1.0));
    check(dsp->enabled() && dsp->stage().rate() == 48000, "the default rate is 48 kHz");
    for (const unsigned other : {44100U, 88200U, 96000U, 176400U, 192000U}) {
        auto refused = std::make_unique<OutDsp>();
        bool threw = false;
        try {
            refused->load(straight(1.0, other), 48000);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        check(threw && !refused->enabled(), "an artifact for another rate is refused at 48 kHz and the stage stays off");
    }
    bool threw = false;
    try {
        dsp->load(straight(1.0), 96000);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "a 48 kHz artifact is refused at 96 kHz");
    auto at96 = std::make_unique<OutDsp>();
    at96->load(straight(1.0, 96000), 96000);
    auto block = noise(48, 9);
    const auto before = block;
    at96->process(block.data(), 48);
    check(at96->stage().rate() == 96000 && block == before, "a 96 kHz artifact at 96 kHz runs, and unity stays bit-exact");
}

// The monitor block after the stage. At its default it is not there at all:
// a transparent preset stays bit-exact, through process() and through the
// three steps the point-of-record owner calls without monitor_gains.
void test_monitor_default_is_bit_exact() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(1.0));
    check(dsp->monitor().at_rest_unity(), "the adapter's monitor block starts at rest at unity");
    for (const std::size_t frames : {std::size_t{1}, std::size_t{48}, OutDsp::kMaxFrames}) {
        auto sent = noise(frames, 40 + static_cast<unsigned>(frames));
        const auto kept = sent;
        dsp->process(sent.data(), frames);
        check(sent == kept, "a transparent preset with the default monitor block is bit-exact");
        dsp->take();
        dsp->to_float(sent.data(), frames);
        dsp->filter(frames);
        dsp->from_float(sent.data(), frames);
        check(sent == kept, "the three steps without monitor_gains are bit-exact as before");
    }
}

void test_monitor_gain_scales() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(1.0));
    usb16x16::MonitorGains::Targets targets;
    targets.gain.fill(1.0);
    targets.ramp_frames.fill(1);
    targets.gain[0] = 0.5;
    targets.gain[2] = 0.0;
    std::string reason;
    check(dsp->monitor().publish(targets, reason), "a monitor publish through the adapter is accepted");
    dsp->take();
    check(dsp->monitor().generation() == 1, "take() takes the monitor's published set too");
    std::vector<std::int32_t> block(2 * kChannels, top24(4000));
    dsp->process(block.data(), 2);
    check(block[0] == top24(2000) && block[kChannels] == top24(2000), "output 1 at gain 0.5 is halved");
    check(block[2] == 0 && block[kChannels + 2] == 0, "output 3 at gain 0 is silent");
    check(block[1] == top24(4000) && block[kChannels + 15] == top24(4000), "outputs at unity are unchanged");
    bool low_byte_zero = true;
    auto sent = noise(480, 11);
    dsp->process(sent.data(), 480);
    for (const auto sample : sent) low_byte_zero = low_byte_zero && (sample & 0xFF) == 0;
    check(low_byte_zero, "the low byte is zero after a monitor gain");
}

// prime_monitor: with a monitor section a prime takes the published targets
// and rises from silence to them; without one it does nothing, no fade-in.
std::string with_monitor_section(const std::string& artifact) {
    return artifact.substr(0, artifact.size() - 4) +
           "monitor 1\nsets 2\nset mains speakers\nset phones headphones\nouts 3\nout 0 speaker 0\nout 1 speaker 0\n"
           "out 14 speaker 1\nexpandsets 16\n0\n0\n-\n-\n-\n-\n-\n-\n-\n-\n-\n-\n-\n-\n1\n-\nfolds 0\nend\n";
}

void test_prime_monitor() {
    usb16x16::MonitorGains::Targets targets;
    targets.gain.fill(1.0);
    targets.ramp_frames.fill(1);
    targets.gain[0] = 0.5;
    targets.gain[1] = 0.0;
    std::string reason;

    auto plain = std::make_unique<OutDsp>();
    plain->load(straight(1.0));
    plain->prime_monitor(480);
    auto sent = noise(480, 21);
    const auto kept = sent;
    plain->process(sent.data(), 480);
    check(sent == kept, "without a monitor section prime_monitor does nothing: no fade-in, bit-exact");
    check(plain->monitor().publish(targets, reason), "a publish to a plain adapter is accepted");
    plain->prime_monitor(480);
    check(plain->monitor().generation() == 0, "without a section prime_monitor does not even take a publish");

    auto dsp = std::make_unique<OutDsp>();
    dsp->load(with_monitor_section(straight(1.0)));
    check(dsp->stage().has_monitor(), "the fixture has a monitor section");
    check(dsp->monitor().publish(targets, reason), "targets published before the prime");
    dsp->prime_monitor(480);
    check(dsp->monitor().generation() == 1, "the prime takes the published targets");
    std::vector<std::int32_t> block(480 * kChannels, top24(4800));
    dsp->process(block.data(), 480);
    const auto at = [&](std::size_t frame, std::size_t channel) { return block[frame * kChannels + channel] >> 8; };
    check(at(0, 0) == 5 && at(0, 2) == 10 && at(0, 15) == 10, "the first frame after a prime is one step above silence");
    check(at(479, 0) == 2400 && at(479, 2) == 4800, "the last frame of the ramp is at the target");
    bool silent = true;
    bool rising = true;
    for (std::size_t frame = 0; frame < 480; ++frame) {
        silent = silent && at(frame, 1) == 0;
        if (frame > 0) rising = rising && at(frame, 2) >= at(frame - 1, 2);
        rising = rising && at(frame, 2) <= 4800 && at(frame, 0) <= 2400;
    }
    check(silent, "an output whose target is zero stays silent from the first frame");
    check(rising, "nothing plays above its target on the way up");

    auto fresh = std::make_unique<OutDsp>();
    fresh->load(with_monitor_section(straight(1.0)));
    fresh->prime_monitor(48);
    std::vector<std::int32_t> unity(48 * kChannels, top24(4800));
    fresh->process(unity.data(), 48);
    check((unity[0] >> 8) == 100 && (unity[47 * kChannels] >> 8) == 4800 && fresh->monitor().at_rest_unity(),
          "with nothing published a prime rises to unity and comes to rest there");

    // With a fold already requested, the prime snaps it: the rise is folded
    // from its first frame, never a 10 ms crossfade from full. Set 0 folds
    // outputs 0 and 1 to their mono sum (input 0 alone carries signal).
    auto folded = std::make_unique<OutDsp>();
    std::string text = with_monitor_section(straight(1.0));
    text.replace(text.find("folds 0\n"), 8, "folds 1\nfold 0 mono 4\n0 0 0.5\n0 1 0.5\n1 0 0.5\n1 1 0.5\n");
    folded->load(text);
    check(folded->stage().set_fold(0, 1), "the mono fold is requested before the prime");
    folded->prime_monitor(48);
    check(folded->stage().fold(0) == 1 && !folded->stage().fold_crossfading(0), "the prime snaps the fold");
    std::vector<std::int32_t> mono(480 * kChannels, 0);
    for (std::size_t frame = 0; frame < 480; ++frame) mono[frame * kChannels] = top24(4800);
    folded->process(mono.data(), 480);
    bool same = true;
    for (std::size_t frame = 0; frame < 480; ++frame) same = same && mono[frame * kChannels] == mono[frame * kChannels + 1];
    check(same && (mono[0] >> 8) != 0 && (mono[479 * kChannels] >> 8) == 2400,
          "every frame of the rise is folded: outputs 0 and 1 are equal from the first frame");
}

// ---- the wide path (milestone A5) ------------------------------------------------------

// One speakers set on outputs 1-16 playing its programme as it is; two sources,
// the computer (the 16 USB inputs) and a 16-channel Dante desk on Dante 1-16,
// onto the same programme slots. Both offered.
std::string sources_artifact() {
    std::string text = "usb16x16-dsp 1\npreset sources\nrate 48000\nchannels 16\ninternal 16\nmaxdelay 480\nexpand 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "branch 0\nassign 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "output 0\nmonitor 2\ninputs usb 16 net 16 ext 0\nsets 1\nset mains speakers\nouts 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += "out " + std::to_string(c) + " speaker 0\n";
    text += "sources 2\nsource usb usb 16 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "source desk net 16 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(16 + c) + " 1\n";
    text += "offers 2\n0 0\n0 1\nexpandsets 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += "0\n";
    return text + "folds 0\nend\n";
}

usb16x16::SourceGains gains(double usb, double desk) {
    usb16x16::SourceGains g;
    g.gain[0][0] = usb;
    g.gain[0][1] = desk;
    g.ramp_frames = 1;
    return g;
}

// Small 24-bit values, so that a sum of two is exact in float.
std::vector<std::int32_t> small(std::size_t frames, std::size_t channels, int seed) {
    std::vector<std::int32_t> block(frames * channels);
    for (std::size_t i = 0; i < block.size(); ++i) {
        block[i] = top24(static_cast<std::int32_t>((i * 7919 + static_cast<std::size_t>(seed) * 104729) % 200001) - 100000);
    }
    return block;
}

void test_wide_path() {
    auto legacy = std::make_unique<OutDsp>();
    auto wide = std::make_unique<OutDsp>();
    legacy->load(sources_artifact());
    wide->load(sources_artifact());
    check(wide->has_net_sources() && wide->stage().in_channels() == 32, "the fixture reads 16 USB and 16 Dante inputs");
    check(!std::make_unique<OutDsp>()->has_net_sources(), "an unloaded adapter has no Dante sources");

    // On its default (the computer at unity, the desk at 0) the legacy path is
    // bit-exact, and the wide path with USB only gives the same bits.
    for (const std::size_t frames : {std::size_t{1}, std::size_t{48}, std::size_t{63}, OutDsp::kMaxFrames}) {
        auto sent = noise(frames, 60 + static_cast<unsigned>(frames));
        const auto kept = sent;
        legacy->process(sent.data(), frames);
        check(sent == kept, "the legacy path on a sources artifact's default is bit-exact");
        std::vector<std::int32_t> out(frames * kChannels, 1);
        wide->process_wide(kept.data(), nullptr, 16, out.data(), frames);
        check(out == kept, "the wide path with USB only gives the legacy path's bits");
    }

    // Dante only: the computer off, the desk on.
    check(wide->stage().snap_source_gains(gains(0.0, 1.0)), "the desk alone");
    const auto net = small(48, 16, 1);
    std::vector<std::int32_t> out(48 * kChannels, 1);
    wide->process_wide(nullptr, net.data(), 16, out.data(), 48);
    check(out == net, "with USB null the desk's 16 channels play bit-exact on outputs 1-16");
    // A 32-wide Dante side: the stage reads its own 16, the rest is ignored.
    std::vector<std::int32_t> net32(48 * 32, top24(12345));
    for (std::size_t f = 0; f < 48; ++f) {
        for (std::size_t c = 0; c < 16; ++c) net32[f * 32 + c] = net[f * 16 + c];
    }
    wide->process_wide(nullptr, net32.data(), 32, out.data(), 48);
    check(out == net, "a 32-channel Dante block plays its first 16 where the stage reads them");
    // A narrower Dante side than the stage declares: the missing inputs are silence.
    std::vector<std::int32_t> net8(48 * 8);
    std::vector<std::int32_t> want(48 * kChannels, 0);
    for (std::size_t f = 0; f < 48; ++f) {
        for (std::size_t c = 0; c < 8; ++c) net8[f * 8 + c] = want[f * kChannels + c] = net[f * 16 + c];
    }
    wide->process_wide(nullptr, net8.data(), 8, out.data(), 48);
    check(out == want, "an 8-channel Dante block plays on 1-8 and the rest is silence");
    wide->process_wide(nullptr, nullptr, 16, out.data(), 48);
    check(out == std::vector<std::int32_t>(48 * kChannels, 0), "both sides null is silence");

    // Both: the programme is their sum.
    check(wide->stage().snap_source_gains(gains(1.0, 1.0)), "both sources");
    const auto usb = small(48, 16, 2);
    wide->process_wide(usb.data(), net.data(), 16, out.data(), 48);
    bool summed = true;
    for (std::size_t i = 0; i < out.size(); ++i) summed = summed && (out[i] >> 8) == (usb[i] >> 8) + (net[i] >> 8);
    check(summed, "USB and Dante together sum, sample for sample");

    // The steps give what process_wide gives, and the pre-fader block is the stage's output.
    wide->to_float_wide(usb.data(), net.data(), 16, 48);
    wide->filter_wide(48);
    check(wide->wide_floats()[0] == usb16x16::s32_to_float(out[0]), "the programme block after the stage");
    wide->monitor_gains_wide(48);
    std::vector<std::int32_t> stepped(48 * kChannels);
    wide->from_float_wide(stepped.data(), 48);
    check(stepped == out, "the steps are process_wide");

    // The domain fade: the computer rises from silence while the desk keeps playing.
    wide->stage().fade_in_domain(usb16x16::SourceDomain::usb, 48);
    std::vector<std::int32_t> zeros(48 * 16, 0);
    std::vector<std::int32_t> loud(48 * 16, top24(48000));
    wide->process_wide(loud.data(), zeros.data(), 16, out.data(), 48);
    check((out[0] >> 8) == 1000 && (out[47 * kChannels] >> 8) == 48000, "the USB side fades in over the ramp");

    // Nothing for an oversized block or an unloaded adapter.
    std::vector<std::int32_t> big((OutDsp::kMaxFrames + 1) * kChannels, 9);
    const auto before = big;
    wide->process_wide(nullptr, nullptr, 16, big.data(), OutDsp::kMaxFrames + 1);
    check(big == before, "a block over kMaxFrames is left alone");
    auto none = std::make_unique<OutDsp>();
    std::vector<std::int32_t> untouched(48 * kChannels, 9);
    none->process_wide(usb.data(), net.data(), 16, untouched.data(), 48);
    check(untouched == std::vector<std::int32_t>(48 * kChannels, 9), "unloaded, process_wide does nothing");
}

// snap_sources: the legacy prime ends any source ramp on the targets last asked for.
void test_snap_sources() {
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(sources_artifact());
    usb16x16::SourceGains asked = gains(0.25, 0.5);
    asked.ramp_frames = 4800;
    check(dsp->stage().set_source_gains(asked), "a ramped request from the control side");
    dsp->snap_sources();
    check(dsp->stage().source_gain(0, 0) == 0.25 && dsp->stage().source_gain(0, 1) == 0.5 &&
              !dsp->stage().source_gains_ramping(0),
          "snap_sources takes the request and lands on it with no ramp");
    auto plain = std::make_unique<OutDsp>();
    plain->load(straight(1.0));
    plain->snap_sources();
    check(!plain->stage().has_sources(), "without sources snap_sources does nothing");
}

void test_print_strips_bank_b_and_bit_exact_bypass() {
    // Artifact with one print-tap compressor on Dante channels 2..3 (initially bypassed).
    const std::string art_byp =
        "usb16x16-dsp 1\npreset print-test\nrate 48000\nchannels 16\ninternal 2\nmaxdelay 480\n"
        "expand 2\n0 0 1\n1 1 1\nbranch 0\nassign 2\n0 0 1\n1 1 1\noutput 0\n"
        "strips 1\ncount 1\n"
        "strip vox print 2\nch 2 3\nbypass 1\n"
        "gate 0 expander peak -40 4 40 1 50 150\n"
        "eq 0\n1 0 0 0 0\n1 0 0 0 0\n1 0 0 0 0\n1 0 0 0 0\n"
        "comp 1 peak -18 4 0 1 20 0\n"
        "monitor 2\ninputs usb 16 net 16 ext 0\n"
        "sets 1\nset mains speakers\nouts 2\nout 0 speaker 0\nout 1 speaker 0\n"
        "sources 2\nsource usb usb 16 16\n"
        "0 0 1\n1 1 1\n2 2 1\n3 3 1\n4 4 1\n5 5 1\n6 6 1\n7 7 1\n"
        "8 8 1\n9 9 1\n10 10 1\n11 11 1\n12 12 1\n13 13 1\n14 14 1\n15 15 1\n"
        "source vox net 2 2\n0 18 1\n1 19 1\n"
        "offers 2\n0 0\n0 1\nexpandsets 2\n0\n0\nfolds 0\nend\n";

    auto dsp = std::make_unique<OutDsp>();
    dsp->load(art_byp, 48000);
    check(dsp->has_print_strips() && dsp->print_strips().count() == 1, "Bank B print strip configured");

    // Settled hard bypass: process_print() returns false and touches zero bits (even low byte!).
    auto rx = noise(48, 77);
    for (auto& s : rx) s |= 0x5A; // deliberate low-byte tag to prove conversion is skipped
    const auto before = rx;
    check(!dsp->process_print(rx.data(), 16, 48), "settled bypassed print strip skips conversion");
    check(rx == before, "settled bypassed print strip is 100% bit-exact");

    // Live-engage print strip: channels 2..3 compress -6 dBFS DC by -9 dB; all other channels untouched!
    auto updated = usb16x16::DspStage::load(art_byp.substr(0, art_byp.find("bypass 1")) + "bypass 0" +
                                            art_byp.substr(art_byp.find("bypass 1") + 8), 48000);
    std::string reason;
    check(dsp->stage().publish(updated, reason), "stage publish on print strip toggle");
    check(dsp->print_strips().publish_params({updated.strip_params()[0]}, reason), "print bank publish");

    const std::int32_t dc = top24(static_cast<std::int32_t>(std::lrint(std::pow(10.0, -6.0 / 20.0) * 8388608.0)));
    std::vector<std::int32_t> block(48 * 16, dc);
    for (std::size_t i = 0; i < block.size(); ++i) {
        if ((i % 16) != 2 && (i % 16) != 3) block[i] |= 0x3C;
    }
    const auto block_orig = block;
    // Run 100 ms (100 blocks of 48) past 10 ms fade-in & comp attack.
    for (int b = 0; b < 100; ++b) {
        // Copy in place: GCC 15 reads vector::operator= as a possible
        // reallocation and raises a false -Wstringop-overflow.
        std::copy(block_orig.begin(), block_orig.end(), block.begin());
        check(dsp->process_print(block.data(), 16, 48), "active print strip runs");
    }
    // Untouched channels retain exact bit pattern including low byte 0x3C!
    bool others_exact = true;
    for (std::size_t i = 0; i < block.size(); ++i) {
        if ((i % 16) != 2 && (i % 16) != 3 && block[i] != block_orig[i]) others_exact = false;
    }
    check(others_exact, "non-printed Dante channels remain 100% bit-exact");
    // Channels 2..3 compressed by ~ -9 dB with low byte zero.
    const double ch2 = static_cast<double>(block[47 * 16 + 2] >> 8) / 8388608.0;
    const double want = std::pow(10.0, -15.0 / 20.0);
    check(std::abs(ch2 - want) < 1e-4 && (block[47 * 16 + 2] & 0xFF) == 0, "printed channel compressed -9 dB top24");
    check(std::abs(dsp->print_strips().block_gr(0).comp_db - (-9.0)) < 0.05, "Bank B GR reads ~ -9 dB");

    // Re-bypass live and run 10 ms (10 blocks of 48) -> returns to true hard bypass!
    auto rebyp = usb16x16::DspStage::load(art_byp, 48000);
    check(dsp->print_strips().publish_params({rebyp.strip_params()[0]}, reason), "print bank re-bypass");
    for (int b = 0; b < 10; ++b) {
        std::copy(block_orig.begin(), block_orig.end(), block.begin());
        dsp->process_print(block.data(), 16, 48);
    }
    std::copy(block_orig.begin(), block_orig.end(), block.begin());
    check(!dsp->process_print(block.data(), 16, 48), "after 10 ms fade-out Bank B returns to hard bypass");
    check(block == block_orig, "after fade-out Bank B leaves buffer bit-exact");
}

void test_talkback_wide() {
    const std::string art =
        "usb16x16-dsp 1\npreset talk-test\nrate 48000\nchannels 16\ninternal 4\nmaxdelay 480\n"
        "expand 4\n0 0 1\n1 1 1\n2 2 1\n3 3 1\nbranch 0\nassign 4\n0 0 1\n1 1 1\n2 2 1\n3 3 1\noutput 0\n"
        "monitor 2\ninputs usb 16 net 16 ext 0\nsets 2\nset mains speakers\nset phones headphones\n"
        "outs 4\nout 0 speaker 0\nout 1 speaker 0\nout 2 speaker 1\nout 3 speaker 1\n"
        "label 0 L\nlabel 1 R\nlabel 2 Phones L\nlabel 3 Phones R\n"
        "sources 1\nsource usb usb 16 16\n"
        "0 0 1\n1 1 1\n2 2 1\n3 3 1\n4 4 1\n5 5 1\n6 6 1\n7 7 1\n"
        "8 8 1\n9 9 1\n10 10 1\n11 11 1\n12 12 1\n13 13 1\n14 14 1\n15 15 1\n"
        "offers 2\n0 0\n1 0\nexpandsets 4\n0\n0\n1\n1\nfolds 0\nend\n";
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(art, 48000);
    check(dsp->has_headphones(), "OutDsp detects headphones set in monitor topology");

    std::vector<std::int32_t> usb(48 * 16, 0);
    std::vector<std::int32_t> net(48 * 32, 0);
    for (std::size_t f = 0; f < 48; ++f) net[f * 32 + 23] = top24(2097152);   // +0.25 FS on Dante RX 24 (idx 23)
    usb16x16::TalkbackMix::Targets tb{};
    tb.mic_channel = 23;
    tb.ramp_frames = 1;
    tb.gain[2] = 0.5;
    tb.gain[3] = 0.5;
    std::string reason;
    check(dsp->talkback().publish(tb, reason), "publish talkback via OutDsp");

    std::vector<std::int32_t> out(48 * 16, 0);
    dsp->to_float_wide(usb.data(), net.data(), 32, 48);
    dsp->filter_wide(48);
    // Pre-fader floats still silent on phones before talkback_wide.
    check(std::abs(dsp->wide_floats()[2]) < 1e-6F, "pre-talkback floats stay clean");
    dsp->talkback_wide(net.data(), 32, 48);
    dsp->monitor_gains_wide(48);
    dsp->from_float_wide(out.data(), 48);
    const double p2 = static_cast<double>(out[47 * 16 + 2] >> 8) / 8388608.0;
    const double p3 = static_cast<double>(out[47 * 16 + 3] >> 8) / 8388608.0;
    check(std::abs(p2 - 0.125) < 1e-4 && std::abs(p3 - 0.125) < 1e-4, "talkback mono summed equally into phones");
    check(out[47 * 16 + 0] == 0, "talkback does not bleed into speakers");
}

int main(int argc, char** argv) {
    test_unloaded_is_inert();
    test_unity_is_bit_exact();
    test_gain_rounds_and_saturates();
    test_reset_clears_state();
    test_oversized_block_is_refused();
    test_rate_must_match();
    test_monitor_default_is_bit_exact();
    test_monitor_gain_scales();
    test_prime_monitor();
    test_wide_path();
    test_snap_sources();
    test_print_strips_bank_b_and_bit_exact_bypass();
    test_talkback_wide();
    for (int i = 1; i < argc; ++i) run_artifact(argv[i]);
    std::printf(failures == 0 ? "dsp_path_test: all passed\n" : "dsp_path_test: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
