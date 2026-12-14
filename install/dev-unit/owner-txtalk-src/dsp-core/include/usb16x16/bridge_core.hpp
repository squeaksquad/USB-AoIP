#pragma once

#include "usb16x16/input_strip.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace usb16x16 {

// Widths (Control Room sources, milestone A2). The stage's pipeline works on
// the 16-wide programme; what feeds it is the computer's USB playback and, from
// a `monitor 2` artifact on, the Dante receive side. Capacities here, the
// running widths on the loaded stage (DspStage::in_channels / out_channels).
constexpr std::size_t kUsbChannels = 16;
constexpr std::size_t kProgrammeChannels = 16;
// The programme width, by its old name: everything before sources says this.
constexpr std::size_t kChannels = kProgrammeChannels;
constexpr std::size_t kMaxDanteRx = 32;
constexpr std::size_t kMaxDanteTx = 32;
constexpr std::size_t kMaxSources = 12;
constexpr std::size_t kMaxExtInputs = kMaxSources * kMaxDanteRx;
// Mix rows one source may carry (`source ID DOMAIN WIDTH ROWS`).
constexpr std::size_t kMaxSourceRows = 64;
constexpr double kNominalRate = 48000.0;

// SHA-256 as lower-case hex. Self-contained so the core stays free of any
// library on the audio host; used for the DSP shape key only, off the audio
// path.
std::string sha256_hex(std::string_view text);

// What an artifact's optional `monitor` section says (phase 3, the monitor
// block): the preset's speaker sets and headphones, which outputs belong to
// which, the outputs' labels, and each speaker set's fold-downs. Read at load,
// off the audio path; the audio thread never touches it.
//
// A fold-down is a 16 x 16 matrix applied to the inputs before anything else
// in the stage, so folded content is bass-managed and gets the EQ of the
// speaker that plays it. Every set has the fold "full" (index 0, the
// identity); the artifact lists the others, in its own order, after it.
struct MonitorTopology {
    static constexpr std::size_t kMaxSets = 8;
    // Fold-downs a set may carry besides "full".
    static constexpr std::size_t kMaxFoldsPerSet = 4;
    static constexpr std::size_t kMaxFoldRows = 256;
    static constexpr std::size_t kMaxLabel = 32;
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    enum class Kind : std::uint8_t { speakers, headphones };
    enum class Role : std::uint8_t { speaker, sub };
    struct Set {
        std::string id;
        Kind kind{};
        // "full" first, then the artifact's fold names in its order.
        std::vector<std::string> folds;
    };
    struct Out {
        std::size_t index{};
        Role role{};
        // Ascending; more than one only for a sub shared by speaker sets.
        std::vector<std::size_t> sets;
    };

    // Version 2 (`monitor 2`): the Control Room's sources. A source is a run
    // of stage inputs laid onto a set's programme by its rows:
    // programme[dest] += gain * in[in]. Stage inputs are the USB side first
    // (0 .. inputs_usb - 1), then the Dante side (inputs_usb ..), then ext.
    enum class Domain : std::uint8_t { usb, net };
    struct SourceRow {
        std::size_t dest{};
        std::size_t in{};
        double gain{};
    };
    struct Source {
        std::string id;
        Domain domain{};
        std::size_t width{};
        std::vector<SourceRow> rows;
        // Empty when the artifact gives none. Not shape.
        std::string label;
    };
    struct Offer {
        std::size_t set_idx{};
        std::size_t src_idx{};
    };

    // 1 or 2. A version 1 section has no inputs line, sources or offers; its
    // headphone rows read the inputs ('-').
    unsigned version{1};
    std::size_t inputs_usb{kUsbChannels};
    std::size_t inputs_net{};
    std::size_t inputs_ext{};

    std::vector<Set> sets;
    // Ascending by index; an output not listed is in no set.
    std::vector<Out> outs;
    // Per output; empty when the artifact gives none.
    std::array<std::string, kChannels> labels{};
    // Version 2 only; empty otherwise.
    std::vector<Source> sources;
    // Ascending (set_idx, src_idx): the set may play the source.
    std::vector<Offer> offers;

    // npos when there is no such set or fold.
    [[nodiscard]] std::size_t set_index(std::string_view id) const noexcept;
    [[nodiscard]] std::size_t fold_index(std::size_t set, std::string_view name) const noexcept;
    [[nodiscard]] std::size_t source_index(std::string_view id) const noexcept;
    [[nodiscard]] bool offered(std::size_t set, std::size_t source) const noexcept;
};

constexpr std::size_t kMaxMonitorSets = MonitorTopology::kMaxSets;
// Which side of the device a source reads: the computer (usb) or Dante (net).
using SourceDomain = MonitorTopology::Domain;
// The largest gain a (set, source) pair may be asked for: 24 dB, a source's
// trim and a headphone cue at their ceilings together.
constexpr double kMaxSourceGain = 16.0;

// What each set plays of each source (Control Room sources, milestone A3):
// one linear gain per (set, source), 0 silent, 1 as the artifact mixes it.
// Rows and columns past the loaded artifact's sets and sources are ignored.
struct SourceGains {
    double gain[kMaxMonitorSets][kMaxSources]{};
    // Frames over which every pair that changes moves to its target; 0 is
    // taken as 1.
    std::size_t ramp_frames = 0;
};

