// Mac-side test of the owner's PI law against a model of the plant: a depth fed
// by the rate difference of two clocks, steered through an integer ppm control,
// observed once a second with wake jitter on the reading.
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/servo_test servo_test.cpp && /tmp/servo_test
#include "servo.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using usb16x16::owner::PitchPi;
using usb16x16::owner::pitch_value;
using usb16x16::owner::tied_error;

namespace {

int failures = 0;

struct Outcome {
    double worst_error_after_settle{};
    double worst_error_ever{};
    double final_integral{};
};

// sign as pitch_value takes it: -1 models the outgoing direction, +1 the return.
Outcome run(double clock_offset_ppm, int sign, double seed_integral, double start_error, unsigned seconds) {
    PitchPi servo;
    servo.restart(seed_integral);
    std::mt19937 rng(7);
    std::normal_distribution<double> jitter(0.0, 1.5);   // frames of reading noise on a one-second mean
    double error = start_error;
    int pitch = pitch_value(servo.output(), sign);
    Outcome outcome;
    for (unsigned second = 0; second < seconds; ++second) {
        // Outgoing depth rises with the host's rate and with Capture Pitch;
        // the return queue falls with the host's rate and with Playback Pitch.
        const double applied_ppm = static_cast<double>(pitch - 1000000);
        const double rate_ppm = sign < 0 ? clock_offset_ppm + applied_ppm : -(clock_offset_ppm + applied_ppm);
        error += 0.048 * rate_ppm;
        const double offset = servo.update(error + jitter(rng), 1.0);
        pitch = pitch_value(offset, sign);
        outcome.worst_error_ever = std::max(outcome.worst_error_ever, std::abs(error));
        if (second >= 600) outcome.worst_error_after_settle = std::max(outcome.worst_error_after_settle, std::abs(error));
    }
    outcome.final_integral = servo.integral();
    return outcome;
}

void check(bool ok, const char* what, const Outcome& o) {
    std::printf("%s %s: worst %.1f frames, after 600 s %.1f, integral %.1f ppm\n", ok ? "ok  " : "FAIL", what,
                o.worst_error_ever, o.worst_error_after_settle, o.final_integral);
    if (!ok) ++failures;
}


// --tie-pitch: one PitchPi on both controls, against a plant with both depths.
// The outgoing lead rises with the host's rate times Capture Pitch, the return
// queue falls with the host's rate times Playback Pitch, each as the
// single-depth model above has it; tied, both pitches are the same integer.
struct TiedOutcome {
    double worst_sum_drift{};       // |tx + rx - starting sum|, worst second
    double worst_tx_after_settle{}; // |tx - its resting point| after 600 s
    double worst_rx_after_settle{};
    double final_integral{};
    std::vector<double> differential;  // the tied error, noiseless, each second
};

TiedOutcome run_tied(double clock_offset_ppm, bool tx_flowing, bool rx_flowing, double tx, double rx, double tx_target,
                     double rx_target, double noise_frames, unsigned seconds) {
    PitchPi servo;
    servo.restart(0.0);
    std::mt19937 rng(11);
    std::normal_distribution<double> jitter(0.0, noise_frames > 0.0 ? noise_frames : 1.0);
    const auto noise = [&] { return noise_frames > 0.0 ? jitter(rng) : 0.0; };
    const double sum = tx + rx;
    // Where each depth rests: its target plus half of what the primes left over,
    // or its own target when it runs alone.
    const double tx_rest = rx_flowing ? tx_target + (sum - tx_target - rx_target) / 2.0 : tx_target;
    const double rx_rest = tx_flowing ? rx_target + (sum - tx_target - rx_target) / 2.0 : rx_target;
    int pitch_c = pitch_value(servo.output(), -1);
    int pitch_p = pitch_value(-servo.output(), +1);
    TiedOutcome outcome;
    for (unsigned second = 0; second < seconds; ++second) {
        if (pitch_c != pitch_p) {
            std::printf("FAIL tied: pitch_c %d and pitch_p %d differ\n", pitch_c, pitch_p);
            ++failures;
        }
        if (tx_flowing) tx += 0.048 * (clock_offset_ppm + static_cast<double>(pitch_c - 1000000));
        if (rx_flowing) rx -= 0.048 * (clock_offset_ppm + static_cast<double>(pitch_p - 1000000));
        const double error = tied_error(tx_flowing, tx + noise(), tx_target, rx_flowing, rx + noise(), rx_target);
        outcome.differential.push_back(tied_error(tx_flowing, tx, tx_target, rx_flowing, rx, rx_target));
        const double offset = servo.update(error, 1.0);
        pitch_c = pitch_value(offset, -1);
        pitch_p = pitch_value(-offset, +1);
        if (tx_flowing && rx_flowing) outcome.worst_sum_drift = std::max(outcome.worst_sum_drift, std::abs(tx + rx - sum));
        if (second >= 600) {
            if (tx_flowing) outcome.worst_tx_after_settle = std::max(outcome.worst_tx_after_settle, std::abs(tx - tx_rest));
            if (rx_flowing) outcome.worst_rx_after_settle = std::max(outcome.worst_rx_after_settle, std::abs(rx - rx_rest));
        }
    }
    outcome.final_integral = servo.integral();
    return outcome;
}

// The single-depth loop of run(), noiseless, its error each second.
std::vector<double> single_trajectory(double clock_offset_ppm, double start_error, unsigned seconds) {
    PitchPi servo;
    servo.restart(0.0);
    double error = start_error;
    int pitch = pitch_value(servo.output(), -1);
    std::vector<double> errors;
    for (unsigned second = 0; second < seconds; ++second) {
        error += 0.048 * (clock_offset_ppm + static_cast<double>(pitch - 1000000));
        errors.push_back(error);
        pitch = pitch_value(servo.update(error, 1.0), -1);
    }
    return errors;
}

// The first second from which an error stays within `band` frames.
unsigned settle_second(const std::vector<double>& errors, double band) {
    unsigned last_out = 0;
    for (unsigned i = 0; i < errors.size(); ++i) if (std::abs(errors[i]) > band) last_out = i + 1;
    return last_out;
}

void tied_checks() {
    // tied_error's three cases and their signs (targets 256 / 192).
    bool ok = tied_error(true, 266.0, 256.0, true, 192.0, 192.0) == 5.0      // lead deep: positive
              && tied_error(true, 256.0, 256.0, true, 182.0, 192.0) == 5.0   // queue shallow: positive
              && tied_error(true, 266.0, 256.0, true, 202.0, 192.0) == 0.0   // both deep: the sum, not steered
              && tied_error(true, 250.0, 256.0, false, 0.0, 192.0) == -6.0   // lead alone, its own error
              && tied_error(false, 0.0, 256.0, true, 200.0, 192.0) == -8.0   // queue alone, its own error negated
              && tied_error(false, 300.0, 256.0, false, 300.0, 192.0) == 0.0;
    std::printf("%s tied: error, both flowing, lead alone, queue alone, neither\n", ok ? "ok  " : "FAIL");
    if (!ok) ++failures;

    // Both flowing, +30 ppm, cold, the primes 18 frames short of 256 + 192: the
    // sum stays, each depth rests 9 frames under its target.
    TiedOutcome both = run_tied(30.0, true, true, 240.0, 190.0, 256.0, 192.0, 1.5, 1800);
    ok = both.worst_sum_drift < 1e-6 && both.worst_tx_after_settle < 6.0 && both.worst_rx_after_settle < 6.0 &&
         std::abs(both.final_integral - 30.0) < 3.0;
    std::printf("%s tied: both flowing, +30 ppm, sum drift %.2g frames, after 600 s tx %.1f rx %.1f off rest, integral %.1f ppm\n",
                ok ? "ok  " : "FAIL", both.worst_sum_drift, both.worst_tx_after_settle, both.worst_rx_after_settle,
                both.final_integral);
    if (!ok) ++failures;

    // The differential moves as one depth does: noiseless, the same start error,
    // the tied error's trajectory is the single-depth loop's.
    TiedOutcome quiet = run_tied(30.0, true, true, 276.0, 172.0, 256.0, 192.0, 0.0, 1800);   // e starts at 20
    const std::vector<double> single = single_trajectory(30.0, 20.0, 1800);
    double worst_gap = 0.0;
    for (unsigned i = 0; i < single.size(); ++i) worst_gap = std::max(worst_gap, std::abs(quiet.differential[i] - single[i]));
    const unsigned tied_settle = settle_second(quiet.differential, 2.0);
    const unsigned single_settle = settle_second(single, 2.0);
    // The settle seconds are compared loosely: the error moves on a lattice of
    // 0.048-frame steps that can land on the band's edge, where 1e-12 decides.
    ok = worst_gap < 1e-6 && std::abs(static_cast<double>(tied_settle) - static_cast<double>(single_settle)) <= 0.05 * single_settle &&
         tied_settle < 600;
    std::printf("%s tied: the differential settles as one depth (within 2 frames at %u s, single %u s, worst gap %.2g)\n",
                ok ? "ok  " : "FAIL", tied_settle, single_settle, worst_gap);
    if (!ok) ++failures;

    // One direction alone settles on its own target.
    TiedOutcome lead = run_tied(30.0, true, false, 220.0, 0.0, 256.0, 192.0, 1.5, 1800);
    ok = lead.worst_tx_after_settle < 6.0 && std::abs(lead.final_integral - 30.0) < 3.0;
    std::printf("%s tied: the lead alone, +30 ppm, after 600 s %.1f off 256, integral %.1f ppm\n", ok ? "ok  " : "FAIL",
                lead.worst_tx_after_settle, lead.final_integral);
    if (!ok) ++failures;
    TiedOutcome queue = run_tied(-40.0, false, true, 0.0, 230.0, 256.0, 192.0, 1.5, 1800);
    ok = queue.worst_rx_after_settle < 6.0 && std::abs(queue.final_integral + 40.0) < 3.0;
    std::printf("%s tied: the queue alone, -40 ppm, after 600 s %.1f off 192, integral %.1f ppm\n", ok ? "ok  " : "FAIL",
                queue.worst_rx_after_settle, queue.final_integral);
    if (!ok) ++failures;
}

}  // namespace

