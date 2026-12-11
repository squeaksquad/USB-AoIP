#include "usb16x16/input_strip.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace usb16x16 {

namespace {

constexpr double kDbToLn = 0.11512925464970228420089957273422; // ln(10) / 20

[[nodiscard]] bool valid_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 32) return false;
    const char first = id[0];
    if (first < 'a' || first > 'z') return false;
    for (const char ch : id) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (!ok) return false;
    }
    return true;
}

[[nodiscard]] bool in_range(double v, double lo, double hi) noexcept {
    return std::isfinite(v) && v >= lo && v <= hi;
}

[[nodiscard]] double time_coeff(double dt_sec, double ms) noexcept {
    const double tau = std::max(ms * 1e-3, 1e-6);
    return 1.0 - std::exp(-dt_sec / tau);
}

[[nodiscard]] std::int32_t double_to_s32_top24(const double sample) noexcept {
    const double scaled = std::clamp(sample, -2.0, 2.0) * 8388608.0;
    const auto rounded = static_cast<std::int32_t>(std::lrint(scaled));
    const std::int32_t clamped = std::clamp(rounded, -8388608, 8388607);
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(clamped) << 8U);
}

[[nodiscard]] double s32_to_double(const std::int32_t sample) noexcept {
    return static_cast<double>(sample) * 0x1p-31;
}

} // namespace

StripBank::StripBank(StripBank&& other) noexcept
    : specs_(std::move(other.specs_)),
      rate_(other.rate_),
      control_step_(other.control_step_),
      bypass_ramp_(other.bypass_ramp_),
      sets_(std::move(other.sets_)),
      active_(other.active_.load(std::memory_order_relaxed)),
      published_(other.published_.load(std::memory_order_relaxed)),
      seen_(other.seen_.load(std::memory_order_relaxed)),
      taken_(other.taken_),
      last_seen_(other.last_seen_),
      states_(std::move(other.states_)),
      s32_scratch_(std::move(other.s32_scratch_)) {}