// The DSP stage: 16 capture channels through the compiled pipeline and back to
// 16 playback channels, in place, on the audio thread.
//
// It runs difference equations and nothing else. Every coefficient is computed
// by `work/dsp-compiler` from the same expressions the UI draws its curve with
// and the same Linkwitz-Riley cascade the engine was measured against, so the
// correctness of a filter here is the correctness of `process()` alone.
//
// Real-time contract. `load()` allocates and may throw; call it off the audio
// path. `process()` and `reset()` allocate nothing, lock nothing, throw
// nothing, and touch only storage sized at load. Arithmetic is double
// throughout, with float only at the buffer boundary: the bridge's samples are
// float, but a 40 Hz bell at Q 6 has poles close enough to the unit circle that
// single-precision coefficients would be measurably wrong, and doubles are also
// what the reference engine uses.
//
// Live coefficient updates (LIVE_COEFFICIENTS_DESIGN.md). A loaded stage has a
// shape -- every count and index in the artifact -- and numbers: the biquad
// coefficients, the mix gains, the output gains and delays. The shape is fixed
// at load. The numbers live in two sets; `process()` takes the active one by a
// single acquire load at the top of each block, and `publish()` (control
// thread, never the audio thread) fills the inactive set from another loaded
// stage of the same shape and switches the index with a release store. Filter
// state is not part of a set and is kept across a switch, which is what makes
// a gain or frequency move continuous rather than a restart from silence.
//
// Unity sections (b0 = 1, the rest 0: the fixed shape's empty band slots) are
// skipped, arithmetic and state alike: a unity section's output is its input,
// so its history is the signal's history at that point in its chain and need
// not be kept. On the block that takes a new set, each section that was unity
// and no longer is gets that history from the nearest section before it that
// was running, or from the chain's own input history, so a band switched on
// live starts exactly where it would have had it run all along.
//
// The source mix (a `monitor 2` section's sources; milestone A3). The stage
// then has in_channels() inputs, the USB side first and the Dante side after
// it, and every set has its own 16-wide programme, made from the inputs before
// anything else in the stage; the set's fold-down, and every expand row tagged
// with the set (in version 2 that is every row, the headphones' too), reads
// that programme where it read the inputs. The arithmetic, exactly, so an
// independent implementation can reproduce it (dsp-compiler/verify-sources.py
// does). Per (set, source) the audio thread holds a ramped gain g, by
// MonitorGains' rule: on the block that takes a set of targets, each pair
// whose new target t differs from its target gets target = t and, unless g is
// already t, step = (t - g) / N and remaining = N, with N = max(ramp_frames,
// 1); per sample, a pair with remaining > 0 does g = g + step, remaining =
// remaining - 1, and g = target when that reaches 0. Per side of the device
// there is a fade f, at rest 1.0; fade_in_domain(side, N) makes it f = 0.0,
// step = 1.0 / max(N, 1), remaining = max(N, 1), and per sample f = f + step,
// remaining = remaining - 1, f = 1.0 when that reaches 0. Then, per sample,
// for each set:
//
//       P[d] = 0.0 for the 16 programme slots
//       for each source, in artifact order, and each of its rows in order:
//           P[row.dest] = P[row.dest] + ((g * f) * row.gain) * in[row.in]
//
// with g the pair's gain and f its side's fade after this sample's step, and
// row.gain the active coefficient set's (a source's level is a live publish).
// Two cases skip the arithmetic and give what it would have given:
//   - every gain of the set is 0.0 and none is ramping: the programme is
//     silence, and the set's expand rows add nothing;
//   - exactly one gain is not 0.0, it is 1.0, nothing of the set is ramping,
//     the source is the 16 USB inputs as they are (16 rows, dest == in, every
//     row gain 1.0) and the USB fade is at rest: the programme is the inputs
//     themselves, no copy and no arithmetic, so a `monitor 2` artifact left
//     on its default source runs bit-identically to its `monitor 1` twin.
// A source whose gain is 0.0 and not ramping is skipped in the mixed case too.
//
// At load every set plays source 0 at 1.0 when source 0 is a USB source the
// set is offered, and nothing otherwise: a Dante source plays only once the
// control side asks for it. The stage does not enforce the offers afterwards;
// whoever resolves the selection does (monitor_ctl). `reset()` leaves the
// gains and the fades alone. The programmes are sized at load; the cost is a
// source's rows per frame for each set it plays on, and nothing for a set on
// one of the two fast paths.
//
// Fold-downs (the artifact's optional `monitor` section, MonitorTopology).
// Each expand row is tagged with a set, or with none; a tagged row reads that
// set's view of the 16 inputs instead of the inputs (with sources: of the
// set's programme). A set on "full" that is
// not crossfading has no view of its own: its rows read the inputs directly,
// with no copy and no arithmetic, so an artifact whose sets all sit on full
// runs bit-identically to the same artifact without the section. The section
// is shape (fold gains included), so a live publish never changes it; which
// fold each set is on is not part of the coefficient sets at all.
//
// `set_fold()` (control thread) stores a per-set request. The audio thread
// reads the requests at the top of each block. A set whose request differs
// from its current fold, and that is not already crossfading, starts a
// crossfade of N = max(monitor_ramp_frames_fast(rate), 1) samples from fold A
// (its current one) to fold B (the request). The arithmetic, exactly:
//
//   A fold applied to a frame's inputs x (doubles):
//       full:   F[d] = x[d]
//       a fold: F[d] = 0.0 for every d, then for each of its rows in artifact
//               order: F[dest] = F[dest] + gain * x[src]
//   At the start: a = 0.0; step = 1.0 / double(N); remaining = N
//   Per sample of the crossfade, in stream order:
//       a = a + step; remaining = remaining - 1
//       if remaining == 0: a = 1.0                  (exact on the Nth sample)
//       view[d] = (1.0 - a) * A[d] + a * B[d]
//   When remaining reaches 0 the set's fold is B, from the next sample on.
//
// So sample k (0-based) of a crossfade uses a = (k+1)/N accumulated by
// repeated addition, never computed as a multiple of the step, and the last
// one is (1 - 1) * A + 1 * B, which is B. A request that changes during a
// crossfade waits: the crossfade finishes and the next one starts at the top
// of the following block, so where a deferred crossfade starts depends on the
// block split (a request made outside a crossfade does not). `reset()` leaves
// fold selection (and a crossfade in progress) alone; `snap_folds()`, at a
// prime, puts every set on its request with no crossfade. The views are sized at
// load, so none of this allocates; the cost is the fold's rows per frame for
// a set on a fold, twice that during its crossfade, and nothing for a set on
// full (dsp-compiler/verify-fold.py checks all of it file to file).
class DspStage {
public:
    // Generous: the worst case a preset can reach is one main branch per
    // distinct speaker source plus one bass branch per input, and outputs cap
    // the first at 16. Checked at load rather than assumed.
    static constexpr std::size_t kMaxInternalChannels = 48;
    // 10 ms at 48 kHz, the alignment-delay ceiling the preset model validates.
    static constexpr std::size_t kMaxDelaySamples = 480;
    // The same 10 ms at any rate the stage runs at (every Dante rate is a
    // whole number of hundreds, so this is exact).
    [[nodiscard]] static constexpr std::size_t max_delay_samples(const unsigned rate) noexcept {
        return rate / 100;
    }

    struct Section {
        double b0{}, b1{}, b2{}, a1{}, a2{};
    };

    DspStage() = default;
    // Atomics are not copyable; the stage moves (into the direction struct)
    // and is copied only by `load()` returning it.
    DspStage(DspStage&& other) noexcept;
    DspStage& operator=(DspStage&& other) noexcept;
    DspStage(const DspStage&) = delete;
    DspStage& operator=(const DspStage&) = delete;

    // Parse the artifact `usb16x16-dsp-compile --bridge` writes. Throws
    // std::runtime_error with the offending line on anything malformed;
    // a bridge that cannot load a preset must refuse it, not run half of one.
    // `rate` is the rate the caller runs at: the coefficients and delays are
    // compiled for one rate, so an artifact that names another is refused
    // (SAMPLE_RATE_DESIGN.md, step 3), never run off-tune.
    static DspStage load(std::string_view text, unsigned rate = static_cast<unsigned>(kNominalRate));

    // The canonical shape text and its SHA-256, as `artifactShape` and
    // `artifactShapeKey` in work/dsp-compiler/bridge-artifact.mjs define them;
    // the three implementations are pinned to one vector.
    [[nodiscard]] const std::string& shape() const noexcept { return shape_; }
    [[nodiscard]] std::string shape_key() const;