// The filter against the artefact as it was logged: a queue that reads 37
// frames deep for part of a second, then for whole seconds, then really moves.
void filter_checks() {
    using usb16x16::owner::DepthFilter;
    DepthFilter filter;
    double figure = 0.0;
    const auto second = [&](int normal, int high, unsigned high_count) {
        for (unsigned i = 0; i < 1000; ++i) filter.add(i < high_count ? high : normal + static_cast<int>(i % 2));
        return filter.finish(figure);
    };
    bool ok = second(142, 0, 0) && std::abs(figure - 142.5) < 0.01;
    std::printf("%s filter: a clean second gives %.2f\n", ok ? "ok  " : "FAIL", figure);
    if (!ok) ++failures;
    ok = second(142, 179, 200) && std::abs(figure - 142.5) < 0.6;
    std::printf("%s filter: a fifth of a second reading high still gives %.2f\n", ok ? "ok  " : "FAIL", figure);
    if (!ok) ++failures;
    bool held = !second(142, 179, 1000) && !second(142, 179, 1000);
    ok = held && second(142, 0, 0) && std::abs(figure - 142.5) < 0.01 && filter.rejected() == 2;
    std::printf("%s filter: two whole seconds reading high are held back, then %.2f\n", ok ? "ok  " : "FAIL", figure);
    if (!ok) ++failures;
    unsigned refused = 0;
    bool accepted = false;
    for (int i = 0; i < 6 && !accepted; ++i) { accepted = second(180, 0, 0); if (!accepted) ++refused; }
    ok = accepted && refused == 5 && std::abs(figure - 180.5) < 0.01;
    std::printf("%s filter: a depth that really moved is believed after %u seconds (%.2f)\n", ok ? "ok  " : "FAIL", refused, figure);
    if (!ok) ++failures;
    for (unsigned i = 0; i < 50; ++i) filter.add(100);
    ok = !filter.finish(figure);
    std::printf("%s filter: too few readings give nothing\n", ok ? "ok  " : "FAIL");
    if (!ok) ++failures;
    // The middle-half mean by selection is the sorted one exactly (the figure the
    // filter computed with std::sort before 2026-12-10), for any count and spread.
    std::mt19937 rng(7);
    unsigned mismatches = 0;
    for (unsigned trial = 0; trial < 2000; ++trial) {
        DepthFilter fresh(1e9);   // never holds a second back
        const unsigned count = DepthFilter::kMinimumReadings + rng() % (DepthFilter::kCapacity - DepthFilter::kMinimumReadings + 1);
        const int base = static_cast<int>(rng() % 4000) - 2000;
        const int spread = 1 + static_cast<int>(rng() % (trial % 3 == 0 ? 4 : 3000));
        std::vector<int> readings(count);
        for (int& r : readings) r = base + static_cast<int>(rng() % static_cast<unsigned>(spread));
        for (const int r : readings) fresh.add(r);
        std::sort(readings.begin(), readings.end());
        double sum = 0.0;
        for (unsigned i = count / 4; i < count - count / 4; ++i) sum += readings[i];
        const double expected = sum / static_cast<double>(count - 2 * (count / 4));
        double got = 0.0;
        if (!fresh.finish(got) || got != expected) ++mismatches;
    }
    ok = mismatches == 0;
    std::printf("%s filter: selection gives the sorted middle-half mean exactly (2000 random seconds, %u off)\n",
                ok ? "ok  " : "FAIL", mismatches);
    if (!ok) ++failures;
}

