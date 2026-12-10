#include "usb16x16/input_strip.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace usb16x16;

int failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << expr << '\n';
        ++failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void check_near(double actual, double expected, double tol, const char* label, int line) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tol) {
        std::cerr << "FAIL line " << line << " (" << label << "): actual=" << actual
                  << " expected=" << expected << " diff=" << std::abs(actual - expected)
                  << " tol=" << tol << '\n';
        ++failures;
    }
}

#define CHECK_NEAR(a, b, t, lbl) check_near((a), (b), (t), (lbl), __LINE__)

StripSpec make_spec(std::string id, StripTap tap, std::size_t first, std::size_t width) {
    StripSpec s;
    s.source_id = std::move(id);
    s.tap = tap;
    s.width = width;
    for (std::size_t c = 0; c < width; ++c) {
        s.channels[c] = first + c;
        s.ext_out[c] = c;
    }
    return s;
}

StripSection cookbook_bell(double freq, double gain_db, double q, double rate) {
    const double A = std::pow(10.0, gain_db / 40.0);
    const double w = 2.0 * 3.14159265358979323846 * freq / rate;
    const double c = std::cos(w);
    const double alpha = std::sin(w) / (2.0 * q);
    const double a0 = 1.0 + alpha / A;
    return {
        (1.0 + alpha * A) / a0,
        (-2.0 * c) / a0,
        (1.0 - alpha * A) / a0,
        (-2.0 * c) / a0,
        (1.0 - alpha / A) / a0,
    };
}

StripSection cookbook_hpf(double freq, double q, double rate) {
    const double w = 2.0 * 3.14159265358979323846 * freq / rate;
    const double c = std::cos(w);
    const double alpha = std::sin(w) / (2.0 * q);
    const double a0 = 1.0 + alpha;
    return {
        ((1.0 + c) * 0.5) / a0,
        (-(1.0 + c)) / a0,
        ((1.0 + c) * 0.5) / a0,
        (-2.0 * c) / a0,
        (1.0 - alpha) / a0,
    };
}

std::vector<std::vector<double>> run_planar(StripBank& bank,
                                            std::size_t idx,
                                            const std::vector<std::vector<double>>& in,
                                            std::size_t block_size) {
    const std::size_t W = in.size();
    const std::size_t total = in[0].size();
    std::vector<std::vector<double>> out(W, std::vector<double>(total, 0.0));
    std::vector<const double*> in_ptrs(W);
    std::vector<double*> out_ptrs(W);

    for (std::size_t pos = 0; pos < total; pos += block_size) {
        const std::size_t n = std::min(block_size, total - pos);
        bank.take_params();
        for (std::size_t c = 0; c < W; ++c) {
            in_ptrs[c] = in[c].data() + pos;
            out_ptrs[c] = out[c].data() + pos;
        }
        bank.process_planar(idx, in_ptrs.data(), out_ptrs.data(), n);
    }
    return out;
}

