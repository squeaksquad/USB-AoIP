#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace usb16x16 {

// Fixed-strip multi-channel input DSP (Phase B, CR_SOURCES_AND_INPUT_DSP_PLAN.md).
//
// Each strip processes a multi-width source (1..kMaxStripChannels channels)
// through a fixed, zero-look-ahead chain with linked settings and linked
// multi-channel peak/RMS detectors:
//
//     Input (W channels) -> Gate/Expander -> 4-Band Biquad EQ -> Compressor -> Dry/Wet Bypass
//
// Real-time contract: `configure()` allocates and may throw; call it off the
// audio path. `publish()` runs on a control thread with no allocation and no
// lock (two parameter sets, atomic index swap, same discipline as DspStage).
// `take_params()`, `process_planar()`, `process_interleaved_s32()`, and
// `reset()` run on the audio thread with zero allocations, zero locks, and
// zero throws.
//
// Exact arithmetic specification (verified to <= 1e-9 against an independent
// Python reference in dsp-compiler/verify-strip.py):
//
//   Control-rate cadence:
//     K = 8 for rate <= 48000, K = 16 for rate > 48000.
//     A per-strip sample counter `ctrl_pos` runs 0 .. K-1 continuously across
//     process() calls, so output is bit-identical regardless of block size.
//     Control-rate time step: dt = double(K) / double(rate).
//     RMS one-pole coefficient: rms_alpha = 1.0 - exp(-1.0 / (0.010 * rate)).
//     Attack/release coefficients: alpha = 1.0 - exp(-dt / max(ms * 1e-3, 1e-6)).
//     Detection floor: kDetectFloor = 1e-12 (-240 dBFS).
//
//   True hard bypass & 10 ms dry/wet crossfade:
//     N_bypass = max(1, rate / 100) samples.
//     - Loaded with bypass=true: wet=0, wet_target=0, wet_remaining=0.
//     - Loaded with bypass=false: wet=1, wet_target=1, wet_remaining=0.
//     - Live bypass change in take_params():
//         If transitioning out of settled hard bypass (wet == 0 && remaining == 0
//         -> bypass=false), strip DSP state (detectors, envelopes, EQ history,
//         ctrl_pos) resets cleanly first, and comp gain starts at resting
//         makeup (if comp enabled) or 1.0.
//         Ramp starts: wet_target = bypass ? 0.0 : 1.0,
//         wet_step = (wet_target - wet) / N_bypass, wet_remaining = N_bypass.
//     - While settled bypassed (wet == 0 && wet_remaining == 0):
//         strip_settled_bypassed(i) is true. process_planar() copies dry input
//         unchanged (no-op when in-place); process_interleaved_s32() skips
//         S32<->double conversion completely so the buffer stays bit-exact.
//
//   Per-sample order (when not settled bypassed):
//     1. Bypass ramp step (if wet_remaining > 0):
//          wet += wet_step; --wet_remaining;
//          if (wet_remaining == 0) wet = wet_target;
//        If wet == 0.0 && wet_remaining == 0: output exact dry sample and skip
//        DSP for the remainder of the block.
//     2. Gate/Expander (skipped when !gate.enabled && gate_g_cur == 1 && gate_g_target == 1):
//        - Detector (if gate.enabled):
//            peak: sub_peak = max(sub_peak, max_c |x[c]|)
//            rms:  ms[c] += rms_alpha * (x[c]*x[c] - ms[c]);
//                  sub_peak = max(sub_peak, max_c ms[c])
//        - Interpolated gain:
//            if (ctrl_pos + 1 == K) gate_g_cur = gate_g_target;
//            else                   gate_g_cur += gate_g_step;
//        - Apply: x[c] *= gate_g_cur for all c.
//     3. 4-Band Biquad EQ (DF-I double, unity sections skipped):
//        For each channel c, save pre-EQ x0 = x[c], run each non-unity band b:
//          y = b0*s + b1*x1 + b2*x2 - a1*y1 - a2*y2
//          (x2=x1, x1=s, y2=y1, y1=y, s=y)
//        Update eq_input_hist[c] = {x0, prev_x1}.
//        On live publish, any band transitioning unity -> active seeds its
//        {x1, x2, y1, y2} from the nearest active predecessor's {y1, y2} (or
//        eq_input_hist[c]), identical to DspStage.
//     4. Compressor (skipped when !comp.enabled && comp_g_cur == 1 && comp_g_target == 1):
//        - Detector (if comp.enabled): same peak/RMS linked max_c on post-EQ x[c].
//        - Interpolated gain:
//            if (ctrl_pos + 1 == K) comp_g_cur = comp_g_target;
//            else                   comp_g_cur += comp_g_step;
//        - Apply: x[c] *= comp_g_cur for all c.
//     5. Control-rate tick (++ctrl_pos; if ctrl_pos == K):
//        ctrl_pos = 0.
//        - Gate update (if gate.enabled):
//            D = (rms) ? sqrt(max(sub_peak, 0)) : sub_peak; sub_peak = 0;
//            L = 20 * log10(max(D, kDetectFloor));
//            if (L >= thresh) { hold_rem = hold_samples; target_gr = 0; }
//            else if (hold_rem > 0) { hold_rem = max(0, hold_rem - K); target_gr = 0; }
//            else if (mode == gate) { target_gr = -range_db; }
//            else { target_gr = max(-range_db, (L - thresh) * (ratio - 1)); }
//            a = (target_gr > env_db) ? alpha_atk : alpha_rel;
//            env_db += a * (target_gr - env_db);
//            gate_g_target = (env_db == 0) ? 1.0 : exp(env_db * ln(10)/20);
//            gate_g_step = (gate_g_target - gate_g_cur) / K;
//          Else if gate still ramping back to 1:
//            gate_sub_peak = 0; gate_env_db = 0; gate_hold_rem = 0;
//            gate_g_target = 1.0; gate_g_step = (1.0 - gate_g_cur) / K;
//        - Comp update (if comp.enabled):
//            D = (rms) ? sqrt(max(sub_peak, 0)) : sub_peak; sub_peak = 0;
//            L = 20 * log10(max(D, kDetectFloor));
//            over = L - thresh; slope = 1 - 1/ratio;
//            if (knee <= 0): target_gr = (over > 0) ? -slope * over : 0;
//            elif (2*over <= -knee): target_gr = 0;
//            elif (2*over >= knee): target_gr = -slope * over;
//            else: u = over + 0.5*knee; target_gr = -slope * u*u / (2*knee);
//            a = (target_gr < env_db) ? alpha_atk : alpha_rel;
//            env_db += a * (target_gr - env_db);
//            total_db = env_db + makeup_db;
//            comp_g_target = (total_db == 0) ? 1.0 : exp(total_db * ln(10)/20);
//            comp_g_step = (comp_g_target - comp_g_cur) / K;
//          Else if comp still ramping back to 1:
//            comp_sub_peak = 0; comp_env_db = 0;
//            comp_g_target = 1.0; comp_g_step = (1.0 - comp_g_cur) / K;
//     6. Dry/wet output:
//        If wet == 1.0 && wet_remaining == 0: out[c][n] = x[c];
//        Else: out[c][n] = (1.0 - wet) * dry[c] + wet * x[c];

