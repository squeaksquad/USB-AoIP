// Mac-side test of the owner's meter taps and their publisher.
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I ../../dsp-core/include
//       -o /tmp/meter_tap_test meter_tap_test.cpp ../../dsp-core/src/bridge_core.cpp && /tmp/meter_tap_test
// (one line)
#include "dsp_path.hpp"
#include "meter_tap.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using usb16x16::owner::MeterPublisher;
using usb16x16::owner::MeterTap;
using usb16x16::owner::OutDsp;
using usb16x16::owner::OwnerMeters;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

constexpr std::size_t kChannels = usb16x16::kChannels;

std::int32_t top24(std::int32_t value24) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(value24) << 8); }

std::string slurp(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return {};
    std::string text(8192, '\0');
    text.resize(std::fread(text.data(), 1, text.size(), file));
    std::fclose(file);
    return text;
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

std::string straight(double gain) {
    std::string text = "usb16x16-dsp 1\npreset straight\nrate 48000\nchannels 16\ninternal 16\nmaxdelay 480\nexpand 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " " + std::to_string(gain) + "\n";
    text += "branch 0\nassign 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "output 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " 0 1 0\n";
    return text + "end\n";
}

// A block with channel 1 at half scale and channel 2 at a quarter, the rest silent.
std::vector<std::int32_t> block_of(std::size_t frames) {
    std::vector<std::int32_t> block(frames * kChannels, 0);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        block[frame * kChannels] = top24(frame % 2 ? 4194304 : -4194304);
        block[frame * kChannels + 1] = top24(2097152);
    }
    return block;
}

void test_levels_and_file(const std::string& directory) {
    const std::string path = directory + "/meters.txt";
    auto meters = std::make_unique<OwnerMeters>();
    MeterPublisher publisher(*meters, path);
    check(!publisher.poll(), "nothing is written before a window closes");
    check(slurp(path).empty(), "and no file appears");

    // Direct: one conversion, both outgoing taps. 50 blocks of 48 frames is exactly one 2400-frame window.
    const auto block = block_of(48);
    for (int n = 0; n < 49; ++n) meters->observe(block.data(), 48, meters->usb_capture, &meters->dante_playback);
    check(!publisher.poll(), "a window that has not closed is not written");
    meters->observe(block.data(), 48, meters->usb_capture, &meters->dante_playback);
    check(publisher.poll(), "the closed window is written");
    const std::string text = slurp(path);
    check(has(text, "METERS v=1 ") && has(text, "window_frames=2400") && has(text, "writes=1"), "the header is the bridge's");
    check(has(text, "TAP stage=usb-capture seq=1 frames=2400 position=2400 peak_dbfs=-6.0,-12.0,-144.0"),
          "usb-capture reads half and quarter scale as -6.0 and -12.0 dBFS peak");
    check(has(text, "rms_dbfs=-6.0,-12.0,-144.0"), "and the same RMS for a square wave and a constant");
    check(has(text, "TAP stage=dante-playback seq=1 frames=2400"), "dante-playback closed the same window");
    check(has(text, "TAP stage=dante-capture seq=0 frames=0"), "a tap with nothing yet is listed with nothing");
    check(!publisher.poll(), "an unchanged set of windows is not written again");
    check(!has(text, "monitor-in") && std::count(text.begin(), text.end(), '\n') == 4,
          "with no monitor-in observed the file is the header and the three taps it always was");

    for (int n = 0; n < 50; ++n) meters->observe(block.data(), 48, meters->dante_capture);
    check(publisher.poll() && has(slurp(path), "TAP stage=dante-capture seq=1 frames=2400"), "the return tap publishes on its own");
    check(publisher.writes() == 2 && publisher.failures() == 0, "two writes, none failed");

    auto untouched = block_of(OwnerMeters::kMaxFrames + 1);
    meters->observe(untouched.data(), OwnerMeters::kMaxFrames + 1, meters->dante_capture);
    check(!publisher.poll(), "a block longer than the scratch is not observed");
}

