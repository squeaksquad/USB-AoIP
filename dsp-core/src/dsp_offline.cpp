// Run the bridge's DSP stage file to file, with no device and no transport.
//
// This exists so the stage can be checked against CamillaDSP on the same
// preset, using the harnesses in `work/dsp-compiler` unchanged: they invoke a
// binary that reads a raw file and writes a raw file, and they do not care
// which binary it is. Agreement between the two is then a measurement rather
// than an argument.
//
// It links only the bridge core, so it builds and runs on the Mac as well as
// the Pi. It opens no ALSA device and touches no service.
//
// One thing to know when reading a comparison: the bridge carries float32
// samples through `playback_scratch`, so this converts to float at the buffer
// boundary exactly as the real path does, even though the filters themselves
// are double. Against an F64 reference the agreement is therefore bounded by
// float32, about 1e-7 relative -- roughly 48 dB below the least significant
// bit of the 24-bit wire, which is where it stops mattering.
//
// The monitor block (MonitorGains) runs after the stage, as it does in the
// owner. Without --monitor-script it stays at its default, every gain 1 and
// nothing ramping, and does not touch the samples: the output is what it was
// before the block existed. With a script, the run is split so that a block
// boundary falls exactly on each event's frame, so the result does not
// depend on --block.
//
// The same script also moves the stage's fold-downs (the artifact's monitor
// section): `FRAME fold SET NAME` asks set SET for fold NAME at that frame,
// which the stage takes at the top of the block that starts there. A fold
// event for an artifact without a monitor section is a script error.
//
// Sources (a `monitor 2` artifact). The stage then has more inputs than the
// 16 of --in: --net-input gives the Dante side, as many channels as the
// artifact's `inputs` line says, in the same format; without it, or past its
// end, that side is silence. --source-script moves what each set plays, a
// block boundary on each event's frame as for the monitor script, so the
// result does not depend on --block either.

#include "usb16x16/bridge_core.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr std::size_t kChannels = usb16x16::kChannels;

enum class Format { s32le, f64le };

std::size_t bytes_per_sample(const Format format) {
    return format == Format::s32le ? 4 : 8;
}

float decode(const unsigned char* const bytes, const Format format) {
    if (format == Format::s32le) {
        std::int32_t value = 0;
        std::memcpy(&value, bytes, sizeof(value));
        return static_cast<float>(static_cast<double>(value) / 2147483648.0);
    }
    double value = 0.0;
    std::memcpy(&value, bytes, sizeof(value));
    return static_cast<float>(value);
}

void encode(unsigned char* const bytes, const float sample, const Format format) {
    if (format == Format::s32le) {
        // Round first, then clamp in the integer domain. The bridge's own
        // converters were changed to this order in 2026-09-02 after the float
        // path wrapped at positive full scale; the same rule applies here.
        double scaled = static_cast<double>(sample) * 2147483648.0;
        scaled = scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5;
        std::int32_t value;
        if (scaled >= 2147483647.0) {
            value = 2147483647;
        } else if (scaled <= -2147483648.0) {
            value = -2147483647 - 1;
        } else {
            value = static_cast<std::int32_t>(scaled);
        }
        std::memcpy(bytes, &value, sizeof(value));
        return;
    }
    const double value = static_cast<double>(sample);
    std::memcpy(bytes, &value, sizeof(value));
}

int usage() {
    std::cerr <<
        "usage: usb16x16-dsp-offline ARTIFACT --in FILE --out FILE [options]\n"
        "\n"
        "  --format s32le|f64le   sample format of both files (default s32le)\n"
        "  --block N              frames per process() call (default 48)\n"
        "  --bypass               load the artifact but do not run it\n"
        "  --rate HZ              the rate the artifact must be compiled for (default 48000)\n"
        "  --bench N              time N process() calls in memory and exit\n"
        "  --shape                print the shape key and canonical shape, then exit\n"
        "  --swap-at FRAME FILE   publish FILE's coefficients at the first block\n"
        "                         boundary at or after FRAME (same shape required)\n"
        "  --monitor-script FILE  drive the monitor block from FILE, one event a line:\n"
        "                           FRAME ramp=N gains=G1,...,G16   publish these targets\n"
        "                           FRAME silence ramp=N            start_from_silence(N)\n"
        "                           FRAME fold SET NAME             the stage's set SET (index or ID)\n"
        "                                                           to fold NAME (full, or a fold the\n"
        "                                                           artifact's monitor section names)\n"
        "                         FRAME is the 0-based input frame the event takes\n"
        "                         effect at, never decreasing; '#' starts a comment.\n"
        "                         The monitor runs after the stage, also with --bypass\n"
        "  --bench-monitor GAIN   with --bench: also run the monitor block with every\n"
        "                         output at GAIN (at rest), inside the timed call\n"
        "  --bench-fold SET NAME  with --bench: put set SET on fold NAME (settled,\n"
        "                         not crossfading) before timing\n"
        "  --net-input FILE       the Dante side of a `monitor 2` artifact's inputs: as\n"
        "                         many channels as it declares, in --format; silence\n"
        "                         without it and past its end\n"
        "  --source-script FILE   drive the source mix from FILE, one event a line:\n"
        "                           FRAME ramp=N SET/SOURCE=GAIN...  set_source_gains: the pairs\n"
        "                                                            named, the others as they were\n"
        "                           FRAME snap SET/SOURCE=GAIN...    snap_source_gains, the same way\n"
        "                           FRAME fade usb|net ramp=N        fade_in_domain\n"
        "                         SET and SOURCE by index or ID; FRAME as in --monitor-script\n"
        "  --bench-sources        time the source mix on built-in artifacts (no ARTIFACT):\n"
        "                         passthrough, 2 sets x 2 sources x 12 channels, and\n"
        "                         8 sets x 3 sources x 16 channels, at --block and --rate,\n"
        "                         --bench N calls each (default 20000)\n";
    return 2;
}