    // Take `other`'s numbers as the next active set. Control thread only.
    // Returns false and sets `reason` without touching anything the audio
    // thread reads when the shapes differ, when the stage is not loaded, or
    // when the audio thread has not yet taken the previous publish (retry on
    // the next poll: the inactive set is still the one it may be reading).
    // Copies into storage sized at load; no allocation.
    bool publish(const DspStage& other, std::string& reason) noexcept;
    // How many publishes the audio thread has taken so far.
    [[nodiscard]] std::uint64_t generation() const noexcept {
        return seen_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool loaded() const noexcept { return internal_channels_ > 0; }
    [[nodiscard]] std::size_t internal_channels() const noexcept { return internal_channels_; }
    [[nodiscard]] const std::string& preset() const noexcept { return preset_; }
    // The rate the artifact was compiled for, which load() checked; 0 unloaded.
    [[nodiscard]] unsigned rate() const noexcept { return rate_; }
    // The transport cost of the alignment delays: the largest of them, because
    // the output is not complete until the most delayed channel is produced.
    [[nodiscard]] std::size_t delay_samples() const noexcept { return delay_samples_; }
    [[nodiscard]] std::size_t biquad_count() const noexcept { return sets_[0].sections.size(); }

    // The monitor section, when the artifact had one. Labels are what the
    // loaded artifact said; a live publish does not change them.
    [[nodiscard]] bool has_monitor() const noexcept { return has_monitor_; }
    [[nodiscard]] const MonitorTopology& monitor() const noexcept { return monitor_; }
    [[nodiscard]] const MonitorTopology& topology() const noexcept { return monitor_; }
    // Input strips (Phase B, `strips 1` section). `strip_specs()` / `strip_params()`
    // hold every parsed strip (both monitor and print taps) in artifact order;
    // `monitor_strips()` is Bank A (monitor-tap strips run inside DspStage::process).
    [[nodiscard]] bool has_strips() const noexcept { return !strip_specs_.empty(); }
    [[nodiscard]] const std::vector<StripSpec>& strip_specs() const noexcept { return strip_specs_; }
    [[nodiscard]] const std::vector<StripParams>& strip_params() const noexcept { return strip_params_; }
    [[nodiscard]] const StripBank& monitor_strips() const noexcept { return monitor_strips_; }
    [[nodiscard]] StripBank& monitor_strips() noexcept { return monitor_strips_; }
    // The stage's input width: 16 (the USB side) for an artifact without a
    // `monitor 2` section, else usb + net + ext as it declares. The output
    // width is 16.
    [[nodiscard]] std::size_t in_channels() const noexcept { return in_channels_; }
    // Physical inputs fed by the caller: USB + net (excludes internal `ext`
    // slots filled by Bank A monitor strips inside DspStage::process).
    [[nodiscard]] std::size_t physical_in_channels() const noexcept {
        return monitor_.version == 2U ? (monitor_.inputs_usb + monitor_.inputs_net) : kUsbChannels;
    }
    [[nodiscard]] std::size_t out_channels() const noexcept { return out_channels_; }
    // Most-negative gate/comp GR (dB) observed in the last process() call for
    // Bank A monitor strip `i`.
    [[nodiscard]] StripGr monitor_strip_gr(std::size_t i) const noexcept {
        return i < kMaxStrips ? monitor_strip_gr_[i] : StripGr{};
    }
    // Whether any source reads the Dante side.
    [[nodiscard]] bool has_net_sources() const noexcept;
    // Ask for `set` to move to `fold` (0 = full). Control thread; no
    // allocation, no lock. False, and nothing stored, when there is no
    // monitor section or either index is out of range.
    bool set_fold(std::size_t set, std::size_t fold) noexcept;
    // Audio-thread state, for tests and the offline runner: the fold a set is
    // on (during a crossfade, the one it is leaving), and whether it is
    // crossfading. 0 for an out-of-range set.
    [[nodiscard]] std::size_t fold(std::size_t set) const noexcept;
    [[nodiscard]] bool fold_crossfading(std::size_t set) const noexcept;
    // Every set's fold becomes its request at once, with no crossfade (one
    // in progress ends on its request too): for a prime, when the output
    // starts from silence and there is nothing to crossfade from. Audio
    // thread, or before the loop; no allocation, no lock.
    void snap_folds() noexcept;

    // The source mix (see the class comment). True when the artifact has
    // sources (a `monitor 2` section); the calls below do nothing without.
    [[nodiscard]] bool has_sources() const noexcept { return source_count_ > 0; }
    // Ask for these gains. Control thread (one of them); wait-free, no
    // allocation, no lock: the newest call wins, and the audio thread takes it
    // at the top of its next block, ramping each pair that changed over
    // targets.ramp_frames. False, and nothing stored, when the artifact has no
    // sources or a gain of a loaded (set, source) is not finite, is negative
    // or exceeds kMaxSourceGain.
    bool set_source_gains(const SourceGains& targets) noexcept;
    // Every pair on `targets` at once, no ramp, and a set_source_gains() not
    // yet taken is dropped: for a prime, when the output starts from silence.
    // Audio thread, or before the loop. Refuses as set_source_gains does.
    bool snap_source_gains(const SourceGains& targets) noexcept;
    // The inputs of one side rise from silence over `ramp_frames` (0 is taken
    // as 1), from the next sample: for the computer starting to play while a
    // Dante source is already heard. Audio thread, or before the loop.
    void fade_in_domain(SourceDomain domain, std::size_t ramp_frames) noexcept;
    // Audio-thread state, for tests, the offline runner and the control
    // side's start: a pair's gain as it stands and where it is going, whether
    // any pair of a set is ramping, and a side's fade. 0 out of range.
    [[nodiscard]] double source_gain(std::size_t set, std::size_t source) const noexcept;
    [[nodiscard]] double source_gain_target(std::size_t set, std::size_t source) const noexcept;
    [[nodiscard]] bool source_gains_ramping(std::size_t set) const noexcept;
    [[nodiscard]] double domain_fade(SourceDomain domain) const noexcept;
    // The gains a freshly loaded stage plays (the load-time default above).
    [[nodiscard]] SourceGains default_source_gains() const noexcept;

    void reset() noexcept;

    // 16 interleaved channels in, the same buffer out. Frames must not exceed
    // what the caller's scratch holds; nothing here depends on the block size.
    // On a stage with more than 16 inputs (a `monitor 2` artifact) the inputs
    // past the 16 given here read as silence.
    void process(float* interleaved, std::size_t frames) noexcept;
    // `in_channels` interleaved channels in, 16 out, into another buffer. The
    // stage reads its own in_channels() of them: inputs the caller does not
    // give read as silence, and channels past the stage's width are ignored.
    // `out` may be `in` only when in_channels is 16. With frames 0 it only
    // takes what the control thread published, and both may be null. An
    // unloaded stage copies the first 16 channels through.
    void process(const float* in, std::size_t in_channels, float* out, std::size_t frames) noexcept;

private:
    // Shape: where things are. Fixed at load.
    struct MixEntry {
        std::uint16_t dest{};
        std::uint16_t source{};
    };
    struct Chain {
        std::uint16_t channel{};
        std::uint32_t first{};
        std::uint32_t count{};
    };
    struct OutputSpec {
        std::uint32_t first{};
        std::uint32_t count{};
    };
    struct State {
        double x1{}, x2{}, y1{}, y2{};
    };
    // Numbers: what a live update may change. Two copies, sized at load.
    struct Coefficients {
        std::vector<Section> sections;
        std::vector<std::uint8_t> unity;   // parallel to sections: 1 where the section is y = x
        // The sections that run, chain by chain (branches, then the 16 outputs):
        // chain i runs running[run_first[i] .. + run_count[i]]. A chain whose
        // run_count is its whole length runs its sections in place instead, so a
        // preset with no unity section pays nothing in the inner loop. Sized at load.
        std::vector<std::uint32_t> running;
        std::vector<std::uint32_t> run_first;
        std::vector<std::uint32_t> run_count;
        std::vector<double> expand_gain;   // parallel to expand_
        std::vector<double> assign_gain;   // parallel to assign_
        std::vector<double> source_gain;   // parallel to source_rows_
        // Per source: 1 when it is the 16 USB inputs as they are, every row
        // gain 1.0 (what the passthrough case needs). Sized at load.
        std::vector<std::uint8_t> source_unit;
        std::array<double, kChannels> output_gain{};
        std::array<std::uint32_t, kChannels> output_delay{};
    };

    // Frames per tile: process() runs each stage of the pipeline over up to
    // this many frames at a time, planar, so a section's coefficients and
    // state stay in registers across the tile. The arithmetic per sample, and
    // its order, is the frame-by-frame form's exactly (bit-identical output).
    static constexpr std::size_t kTile = 64;

    // One chain over `frames` (<= kTile) consecutive samples of one channel,
    // in place: records the chain's input history, then runs each section
    // that runs over the whole tile, in chain order.
    void run_chain(const Coefficients& c, std::uint32_t first, std::uint32_t count,
                   std::size_t chain, double* samples, std::size_t frames) noexcept;
    // On the audio thread, when `now` replaces `before`: history for each section
    // that `before` skipped and `now` runs.
    void adopt(const Coefficients& before, const Coefficients& now) noexcept;
    // Fills `unity` and the running lists from the sections. Off the audio thread.
    void index_sections(Coefficients& c) const;
    // Fills `source_unit` from the source rows and their gains. Off the audio thread.
    void index_sources(Coefficients& c) const;
    // Both process() overloads.
    void run(const float* input, std::size_t in_channels, float* output, std::size_t frames) noexcept;
    void flush_denormals() noexcept;
    static std::string shape_text(const DspStage& stage);

    // Fold-downs, flat: set s's fold f (f >= 1) is folds_[fold_first_[s] + f - 1],
    // and its rows fold_rows_[first .. first + count].
    struct FoldRow {
        std::uint16_t dest{};
        std::uint16_t source{};
        double gain{};
    };
    struct FoldSpan {
        std::uint32_t first{};
        std::uint32_t count{};
    };
    // Audio thread only.
    struct FoldState {
        std::uint32_t current{};
        std::uint32_t to{};
        std::uint32_t remaining{};
        double a{};
    };
    // The fold's matrix applied to `in`, into `into` (see the class comment).
    void apply_fold(std::size_t set, std::uint32_t fold, const double* in, double* into) const noexcept;
    // Set s's view of this frame's inputs: `in` itself when on full and not
    // crossfading, else its row of views_. Advances a crossfade by one sample.
    const double* fold_view(std::size_t set, const double* in) noexcept;
    // The same over `frames` (<= kTile) samples, planar: set s's view of the
    // programme `programme` (kChannels rows of kTile, or null for silence).
    // Returns `programme` itself when the set is on full and not crossfading,
    // else `own` (which may be `programme`), filled; null for silence.
    const double* fold_tile(std::size_t set, const double* programme, double* own, std::size_t frames) noexcept;

    // The source mix. Shape: every source's rows, flat, source s's being
    // source_rows_[source_spans_[s].first .. + count].
    struct SourceRowSpec {
        std::uint16_t dest{};
        std::uint16_t in{};
    };
    // Audio thread only: one ramped value (a pair's gain, a side's fade).
    struct Ramp {
        double gain{};
        double target{};
        double step{};
        std::uint32_t remaining{};
    };
    struct SourceMixState {
        Ramp pair[kMaxMonitorSets][kMaxSources]{};
        Ramp fade[2]{{1.0, 1.0, 0.0, 0}, {1.0, 1.0, 0.0, 0}};
    };
    [[nodiscard]] bool source_gains_ok(const SourceGains& targets) const noexcept;
    // Takes the newest published gains, if any: a ramp per pair that changed.
    void take_source_gains() noexcept;
    // Set s's programme over `frames` samples of the planar inputs `in`: `in`
    // itself (passthrough), null (silence) or `own`, mixed. `fades` is each
    // side's fade over these samples, null where the side is at rest.
    const double* mix_sources(const Coefficients& c, std::size_t set, const double* in, double* own,
                              std::size_t frames, const double* const* fades) noexcept;

    std::string preset_;
    std::string shape_;
    std::size_t in_channels_{kUsbChannels};
    std::size_t out_channels_{kChannels};
    std::size_t internal_channels_{};
    std::size_t delay_samples_{};
    unsigned rate_{};
    std::size_t max_delay_{};
    std::vector<MixEntry> expand_;
    std::vector<MixEntry> assign_;
    std::vector<Chain> branches_;
    std::vector<State> states_;
    // Each chain's last two inputs (x1, x2), branches first then the 16 outputs:
    // the history a section switched on live at the head of its chain takes.
    std::vector<State> inputs_;
    std::array<OutputSpec, kChannels> outputs_{};
    std::array<Coefficients, 2> sets_{};
    // Which set the audio thread reads, and the publish count on each side.
    // `published_` is stored before `active_` (release); the audio thread
    // loads `active_` (acquire), then `published_`, and records it in `seen_`.
    // The control thread writes the first two and the audio thread the third:
    // separate cache lines, so neither side's store evicts the other's line.
    alignas(64) std::atomic<unsigned> active_{0};
    std::atomic<std::uint64_t> published_{0};
    alignas(64) std::atomic<std::uint64_t> seen_{0};
    // The set the last block ran on, and the count last stored in `seen_`
    // (stored again only when it changes). Audio thread only.
    unsigned taken_{0};
    std::uint64_t last_seen_{0};
    // One contiguous block, max_delay_ per output, so a delay line never
    // allocates and the whole stage is one cache-friendly region.
    std::vector<double> delay_lines_;
    std::array<std::uint32_t, kChannels> delay_write_{};

    // The monitor section. Shape, fixed at load.
    bool has_monitor_{};
    MonitorTopology monitor_;
    // Its canonical shape lines (every line but the labels, words joined by
    // single spaces), which shape_text() puts before `end`.
    std::vector<std::string> monitor_shape_;
    // Parallel to expand_: 0 reads the inputs, s + 1 reads set s's view.
    std::vector<std::uint8_t> expand_view_;
    std::vector<FoldRow> fold_rows_;
    std::vector<FoldSpan> folds_;
    std::array<std::uint32_t, MonitorTopology::kMaxSets> fold_first_{};
    // Folds per set, "full" included.
    std::array<std::uint32_t, MonitorTopology::kMaxSets> fold_count_{};
    std::size_t monitor_sets_{};
    std::uint32_t fold_ramp_{1};
    double fold_step_{1.0};
    // Requests from the control thread: one value each, so relaxed suffices.
    // On their own cache line, away from the audio thread's state.
    alignas(64) std::array<std::atomic<std::uint32_t>, MonitorTopology::kMaxSets> fold_request_{};
    alignas(64) std::array<FoldState, MonitorTopology::kMaxSets> fold_state_{};
    // kChannels per set, sized at load.
    std::vector<double> views_;
    // process()'s planar scratch, sized at load: the inputs (in_channels_
    // rows), the internal channels (internal_channels_ rows), the outputs
    // (kChannels rows), one programme or view per set (kChannels rows each)
    // and, with sources, a row for each side's fade, kTile frames each.
    std::vector<double> tile_;

    // The source mix. Shape, fixed at load.
    std::size_t source_count_{};
    std::vector<SourceRowSpec> source_rows_;
    std::array<FoldSpan, kMaxSources> source_spans_{};
    std::array<std::uint8_t, kMaxSources> source_domain_{};
    // Input strips (Phase B, `strips 1` section).
    std::vector<StripSpec> strip_specs_;
    std::vector<StripParams> strip_params_;
    std::vector<std::string> strips_shape_;
    StripBank monitor_strips_;
    std::array<StripGr, kMaxStrips> monitor_strip_gr_{};
    // Audio thread only.
    SourceMixState source_state_{};
    // The gains on their way from the control thread: three sets, of which
    // the control thread owns one (`source_back_`), the audio thread one
    // (`source_front_`) and `source_middle_` names the third, with kSourceDirty
    // set when it holds a set the audio thread has not taken. Each side swaps
    // its own for the middle one with one exchange, so neither ever waits.
    static constexpr unsigned kSourceDirty = 4;
    std::array<SourceGains, 3> source_sets_{};
    unsigned source_back_{0};
    unsigned source_front_{2};
    alignas(64) std::atomic<unsigned> source_middle_{1};
};

// Ramp lengths for the monitor block, in one place so every caller moves at
// the same speed: a mute, dim or solo is 10 ms, a level move 40 ms. Every
// Dante rate is a whole number of hundreds, so both are exact.
[[nodiscard]] constexpr std::uint32_t monitor_ramp_frames_fast(const unsigned rate) noexcept {
    return rate / 100;
}
[[nodiscard]] constexpr std::uint32_t monitor_ramp_frames_level(const unsigned rate) noexcept {
    return rate / 25;
}

// The monitor block (phase 3): one ramped linear gain per output channel,
// applied to the stage's output after DspStage::process. Later it carries
// monitor volume, dim, mute, solo and set switching; here it takes raw
// per-channel targets.
//
// Real-time contract, as DspStage's. `publish()` runs on a control thread;
// `process()` and `start_from_silence()` on the audio thread (or before the
// loop) and allocate nothing, lock nothing, throw nothing.
//
// Targets reach the audio thread through two sets, as DspStage's numbers do:
// `publish()` fills the inactive set and switches the index; `process()` takes
// the active set at the top of each block, so a block runs on one set
// throughout and a publish waits until the previous one has been taken. The
// publish count is stored after the index (both release) and loaded before it
// (both acquire), so the count the audio thread records as seen is never
// newer than the set it read.
//
// The arithmetic, exactly, so an independent implementation can reproduce it
// bit for bit (dsp-compiler/verify-monitor.py does). Per channel the audio
// thread holds `gain`, `target`, `step` (double) and `remaining` (frames).
//
//   On the block that takes a set, for each channel whose new target t
//   differs from `target` (compared as doubles):
//       target = t; N = max(ramp_frames, 1)
//       if gain == t:  remaining = 0                 (already there)
//       else:          step = (t - gain) / N; remaining = N
//   A channel whose target is unchanged keeps its ramp, so a publish that
//   moves other channels never restarts it, and a retarget mid-ramp starts
//   from wherever the gain has got to: there is never a jump.
//
//   Per sample x (float), in stream order:
//       if remaining > 0:  gain = gain + step; remaining = remaining - 1
//                          if remaining == 0: gain = target
//       y = float(double(x) * gain)              (round to nearest)
//   So a ramp of N reaches its target exactly on its Nth sample (index N-1
//   from the block that took it), and the gain is accumulated by repeated
//   addition, not computed as a multiple of the step.
//
//   A channel not ramping and at exactly 1.0 is not multiplied at all, and
//   when every channel is, `process()` returns without touching the buffer:
//   at rest and unity the block is bit-identical to not having it. The
//   default object is in that state (targets 1, gains 1), so an owner that
//   never publishes behaves as it did before the block existed.
//
//   start_from_silence(N): gain = 0 on every channel, then for each channel
//   whose target is not 0, step = target / N' and remaining = N' with
//   N' = max(N, 1). A start or re-prime then rises from silence.
class MonitorGains {
public:
    struct Targets {
        // Linear gain per output: 0 silent, 1 unity. Finite and in [0, 1].
        std::array<double, kChannels> gain{};
        // Frames over which to move to this target; 0 is taken as 1.
        std::array<std::uint32_t, kChannels> ramp_frames{};
    };