void test_validation() {
    auto expect_throw = [](auto fn, const char* label) {
        bool threw = false;
        try {
            fn();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        if (!threw) {
            std::cerr << "FAIL: expected throw for " << label << '\n';
            ++failures;
        }
    };

    StripParams good;
    StripBank::validate_params(good, "ok");

    expect_throw([&] { auto p = good; p.gate.threshold_db = 1.0; StripBank::validate_params(p); }, "gate thresh > 0");
    expect_throw([&] { auto p = good; p.gate.ratio = 0.5; StripBank::validate_params(p); }, "gate ratio < 1");
    expect_throw([&] { auto p = good; p.gate.range_db = -1.0; StripBank::validate_params(p); }, "gate range < 0");
    expect_throw([&] { auto p = good; p.gate.attack_ms = 0.01; StripBank::validate_params(p); }, "gate attack too small");
    expect_throw([&] { auto p = good; p.gate.hold_ms = 600.0; StripBank::validate_params(p); }, "gate hold too big");
    expect_throw([&] { auto p = good; p.gate.release_ms = 1.0; StripBank::validate_params(p); }, "gate release too small");
    expect_throw([&] { auto p = good; p.comp.threshold_db = -70.0; StripBank::validate_params(p); }, "comp thresh < -60");
    expect_throw([&] { auto p = good; p.comp.ratio = 25.0; StripBank::validate_params(p); }, "comp ratio > 20");
    expect_throw([&] { auto p = good; p.comp.knee_db = 30.0; StripBank::validate_params(p); }, "comp knee > 24");
    expect_throw([&] { auto p = good; p.comp.makeup_db = 30.0; StripBank::validate_params(p); }, "comp makeup > 24");
    expect_throw([&] { auto p = good; p.eq.bands[0].b0 = std::numeric_limits<double>::quiet_NaN(); StripBank::validate_params(p); }, "eq NaN");
    expect_throw([&] { auto s = make_spec("BAD_ID", StripTap::monitor, 0, 2); StripBank::validate_spec(s); }, "bad id");
    expect_throw([&] { auto s = make_spec("ok", StripTap::monitor, 0, 0); StripBank::validate_spec(s); }, "zero width");
}

void test_hard_bypass_and_s32() {
    StripBank bank;
    StripParams p;
    p.bypass = true;
    p.comp.enabled = true;
    p.comp.threshold_db = -30.0;
    p.comp.ratio = 10.0;
    p.comp.makeup_db = 12.0;

    bank.configure({make_spec("dante-1", StripTap::print, 2, 4)}, {p}, 48000);
    CHECK(bank.control_step() == 8);
    CHECK(bank.bypass_ramp_frames() == 480);
    bank.take_params();
    CHECK(bank.strip_settled_bypassed(0));

    // Interleaved S32 with deliberate low-byte noise on all channels; hard
    // bypass must not convert or touch a single bit of any channel.
    constexpr std::size_t stride = 16;
    constexpr std::size_t frames = 64;
    std::vector<std::int32_t> buf(stride * frames);
    for (std::size_t i = 0; i < buf.size(); ++i) {
        buf[i] = static_cast<std::int32_t>((i * 2654435761u) ^ 0x5A5A5A5Au);
    }
    const auto copy = buf;
    const bool ran = bank.process_interleaved_s32(buf.data(), stride, frames);
    CHECK(!ran);
    CHECK(buf == copy);
    CHECK(bank.block_gr(0).gate_db == 0.0);
    CHECK(bank.block_gr(0).comp_db == 0.0);

    // Engage strip live: must fade in over 480 frames (10 ms) and touch ONLY
    // channels 2..5 (leaving channels 0, 1, 6..15 completely untouched!).
    p.bypass = false;
    std::string reason;
    CHECK(bank.publish_params({p}, reason));
    const bool ran2 = bank.process_interleaved_s32(buf.data(), stride, frames);
    CHECK(ran2);
    CHECK(!bank.strip_settled_bypassed(0));
    CHECK(bank.generation() == 1);
    for (std::size_t n = 0; n < frames; ++n) {
        for (std::size_t c = 0; c < stride; ++c) {
            if (c < 2 || c >= 6) {
                CHECK(buf[n * stride + c] == copy[n * stride + c]);
            }
        }
    }

    // Re-bypass live and run 10 ms (480 frames = 10 blocks of 48) -> must settle
    // back into true hard bypass on the next block.
    p.bypass = true;
    CHECK(bank.publish_params({p}, reason));
    for (int b = 0; b < 10; ++b) {
        bank.process_interleaved_s32(buf.data(), stride, 48);
    }
    CHECK(bank.strip_settled_bypassed(0));
    const auto settled_copy = buf;
    CHECK(!bank.process_interleaved_s32(buf.data(), stride, 48));
    CHECK(buf == settled_copy);
}

void test_block_size_independence() {
    constexpr unsigned rate = 48000;
    constexpr std::size_t N = 2400;
    std::vector<std::vector<double>> in(6, std::vector<double>(N, 0.0));
    for (std::size_t n = 0; n < N; ++n) {
        const double env = (n < 600) ? 0.002 : ((n < 1500) ? 0.6 : 0.01);
        for (std::size_t c = 0; c < 6; ++c) {
            in[c][n] = env * std::sin(2.0 * 3.14159265358979323846 * (220.0 + 90.0 * c) * n / rate);
        }
    }

    StripParams p;
    p.bypass = false;
    p.gate.enabled = true;
    p.gate.mode = GateMode::expander;
    p.gate.detector = DetectorKind::rms;
    p.gate.threshold_db = -30.0;
    p.gate.ratio = 4.0;
    p.gate.range_db = 40.0;
    p.gate.attack_ms = 2.0;
    p.gate.hold_ms = 10.0;
    p.gate.release_ms = 40.0;
    p.eq.enabled = true;
    p.eq.bands[0] = cookbook_hpf(80.0, 0.7071067811865475, rate);
    p.eq.bands[1] = cookbook_bell(1000.0, 3.0, 1.4, rate);
    p.comp.enabled = true;
    p.comp.detector = DetectorKind::peak;
    p.comp.threshold_db = -14.0;
    p.comp.ratio = 4.0;
    p.comp.knee_db = 6.0;
    p.comp.attack_ms = 5.0;
    p.comp.release_ms = 50.0;
    p.comp.makeup_db = 2.5;

    StripBank ref_bank;
    ref_bank.configure({make_spec("surround", StripTap::monitor, 0, 6)}, {p}, rate);
    const auto ref = run_planar(ref_bank, 0, in, 48);

    for (const std::size_t blk : {std::size_t{1}, std::size_t{7}, std::size_t{13}, std::size_t{32}, std::size_t{96}, std::size_t{256}}) {
        StripBank b;
        b.configure({make_spec("surround", StripTap::monitor, 0, 6)}, {p}, rate);
        const auto got = run_planar(b, 0, in, blk);
        bool exact = true;
        for (std::size_t c = 0; c < 6 && exact; ++c) {
            if (std::memcmp(got[c].data(), ref[c].data(), N * sizeof(double)) != 0) exact = false;
        }
        if (!exact) {
            std::cerr << "FAIL: block size " << blk << " not bit-identical to block 48\n";
            ++failures;
        }
    }
}

void test_static_curves_and_linking() {
    constexpr unsigned rate = 48000;
    constexpr std::size_t N = 24000; // 0.5 s for full steady state

    // 1. Compressor hard knee + soft knee steady-state accuracy with DC input.
    {
        // DC level = -6 dBFS -> amplitude 10^(-6/20).
        const double amp = std::pow(10.0, -6.0 / 20.0);
        // 8-channel strip: ONLY channel 5 carries signal; channel 0 carries tiny -40 dB DC.
        // Linked detector must apply the EXACT same gain reduction to channel 0 and channel 5!
        std::vector<std::vector<double>> in(8, std::vector<double>(N, 0.0));
        const double probe = 0.01;
        std::fill(in[0].begin(), in[0].end(), probe);
        std::fill(in[5].begin(), in[5].end(), amp);

        StripParams p;
        p.bypass = false;
        p.comp.enabled = true;
        p.comp.detector = DetectorKind::peak;
        p.comp.threshold_db = -18.0; // over = +12 dB
        p.comp.ratio = 4.0;          // slope = 0.75 -> GR = -9.0 dB
        p.comp.knee_db = 0.0;        // hard knee
        p.comp.attack_ms = 1.0;
        p.comp.release_ms = 20.0;
        p.comp.makeup_db = 3.0;      // net = -6.0 dB

        StripBank bank;
        bank.configure({make_spec("linked", StripTap::monitor, 0, 8)}, {p}, rate);
        const auto out = run_planar(bank, 0, in, 48);

        const double expected_gain = std::pow(10.0, (-9.0 + 3.0) / 20.0);
        CHECK_NEAR(out[5].back() / amp, expected_gain, 1e-6, "hard-knee comp hot ch");
        CHECK_NEAR(out[0].back() / probe, expected_gain, 1e-6, "hard-knee comp linked quiet ch");
        CHECK_NEAR(bank.block_gr(0).comp_db, -9.0, 1e-4, "hard-knee GR readout");

        // Soft knee midpoint: input exactly at threshold (-18 dB), knee = 12 dB ->
        // target_gr = -slope * (W/2)^2 / (2W) = -0.75 * 12 / 8 = -1.125 dB.
        const double t_amp = std::pow(10.0, -18.0 / 20.0);
        std::fill(in[5].begin(), in[5].end(), t_amp);
        p.comp.knee_db = 12.0;
        p.comp.makeup_db = 0.0;
        StripBank soft_bank;
        soft_bank.configure({make_spec("soft", StripTap::monitor, 0, 8)}, {p}, rate);
        const auto soft_out = run_planar(soft_bank, 0, in, 48);
        CHECK_NEAR(soft_out[5].back() / t_amp, std::pow(10.0, -1.125 / 20.0), 1e-6, "soft-knee midpoint");
        CHECK_NEAR(soft_bank.block_gr(0).comp_db, -1.125, 1e-4, "soft-knee GR readout");
    }

    // 2. Gate hold + release timing + Expander ratio & range clamp.
    {
        // High level (-10 dB) for 0..4799 (100 ms), then low (-50 dB) for 4800..23999 (400 ms).
        // Hold = 50 ms (2400 samples), so gate must stay open (~0 dB GR) through sample 7199,
        // and then close toward -30 dB range floor.
        const double hi = std::pow(10.0, -10.0 / 20.0);
        const double lo = std::pow(10.0, -50.0 / 20.0);
        std::vector<std::vector<double>> in(2, std::vector<double>(N, lo));
        std::fill(in[0].begin(), in[0].begin() + 4800, hi);

        StripParams p;
        p.bypass = false;
        p.gate.enabled = true;
        p.gate.mode = GateMode::gate;
        p.gate.detector = DetectorKind::peak;
        p.gate.threshold_db = -30.0;
        p.gate.range_db = 30.0;
        p.gate.attack_ms = 1.0;
        p.gate.hold_ms = 50.0;
        p.gate.release_ms = 20.0;

        StripBank bank;
        bank.configure({make_spec("gate", StripTap::monitor, 0, 2)}, {p}, rate);
        const auto out = run_planar(bank, 0, in, 48);

        // During hold (at 4800 + 2000 = 6800, 41.7 ms after drop): still open!
        CHECK_NEAR(out[0][6800] / lo, 1.0, 1e-9, "gate stays open during hold");
        CHECK_NEAR(out[1][6800] / lo, 1.0, 1e-9, "gate linked ch2 open during hold");
        // After hold + 1 time constant (4800 + 2400 + 960 = 8160): ~63.2% of -30 dB = -18.96 dB.
        const double g_tau = out[0][8160] / lo;
        const double db_tau = 20.0 * std::log10(g_tau);
        CHECK_NEAR(db_tau, -30.0 * (1.0 - std::exp(-1.0)), 0.5, "gate release 1-tau");
        // Steady state closed: -30 dB floor.
        CHECK_NEAR(20.0 * std::log10(out[0].back() / lo), -30.0, 1e-3, "gate closed floor");
        CHECK_NEAR(bank.block_gr(0).gate_db, -30.0, 1e-3, "gate GR readout");

        // Expander mode: L = -50 dB, thresh = -40 dB, ratio = 3.0 ->
        // target_gr = (-50 - -40) * (3 - 1) = -20 dB (above -30 dB floor).
        p.gate.mode = GateMode::expander;
        p.gate.threshold_db = -40.0;
        p.gate.ratio = 3.0;
        p.gate.hold_ms = 0.0;
        StripBank exp_bank;
        exp_bank.configure({make_spec("exp", StripTap::monitor, 0, 2)}, {p}, rate);
        const auto exp_out = run_planar(exp_bank, 0, in, 48);
        CHECK_NEAR(20.0 * std::log10(exp_out[0].back() / lo), -20.0, 1e-3, "expander steady-state -20 dB");
    }
}

void test_96k_control_step_and_live_eq_seed() {
    StripBank b96;
    StripParams p;
    p.bypass = false;
    p.eq.enabled = true;
    p.eq.bands[0] = cookbook_bell(1000.0, 6.0, 1.0, 96000.0);
    b96.configure({make_spec("hi", StripTap::monitor, 0, 2)}, {p}, 96000);
    CHECK(b96.control_step() == 16);
    CHECK(b96.bypass_ramp_frames() == 960);

    // Live-enable band 1 on DC input with unity DC gain (a bell filter has 0 dB gain at DC):
    // warm band 0 past its step transient (2000 samples at 96 kHz), then seeding
    // band 1's history from band 0's {y1, y2} must keep DC output rock-steady at 0.5!
    std::vector<double> ch0(2400, 0.5), ch1(2400, 0.5);
    const double* in_p[2] = {ch0.data(), ch1.data()};
    std::vector<double> out0(2400, 0.0), out1(2400, 0.0);
    double* out_p[2] = {out0.data(), out1.data()};
    b96.take_params();
    b96.process_planar(0, in_p, out_p, 2400);
    CHECK_NEAR(out0[2399], 0.5, 1e-9, "bell DC steady before live enable");

    p.eq.bands[1] = cookbook_bell(3000.0, -6.0, 2.0, 96000.0);
    std::string reason;
    CHECK(b96.publish_params({p}, reason));
    b96.take_params();
    b96.process_planar(0, in_p, out_p, 192);
    double max_dev = 0.0;
    for (std::size_t n = 0; n < 192; ++n) {
        max_dev = std::max(max_dev, std::abs(out0[n] - 0.5));
    }
    CHECK_NEAR(max_dev, 0.0, 1e-9, "live EQ band enable DC click-free");

    // Shape mismatch refusal.
    StripBank other;
    other.configure({make_spec("hi", StripTap::monitor, 0, 4)}, {p}, 96000);
    CHECK(!b96.publish(other, reason));
    CHECK(!reason.empty());
}

void test_bypass_click_free() {
    // Active strip at +6 dB makeup on DC = 0.25 -> output = ~0.5.
    // Toggling bypass -> true must linearly crossfade over 480 samples with
    // per-sample step <= |0.5 - 0.25| / 480 + 1e-9.
    constexpr unsigned rate = 48000;
    StripParams p;
    p.bypass = false;
    p.comp.enabled = true;
    p.comp.threshold_db = 0.0; // no compression, only +6 dB makeup
    p.comp.makeup_db = 6.0;

    StripBank bank;
    bank.configure({make_spec("s", StripTap::monitor, 0, 1)}, {p}, rate);

    std::vector<double> in(960, 0.25), out(960, 0.0);
    const double* in_p[1] = {in.data()};
    double* out_p[1] = {out.data()};

    bank.take_params();
    bank.process_planar(0, in_p, out_p, 48); // warm active
    const double active_val = out[47];

    p.bypass = true;
    std::string reason;
    CHECK(bank.publish_params({p}, reason));
    bank.take_params();
    bank.process_planar(0, in_p, out_p, 960);

    const double expected_step = std::abs(active_val - 0.25) / 480.0;
    double prev = active_val;
    for (std::size_t n = 0; n < 960; ++n) {
        const double step = std::abs(out[n] - prev);
        if (step > expected_step + 1e-9) {
            std::cerr << "FAIL: bypass fade click at n=" << n << " step=" << step
                      << " expected<=" << expected_step << '\n';
            ++failures;
            break;
        }
        prev = out[n];
    }
    CHECK(bank.strip_settled_bypassed(0));
    CHECK_NEAR(out[479], 0.25, 1e-12, "fade settled exact dry at sample 479");
    CHECK(out[480] == 0.25);
}

} // namespace

int main() {
    test_validation();
    test_hard_bypass_and_s32();
    test_block_size_independence();
    test_static_curves_and_linking();
    test_96k_control_step_and_live_eq_seed();
    test_bypass_click_free();
    if (failures != 0) {
        std::cerr << failures << " strip_tests failure(s)\n";
        return 1;
    }
    std::cout << "strip_tests: all checks passed\n";
    return 0;
}