struct MonitorEvent {
    std::uint64_t frame{};
    std::size_t line{};
    bool silence{};
    // A fold event: the stage's set and fold, as written, then resolved.
    bool fold{};
    std::string fold_set;
    std::string fold_name;
    std::size_t set_index{};
    std::size_t fold_index{};
    usb16x16::MonitorGains::Targets targets{};
    std::uint32_t ramp{};
};

struct SourceEvent {
    enum class Kind { gains, snap, fade };
    std::uint64_t frame{};
    std::size_t line{};
    Kind kind{Kind::gains};
    std::size_t ramp{};
    usb16x16::SourceDomain domain{};
    struct Pair {
        std::string set;
        std::string source;
        double gain{};
        std::size_t set_index{};
        std::size_t source_index{};
    };
    std::vector<Pair> pairs;
};

// The whole of `text` as an unsigned integer, or false.
bool parse_unsigned(const std::string& text, std::uint64_t& value) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) return false;
    try {
        value = std::stoull(text);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

bool parse_double(const std::string& text, double& value) {
    if (text.empty()) return false;
    std::size_t used = 0;
    try {
        value = std::stod(text, &used);
    } catch (const std::exception&) {
        return false;
    }
    return used == text.size();
}

// Reads the script, or prints what is wrong with it (file and line) and
// returns false. Gains are checked here by the same rule publish() applies,
// so a script the runner accepts never has an event refused mid-run.
bool read_monitor_script(const std::string& path, std::vector<MonitorEvent>& events) {
    std::ifstream file(path);
    if (!file) {
        std::cerr << "cannot read " << path << '\n';
        return false;
    }
    std::string line;
    std::size_t number = 0;
    const auto refuse = [&](const std::string& why) {
        std::cerr << path << ':' << number << ": " << why << '\n';
        return false;
    };
    while (std::getline(file, line)) {
        ++number;
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        std::vector<std::string> fields;
        for (std::string word; words >> word;) fields.push_back(word);
        if (fields.empty()) continue;
        MonitorEvent event;
        event.line = number;
        if (!parse_unsigned(fields[0], event.frame)) return refuse("the first field must be a frame number");
        if (!events.empty() && event.frame < events.back().frame) {
            return refuse("frame " + fields[0] + " is before the previous event's");
        }
        std::size_t next = 1;
        if (next < fields.size() && fields[next] == "fold") {
            if (fields.size() != 4) return refuse("expected FRAME fold SET NAME");
            event.fold = true;
            event.fold_set = fields[2];
            event.fold_name = fields[3];
            events.push_back(event);
            continue;
        }
        if (next < fields.size() && fields[next] == "silence") {
            event.silence = true;
            ++next;
        }
        if (next >= fields.size() || fields[next].rfind("ramp=", 0) != 0) return refuse("expected ramp=N");
        std::uint64_t ramp = 0;
        if (!parse_unsigned(fields[next].substr(5), ramp) || ramp > std::numeric_limits<std::uint32_t>::max()) {
            return refuse("ramp must be a whole number of frames that fits 32 bits");
        }
        event.ramp = static_cast<std::uint32_t>(ramp);
        event.targets.ramp_frames.fill(event.ramp);
        ++next;
        if (!event.silence) {
            if (next >= fields.size() || fields[next].rfind("gains=", 0) != 0) return refuse("expected gains=G1,...,G16");
            const std::string list = fields[next].substr(6) + ",";
            std::size_t channel = 0;
            std::size_t start = 0;
            for (std::size_t comma = list.find(','); comma != std::string::npos; comma = list.find(',', start)) {
                double gain = 0.0;
                if (channel >= kChannels) return refuse("more than 16 gains");
                if (!parse_double(list.substr(start, comma - start), gain)) {
                    return refuse("gain " + std::to_string(channel + 1) + " is not a number");
                }
                if (!(std::isfinite(gain) && gain >= 0.0 && gain <= 1.0)) {
                    return refuse("gain " + std::to_string(channel + 1) + " is not a finite value in [0, 1]");
                }
                event.targets.gain[channel++] = gain;
                start = comma + 1;
            }
            if (channel != kChannels) return refuse("expected 16 gains, found " + std::to_string(channel));
            ++next;
        }
        if (next != fields.size()) return refuse("unexpected '" + fields[next] + "'");
        events.push_back(event);
    }
    return true;
}

// Reads the source script, or prints what is wrong with it and returns false.
bool read_source_script(const std::string& path, std::vector<SourceEvent>& events) {
    std::ifstream file(path);
    if (!file) {
        std::cerr << "cannot read " << path << '\n';
        return false;
    }
    std::string line;
    std::size_t number = 0;
    const auto refuse = [&](const std::string& why) {
        std::cerr << path << ':' << number << ": " << why << '\n';
        return false;
    };
    while (std::getline(file, line)) {
        ++number;
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        std::vector<std::string> fields;
        for (std::string word; words >> word;) fields.push_back(word);
        if (fields.empty()) continue;
        SourceEvent event;
        event.line = number;
        if (!parse_unsigned(fields[0], event.frame)) return refuse("the first field must be a frame number");
        if (!events.empty() && event.frame < events.back().frame) {
            return refuse("frame " + fields[0] + " is before the previous event's");
        }
        const auto ramp = [&](const std::string& field) {
            std::uint64_t frames = 0;
            if (field.rfind("ramp=", 0) != 0 || !parse_unsigned(field.substr(5), frames) ||
                frames > std::numeric_limits<std::uint32_t>::max()) {
                return false;
            }
            event.ramp = static_cast<std::size_t>(frames);
            return true;
        };
        if (fields.size() >= 2 && fields[1] == "fade") {
            if (fields.size() != 4 || (fields[2] != "usb" && fields[2] != "net") || !ramp(fields[3])) {
                return refuse("expected FRAME fade usb|net ramp=N");
            }
            event.kind = SourceEvent::Kind::fade;
            event.domain = fields[2] == "net" ? usb16x16::SourceDomain::net : usb16x16::SourceDomain::usb;
            events.push_back(event);
            continue;
        }
        if (fields.size() >= 2 && fields[1] == "snap") {
            event.kind = SourceEvent::Kind::snap;
        } else if (fields.size() < 2 || !ramp(fields[1])) {
            return refuse("expected ramp=N, snap or fade");
        }
        for (std::size_t at = 2; at < fields.size(); ++at) {
            const std::size_t slash = fields[at].find('/');
            const std::size_t equals = fields[at].find('=');
            SourceEvent::Pair pair;
            if (slash == std::string::npos || equals == std::string::npos || slash == 0 || equals < slash + 2 ||
                !parse_double(fields[at].substr(equals + 1), pair.gain)) {
                return refuse("expected SET/SOURCE=GAIN, found '" + fields[at] + "'");
            }
            if (!(pair.gain >= 0.0 && pair.gain <= usb16x16::kMaxSourceGain)) {
                return refuse("gain in '" + fields[at] + "' is not a finite value in [0, 16]");
            }
            pair.set = fields[at].substr(0, slash);
            pair.source = fields[at].substr(slash + 1, equals - slash - 1);
            event.pairs.push_back(pair);
        }
        if (event.pairs.empty()) return refuse("expected at least one SET/SOURCE=GAIN");
        events.push_back(event);
    }
    return true;
}

// A set and a source by index or ID, in the loaded stage's topology.
bool resolve_pair(const usb16x16::DspStage& stage, SourceEvent::Pair& pair, std::string& why) {
    const usb16x16::MonitorTopology& topology = stage.monitor();
    std::uint64_t index = 0;
    pair.set_index = parse_unsigned(pair.set, index)
        ? (index < topology.sets.size() ? static_cast<std::size_t>(index) : usb16x16::MonitorTopology::npos)
        : topology.set_index(pair.set);
    if (pair.set_index == usb16x16::MonitorTopology::npos) {
        why = "no set '" + pair.set + "'";
        return false;
    }
    pair.source_index = parse_unsigned(pair.source, index)
        ? (index < topology.sources.size() ? static_cast<std::size_t>(index) : usb16x16::MonitorTopology::npos)
        : topology.source_index(pair.source);
    if (pair.source_index == usb16x16::MonitorTopology::npos) {
        why = "no source '" + pair.source + "'";
        return false;
    }
    return true;
}

// A set by index or ID, and a fold by name, in the loaded stage's topology.
bool resolve_fold(const usb16x16::DspStage& stage, const std::string& set_text, const std::string& name,
                  std::size_t& set, std::size_t& fold, std::string& why) {
    if (!stage.has_monitor()) {
        why = "the artifact has no monitor section, so it has no folds";
        return false;
    }
    const usb16x16::MonitorTopology& topology = stage.monitor();
    std::uint64_t index = 0;
    if (parse_unsigned(set_text, index)) {
        set = index < topology.sets.size() ? static_cast<std::size_t>(index) : usb16x16::MonitorTopology::npos;
    } else {
        set = topology.set_index(set_text);
    }
    if (set == usb16x16::MonitorTopology::npos) {
        why = "no set '" + set_text + "'";
        return false;
    }
    fold = topology.fold_index(set, name);
    if (fold == usb16x16::MonitorTopology::npos) {
        why = "set '" + topology.sets[set].id + "' has no fold '" + name + "'";
        return false;
    }
    return true;
}

// What one process() call costs, at the block size the caller asks for.
//
// No file, no device, no transport: just the arithmetic, on a buffer already
// in cache. That makes it an underestimate of what the audio thread pays and
// the right number for the question it answers, which is whether the stage can
// fit in a cycle at all. The maximum is the figure that decides that; a mean
// hides exactly the cycle that would have missed.
int benchmark(usb16x16::DspStage& stage, usb16x16::MonitorGains* const monitor,
              const std::size_t block, const std::size_t runs, const unsigned rate,
              const std::string& fold_label) {
    std::vector<float> buffer(block * kChannels);
    // Real signal rather than silence: an IIR fed zeros settles into denormals,
    // and the cost measured would be the denormal handling.
    for (std::size_t frame = 0; frame < block; ++frame) {
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            buffer[frame * kChannels + channel] = static_cast<float>(
                0.25 * std::sin(2.0 * M_PI * (55.0 * static_cast<double>(channel + 1)) *
                                static_cast<double>(frame) / static_cast<double>(rate)));
        }
    }
    std::vector<double> spent;
    spent.reserve(runs);
    for (std::size_t run = 0; run < runs; ++run) {
        const auto started = std::chrono::steady_clock::now();
        stage.process(buffer.data(), block);
        if (monitor != nullptr) monitor->process(buffer.data(), block);
        const auto finished = std::chrono::steady_clock::now();
        spent.push_back(std::chrono::duration<double, std::micro>(finished - started).count());
    }
    std::sort(spent.begin(), spent.end());
    const double total = std::accumulate(spent.begin(), spent.end(), 0.0);
    const double audio_us = static_cast<double>(block) / static_cast<double>(rate) * 1.0e6;
    std::cout << "{\"rate\":" << rate << ",\"block\":" << block
              << ",\"monitor\":" << (monitor != nullptr ? "true" : "false")
              << ",\"fold\":\"" << fold_label << "\""
              << ",\"runs\":" << runs
              << ",\"audio_us\":" << audio_us
              << ",\"min_us\":" << spent.front()
              << ",\"median_us\":" << spent[spent.size() / 2]
              << ",\"p99_us\":" << spent[static_cast<std::size_t>(
                     static_cast<double>(spent.size()) * 0.99)]
              << ",\"max_us\":" << spent.back()
              << ",\"mean_us\":" << total / static_cast<double>(runs)
              // The share of one cycle the stage would take at this block size.
              << ",\"duty_median\":" << spent[spent.size() / 2] / audio_us
              << ",\"duty_max\":" << spent.back() / audio_us
              << "}\n";
    return 0;
}