    MonitorGains() noexcept;
    MonitorGains(const MonitorGains&) = delete;
    MonitorGains& operator=(const MonitorGains&) = delete;

    // Control thread only. False with `reason` set, and nothing the audio
    // thread reads touched, when a gain is not finite or not in [0, 1], or
    // when the audio thread has not yet taken the previous publish (retry on
    // the next poll with the newest state).
    bool publish(const Targets& targets, std::string& reason) noexcept;
    // How many publishes the audio thread has taken so far.
    [[nodiscard]] std::uint64_t generation() const noexcept {
        return seen_.load(std::memory_order_acquire);
    }

    // 16 interleaved channels, in place. With frames 0 it only takes the
    // published set (a wake with no audio), and `interleaved` may be null.
    void process(float* interleaved, std::size_t frames) noexcept;
    // Every gain to 0, ramping to the current targets over `frames`.
    void start_from_silence(std::uint32_t frames) noexcept;

    // Audio-thread state, for tests and the offline runner.
    [[nodiscard]] bool at_rest_unity() const noexcept { return rest_unity_; }
    [[nodiscard]] double gain(const std::size_t channel) const noexcept { return gain_[channel]; }

private:
    void take() noexcept;
    void update_rest() noexcept;

    // Control-written: the sets, the index and the count. The audio thread's
    // `seen_` and state start on their own cache line.
    std::array<Targets, 2> sets_{};
    alignas(64) std::atomic<unsigned> active_{0};
    std::atomic<std::uint64_t> published_{0};
    alignas(64) std::atomic<std::uint64_t> seen_{0};
    // Audio thread only.
    unsigned taken_{0};
    std::uint64_t last_seen_{0};
    std::array<double, kChannels> gain_{};
    std::array<double, kChannels> target_{};
    std::array<double, kChannels> step_{};
    std::array<std::uint32_t, kChannels> remaining_{};
    bool rest_unity_{true};
    // True while any channel has a ramp left. When false, a block changes no
    // state, so process() runs the steady loop and skips update_rest().
    bool ramping_{false};
};

// Control Room Talkback: adds one mono Dante RX channel into headphones outputs
// before MonitorGains, with smooth 10 ms ramps on engage/disengage and
// click-free mic channel switches (fade down -> swap -> fade up).
// When resting silent it touches no audio samples.
class TalkbackMix {
public:
    static constexpr double kMaxGain = 4.0;   // covers up to +12.0 dB (3.981x)