int main() {
    filter_checks();
    tied_checks();
    // A cold start against a 30 ppm crystal difference, each direction.
    Outcome out = run(30.0, -1, 0.0, 0.0, 1800);
    check(out.worst_error_ever < 48.0 && out.worst_error_after_settle < 6.0 && std::abs(out.final_integral - 30.0) < 3.0,
          "outgoing, +30 ppm, cold", out);
    Outcome back = run(30.0, +1, 0.0, 0.0, 1800);
    check(back.worst_error_ever < 48.0 && back.worst_error_after_settle < 6.0 && std::abs(back.final_integral + 30.0) < 3.0,
          "return, +30 ppm, cold", back);
    // The other way round, and a seeded start, which should barely move.
    Outcome negative = run(-40.0, -1, 0.0, 0.0, 1800);
    check(negative.worst_error_ever < 64.0 && negative.worst_error_after_settle < 6.0, "outgoing, -40 ppm, cold", negative);
    Outcome seeded = run(30.0, +1, -30.0, 0.0, 1800);
    check(seeded.worst_error_ever < 8.0, "return, +30 ppm, seeded from the other direction", seeded);
    // A start 40 frames off the setpoint with the offset known.
    Outcome offset = run(30.0, -1, 30.0, 40.0, 1800);
    check(offset.worst_error_ever < 41.0 && offset.worst_error_after_settle < 6.0, "outgoing, 40 frames high, seeded", offset);
    // The control saturates rather than winding up when the offset is out of range.
    Outcome wild = run(400.0, -1, 0.0, 0.0, 120);
    check(std::abs(wild.final_integral) <= 250.0, "outgoing, 400 ppm (out of range), no wind-up", wild);
    return failures == 0 ? 0 : 1;
}