// --bench-sources: what the source mix costs, on artifacts built here so the
// pipeline behind it is the least there can be (each set's programme summed
// onto two outputs, no filter): the difference between a mixed case and the
// passthrough with as many sets is the mix.
struct BenchSource {
    bool net{};
    std::size_t first{};
    std::size_t width{};
};

std::string bench_sources_artifact(const unsigned rate, const std::size_t sets,
                                   const std::vector<BenchSource>& sources) {
    std::size_t net = 0;
    for (const BenchSource& source : sources) {
        if (source.net) net = std::max(net, source.first + source.width);
    }
    net = net > 16 ? 32 : 16;
    std::ostringstream text;
    text << "usb16x16-dsp 1\npreset bench sources\nrate " << rate << "\nchannels 16\ninternal " << sets * 2
         << "\nmaxdelay " << rate / 100 << "\nexpand " << sets * kChannels << '\n';
    for (std::size_t set = 0; set < sets; ++set) {
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            text << set * 2 + channel % 2 << ' ' << channel << " 0.125\n";
        }
    }
    text << "branch 0\nassign " << sets * 2 << '\n';
    for (std::size_t channel = 0; channel < sets * 2; ++channel) text << channel << ' ' << channel << " 1\n";
    text << "output 16\n";
    for (std::size_t channel = 0; channel < kChannels; ++channel) text << channel << " 0 1 0\n";
    text << "monitor 2\ninputs usb 16 net " << net << " ext 0\nsets " << sets << '\n';
    for (std::size_t set = 0; set < sets; ++set) text << "set s" << set << " speakers\n";
    text << "outs " << sets * 2 << '\n';
    for (std::size_t channel = 0; channel < sets * 2; ++channel) text << "out " << channel << " speaker " << channel / 2 << '\n';
    text << "sources " << sources.size() << '\n';
    for (std::size_t index = 0; index < sources.size(); ++index) {
        const BenchSource& source = sources[index];
        text << "source b" << index << (source.net ? " net " : " usb ") << source.width << ' ' << source.width << '\n';
        for (std::size_t channel = 0; channel < source.width; ++channel) {
            text << channel << ' ' << (source.net ? kChannels : 0) + source.first + channel << " 1\n";
        }
    }
    text << "offers " << sets * sources.size() << '\n';
    for (std::size_t set = 0; set < sets; ++set) {
        for (std::size_t index = 0; index < sources.size(); ++index) text << set << ' ' << index << '\n';
    }
    text << "expandsets " << sets * kChannels << '\n';
    for (std::size_t set = 0; set < sets; ++set) {
        for (std::size_t channel = 0; channel < kChannels; ++channel) text << set << '\n';
    }
    text << "folds 0\nend\n";
    return text.str();
}