    struct Targets {
        std::size_t mic_channel{0};
        // Linear per-output gain applied to the mono talkback mic (0 silent).
        std::array<double, kChannels> gain{};
        // Frames over which gain transitions ramp; 0 is taken as 1.
        std::uint32_t ramp_frames{1};
    };

    TalkbackMix() noexcept = default;
    TalkbackMix(const TalkbackMix&) = delete;
    TalkbackMix& operator=(const TalkbackMix&) = delete;

    // Control thread only. False with `reason` set when a gain is invalid or
    // the previous publish has not been taken yet.
    bool publish(const Targets& targets, std::string& reason) noexcept;
    [[nodiscard]] std::uint64_t generation() const noexcept {
        return seen_.load(std::memory_order_acquire);
    }

    // Audio thread only. Takes pending targets (even with frames=0 / null
    // buffers) and, when non-silent or ramping, sums `net_ring[frame * net_channels + mic]`
    // (as float) * per-output gain into `out`. Out-of-range mic indices contribute 0.
    void process(float* out, const std::int32_t* net_ring, std::size_t net_channels, std::size_t frames) noexcept;
    void reset() noexcept;

    [[nodiscard]] bool at_rest_silent() const noexcept { return rest_silent_; }
    [[nodiscard]] double gain(const std::size_t channel) const noexcept { return gain_[channel]; }
    [[nodiscard]] std::size_t mic_channel() const noexcept { return active_mic_; }

private:
    void take() noexcept;
    void update_rest() noexcept;
    void start_mic_ramp(const std::array<double, kChannels>& dest, std::uint32_t frames) noexcept;