constexpr std::size_t kMaxStrips = 12;
constexpr std::size_t kMaxStripChannels = 32;
constexpr std::size_t kStripEqBands = 4;
constexpr double kStripDetectFloor = 1e-12;
constexpr double kStripRmsTauSec = 0.010;

[[nodiscard]] constexpr std::uint32_t strip_control_step(const unsigned rate) noexcept {
    return rate <= 48000U ? 8U : 16U;
}

[[nodiscard]] constexpr std::uint32_t strip_bypass_ramp_frames(const unsigned rate) noexcept {
    return rate >= 100U ? (rate / 100U) : 1U;
}

enum class StripTap : std::uint8_t { monitor, print };
enum class GateMode : std::uint8_t { gate, expander };
enum class DetectorKind : std::uint8_t { peak, rms };

struct StripSection {
    double b0{1.0};
    double b1{0.0};
    double b2{0.0};
    double a1{0.0};
    double a2{0.0};
};

[[nodiscard]] inline bool is_unity_section(const StripSection& s) noexcept {
    return s.b0 == 1.0 && s.b1 == 0.0 && s.b2 == 0.0 && s.a1 == 0.0 && s.a2 == 0.0;
}

// Fixed topology ("shape") of one strip.
struct StripSpec {
    std::string source_id;
    StripTap tap{StripTap::monitor};
    std::size_t width{0};
    // Input channel indices (stage input indices for monitor tap, Dante RX
    // indices for print tap).
    std::array<std::size_t, kMaxStripChannels> channels{};
    // For monitor tap: destination ext input slots in DspStage. Unused for print.
    std::array<std::size_t, kMaxStripChannels> ext_out{};
};