int benchmark_sources(const std::size_t block, const std::size_t runs, const unsigned rate) {
    struct Case {
        const char* name;
        std::size_t sets;
        std::vector<BenchSource> sources;
        double gain;        // every pair; 0 leaves the load-time default (passthrough)
        bool ramping;
    };
    const std::vector<BenchSource> one{{false, 0, 16}};
    const std::vector<BenchSource> typical{{false, 0, 12}, {true, 0, 12}};
    const std::vector<BenchSource> worst{{false, 0, 16}, {true, 0, 16}, {true, 16, 16}};
    const std::vector<Case> cases{
        {"passthrough-2-sets", 2, one, 0.0, false},
        {"typical-2x2x12", 2, typical, 0.5, false},
        {"passthrough-8-sets", 8, one, 0.0, false},
        {"worst-8x3x16", 8, worst, 1.0 / 3.0, false},
        {"worst-8x3x16-ramping", 8, worst, 1.0 / 3.0, true},
    };
    for (const Case& test : cases) {
        usb16x16::DspStage stage;
        try {
            stage = usb16x16::DspStage::load(bench_sources_artifact(rate, test.sets, test.sources), rate);
        } catch (const std::exception& error) {
            std::cerr << "--bench-sources: " << test.name << ": " << error.what() << '\n';
            return 4;
        }
        const std::size_t width = stage.in_channels();
        std::size_t rows = 0;
        if (test.gain != 0.0) {
            usb16x16::SourceGains gains;
            for (std::size_t set = 0; set < test.sets; ++set) {
                for (std::size_t source = 0; source < test.sources.size(); ++source) gains.gain[set][source] = test.gain;
            }
            stage.snap_source_gains(gains);
            for (const BenchSource& source : test.sources) rows += source.width * test.sets;
            if (test.ramping) {
                // A ramp longer than the run: every timed call is mid-ramp.
                for (std::size_t set = 0; set < test.sets; ++set) {
                    for (std::size_t source = 0; source < test.sources.size(); ++source) gains.gain[set][source] = 1.0;
                }
                gains.ramp_frames = std::numeric_limits<std::uint32_t>::max();
                stage.set_source_gains(gains);
            }
        }
        std::vector<float> in(block * width);
        std::vector<float> out(block * kChannels);
        for (std::size_t frame = 0; frame < block; ++frame) {
            for (std::size_t channel = 0; channel < width; ++channel) {
                in[frame * width + channel] = static_cast<float>(
                    0.25 * std::sin(2.0 * M_PI * (55.0 * static_cast<double>(channel + 1)) *
                                    static_cast<double>(frame) / static_cast<double>(rate)));
            }
        }
        std::vector<double> spent;
        spent.reserve(runs);
        for (std::size_t run = 0; run < runs; ++run) {
            const auto started = std::chrono::steady_clock::now();
            stage.process(in.data(), width, out.data(), block);
            const auto finished = std::chrono::steady_clock::now();
            spent.push_back(std::chrono::duration<double, std::micro>(finished - started).count());
        }
        std::sort(spent.begin(), spent.end());
        const double mean = std::accumulate(spent.begin(), spent.end(), 0.0) / static_cast<double>(runs);
        const double audio_us = static_cast<double>(block) / static_cast<double>(rate) * 1.0e6;
        std::cout << "{\"case\":\"" << test.name << "\",\"rate\":" << rate << ",\"block\":" << block
                  << ",\"sets\":" << test.sets << ",\"sources\":" << test.sources.size()
                  << ",\"in_channels\":" << width
                  // Multiply-adds per frame in the mix (0 on the fast path).
                  << ",\"mix_rows\":" << rows
                  << ",\"runs\":" << runs
                  << ",\"audio_us\":" << audio_us
                  << ",\"min_us\":" << spent.front()
                  << ",\"median_us\":" << spent[spent.size() / 2]
                  << ",\"p99_us\":" << spent[static_cast<std::size_t>(static_cast<double>(spent.size()) * 0.99)]
                  << ",\"max_us\":" << spent.back()
                  << ",\"mean_us\":" << mean
                  // The same, per millisecond of audio.
                  << ",\"median_us_per_ms\":" << spent[spent.size() / 2] * 1000.0 / audio_us
                  << ",\"mean_us_per_ms\":" << mean * 1000.0 / audio_us
                  << "}\n";
    }
    return 0;
}

}  // namespace