    std::array<Targets, 2> sets_{};
    alignas(64) std::atomic<unsigned> active_{0};
    std::atomic<std::uint64_t> published_{0};
    alignas(64) std::atomic<std::uint64_t> seen_{0};

    unsigned taken_{0};
    std::uint64_t last_seen_{0};
    std::size_t active_mic_{0};
    std::size_t wanted_mic_{0};
    bool pending_mic_switch_{false};
    std::uint32_t switch_ramp_{1};
    std::array<double, kChannels> gain_{};
    std::array<double, kChannels> target_{};
    std::array<double, kChannels> wanted_gain_{};
    std::array<double, kChannels> step_{};
    std::array<std::uint32_t, kChannels> remaining_{};
    bool rest_silent_{true};
    bool ramping_{false};
};

class AudioRing {
public:
    explicit AudioRing(std::size_t capacity_frames);

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_frames_; }
    [[nodiscard]] std::size_t size() const noexcept { return size_frames_; }
    [[nodiscard]] std::size_t free() const noexcept { return capacity_frames_ - size_frames_; }

    void clear() noexcept;
    bool push(const float* interleaved, std::size_t frames) noexcept;
    void pop(std::size_t frames) noexcept;
    [[nodiscard]] float sample(std::size_t frame, std::size_t channel) const noexcept;
    // The kChannels samples of logical frame `frame`, which must be < size().
    // No bounds check: for a caller that has already checked the range.
    [[nodiscard]] const float* frame_data(const std::size_t frame) const noexcept {
        return samples_.data() + ((read_frame_ + frame) % capacity_frames_) * kChannels;
    }

private:
    std::vector<float> samples_;
    std::size_t capacity_frames_{};
    std::size_t read_frame_{};
    std::size_t size_frames_{};
};

class FarrowResampler {
public:
    // The interpolator reads source frames center-1 through center+2 with
    // center at least 1, so the ring must never be drawn below this.
    static constexpr std::size_t kLookaheadFrames = 8;

    void reset() noexcept { position_ = 1.0; }

    // source_step is input frames consumed per output frame. The four-point
    // cubic Farrow kernel is appropriate here because the rate remains within
    // a few hundred ppm of unity; it is not an arbitrary-ratio converter.
    std::size_t render(AudioRing& source,
                       float* output,
                       std::size_t output_capacity_frames,
                       double source_step) noexcept;

    [[nodiscard]] double fractional_position() const noexcept { return position_; }

    // Cumulative source frames actually popped. Divided by the frames produced
    // it gives the rate the converter really achieved, which is the only direct
    // way to confirm a direction is applying the ratio it was handed.
    [[nodiscard]] std::uint64_t consumed_frames() const noexcept { return consumed_frames_; }

private:
    double position_{1.0};
    std::uint64_t consumed_frames_{0};
};

class SharedDriftEstimator {
public:
    struct Config {
        double proportional_ppm_per_frame{1.0};
        double integral_ppm_per_frame_update{0.05};
        double maximum_ppm{250.0};
        double maximum_slew_ppm{2.0};
        double smoothing{0.8};
        double rate_smoothing{0.8};
    };

    SharedDriftEstimator();
    explicit SharedDriftEstimator(Config config);

    void reset(double initial_ppm = 0.0) noexcept;
    void update_phase_error(double differential_phase_error_frames) noexcept;
    void update_rate_observation(double observed_ppm) noexcept;

    // q = USB clock rate / RAVENNA clock rate. USB->RAVENNA consumes q USB
    // frames per RAVENNA output frame. RAVENNA->USB consumes 1/q RAVENNA
    // frames per USB output frame. There is deliberately no second estimator.
    [[nodiscard]] double clock_ratio() const noexcept { return 1.0 + ppm_ * 1.0e-6; }
    [[nodiscard]] double ppm() const noexcept { return ppm_; }
    [[nodiscard]] double phase_error() const noexcept { return phase_error_; }
    [[nodiscard]] double observed_ppm() const noexcept { return observed_ppm_; }

private:
    Config config_;
    double integral_ppm_{};
    double ppm_{};
    double phase_error_{};
    bool have_error_{};
    double observed_ppm_{};
    bool have_rate_observation_{};
};

// Per-direction level law for the split USB pitch servo. Proportional only:
// the plant (a depth fed by a rate difference) is already an integrator, so
// a proportional pitch offset gives a first-order return to the setpoint
// with no steady-state error. The pitch control steps in 1 ppm, so the gain
// must turn a few tens of frames into a whole ppm or the loop sits in a dead
// zone: 0.01 ppm/frame did exactly that (run 142307Z moved nothing in
// 600 s). At 0.05 ppm/frame, 20 frames is 1 ppm and the time constant is
// about 420 s per direction. A wider clamp applies while the error is large,
// which is the cold-boot case: 480 frames of excess drain in minutes rather
// than most of an hour.
class LevelServo {
public:
    struct Config {
        double gain_ppm_per_frame{0.05};
        double clamp_ppm{2.0};
        double wide_error_frames{192.0};
        double wide_clamp_ppm{8.0};
    };