void test_through_the_stage(const std::string& directory) {
    // The caller's sequence in main.cpp: to_float, meter, filter, meter, from_float.
    const std::string path = directory + "/stage.txt";
    auto meters = std::make_unique<OwnerMeters>();
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(4.0));
    MeterPublisher publisher(*meters, path);
    auto block = block_of(48);
    for (int n = 0; n < 50; ++n) {
        block = block_of(48);
        check(dsp->ready(48), "the stage is ready for an ordinary block");
        dsp->to_float(block.data(), 48);
        meters->usb_capture.observe(dsp->floats(), 48);
        dsp->filter(48);
        meters->dante_playback.observe(dsp->floats(), 48);
        dsp->from_float(block.data(), 48);
    }
    check(block[0] == top24(-8388608) && block[1] == top24(8388607), "the stepwise path saturates as process() does");
    check(publisher.poll(), "both taps closed a window");
    const std::string text = slurp(path);
    check(has(text, "TAP stage=usb-capture seq=1 frames=2400 position=2400 peak_dbfs=-6.0,-12.0"), "the input tap is before the gain");
    check(has(text, "TAP stage=dante-playback seq=1 frames=2400 position=2400 peak_dbfs=6.0,0.0"), "the output tap is after it");
    // Channel 1 at +/-2.0 clips every sample; channel 2 at exactly +1.0 counts as well.
    check(has(text, "clip=2400,2400,0,"), "the output tap counts what the converter will have to clamp");
    check(has(text, "stage=usb-capture") && has(text.substr(0, text.find("TAP stage=dante-playback")), "clip=0,0,0,"),
          "and the input tap counts none");
}

// The fourth tap, monitor-in: after the stage, before the monitor gains (pre-fader).
void test_monitor_in_tap(const std::string& directory) {
    const std::string path = directory + "/monitor.txt";
    auto meters = std::make_unique<OwnerMeters>();
    auto dsp = std::make_unique<OutDsp>();
    dsp->load(straight(1.0));
    usb16x16::MonitorGains::Targets targets;
    targets.gain.fill(0.5);
    targets.ramp_frames.fill(1);
    std::string reason;
    check(dsp->monitor().publish(targets, reason), "the monitor gains published");
    MeterPublisher publisher(*meters, path);
    for (int n = 0; n < 50; ++n) {
        auto block = block_of(48);
        dsp->to_float(block.data(), 48);
        meters->usb_capture.observe(dsp->floats(), 48);
        dsp->filter(48);
        meters->monitor_in.observe(dsp->floats(), 48);
        dsp->monitor_gains(48);
        meters->dante_playback.observe(dsp->floats(), 48);
        dsp->from_float(block.data(), 48);
    }
    check(publisher.poll(), "the taps closed a window");
    const std::string text = slurp(path);
    check(has(text, "TAP stage=monitor-in seq=1 frames=2400 position=2400 peak_dbfs=-6.0,-12.0"),
          "monitor-in reads the stage's output before the monitor gains");
    check(has(text, "TAP stage=dante-playback seq=1 frames=2400 position=2400 peak_dbfs=-12.0,-18.1"),
          "dante-playback reads it after them");
    check(text.find("TAP stage=monitor-in") > text.find("TAP stage=dante-capture") &&
              std::count(text.begin(), text.end(), '\n') == 5,
          "monitor-in is the fourth and last TAP line");
}

