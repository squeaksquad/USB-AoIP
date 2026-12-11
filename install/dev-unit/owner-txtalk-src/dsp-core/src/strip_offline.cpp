// Standalone double-precision runner and micro-benchmark for StripBank (Phase B).
//
// Used by dsp-compiler/verify-strip.py to compare StripBank against an
// independent Python implementation in raw f64le (no float32 truncation), and
// on Pi 5 with --bench-strips to calibrate dsp-compiler/budget.mjs.

#include "usb16x16/input_strip.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace usb16x16;

struct Event {
    std::uint64_t frame{0};
    StripParams params{};
};

bool parse_params_file(const std::string& path,
                       std::size_t& width,
                       unsigned& rate,
                       StripParams& initial,
                       std::vector<Event>& events) {
    std::ifstream in(path);
    if (!in) {
        std::cerr << "cannot open " << path << '\n';
        return false;
    }
    StripParams cur;
    bool have_event = false;
    std::uint64_t ev_frame = 0;

    auto flush_event = [&]() {
        if (have_event) {
            events.push_back(Event{ev_frame, cur});
            have_event = false;
        }
    };

    std::string line;
    while (std::getline(in, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        std::istringstream ss(line);
        std::string key;
        if (!(ss >> key)) continue;
        if (key == "width") {
            ss >> width;
        } else if (key == "rate") {
            ss >> rate;
        } else if (key == "at") {
            if (!have_event) {
                initial = cur;
            } else {
                flush_event();
            }
            ss >> ev_frame;
            have_event = true;
        } else if (key == "bypass") {
            int v = 0; ss >> v; cur.bypass = (v != 0);
        } else if (key == "gate") {
            int en = 0; std::string mode, det;
            ss >> en >> mode >> det
               >> cur.gate.threshold_db >> cur.gate.ratio >> cur.gate.range_db
               >> cur.gate.attack_ms >> cur.gate.hold_ms >> cur.gate.release_ms;
            cur.gate.enabled = (en != 0);
            cur.gate.mode = (mode == "gate") ? GateMode::gate : GateMode::expander;
            cur.gate.detector = (det == "rms") ? DetectorKind::rms : DetectorKind::peak;
        } else if (key == "eq") {
            int en = 0; ss >> en; cur.eq.enabled = (en != 0);
        } else if (key == "band") {
            std::size_t b = 0; StripSection s;
            ss >> b >> s.b0 >> s.b1 >> s.b2 >> s.a1 >> s.a2;
            if (b < kStripEqBands) cur.eq.bands[b] = s;
        } else if (key == "comp") {
            int en = 0; std::string det;
            ss >> en >> det
               >> cur.comp.threshold_db >> cur.comp.ratio >> cur.comp.knee_db
               >> cur.comp.attack_ms >> cur.comp.release_ms >> cur.comp.makeup_db;
            cur.comp.enabled = (en != 0);
            cur.comp.detector = (det == "rms") ? DetectorKind::rms : DetectorKind::peak;
        } else {
            std::cerr << "unknown key: " << key << '\n';
            return false;
        }
    }
    if (have_event) {
        flush_event();
    } else {
        initial = cur;
    }
    return true;
}

int run_bench(unsigned rate, std::size_t block, std::size_t iters) {
    auto bench_case = [&](const char* label, std::size_t strips, std::size_t width,
                          bool bypass, bool gate, bool eq, bool comp, DetectorKind det) {
        std::vector<StripSpec> specs;
        std::vector<StripParams> params;
        for (std::size_t i = 0; i < strips; ++i) {
            StripSpec sp;
            sp.source_id = "s" + std::to_string(i);
            sp.tap = StripTap::monitor;
            sp.width = width;
            for (std::size_t c = 0; c < width; ++c) {
                sp.channels[c] = c;
                sp.ext_out[c] = c;
            }
            StripParams pm;
            pm.bypass = bypass;
            pm.gate.enabled = gate;
            pm.gate.detector = det;
            pm.eq.enabled = eq;
            for (std::size_t b = 0; b < kStripEqBands; ++b) {
                const double f = 100.0 * std::pow(3.5, static_cast<double>(b));
                const double A = std::pow(10.0, 3.0 / 40.0);
                const double w = 2.0 * 3.14159265358979323846 * f / rate;
                const double c = std::cos(w);
                const double alpha = std::sin(w) / 2.0;
                const double a0 = 1.0 + alpha / A;
                pm.eq.bands[b] = {(1.0 + alpha * A) / a0, (-2.0 * c) / a0, (1.0 - alpha * A) / a0,
                                  (-2.0 * c) / a0, (1.0 - alpha / A) / a0};
            }
            pm.comp.enabled = comp;
            pm.comp.detector = det;
            specs.push_back(sp);
            params.push_back(pm);
        }

        StripBank bank;
        bank.configure(std::move(specs), params, rate);

        std::vector<std::vector<double>> in(width, std::vector<double>(block, 0.0));
        std::vector<std::vector<double>> out(width, std::vector<double>(block, 0.0));
        for (std::size_t c = 0; c < width; ++c) {
            for (std::size_t n = 0; n < block; ++n) {
                in[c][n] = 0.25 * std::sin(0.05 * static_cast<double>(n + c * 17));
            }
        }
        std::vector<const double*> in_p(width);
        std::vector<double*> out_p(width);
        for (std::size_t c = 0; c < width; ++c) {
            in_p[c] = in[c].data();
            out_p[c] = out[c].data();
        }

        // Warmup.
        for (std::size_t k = 0; k < 200; ++k) {
            bank.take_params();
            for (std::size_t i = 0; i < strips; ++i) bank.process_planar(i, in_p.data(), out_p.data(), block);
        }

        std::vector<double> us(iters);
        for (std::size_t k = 0; k < iters; ++k) {
            const auto t0 = std::chrono::steady_clock::now();
            bank.take_params();
            for (std::size_t i = 0; i < strips; ++i) bank.process_planar(i, in_p.data(), out_p.data(), block);
            const auto t1 = std::chrono::steady_clock::now();
            us[k] = std::chrono::duration<double, std::micro>(t1 - t0).count();
        }
        double sum = 0.0;
        for (double v : us) sum += v;
        std::sort(us.begin(), us.end());
        const double mean = sum / static_cast<double>(iters);
        const double med = us[iters / 2];
        const double p99 = us[(iters * 99) / 100];
        const double mx = us.back();
        const double block_us = 1e6 * static_cast<double>(block) / static_cast<double>(rate);
        std::cout << std::fixed << std::setprecision(2)
                  << "BENCH " << label
                  << " rate=" << rate << " block=" << block
                  << " mean_us=" << mean << " median_us=" << med
                  << " p99_us=" << p99 << " max_us=" << mx
                  << " duty_pct=" << (100.0 * mean / block_us) << '\n';
    };

    bench_case("bypass_1x16", 1, 16, true, true, true, true, DetectorKind::peak);
    bench_case("full_peak_1x2", 1, 2, false, true, true, true, DetectorKind::peak);
    bench_case("full_rms_1x2", 1, 2, false, true, true, true, DetectorKind::rms);
    bench_case("full_peak_1x6", 1, 6, false, true, true, true, DetectorKind::peak);
    bench_case("full_peak_1x12", 1, 12, false, true, true, true, DetectorKind::peak);
    bench_case("full_peak_1x16", 1, 16, false, true, true, true, DetectorKind::peak);
    bench_case("full_rms_1x16", 1, 16, false, true, true, true, DetectorKind::rms);
    bench_case("eq_only_1x16", 1, 16, false, false, true, false, DetectorKind::peak);
    bench_case("dyn_only_1x16", 1, 16, false, true, false, true, DetectorKind::peak);
    bench_case("full_peak_4x16", 4, 16, false, true, true, true, DetectorKind::peak);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    bool bench = false;
    std::string spec_path, in_path, out_path, gr_path;
    unsigned rate = 48000;
    std::size_t block = 48;
    std::size_t iters = 10000;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--bench-strips") {
            bench = true;
        } else if (arg == "--spec" && i + 1 < argc) {
            spec_path = argv[++i];
        } else if (arg == "--in" && i + 1 < argc) {
            in_path = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            out_path = argv[++i];
        } else if (arg == "--gr" && i + 1 < argc) {
            gr_path = argv[++i];
        } else if (arg == "--rate" && i + 1 < argc) {
            rate = static_cast<unsigned>(std::stoul(argv[++i]));
        } else if (arg == "--block" && i + 1 < argc) {
            block = static_cast<std::size_t>(std::stoull(argv[++i]));
        } else if (arg == "--iters" && i + 1 < argc) {
            iters = static_cast<std::size_t>(std::stoull(argv[++i]));
        } else {
            std::cerr << "usage: usb16x16-strip-verify --spec FILE --in F64 --out F64 [--block N] [--gr FILE]\n"
                         "       usb16x16-strip-verify --bench-strips [--rate HZ] [--block N] [--iters N]\n";
            return 2;
        }
    }

    if (bench) return run_bench(rate, block, iters);
    if (spec_path.empty() || in_path.empty() || out_path.empty()) return 2;

    std::size_t width = 2;
    StripParams initial;
    std::vector<Event> events;
    if (!parse_params_file(spec_path, width, rate, initial, events)) return 1;

    std::ifstream fin(in_path, std::ios::binary);
    if (!fin) { std::cerr << "cannot read " << in_path << '\n'; return 1; }
    fin.seekg(0, std::ios::end);
    const std::size_t bytes = static_cast<std::size_t>(fin.tellg());
    fin.seekg(0, std::ios::beg);
    if (bytes % (width * sizeof(double)) != 0) {
        std::cerr << "input size not multiple of width * 8\n";
        return 1;
    }
    const std::size_t total_frames = bytes / (width * sizeof(double));
    std::vector<double> interleaved(total_frames * width);
    fin.read(reinterpret_cast<char*>(interleaved.data()), static_cast<std::streamsize>(bytes));

    StripSpec sp;
    sp.source_id = "test";
    sp.tap = StripTap::monitor;
    sp.width = width;
    for (std::size_t c = 0; c < width; ++c) { sp.channels[c] = c; sp.ext_out[c] = c; }

    StripBank bank;
    bank.configure({sp}, {initial}, rate);

    std::vector<std::vector<double>> buf(width, std::vector<double>(block));
    std::vector<const double*> in_p(width);
    std::vector<double*> out_p(width);
    for (std::size_t c = 0; c < width; ++c) { in_p[c] = buf[c].data(); out_p[c] = buf[c].data(); }

    std::ofstream fgr;
    if (!gr_path.empty()) {
        fgr.open(gr_path);
        fgr << std::fixed << std::setprecision(9);
    }

    std::size_t ev_idx = 0;
    std::size_t pos = 0;
    while (pos < total_frames) {
        while (ev_idx < events.size() && events[ev_idx].frame == pos) {
            std::string reason;
            if (!bank.publish_params({events[ev_idx].params}, reason)) {
                std::cerr << "publish failed at frame " << pos << ": " << reason << '\n';
                return 1;
            }
            bank.take_params();
            ++ev_idx;
        }
        std::size_t n = std::min(block, total_frames - pos);
        if (ev_idx < events.size() && events[ev_idx].frame > pos) {
            n = std::min(n, static_cast<std::size_t>(events[ev_idx].frame - pos));
        }

        for (std::size_t f = 0; f < n; ++f) {
            for (std::size_t c = 0; c < width; ++c) {
                buf[c][f] = interleaved[(pos + f) * width + c];
            }
        }
        bank.take_params();
        bank.process_planar(0, in_p.data(), out_p.data(), n);
        for (std::size_t f = 0; f < n; ++f) {
            for (std::size_t c = 0; c < width; ++c) {
                interleaved[(pos + f) * width + c] = buf[c][f];
            }
        }
        if (fgr) {
            const auto gr = bank.block_gr(0);
            fgr << pos << ' ' << n << ' ' << gr.gate_db << ' ' << gr.comp_db << '\n';
        }
        pos += n;
    }

    std::ofstream fout(out_path, std::ios::binary);
    fout.write(reinterpret_cast<const char*>(interleaved.data()), static_cast<std::streamsize>(bytes));
    return fout ? 0 : 1;
}