int main(const int argc, char** const argv) {
    std::string artifact_path;
    std::string input_path;
    std::string output_path;
    Format format = Format::s32le;
    std::size_t block = 48;
    std::size_t bench = 0;
    bool bypass = false;
    unsigned rate = 48000;
    bool shape_only = false;
    bool swap = false;
    std::size_t swap_frame = 0;
    std::string swap_path;
    std::string monitor_path;
    bool bench_monitor = false;
    double bench_gain = 1.0;
    std::string bench_fold_set;
    std::string bench_fold_name;
    std::string net_path;
    std::string source_path;
    bool bench_sources = false;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const auto take = [&]() -> std::string {
            if (index + 1 >= argc) {
                std::cerr << argument << " needs a value\n";
                std::exit(2);
            }
            return argv[++index];
        };
        if (argument == "--in") input_path = take();
        else if (argument == "--out") output_path = take();
        else if (argument == "--block") block = std::stoul(take());
        else if (argument == "--bypass") bypass = true;
        else if (argument == "--rate") rate = static_cast<unsigned>(std::stoul(take()));
        else if (argument == "--bench") bench = std::stoul(take());
        else if (argument == "--shape") shape_only = true;
        else if (argument == "--swap-at") { swap = true; swap_frame = std::stoul(take()); swap_path = take(); }
        else if (argument == "--monitor-script") monitor_path = take();
        else if (argument == "--bench-monitor") { bench_monitor = true; bench_gain = std::stod(take()); }
        else if (argument == "--bench-fold") { bench_fold_set = take(); bench_fold_name = take(); }
        else if (argument == "--net-input") net_path = take();
        else if (argument == "--source-script") source_path = take();
        else if (argument == "--bench-sources") bench_sources = true;
        else if (argument == "--format") {
            const std::string value = take();
            if (value == "s32le") format = Format::s32le;
            else if (value == "f64le") format = Format::f64le;
            else { std::cerr << "unknown format " << value << '\n'; return 2; }
        } else if (argument == "-h" || argument == "--help") return usage();
        else if (!argument.empty() && argument.front() == '-') return usage();
        else artifact_path = argument;
    }
    if (block == 0) { std::cerr << "--block must be positive\n"; return 2; }
    if (bench_sources) return benchmark_sources(block, bench > 0 ? bench : 20000, rate);
    if (artifact_path.empty()) return usage();
    if (bench == 0 && !shape_only && (input_path.empty() || output_path.empty())) return usage();
    std::vector<MonitorEvent> events;
    if (!monitor_path.empty() && !read_monitor_script(monitor_path, events)) return 6;
    std::vector<SourceEvent> source_events;
    if (!source_path.empty() && !read_source_script(source_path, source_events)) return 6;

    std::ifstream artifact_file(artifact_path, std::ios::binary);
    if (!artifact_file) {
        std::cerr << "cannot read " << artifact_path << '\n';
        return 3;
    }
    std::ostringstream artifact_text;
    artifact_text << artifact_file.rdbuf();

    usb16x16::DspStage stage;
    try {
        stage = usb16x16::DspStage::load(artifact_text.str(), rate);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 4;
    }
    if (shape_only) {
        std::cout << "shape_key=" << stage.shape_key() << '\n' << stage.shape();
        return 0;
    }
    for (MonitorEvent& event : events) {
        if (!event.fold) continue;
        std::string why;
        if (!resolve_fold(stage, event.fold_set, event.fold_name, event.set_index, event.fold_index, why)) {
            std::cerr << monitor_path << ':' << event.line << ": " << why << '\n';
            return 6;
        }
    }
    if (!source_events.empty() && !stage.has_sources()) {
        std::cerr << source_path << ": the artifact has no sources (no `monitor 2` section)\n";
        return 6;
    }
    for (SourceEvent& event : source_events) {
        for (SourceEvent::Pair& pair : event.pairs) {
            std::string why;
            if (!resolve_pair(stage, pair, why)) {
                std::cerr << source_path << ':' << event.line << ": " << why << '\n';
                return 6;
            }
        }
    }
    const std::size_t net_channels = stage.has_sources() ? stage.monitor().inputs_net : 0;
    if (!net_path.empty() && net_channels == 0) {
        std::cerr << "--net-input: the artifact has no Dante inputs\n";
        return 2;
    }
    usb16x16::DspStage update;
    if (swap) {
        std::ifstream update_file(swap_path, std::ios::binary);
        if (!update_file) { std::cerr << "cannot read " << swap_path << '\n'; return 3; }
        std::ostringstream update_text;
        update_text << update_file.rdbuf();
        try {
            update = usb16x16::DspStage::load(update_text.str(), rate);
        } catch (const std::exception& error) {
            std::cerr << swap_path << ": " << error.what() << '\n';
            return 4;
        }
        if (update.shape_key() != stage.shape_key()) {
            std::cerr << "swap refused: " << swap_path << " has shape " << update.shape_key()
                      << ", the loaded artifact " << stage.shape_key() << '\n';
            return 5;
        }
    }
    std::cerr << "preset=\"" << stage.preset() << "\""
              << " internal=" << stage.internal_channels()
              << " biquads=" << stage.biquad_count()
              << " delay=" << stage.delay_samples() << " samples"
              << " block=" << block
              << (bypass ? " BYPASSED" : "") << '\n';

    usb16x16::MonitorGains monitor;
    if (bench > 0) {
        std::string fold_label = "full";
        if (!bench_fold_set.empty()) {
            std::size_t set = 0;
            std::size_t fold = 0;
            std::string why;
            if (!resolve_fold(stage, bench_fold_set, bench_fold_name, set, fold, why)) {
                std::cerr << "--bench-fold: " << why << '\n';
                return 2;
            }
            stage.set_fold(set, fold);
            // Settle past the crossfade so the timed calls run on the fold itself.
            std::vector<float> settle(static_cast<std::size_t>(rate / 100 + 1) * kChannels, 0.0F);
            stage.process(settle.data(), rate / 100 + 1);
            fold_label = stage.monitor().sets[set].id + ":" + bench_fold_name;
        }
        if (!bench_monitor) return benchmark(stage, nullptr, block, bench, rate, fold_label);
        usb16x16::MonitorGains::Targets targets;
        targets.gain.fill(bench_gain);
        targets.ramp_frames.fill(1);
        std::string reason;
        if (!monitor.publish(targets, reason)) {
            std::cerr << "--bench-monitor: " << reason << '\n';
            return 2;
        }
        monitor.process(nullptr, 0);
        return benchmark(stage, &monitor, block, bench, rate, fold_label);
    }

    std::ifstream input(input_path, std::ios::binary);
    if (!input) { std::cerr << "cannot read " << input_path << '\n'; return 3; }
    std::ofstream output(output_path, std::ios::binary);
    if (!output) { std::cerr << "cannot write " << output_path << '\n'; return 3; }

    std::ifstream net_input;
    if (!net_path.empty()) {
        net_input.open(net_path, std::ios::binary);
        if (!net_input) { std::cerr << "cannot read " << net_path << '\n'; return 3; }
    }

    const std::size_t width = bytes_per_sample(format);
    std::vector<unsigned char> raw(block * kChannels * width);
    std::vector<float> samples(block * kChannels);
    // A stage with more than the 16 USB inputs is fed from this, the USB side
    // first and the Dante side after it; otherwise the 16 run in place.
    const std::size_t stage_width = stage.physical_in_channels();
    const bool wide = stage_width > kChannels;
    std::vector<float> stage_in(wide ? block * stage_width : 0);
    std::vector<unsigned char> net_raw(block * net_channels * width);
    usb16x16::SourceGains source_gains = stage.default_source_gains();
    std::uint64_t frames_done = 0;
    std::size_t next_event = 0;
    std::size_t next_source = 0;

    while (input) {
        // Every event due at this frame, in file order. Each publish is taken
        // at once (a zero-frame process), as it would be at the top of the
        // next block, so several events on one frame apply in turn.
        while (next_event < events.size() && events[next_event].frame == frames_done) {
            const MonitorEvent& event = events[next_event++];
            if (event.fold) {
                // Taken by the stage at the top of the block that starts here.
                stage.set_fold(event.set_index, event.fold_index);
                std::cerr << "FOLD frame " << frames_done << " set " << event.set_index << " fold "
                          << event.fold_index << " (" << event.fold_name << ")\n";
            } else if (event.silence) {
                monitor.start_from_silence(event.ramp);
            } else {
                std::string reason;
                if (!monitor.publish(event.targets, reason)) {
                    std::cerr << monitor_path << ':' << event.line << ": refused: " << reason << '\n';
                    return 6;
                }
                monitor.process(nullptr, 0);
            }
        }
        while (next_source < source_events.size() && source_events[next_source].frame == frames_done) {
            const SourceEvent& event = source_events[next_source++];
            if (event.kind == SourceEvent::Kind::fade) {
                stage.fade_in_domain(event.domain, event.ramp);
                continue;
            }
            for (const SourceEvent::Pair& pair : event.pairs) {
                source_gains.gain[pair.set_index][pair.source_index] = pair.gain;
            }
            source_gains.ramp_frames = event.ramp;
            const bool taken = event.kind == SourceEvent::Kind::snap ? stage.snap_source_gains(source_gains)
                                                                     : stage.set_source_gains(source_gains);
            if (!taken) {
                std::cerr << source_path << ':' << event.line << ": refused\n";
                return 6;
            }
            // Taken at once, so several events on one frame apply in turn.
            stage.process(nullptr, 0, nullptr, 0);
        }
        // A block boundary on the next event's frame.
        std::size_t want = block;
        if (next_event < events.size()) {
            want = static_cast<std::size_t>(std::min<std::uint64_t>(want, events[next_event].frame - frames_done));
        }
        if (next_source < source_events.size()) {
            want = static_cast<std::size_t>(
                std::min<std::uint64_t>(want, source_events[next_source].frame - frames_done));
        }
        input.read(reinterpret_cast<char*>(raw.data()),
                   static_cast<std::streamsize>(want * kChannels * width));
        const std::size_t read_bytes = static_cast<std::size_t>(input.gcount());
        const std::size_t frames = read_bytes / (kChannels * width);
        if (frames == 0) break;
        for (std::size_t index = 0; index < frames * kChannels; ++index) {
            samples[index] = decode(raw.data() + index * width, format);
        }
        if (wide) {
            std::size_t net_frames = 0;
            if (net_input.is_open() && net_input) {
                net_input.read(reinterpret_cast<char*>(net_raw.data()),
                               static_cast<std::streamsize>(frames * net_channels * width));
                net_frames = static_cast<std::size_t>(net_input.gcount()) / (net_channels * width);
            }
            for (std::size_t frame = 0; frame < frames; ++frame) {
                float* const into = stage_in.data() + frame * stage_width;
                std::copy(samples.data() + frame * kChannels, samples.data() + (frame + 1) * kChannels, into);
                std::fill(into + kChannels, into + stage_width, 0.0F);
                if (frame < net_frames) {
                    for (std::size_t channel = 0; channel < net_channels; ++channel) {
                        into[kChannels + channel] =
                            decode(net_raw.data() + (frame * net_channels + channel) * width, format);
                    }
                }
            }
        }
        if (swap && frames_done >= swap_frame) {
            // The first block boundary at or after the frame, once.
            std::string reason;
            if (stage.publish(update, reason)) {
                std::cerr << "DSPLIVE published at frame " << frames_done
                          << " preset=\"" << update.preset() << "\"" << '\n';
            } else {
                std::cerr << "DSPLIVE refused at frame " << frames_done << ": " << reason << '\n';
                return 5;
            }
            swap = false;
        }
        if (!bypass) {
            if (wide) stage.process(stage_in.data(), stage_width, samples.data(), frames);
            else stage.process(samples.data(), frames);
        }
        monitor.process(samples.data(), frames);
        for (std::size_t index = 0; index < frames * kChannels; ++index) {
            encode(raw.data() + index * width, samples[index], format);
        }
        output.write(reinterpret_cast<const char*>(raw.data()),
                     static_cast<std::streamsize>(frames * kChannels * width));
        frames_done += frames;
    }
    output.flush();
    std::cerr << "frames=" << frames_done << '\n';
    if (next_event < events.size()) {
        std::cerr << monitor_path << ':' << events[next_event].line << ": event at frame "
                  << events[next_event].frame << " is past the end of the input\n";
        return 6;
    }
    if (next_source < source_events.size()) {
        std::cerr << source_path << ':' << source_events[next_source].line << ": event at frame "
                  << source_events[next_source].frame << " is past the end of the input\n";
        return 6;
    }
    if (!events.empty()) std::cerr << "MONITOR events=" << events.size() << '\n';
    if (!source_events.empty()) std::cerr << "SOURCES events=" << source_events.size() << '\n';
    return 0;
}