// SAMPLE_RATE_DESIGN.md, step 3: windows are 50 ms at the owner's rate.
void test_window_follows_the_rate(const std::string& directory) {
    check(OwnerMeters().usb_capture.window_frames() == 2400, "the default is 50 ms at 48 kHz, the bridge's 2400");
    check(OwnerMeters(48000).dante_capture.window_frames() == 2400, "48 kHz given is the same");
    check(OwnerMeters(44100).dante_playback.window_frames() == 2205, "50 ms at 44.1 kHz is 2205 frames");
    auto meters = std::make_unique<OwnerMeters>(96000);
    MeterPublisher publisher(*meters, directory + "/meters96.txt");
    const auto block = block_of(48);
    for (int n = 0; n < 50; ++n) meters->observe(block.data(), 48, meters->usb_capture);
    check(!publisher.poll(), "at 96 kHz, 2400 frames is half a window");
    for (int n = 0; n < 50; ++n) meters->observe(block.data(), 48, meters->usb_capture);
    check(publisher.poll(), "and 4800 frames closes it");
    check(has(slurp(directory + "/meters96.txt"), "window_frames=4800"), "the file says the window it was measured over");
}

// Milestone A5: a tap as wide as the Dante receive side, up to 32.
void test_wide_and_narrow_taps(const std::string& directory) {
    const std::string path = directory + "/wide.txt";
    auto meters = std::make_unique<OwnerMeters>();
    check(meters->dante_capture.channels() == 16, "every tap is 16 wide by default");
    check(!meters->dante_capture.set_channels(0) && !meters->dante_capture.set_channels(33), "0 and 33 are refused");
    check(meters->dante_capture.set_channels(32) && meters->dante_capture.channels() == 32, "the Dante capture tap is 32 wide");
    MeterPublisher publisher(*meters, path);

    // 32 channels: channel 1 at half scale, channel 17 at a quarter, channel 32 at an eighth.
    std::vector<std::int32_t> wide(48 * 32, 0);
    for (std::size_t frame = 0; frame < 48; ++frame) {
        wide[frame * 32] = top24(4194304);
        wide[frame * 32 + 16] = top24(2097152);
        wide[frame * 32 + 31] = top24(1048576);
    }
    for (int n = 0; n < 50; ++n) meters->observe(wide.data(), 48, meters->dante_capture);
    check(publisher.poll(), "the 32-wide tap closed a window");
    const std::string text = slurp(path);
    const std::size_t at = text.find("TAP stage=dante-capture");
    const std::string line = text.substr(at, text.find('\n', at) - at);
    const std::string peaks = line.substr(line.find("peak_dbfs=") + 10, line.find(" rms_dbfs=") - line.find("peak_dbfs=") - 10);
    check(std::count(peaks.begin(), peaks.end(), ',') == 31, "its TAP line lists 32 peaks");
    check(peaks.rfind("-6.0,", 0) == 0 && has(peaks, ",-12.0,") && peaks.size() > 6 &&
              peaks.substr(peaks.size() - 6) == ",-18.1",
          "channel 1, 17 and 32 read in their places");
    const std::string clips = line.substr(line.find("clip=") + 5);
    check(std::count(clips.begin(), clips.end(), ',') == 31, "and 32 clip counts");
    check(has(text, "TAP stage=usb-capture seq=0 frames=0 position=0 peak_dbfs=") &&
              std::count(text.begin(), text.end(), '\n') == 4,
          "the other taps stay 16 wide, and are listed as before");
    const std::size_t usb_at = text.find("TAP stage=usb-capture");
    const std::string usb_line = text.substr(usb_at, text.find('\n', usb_at) - usb_at);
    check(std::count(usb_line.begin(), usb_line.end(), ',') == 3 * 15, "a 16-wide tap still lists 16 values three ways");

    // A narrower tap (8 channels).
    auto narrow = std::make_unique<OwnerMeters>();
    check(narrow->dante_capture.set_channels(8), "8 channels");
    MeterPublisher narrow_publisher(*narrow, directory + "/narrow.txt");
    std::vector<std::int32_t> eight(48 * 8, 0);
    for (std::size_t frame = 0; frame < 48; ++frame) eight[frame * 8 + 7] = top24(4194304);
    for (int n = 0; n < 50; ++n) narrow->observe(eight.data(), 48, narrow->dante_capture);
    check(narrow_publisher.poll(), "the 8-wide tap closed a window");
    const std::string small = slurp(directory + "/narrow.txt");
    check(has(small, "peak_dbfs=-144.0,-144.0,-144.0,-144.0,-144.0,-144.0,-144.0,-6.0 rms_dbfs="),
          "an 8-wide tap lists 8 values, channel 8 in its place");

    // Two taps fed together must be as wide: a mismatched second is left alone.
    auto mixed = std::make_unique<OwnerMeters>();
    mixed->dante_playback.set_channels(32);
    const auto block = block_of(48);
    for (int n = 0; n < 50; ++n) mixed->observe(block.data(), 48, mixed->usb_capture, &mixed->dante_playback);
    check(mixed->usb_capture.sequence() == 1 && mixed->dante_playback.sequence() == 0,
          "a second tap of another width is not fed the first's block");

    // The snapshot itself: both halves of the same window.
    MeterTap::Snapshot snapshot;
    check(meters->dante_capture.read(snapshot) && snapshot.channels == 32 && snapshot.sequence == 1 &&
              snapshot.frames == 2400 && snapshot.peak[16] == 0.25F && snapshot.peak[15] == 0.0F,
          "a 32-wide snapshot carries both halves of one window");
}