// Live-editable parameters of one strip.
struct StripParams {
    struct Gate {
        bool enabled{false};
        GateMode mode{GateMode::expander};
        DetectorKind detector{DetectorKind::peak};
        double threshold_db{-40.0};
        double ratio{4.0};
        double range_db{40.0};
        double attack_ms{1.0};
        double hold_ms{50.0};
        double release_ms{150.0};
    };
    struct Eq {
        bool enabled{false};
        std::array<StripSection, kStripEqBands> bands{};
    };
    struct Comp {
        bool enabled{false};
        DetectorKind detector{DetectorKind::peak};
        double threshold_db{-18.0};
        double ratio{4.0};
        double knee_db{6.0};
        double attack_ms{10.0};
        double release_ms{100.0};
        double makeup_db{0.0};
    };

    bool bypass{true};
    Gate gate{};
    Eq eq{};
    Comp comp{};
};

// Most-negative gain reduction observed during the last processed block (<= 0 dB).
struct StripGr {
    double gate_db{0.0};
    double comp_db{0.0};
};

class StripBank {
public:
    static constexpr std::size_t kMaxBlockFrames = 1024;

    StripBank() = default;
    StripBank(StripBank&& other) noexcept;
    StripBank& operator=(StripBank&& other) noexcept;
    StripBank(const StripBank&) = delete;
    StripBank& operator=(const StripBank&) = delete;

    // Validate parameters; throws std::runtime_error on invalid/out-of-range fields.
    static void validate_params(const StripParams& params, std::string_view context = {});
    static void validate_spec(const StripSpec& spec, std::size_t max_in_channels = kMaxStripChannels);

    // Configure the bank off the audio path. Allocates scratch once and resets state.
    void configure(std::vector<StripSpec> specs, const std::vector<StripParams>& params, unsigned rate);

    [[nodiscard]] bool empty() const noexcept { return specs_.empty(); }
    [[nodiscard]] std::size_t count() const noexcept { return specs_.size(); }
    [[nodiscard]] unsigned rate() const noexcept { return rate_; }
    [[nodiscard]] std::uint32_t control_step() const noexcept { return control_step_; }
    [[nodiscard]] std::uint32_t bypass_ramp_frames() const noexcept { return bypass_ramp_; }
    [[nodiscard]] const std::vector<StripSpec>& specs() const noexcept { return specs_; }
    [[nodiscard]] const StripSpec& spec(std::size_t i) const noexcept { return specs_[i]; }
    [[nodiscard]] bool same_shape(const StripBank& other) const noexcept;

    // Live parameter publish (control thread, wait-free, no allocation).
    // Returns false and fills `reason` on shape mismatch or if the audio thread
    // has not yet taken the previous publish.
    bool publish(const StripBank& other, std::string& reason) noexcept;
    bool publish_params(const std::vector<StripParams>& params, std::string& reason) noexcept;

    [[nodiscard]] std::uint64_t generation() const noexcept {
        return seen_.load(std::memory_order_acquire);
    }

    // Audio thread: latch any newly published parameter set, update bypass
    // crossfade targets, and seed newly un-unity EQ band histories.
    void take_params() noexcept;

    // Audio thread: reset all DSP state (detectors, envelopes, EQ history,
    // ctrl_pos, block GR) and snap bypass crossfade to the current set's bypass.
    void reset() noexcept;

    // Audio thread (call after take_params()): true when strip `i` is bypassed
    // and its 10 ms dry/wet crossfade has settled to 0.0 (true hard bypass).
    [[nodiscard]] bool strip_settled_bypassed(std::size_t i) const noexcept;