    LevelServo() = default;
    explicit LevelServo(Config config) : config_(config) {}

    void set_setpoint(double frames) noexcept;
    [[nodiscard]] bool have_setpoint() const noexcept { return have_setpoint_; }
    [[nodiscard]] double setpoint() const noexcept { return setpoint_; }
    // Bias in ppm, positive when the depth sits above the setpoint. The
    // caller decides the sign it applies to its pitch control.
    double update(double depth_frames) noexcept;
    [[nodiscard]] double bias() const noexcept { return bias_; }
    [[nodiscard]] const Config& config() const noexcept { return config_; }

private:
    Config config_{};
    double setpoint_{};
    bool have_setpoint_{};
    double bias_{};
};

class WindowedLinearRegression {
public:
    static constexpr std::size_t kCapacity = 120;

    void clear() noexcept;
    void add(double independent, double dependent) noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] bool slope(double& result) const noexcept;

private:
    struct Sample {
        double independent{};
        double dependent{};
    };
    std::array<Sample, kCapacity> samples_{};
    std::size_t count_{};
    std::size_t next_{};
};

// The aligned start observes the RAVENNA driver's tick through capture
// period wakeups and needs the tick period from a handful of wake times.
// The median of the consecutive intervals ignores a short first interval
// (the wake that drains a backlog) and a late wake on the way; fewer than
// two wake times give 0. Even counts take the mean of the two middles.
[[nodiscard]] std::int64_t median_wake_interval(const std::vector<std::int64_t>& wake_times) noexcept;
// The first instant reference + n * period, n >= 0, that is not before
// not_before: where a recovery re-prepares the RAVENNA capture so it lands
// on the same tick phase the start alignment chose. period must be
// positive; a not_before at or before the reference returns the reference.
// Phase of one periodic grid against another: where `wake` falls inside the
// `tick`-long cycle that starts at `reference`, in [0, tick). Used for the
// RAVENNA tick grid (an RX capture fresh wake) against the host's USB frame
// grid (a USB capture fresh wake); the two drift at the crystal offset the
// pitch servo corrects, so the value slides through a full cycle over
// roughly a minute and the level a session starts at depends on it.
[[nodiscard]] inline std::int64_t grid_phase_ns(const std::int64_t wake,
                                                const std::int64_t reference,
                                                const std::int64_t tick) noexcept {
    if (tick <= 0) {
        return 0;
    }
    const std::int64_t remainder = (wake - reference) % tick;
    return remainder < 0 ? remainder + tick : remainder;
}

// True when `phase` lies inside [low, high]; a window with high < low wraps
// around the cycle end, so {900000, 100000} at a 1 ms tick covers the 200 us
// straddling the boundary.
[[nodiscard]] inline bool phase_in_window(const std::int64_t phase,
                                          const std::int64_t low,
                                          const std::int64_t high) noexcept {
    return low <= high ? (phase >= low && phase <= high) : (phase >= low || phase <= high);
}

[[nodiscard]] std::int64_t next_aligned_time(std::int64_t reference,
                                             std::int64_t period,
                                             std::int64_t not_before) noexcept;

// Zero-run detector, the instrument for the exactly-41-sample holes of
// 2026-09-04. Per channel it counts consecutive frames whose sample is
// exactly zero and, when the run ends, reports it if its length lies in
// [minimum, maximum]; channels whose runs share a start and a length are
// coalesced into one event with a channel mask, so an all-channel hole is
// one event with mask 0xffff. A channel that is silent (a run that never
// ends, or one longer than the maximum, which is a real gap in the
// material and counted as such) produces no event, so undriven channels
// cost nothing. Placed at the four points where audio enters or leaves the
// bridge, it names the stage where zeros first appear. Real-time safe:
// fixed storage, no allocation after construction, one compare per sample.
class ZeroRunDetector {
public:
    struct Config {
        std::size_t minimum_frames{8};
        std::size_t maximum_frames{480};
    };
    struct Event {
        std::uint64_t start_frame{};
        std::size_t length{};
        std::uint32_t channel_mask{};
    };
    static constexpr std::size_t kEventCapacity = 8;

    ZeroRunDetector() = default;
    explicit ZeroRunDetector(Config config) : config_(config) {}

    // Forget every open run without reporting it: a direction restart.
    void reset() noexcept;
    // first_frame_position is the stream position of frame 0 of this block,
    // monotonic across calls; a run may span any number of calls.
    void observe(const float* interleaved, std::size_t frames, std::uint64_t first_frame_position) noexcept;
    bool pop_event(Event& event) noexcept;

    [[nodiscard]] const Config& config() const noexcept { return config_; }
    // Events reported, including any the queue could not hold.
    [[nodiscard]] std::uint64_t events() const noexcept { return events_; }
    // Frames inside reported events (one count per event, not per channel).
    [[nodiscard]] std::uint64_t zero_frames() const noexcept { return zero_frames_; }
    [[nodiscard]] std::size_t longest() const noexcept { return longest_; }
    // Per-channel runs that exceeded the maximum: silence, not holes.
    [[nodiscard]] std::uint64_t long_runs() const noexcept { return long_runs_; }
    [[nodiscard]] std::uint64_t dropped_events() const noexcept { return dropped_events_; }

private:
    void end_run(std::size_t channel) noexcept;
    void enqueue(const Event& event) noexcept;

    Config config_{};
    std::array<std::uint64_t, kChannels> run_start_{};
    std::array<std::size_t, kChannels> run_length_{};
    std::array<Event, kChannels> pending_{};
    std::size_t pending_count_{};
    std::array<Event, kEventCapacity> events_queue_{};
    std::size_t queue_head_{};
    std::size_t queue_count_{};
    std::uint64_t events_{};
    std::uint64_t zero_frames_{};
    std::size_t longest_{};
    std::uint64_t long_runs_{};
    std::uint64_t dropped_events_{};
};

// Impulse trace (2026-09-06): on one channel, report the stream position
// of the first sample whose magnitude exceeds a threshold, then hold off
// for a fixed number of frames so one impulse (and anything it rings into)
// is one event. Placed at the four points where audio enters or leaves the
// bridge, it stamps the harness impulse at each stage, which splits the
// device-timeline round trip into the bridge's two dwells, the AES67 loop
// between them, and by subtraction the two USB legs. Real-time safe: fixed
// storage, no allocation after construction, one compare per frame.
class ImpulseTraceDetector {
public:
    struct Config {
        std::size_t channel{0};
        float threshold{0.1F};
        std::uint64_t holdoff_frames{2400};
    };
    struct Event {
        std::uint64_t position{};
        float value{};
    };
    static constexpr std::size_t kEventCapacity = 8;

    ImpulseTraceDetector() = default;
    explicit ImpulseTraceDetector(Config config) : config_(config) {}

    // Forget the hold-off: a direction restart.
    void reset() noexcept;
    // first_frame_position is the stream position of frame 0 of this block,
    // monotonic across calls.
    void observe(const float* interleaved, std::size_t frames, std::uint64_t first_frame_position) noexcept;
    bool pop_event(Event& event) noexcept;