void test_gr_meter_tap(const std::string& directory) {
    const std::string path = directory + "/gr.txt";
    auto meters = std::make_unique<OwnerMeters>(48000);
    usb16x16::StripSpec s_mon;
    s_mon.source_id = "usb";
    s_mon.tap = usb16x16::StripTap::monitor;
    s_mon.width = 2;
    usb16x16::StripSpec s_print;
    s_print.source_id = "console";
    s_print.tap = usb16x16::StripTap::print;
    s_print.width = 6;
    meters->configure_strips({s_mon, s_print});
    check(meters->strip_count() == 2, "two GR slots configured");

    MeterPublisher publisher(*meters, path);
    const auto block = block_of(48);
    // Feed one 2400-frame window (50 blocks of 48) with worst-case GR midway through.
    for (int n = 0; n < 50; ++n) {
        meters->observe(block.data(), 48, meters->usb_capture);
        meters->observe_monitor_gr(0, {n == 20 ? -12.4 : -1.0, n == 30 ? -6.5 : -2.0}, 48);
        meters->observe_print_gr(0, {0.0, n == 10 ? -9.2 : -0.5}, 48);
    }
    check(publisher.poll(), "GR window closes and publishes");
    const std::string text = slurp(path);
    check(has(text, "GR source=usb seq=1 gate_db=-12.4 comp_db=-6.5\n"), "monitor GR line captures window min");
    check(has(text, "GR source=console seq=1 gate_db=0.0 comp_db=-9.2\n"), "print GR line captures window min");
}

void test_unwritable() {
    auto meters = std::make_unique<OwnerMeters>();
    MeterPublisher publisher(*meters, "/nonexistent-directory/meters.txt");
    const auto block = block_of(48);
    for (int n = 0; n < 50; ++n) meters->observe(block.data(), 48, meters->usb_capture);
    check(publisher.poll() && publisher.failures() == 1, "a file that cannot be written is counted, not fatal");
}

}  // namespace

int main() {
    char pattern[] = "/tmp/meter-tap-test-XXXXXX";
    const char* directory = mkdtemp(pattern);
    if (directory == nullptr) {
        std::printf("FAIL: no temporary directory\n");
        return 1;
    }
    test_levels_and_file(directory);
    test_through_the_stage(directory);
    test_monitor_in_tap(directory);
    test_window_follows_the_rate(directory);
    test_wide_and_narrow_taps(directory);
    test_gr_meter_tap(directory);
    test_unwritable();
    std::printf(failures == 0 ? "meter_tap_test: all passed\n" : "meter_tap_test: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