StripBank& StripBank::operator=(StripBank&& other) noexcept {
    if (this == &other) return *this;
    specs_ = std::move(other.specs_);
    rate_ = other.rate_;
    control_step_ = other.control_step_;
    bypass_ramp_ = other.bypass_ramp_;
    sets_ = std::move(other.sets_);
    active_.store(other.active_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    published_.store(other.published_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    seen_.store(other.seen_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    taken_ = other.taken_;
    last_seen_ = other.last_seen_;
    states_ = std::move(other.states_);
    s32_scratch_ = std::move(other.s32_scratch_);
    return *this;
}

void StripBank::validate_spec(const StripSpec& spec, const std::size_t max_in_channels) {
    if (!valid_id(spec.source_id)) {
        throw std::runtime_error("strip: invalid source id '" + spec.source_id + "'");
    }
    if (spec.width == 0 || spec.width > kMaxStripChannels) {
        throw std::runtime_error("strip " + spec.source_id + ": width out of range");
    }
    for (std::size_t c = 0; c < spec.width; ++c) {
        if (spec.channels[c] >= max_in_channels) {
            throw std::runtime_error("strip " + spec.source_id + ": input channel out of range");
        }
    }
}

void StripBank::validate_params(const StripParams& p, std::string_view context) {
    const std::string prefix = context.empty() ? "strip: " : ("strip " + std::string(context) + ": ");
    if (!in_range(p.gate.threshold_db, -80.0, 0.0)) throw std::runtime_error(prefix + "gate threshold_db out of range");
    if (!in_range(p.gate.ratio, 1.0, 20.0)) throw std::runtime_error(prefix + "gate ratio out of range");
    if (!in_range(p.gate.range_db, 0.0, 80.0)) throw std::runtime_error(prefix + "gate range_db out of range");
    if (!in_range(p.gate.attack_ms, 0.1, 100.0)) throw std::runtime_error(prefix + "gate attack_ms out of range");
    if (!in_range(p.gate.hold_ms, 0.0, 500.0)) throw std::runtime_error(prefix + "gate hold_ms out of range");
    if (!in_range(p.gate.release_ms, 5.0, 2000.0)) throw std::runtime_error(prefix + "gate release_ms out of range");

    for (std::size_t b = 0; b < kStripEqBands; ++b) {
        const auto& s = p.eq.bands[b];
        if (!std::isfinite(s.b0) || !std::isfinite(s.b1) || !std::isfinite(s.b2) ||
            !std::isfinite(s.a1) || !std::isfinite(s.a2)) {
            throw std::runtime_error(prefix + "eq band " + std::to_string(b + 1) + " has non-finite coefficient");
        }
    }

    if (!in_range(p.comp.threshold_db, -60.0, 0.0)) throw std::runtime_error(prefix + "comp threshold_db out of range");
    if (!in_range(p.comp.ratio, 1.0, 20.0)) throw std::runtime_error(prefix + "comp ratio out of range");
    if (!in_range(p.comp.knee_db, 0.0, 24.0)) throw std::runtime_error(prefix + "comp knee_db out of range");
    if (!in_range(p.comp.attack_ms, 0.1, 100.0)) throw std::runtime_error(prefix + "comp attack_ms out of range");
    if (!in_range(p.comp.release_ms, 10.0, 2000.0)) throw std::runtime_error(prefix + "comp release_ms out of range");
    if (!in_range(p.comp.makeup_db, -12.0, 24.0)) throw std::runtime_error(prefix + "comp makeup_db out of range");
}

StripBank::CompiledParams StripBank::compile_params(const StripParams& p) const noexcept {
    CompiledParams cp;
    cp.raw = p;
    const double dt = static_cast<double>(control_step_) / static_cast<double>(rate_);
    const double rms_alpha = 1.0 - std::exp(-1.0 / (kStripRmsTauSec * static_cast<double>(rate_)));

    cp.gate_alpha_atk = time_coeff(dt, p.gate.attack_ms);
    cp.gate_alpha_rel = time_coeff(dt, p.gate.release_ms);
    cp.gate_hold_samples = static_cast<std::uint32_t>(std::llround(p.gate.hold_ms * static_cast<double>(rate_) / 1000.0));
    cp.gate_rms_alpha = rms_alpha;

    for (std::size_t b = 0; b < kStripEqBands; ++b) {
        cp.eq_band_unity[b] = !p.eq.enabled || is_unity_section(p.eq.bands[b]);
    }

    cp.comp_alpha_atk = time_coeff(dt, p.comp.attack_ms);
    cp.comp_alpha_rel = time_coeff(dt, p.comp.release_ms);
    cp.comp_rms_alpha = rms_alpha;
    cp.comp_slope = 1.0 - (1.0 / p.comp.ratio);
    cp.comp_makeup_lin = (p.comp.makeup_db == 0.0) ? 1.0 : std::exp(p.comp.makeup_db * kDbToLn);
    return cp;
}

void StripBank::reset_dsp_state(StripState& st, const CompiledParams& cp, const std::size_t width) noexcept {
    st.ctrl_pos = 0;

    st.gate_sub_peak = 0.0;
    for (std::size_t c = 0; c < width; ++c) st.gate_ms[c] = 0.0;
    st.gate_env_db = 0.0;
    st.gate_hold_rem = 0;
    st.gate_g_cur = 1.0;
    st.gate_g_target = 1.0;
    st.gate_g_step = 0.0;

    st.prev_band_unity = cp.eq_band_unity;
    for (std::size_t c = 0; c < width; ++c) {
        st.eq_input_hist[c] = {};
        for (std::size_t b = 0; b < kStripEqBands; ++b) {
            st.eq_state[b][c] = {};
        }
    }

    st.comp_sub_peak = 0.0;
    for (std::size_t c = 0; c < width; ++c) st.comp_ms[c] = 0.0;
    st.comp_env_db = 0.0;
    const double rest_comp_g = cp.raw.comp.enabled ? cp.comp_makeup_lin : 1.0;
    st.comp_g_cur = rest_comp_g;
    st.comp_g_target = rest_comp_g;
    st.comp_g_step = 0.0;

    st.last_gr = {};
}

void StripBank::configure(std::vector<StripSpec> specs, const std::vector<StripParams>& params, const unsigned rate) {
    if (rate == 0) throw std::runtime_error("strip bank: sample rate must be positive");
    if (specs.size() > kMaxStrips) throw std::runtime_error("strip bank: too many strips");
    if (specs.size() != params.size()) throw std::runtime_error("strip bank: spec/param count mismatch");

    for (std::size_t i = 0; i < specs.size(); ++i) {
        // Stage inputs can be up to 16 USB + 32 Dante = 48 (plus ext if ever needed).
        validate_spec(specs[i], 64);
        validate_params(params[i], specs[i].source_id);
    }

    specs_ = std::move(specs);
    rate_ = rate;
    control_step_ = strip_control_step(rate);
    bypass_ramp_ = strip_bypass_ramp_frames(rate);

    sets_[0].resize(specs_.size());
    sets_[1].resize(specs_.size());
    for (std::size_t i = 0; i < specs_.size(); ++i) {
        sets_[0][i] = compile_params(params[i]);
        sets_[1][i] = sets_[0][i];
    }

    active_.store(0, std::memory_order_relaxed);
    published_.store(0, std::memory_order_relaxed);
    seen_.store(0, std::memory_order_relaxed);
    taken_ = 0;
    last_seen_ = 0;

    states_.assign(specs_.size(), StripState{});
    s32_scratch_.assign(specs_.empty() ? 0 : kMaxStripChannels * kMaxBlockFrames, 0.0);

    reset();
}

bool StripBank::same_shape(const StripBank& other) const noexcept {
    if (rate_ != other.rate_ || specs_.size() != other.specs_.size()) return false;
    for (std::size_t i = 0; i < specs_.size(); ++i) {
        const auto& a = specs_[i];
        const auto& b = other.specs_[i];
        if (a.source_id != b.source_id || a.tap != b.tap || a.width != b.width) return false;
        for (std::size_t c = 0; c < a.width; ++c) {
            if (a.channels[c] != b.channels[c]) return false;
            if (a.tap == StripTap::monitor && a.ext_out[c] != b.ext_out[c]) return false;
        }
    }
    return true;
}

bool StripBank::publish(const StripBank& other, std::string& reason) noexcept {
    if (!same_shape(other)) {
        reason = "strip bank shape mismatch";
        return false;
    }
    const std::uint64_t pub = published_.load(std::memory_order_relaxed);
    if (seen_.load(std::memory_order_acquire) < pub) {
        reason = "previous strip publish not yet taken";
        return false;
    }
    const unsigned cur = active_.load(std::memory_order_relaxed);
    const unsigned next = 1U - cur;
    const unsigned other_cur = other.active_.load(std::memory_order_acquire);
    sets_[next] = other.sets_[other_cur];
    active_.store(next, std::memory_order_release);
    published_.store(pub + 1, std::memory_order_release);
    return true;
}

bool StripBank::publish_params(const std::vector<StripParams>& params, std::string& reason) noexcept {
    if (params.size() != specs_.size()) {
        reason = "strip parameter count mismatch";
        return false;
    }
    const std::uint64_t pub = published_.load(std::memory_order_relaxed);
    if (seen_.load(std::memory_order_acquire) < pub) {
        reason = "previous strip publish not yet taken";
        return false;
    }
    const unsigned cur = active_.load(std::memory_order_relaxed);
    const unsigned next = 1U - cur;
    for (std::size_t i = 0; i < specs_.size(); ++i) {
        sets_[next][i] = compile_params(params[i]);
    }
    active_.store(next, std::memory_order_release);
    published_.store(pub + 1, std::memory_order_release);
    return true;
}

void StripBank::apply_set_transition(const std::size_t i, const CompiledParams& cp) noexcept {
    auto& st = states_[i];
    const std::size_t width = specs_[i].width;

    // 1. Bypass toggle -> 10 ms linear dry/wet crossfade.
    if (cp.raw.bypass != st.last_bypass) {
        const bool was_settled_bypassed = (st.wet == 0.0 && st.wet_remaining == 0);
        st.last_bypass = cp.raw.bypass;
        if (!cp.raw.bypass && was_settled_bypassed) {
            // Coming out of true hard bypass: reset state cleanly before fade-in.
            reset_dsp_state(st, cp, width);
        }
        st.wet_target = cp.raw.bypass ? 0.0 : 1.0;
        if (st.wet == st.wet_target) {
            st.wet_remaining = 0;
            st.wet_step = 0.0;
        } else {
            st.wet_remaining = bypass_ramp_;
            st.wet_step = (st.wet_target - st.wet) / static_cast<double>(bypass_ramp_);
        }
    }

    // 1.5 Clear RMS accumulators when RMS detection is not active so a later
    //     switch to RMS never inherits stale squared energy.
    if (!cp.raw.gate.enabled || cp.raw.gate.detector != DetectorKind::rms) {
        for (std::size_t c = 0; c < width; ++c) st.gate_ms[c] = 0.0;
    }
    if (!cp.raw.comp.enabled || cp.raw.comp.detector != DetectorKind::rms) {
        for (std::size_t c = 0; c < width; ++c) st.comp_ms[c] = 0.0;
    }

    // 2. Seed EQ band histories for any band transitioning unity -> active
    //    (skip if currently settled bypassed, since state resets on engage).
    if (!(st.wet == 0.0 && st.wet_remaining == 0)) {
        for (std::size_t b = 0; b < kStripEqBands; ++b) {
            if (st.prev_band_unity[b] && !cp.eq_band_unity[b]) {
                // Find nearest active predecessor in previous set.
                std::size_t pred = kStripEqBands;
                for (std::size_t p = b; p > 0; --p) {
                    if (!st.prev_band_unity[p - 1]) {
                        pred = p - 1;
                        break;
                    }
                }
                for (std::size_t c = 0; c < width; ++c) {
                    double h1 = 0.0;
                    double h2 = 0.0;
                    if (pred < kStripEqBands) {
                        h1 = st.eq_state[pred][c].y1;
                        h2 = st.eq_state[pred][c].y2;
                    } else {
                        h1 = st.eq_input_hist[c].x1;
                        h2 = st.eq_input_hist[c].x2;
                    }
                    st.eq_state[b][c] = BiquadState{h1, h2, h1, h2};
                }
            }
        }
        st.prev_band_unity = cp.eq_band_unity;
    }
}

void StripBank::take_params() noexcept {
    if (specs_.empty()) return;
    // Load `published_` (acquire) before `active_` (acquire) matching the
    // publisher's `active_` then `published_` release order, so seeing a new
    // generation guarantees `active_` and `sets_[idx]` are already visible.
    const std::uint64_t pub = published_.load(std::memory_order_acquire);
    const unsigned idx = active_.load(std::memory_order_acquire);
    if (pub != last_seen_ || idx != taken_) {
        taken_ = idx;
        for (std::size_t i = 0; i < specs_.size(); ++i) {
            apply_set_transition(i, sets_[taken_][i]);
        }
        last_seen_ = pub;
        seen_.store(pub, std::memory_order_release);
    }
}

void StripBank::reset() noexcept {
    const std::uint64_t pub = published_.load(std::memory_order_acquire);
    const unsigned idx = active_.load(std::memory_order_acquire);
    taken_ = idx;
    last_seen_ = pub;
    seen_.store(pub, std::memory_order_release);

    for (std::size_t i = 0; i < specs_.size(); ++i) {
        const auto& cp = sets_[taken_][i];
        auto& st = states_[i];
        st.last_bypass = cp.raw.bypass;
        st.wet = cp.raw.bypass ? 0.0 : 1.0;
        st.wet_target = st.wet;
        st.wet_step = 0.0;
        st.wet_remaining = 0;
        reset_dsp_state(st, cp, specs_[i].width);
    }
}

bool StripBank::strip_settled_bypassed(const std::size_t i) const noexcept {
    if (i >= states_.size()) return true;
    const auto& st = states_[i];
    return st.wet == 0.0 && st.wet_remaining == 0;
}

StripGr StripBank::block_gr(const std::size_t i) const noexcept {
    if (i >= states_.size()) return {};
    return states_[i].last_gr;
}

double StripBank::strip_wet(const std::size_t i) const noexcept {
    if (i >= states_.size()) return 0.0;
    return states_[i].wet;
}

void StripBank::process_planar(const std::size_t strip_index,
                               const double* const* const in_ch,
                               double* const* const out_ch,
                               const std::size_t frames) noexcept {
    if (strip_index >= specs_.size() || frames == 0) return;
    const auto& spec = specs_[strip_index];
    const auto& cp = sets_[taken_][strip_index];
    auto& st = states_[strip_index];
    const std::size_t W = spec.width;

    // Fast path: true hard bypass (settled at wet == 0.0).
    if (st.wet == 0.0 && st.wet_remaining == 0) {
        st.last_gr = {0.0, 0.0};
        for (std::size_t c = 0; c < W; ++c) {
            if (out_ch[c] != in_ch[c]) {
                std::memcpy(out_ch[c], in_ch[c], frames * sizeof(double));
            }
        }
        return;
    }

    const std::uint32_t K = control_step_;
    const double inv_K = 1.0 / static_cast<double>(K);

    double min_gate = cp.raw.gate.enabled ? st.gate_env_db : 0.0;
    double min_comp = cp.raw.comp.enabled ? st.comp_env_db : 0.0;

    double x[kMaxStripChannels];
    double dry[kMaxStripChannels];

    for (std::size_t n = 0; n < frames; ++n) {
        // 1. Bypass crossfade ramp.
        if (st.wet_remaining > 0) {
            st.wet += st.wet_step;
            --st.wet_remaining;
            if (st.wet_remaining == 0) {
                st.wet = st.wet_target;
            }
        }

        // If a fade-out just reached exact 0.0, enter hard bypass for the rest
        // of the block (exact dry passthrough, block-size independent).
        if (st.wet == 0.0 && st.wet_remaining == 0) {
            const std::size_t rem = frames - n;
            for (std::size_t c = 0; c < W; ++c) {
                if (out_ch[c] != in_ch[c]) {
                    std::memcpy(out_ch[c] + n, in_ch[c] + n, rem * sizeof(double));
                }
            }
            break;
        }

        const bool blending = (st.wet != 1.0 || st.wet_remaining != 0);
        for (std::size_t c = 0; c < W; ++c) {
            const double v = in_ch[c][n];
            x[c] = v;
            if (blending) dry[c] = v;
        }

        const bool last_of_subblock = (st.ctrl_pos + 1U == K);

        // 2. Gate / Expander.
        const bool gate_run = cp.raw.gate.enabled || st.gate_g_cur != 1.0 || st.gate_g_target != 1.0;
        if (gate_run) {
            if (cp.raw.gate.enabled) {
                if (cp.raw.gate.detector == DetectorKind::peak) {
                    double d = 0.0;
                    for (std::size_t c = 0; c < W; ++c) {
                        const double a = std::abs(x[c]);
                        if (a > d) d = a;
                    }
                    if (d > st.gate_sub_peak) st.gate_sub_peak = d;
                } else {
                    const double alpha = cp.gate_rms_alpha;
                    double d2 = 0.0;
                    for (std::size_t c = 0; c < W; ++c) {
                        const double sq = x[c] * x[c];
                        st.gate_ms[c] += alpha * (sq - st.gate_ms[c]);
                        if (st.gate_ms[c] > d2) d2 = st.gate_ms[c];
                    }
                    if (d2 > st.gate_sub_peak) st.gate_sub_peak = d2;
                }
            }
            if (last_of_subblock) {
                st.gate_g_cur = st.gate_g_target;
            } else {
                st.gate_g_cur += st.gate_g_step;
            }
            const double g = st.gate_g_cur;
            for (std::size_t c = 0; c < W; ++c) {
                x[c] *= g;
            }
        }

        // 3. 4-Band Biquad EQ (linked coefficients, per-channel DF-I state,
        //    unity bands skipped).
        for (std::size_t c = 0; c < W; ++c) {
            const double pre_eq = x[c];
            double s = pre_eq;
            for (std::size_t b = 0; b < kStripEqBands; ++b) {
                if (!cp.eq_band_unity[b]) {
                    const auto& sec = cp.raw.eq.bands[b];
                    auto& bs = st.eq_state[b][c];
                    const double y = sec.b0 * s + sec.b1 * bs.x1 + sec.b2 * bs.x2
                                     - sec.a1 * bs.y1 - sec.a2 * bs.y2;
                    bs.x2 = bs.x1;
                    bs.x1 = s;
                    bs.y2 = bs.y1;
                    bs.y1 = y;
                    s = y;
                }
            }
            st.eq_input_hist[c].x2 = st.eq_input_hist[c].x1;
            st.eq_input_hist[c].x1 = pre_eq;
            x[c] = s;
        }

        // 4. Compressor.
        const bool comp_run = cp.raw.comp.enabled || st.comp_g_cur != 1.0 || st.comp_g_target != 1.0;
        if (comp_run) {
            if (cp.raw.comp.enabled) {
                if (cp.raw.comp.detector == DetectorKind::peak) {
                    double d = 0.0;
                    for (std::size_t c = 0; c < W; ++c) {
                        const double a = std::abs(x[c]);
                        if (a > d) d = a;
                    }
                    if (d > st.comp_sub_peak) st.comp_sub_peak = d;
                } else {
                    const double alpha = cp.comp_rms_alpha;
                    double d2 = 0.0;
                    for (std::size_t c = 0; c < W; ++c) {
                        const double sq = x[c] * x[c];
                        st.comp_ms[c] += alpha * (sq - st.comp_ms[c]);
                        if (st.comp_ms[c] > d2) d2 = st.comp_ms[c];
                    }
                    if (d2 > st.comp_sub_peak) st.comp_sub_peak = d2;
                }
            }
            if (last_of_subblock) {
                st.comp_g_cur = st.comp_g_target;
            } else {
                st.comp_g_cur += st.comp_g_step;
            }
            const double g = st.comp_g_cur;
            for (std::size_t c = 0; c < W; ++c) {
                x[c] *= g;
            }
        }

        // 5. Control-rate gain computer tick (every K samples).
        ++st.ctrl_pos;
        if (st.ctrl_pos == K) {
            st.ctrl_pos = 0;

            // Gate / Expander gain computer.
            if (cp.raw.gate.enabled) {
                const double D = (cp.raw.gate.detector == DetectorKind::rms)
                                     ? std::sqrt(std::max(st.gate_sub_peak, 0.0))
                                     : st.gate_sub_peak;
                st.gate_sub_peak = 0.0;
                const double L = 20.0 * std::log10(std::max(D, kStripDetectFloor));
                double target_gr = 0.0;
                if (L >= cp.raw.gate.threshold_db) {
                    st.gate_hold_rem = cp.gate_hold_samples;
                    target_gr = 0.0;
                } else if (st.gate_hold_rem > 0) {
                    st.gate_hold_rem = (st.gate_hold_rem > K) ? (st.gate_hold_rem - K) : 0U;
                    target_gr = 0.0;
                } else if (cp.raw.gate.mode == GateMode::gate) {
                    target_gr = -cp.raw.gate.range_db;
                } else {
                    target_gr = std::max(-cp.raw.gate.range_db,
                                         (L - cp.raw.gate.threshold_db) * (cp.raw.gate.ratio - 1.0));
                }
                const double a = (target_gr > st.gate_env_db) ? cp.gate_alpha_atk : cp.gate_alpha_rel;
                st.gate_env_db += a * (target_gr - st.gate_env_db);
                st.gate_g_target = (st.gate_env_db == 0.0) ? 1.0 : std::exp(st.gate_env_db * kDbToLn);
                st.gate_g_step = (st.gate_g_target - st.gate_g_cur) * inv_K;
                if (st.gate_env_db < min_gate) min_gate = st.gate_env_db;
            } else if (st.gate_g_cur != 1.0 || st.gate_g_target != 1.0) {
                st.gate_sub_peak = 0.0;
                st.gate_env_db = 0.0;
                st.gate_hold_rem = 0;
                st.gate_g_target = 1.0;
                st.gate_g_step = (1.0 - st.gate_g_cur) * inv_K;
            }

            // Compressor gain computer.
            if (cp.raw.comp.enabled) {
                const double D = (cp.raw.comp.detector == DetectorKind::rms)
                                     ? std::sqrt(std::max(st.comp_sub_peak, 0.0))
                                     : st.comp_sub_peak;
                st.comp_sub_peak = 0.0;
                const double L = 20.0 * std::log10(std::max(D, kStripDetectFloor));
                const double over = L - cp.raw.comp.threshold_db;
                const double knee = cp.raw.comp.knee_db;
                double target_gr = 0.0;
                if (knee <= 0.0) {
                    target_gr = (over > 0.0) ? (-cp.comp_slope * over) : 0.0;
                } else if (2.0 * over <= -knee) {
                    target_gr = 0.0;
                } else if (2.0 * over >= knee) {
                    target_gr = -cp.comp_slope * over;
                } else {
                    const double u = over + 0.5 * knee;
                    target_gr = -cp.comp_slope * (u * u) / (2.0 * knee);
                }
                const double a = (target_gr < st.comp_env_db) ? cp.comp_alpha_atk : cp.comp_alpha_rel;
                st.comp_env_db += a * (target_gr - st.comp_env_db);
                const double total_db = st.comp_env_db + cp.raw.comp.makeup_db;
                st.comp_g_target = (total_db == 0.0) ? 1.0 : std::exp(total_db * kDbToLn);
                st.comp_g_step = (st.comp_g_target - st.comp_g_cur) * inv_K;
                if (st.comp_env_db < min_comp) min_comp = st.comp_env_db;
            } else if (st.comp_g_cur != 1.0 || st.comp_g_target != 1.0) {
                st.comp_sub_peak = 0.0;
                st.comp_env_db = 0.0;
                st.comp_g_target = 1.0;
                st.comp_g_step = (1.0 - st.comp_g_cur) * inv_K;
            }
        }

        // 6. Write output (dry/wet blend only while ramping).
        if (!blending) {
            for (std::size_t c = 0; c < W; ++c) {
                out_ch[c][n] = x[c];
            }
        } else {
            const double dry_w = 1.0 - st.wet;
            const double wet_w = st.wet;
            for (std::size_t c = 0; c < W; ++c) {
                out_ch[c][n] = dry_w * dry[c] + wet_w * x[c];
            }
        }
    }

    st.last_gr = {min_gate, min_comp};
}

bool StripBank::process_interleaved_s32(std::int32_t* const interleaved,
                                        const std::size_t stride,
                                        const std::size_t frames) noexcept {
    if (specs_.empty()) return false;
    take_params();
    if (interleaved == nullptr || frames == 0 || frames > kMaxBlockFrames) return false;

    bool any_ran = false;
    double* ptrs[kMaxStripChannels];

    for (std::size_t i = 0; i < specs_.size(); ++i) {
        if (strip_settled_bypassed(i)) {
            states_[i].last_gr = {0.0, 0.0};
            continue;
        }
        const auto& spec = specs_[i];
        const std::size_t W = spec.width;

        // Verify all strip channels fit in `stride`.
        bool fits = true;
        for (std::size_t c = 0; c < W; ++c) {
            if (spec.channels[c] >= stride) {
                fits = false;
                break;
            }
        }
        if (!fits) continue;

        any_ran = true;
        for (std::size_t c = 0; c < W; ++c) {
            ptrs[c] = s32_scratch_.data() + c * frames;
        }

        // Deinterleave S32 top-24 -> double for only this strip's channels.
        for (std::size_t n = 0; n < frames; ++n) {
            const std::int32_t* const frame = interleaved + n * stride;
            for (std::size_t c = 0; c < W; ++c) {
                ptrs[c][n] = s32_to_double(frame[spec.channels[c]]);
            }
        }

        process_planar(i, ptrs, ptrs, frames);

        // Re-interleave double -> S32 top-24 back into only this strip's channels.
        for (std::size_t n = 0; n < frames; ++n) {
            std::int32_t* const frame = interleaved + n * stride;
            for (std::size_t c = 0; c < W; ++c) {
                frame[spec.channels[c]] = double_to_s32_top24(ptrs[c][n]);
            }
        }
    }

    return any_ran;
}

} // namespace usb16x16