    // Audio thread: process strip `i` on `width` planar double buffers of
    // `frames` samples. `out_ch` may alias `in_ch` (in-place).
    // Caller should call `take_params()` once per audio block before processing.
    void process_planar(std::size_t strip_index,
                        const double* const* in_ch,
                        double* const* out_ch,
                        std::size_t frames) noexcept;

    // Audio thread (Bank B print tap): process all strips in this bank in place
    // on an interleaved S32 top-24 buffer (`frames` frames, `stride` channels).
    // Calls `take_params()` first. Any strip in settled hard bypass is skipped
    // without S32<->double conversion (leaving its channels bit-exact).
    // Returns true if at least one strip ran (was not in settled hard bypass).
    bool process_interleaved_s32(std::int32_t* interleaved,
                                 std::size_t stride,
                                 std::size_t frames) noexcept;

    // Audio thread: minimum (most negative) gate and comp GR in dB observed
    // during the last block processed for strip `i`.
    [[nodiscard]] StripGr block_gr(std::size_t i) const noexcept;

    // Current audio-thread bypass wet weight (for tests/diagnostics).
    [[nodiscard]] double strip_wet(std::size_t i) const noexcept;

private:
    struct CompiledParams {
        StripParams raw{};
        double gate_alpha_atk{1.0};
        double gate_alpha_rel{1.0};
        std::uint32_t gate_hold_samples{0};
        double gate_rms_alpha{1.0};
        std::array<bool, kStripEqBands> eq_band_unity{true, true, true, true};
        double comp_alpha_atk{1.0};
        double comp_alpha_rel{1.0};
        double comp_rms_alpha{1.0};
        double comp_slope{0.0};
        double comp_makeup_lin{1.0};
    };

    struct BiquadState {
        double x1{0.0};
        double x2{0.0};
        double y1{0.0};
        double y2{0.0};
    };

    struct InputHist {
        double x1{0.0};
        double x2{0.0};
    };

    struct StripState {
        // Bypass crossfade state.
        double wet{0.0};
        double wet_target{0.0};
        double wet_step{0.0};
        std::uint32_t wet_remaining{0};
        bool last_bypass{true};

        // Control-rate counter (0 .. K-1, independent of block boundaries).
        std::uint32_t ctrl_pos{0};

        // Gate/Expander state.
        double gate_sub_peak{0.0};
        std::array<double, kMaxStripChannels> gate_ms{};
        double gate_env_db{0.0};
        std::uint32_t gate_hold_rem{0};
        double gate_g_cur{1.0};
        double gate_g_target{1.0};
        double gate_g_step{0.0};

        // 4-band Biquad EQ state.
        std::array<bool, kStripEqBands> prev_band_unity{true, true, true, true};
        std::array<InputHist, kMaxStripChannels> eq_input_hist{};
        std::array<std::array<BiquadState, kMaxStripChannels>, kStripEqBands> eq_state{};

        // Compressor state.
        double comp_sub_peak{0.0};
        std::array<double, kMaxStripChannels> comp_ms{};
        double comp_env_db{0.0};
        double comp_g_cur{1.0};
        double comp_g_target{1.0};
        double comp_g_step{0.0};

        // Last block GR readout.
        StripGr last_gr{};
    };

    [[nodiscard]] CompiledParams compile_params(const StripParams& params) const noexcept;
    void reset_dsp_state(StripState& st, const CompiledParams& cp, std::size_t width) noexcept;
    void apply_set_transition(std::size_t i, const CompiledParams& cp) noexcept;

    std::vector<StripSpec> specs_;
    unsigned rate_{48000};
    std::uint32_t control_step_{8};
    std::uint32_t bypass_ramp_{480};

    std::array<std::vector<CompiledParams>, 2> sets_{};
    alignas(64) std::atomic<unsigned> active_{0};
    std::atomic<std::uint64_t> published_{0};
    alignas(64) std::atomic<std::uint64_t> seen_{0};
    unsigned taken_{0};
    std::uint64_t last_seen_{0};

    std::vector<StripState> states_;
    // Pre-allocated planar scratch for process_interleaved_s32 (kMaxStripChannels * kMaxBlockFrames).
    std::vector<double> s32_scratch_;
};

} // namespace usb16x16