    [[nodiscard]] const Config& config() const noexcept { return config_; }
    [[nodiscard]] std::uint64_t events() const noexcept { return events_; }
    [[nodiscard]] std::uint64_t dropped_events() const noexcept { return dropped_events_; }
    // Events waiting to be popped: lets the caller pay for an exact depth
    // query only on the blocks that carry a hit.
    [[nodiscard]] std::size_t pending() const noexcept { return queue_count_; }

private:
    Config config_{};
    // Position from which detection is armed again; 0 means armed.
    std::uint64_t armed_at_{0};
    std::array<Event, kEventCapacity> events_queue_{};
    std::size_t queue_head_{};
    std::size_t queue_count_{};
    std::uint64_t events_{};
    std::uint64_t dropped_events_{};
};

// Level meter tap (2026-09-11): per-channel peak, sum of squares and
// full-scale count over a window of frames, taken from a block already in
// hand at each of the four points where audio enters or leaves the bridge.
// It reads the buffer and writes nothing into it. The window closes on the
// first block boundary at or past window_frames, so a window is between
// window_frames and window_frames plus one block long and carries its own
// frame count; RMS is sum_squares / frames. The clip counts are cumulative
// since construction so a client that polls slower than a window still sees
// every full-scale sample; the peaks are per window, which is why a reader
// that wants to hold them must read at least once per window.
//
// Real-time contract. observe() runs on the audio thread: fixed storage, no
// allocation, no lock, no syscall, one pass over the block. The finished
// window is published through a seqlock: the writer bumps a sequence to odd,
// copies the window in, bumps it to even; a reader copies the snapshot out
// and keeps it only when the sequence was even and unchanged across the copy.
// The writer never waits for a reader; a reader that keeps losing the race
// (it cannot, at one write per 50 ms) gives up after a bounded number of
// tries and reports no snapshot.
class LevelMeter {
public:
    struct Snapshot {
        // Windows published so far; 0 until the first one closes.
        std::uint64_t sequence{};
        // Stream frames observed at the end of this window.
        std::uint64_t position{};
        // Frames in this window.
        std::uint32_t frames{};
        // Largest |sample| in the window, per channel.
        std::array<float, kChannels> peak{};
        // Sum of sample squares over the window, per channel.
        std::array<double, kChannels> sum_squares{};
        // Samples the integer converters would clamp, per channel, since construction.
        std::array<std::uint64_t, kChannels> clipped{};
    };
    static constexpr std::size_t kDefaultWindowFrames = 2400;  // 50 ms at 48 kHz

    LevelMeter() = default;
    explicit LevelMeter(std::size_t window_frames) noexcept;

    void observe(const float* interleaved, std::size_t frames) noexcept;
    // Copies the last published window. False until one has been published
    // or when a consistent copy could not be taken.
    [[nodiscard]] bool read(Snapshot& out) const noexcept;
    [[nodiscard]] std::size_t window_frames() const noexcept { return window_frames_; }
    // Windows published; the same figure a reader sees in Snapshot::sequence.
    [[nodiscard]] std::uint64_t sequence() const noexcept { return published_sequence_.load(std::memory_order_relaxed) / 2; }

private:
    void publish() noexcept;

    std::size_t window_frames_{kDefaultWindowFrames};
    // The open window, writer-private.
    Snapshot open_{};
    // The published window and its seqlock word: odd while the writer is
    // copying, and twice the number of windows published otherwise.
    Snapshot published_{};
    std::atomic<std::uint64_t> published_sequence_{0};
};

// 20 log10 of an amplitude in dBFS, floored so silence prints a number.
[[nodiscard]] inline double amplitude_to_dbfs(const double amplitude, const double floor_db = -144.0) noexcept {
    if (!(amplitude > 0.0)) {
        return floor_db;
    }
    return std::max(floor_db, 20.0 * std::log10(amplitude));
}

// The per-sample converters, inline: the audio loops call them once per
// sample, and a call across translation units costs more than the work.

[[nodiscard]] inline std::int32_t unpack_s24le(const std::uint8_t* const source) noexcept {
    std::uint32_t value = static_cast<std::uint32_t>(source[0]) |
                          (static_cast<std::uint32_t>(source[1]) << 8U) |
                          (static_cast<std::uint32_t>(source[2]) << 16U);
    if ((value & 0x00800000U) != 0U) {
        value |= 0xFF000000U;
    }
    return static_cast<std::int32_t>(value);
}

inline void pack_s24le(const std::int32_t sample, std::uint8_t* const destination) noexcept {
    const std::int32_t clipped = std::clamp(sample, -8388608, 8388607);
    const auto value = static_cast<std::uint32_t>(clipped);
    destination[0] = static_cast<std::uint8_t>(value & 0xFFU);
    destination[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    destination[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
}

[[nodiscard]] inline float s24_to_float(const std::uint8_t* const source) noexcept {
    return static_cast<float>(unpack_s24le(source)) / 8388608.0F;
}

// The float rounded to nearest and saturated to a signed 24-bit integer, in
// [-8388608, 8388607]: what float_to_s24 packs. Both converters clamp in the
// integer domain, after rounding. The previous form clamped the float to
// nextafter(1.0, 0) and rounded afterwards, and that rounds back up to
// exactly +full scale: 8388607.5 -> 8388608 for S24 and 2147483647.9999998 ->
// 2147483648 for S32. pack_s24le clamps its integer so the USB side survived,
// but the S32 cast wrapped to -2147483648, so every positive intersample
// overshoot the Farrow interpolator produced on hot material left the bridge
// as a negative full-scale sample on the AES67 wire. Measured 2026-09-02:
// audible crackle on 0 dBFS masters, gone at -3 dB. The clamp to [-2, 2]
// before rounding keeps lrint in range (and a NaN where lrint puts it).
[[nodiscard]] inline std::int32_t float_to_s24_value(const float sample) noexcept {
    const double scaled = std::clamp(static_cast<double>(sample), -2.0, 2.0) * 8388608.0;
    const auto rounded = static_cast<std::int32_t>(std::lrint(scaled));
    return std::clamp(rounded, -8388608, 8388607);
}

inline void float_to_s24(const float sample, std::uint8_t* const destination) noexcept {
    pack_s24le(float_to_s24_value(sample), destination);
}

// float_to_s24's 24 bits in the top of an S32, low byte zero: the owner's
// wire form. The same value as packing with float_to_s24 and unpacking the
// three bytes shifted up by 8, without the byte round trip or the second clamp.
[[nodiscard]] inline std::int32_t float_to_s32_top24(const float sample) noexcept {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(float_to_s24_value(sample)) << 8U);
}

// Exact: sample * 2^-31 rounded once to float. Converting to float first and
// scaling by a power of two (exact, no underflow in this range) rounds the
// same value once, the same way, as dividing in double and narrowing.
[[nodiscard]] inline float s32_to_float(const std::int32_t sample) noexcept {
    return static_cast<float>(sample) * 0x1p-31F;
}

[[nodiscard]] std::int32_t float_to_s32(float sample) noexcept;
// True when float_to_s24 / float_to_s32 will clamp this sample.
[[nodiscard]] bool exceeds_full_scale(float sample) noexcept;

} // namespace usb16x16
