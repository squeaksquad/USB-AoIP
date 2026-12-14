// usb16x16-dante-owner: the long-lived owner of the Inferno (Dante) device.
// Design and the measurements behind every rule here: ../OWNER_DESIGN.md and
// ../RESULTS.md.
//
// The network half opens the Inferno PCMs once, keeps the playback pointer a
// lead ahead of the Dante clock, takes everything the capture delivers, and
// never calls prepare, drop or start again until it exits. The USB half joins
// the gadget's two PCMs to it whenever a host is streaming, each direction on
// its own, and goes away again without the network half doing anything but
// sending silence. With --no-usb only the network half runs.
//
// The three rules the network half exists to keep:
//   1. No prepare after start. A stall is absorbed by forwarding the
//      application pointers (needs the plugin built from patches/0001 with
//      XRUN_REPORT "0"; the stock plugin reports the underrun and the only way
//      out of that is the prepare that costs six seconds of audio).
//   2. Nothing but the lead holds audio. The transmit thread sends whatever the
//      buffer holds at the clock, written or not, so the buffer is cleared
//      behind the clock (less a guard) on every wake.
//   3. Every thread exists before the loop starts, and the Inferno device is
//      opened before the loop thread turns real-time, so the plugin's control
//      threads do not inherit that.
//
// With --dsp-preset the outgoing direction (gadget capture to Dante) passes
// through the bridge core's DspStage on its way to the Inferno buffer
// (dsp_path.hpp). Without it no sample is converted and the path is the
// integer copy it always was. With --dsp-live-file as well, a thread made
// before the device is opened (rule 3) follows that file and publishes each
// same-shape artifact written to it into the running stage (dsp_live.hpp).
// With --meter-file, three level meters (what the host sent, what goes to
// Dante, what Dante returned) are published to that file by another such
// thread (meter_tap.hpp); with or without a preset. With a preset that has a
// monitor section a fourth tap, monitor-in, reads the stage's output before
// the monitor gains (pre-fader).
//
// The monitor block (phase 3; docs/web/MONITOR-FILES.md, monitor_ctl.hpp): a
// thread made before the device is opened (rule 3), never real-time, polls
// every 10 ms the state file the web service writes (--monitor-state, default
// /run/usb-aoip-monitor/state) and the limits root's applier writes
// (--monitor-limits, default /var/lib/usb16x16-apply/monitor-limits), and at
// its first poll, when there is no valid state file, applies the start rule
// with the remembered copy (--monitor-saved, default
// /var/lib/usb-aoip-monitor/state). It publishes per-output gains to the
// MonitorGains after the stage, asks the stage for each set's fold-down, and
// writes what is in force to --monitor-status (default
// /run/usb16x16-dante/monitor.status) whenever that changes. The defaults are
// compiled in so the start wrapper need not change. It runs with or without a
// preset: without a monitor section it writes one idle status and nothing
// else. With --no-monitor there is no thread and no status file, and the
// gains are never published (a monitor-section preset then plays at unity).
// No block with a monitor-section preset goes out before its targets: the
// first poll is made, and published, before the loop starts, and every prime
// takes the published targets and starts the gains from silence
// (OutDsp::prime_monitor), 10 ms up to them.
//
// --rate (default 48000) is the one rate the owner runs at, both PCMs and the
// DSP preset alike (SAMPLE_RATE_DESIGN.md, step 3): a preset compiled for
// another rate is refused at start, and the gadget is not joined while the
// host's rate controls name another rate (rate_check.hpp). Queue depths and
// periods stay in frames, so their length in time follows the rate.
//
// With --gap-trace US (diagnostic, off by default) every wake that comes US
// microseconds or more after the one before is printed at once as a LOOPGAP
// line: how much of the gap was spent waiting, how much in each stage of the
// wake before it, the CPU either side, and the thread's context switches and
// page faults over the gap. It costs the loop two system calls a wake.
//
// With --event-trace (diagnostic, off by default) the telemetry thread prints
// an EVENT line within 100 ms of any change to the counters that move frames
// by a step (re-primes, primes, overflow and idle discards, resyncs, faults),
// and a SERVO line once a second with both pitches and mean depths. Both carry
// the wall clock (CLOCK_REALTIME) as well as t, to align them with what the
// Mac's `bitexact` records. Nothing is added to the loop.
//
// With --seq-check N (diagnostic, off by default) the loop checks channels 1..N
// against the Mac's `bitexact` sequence where the owner sees them: as the gadget
// delivers them (point out) and as Inferno delivers them (point back), and the
// telemetry thread prints a SEQ line, with the wall clock, for each lost lock:
// frames dropped, repeated, or other (seq_check.hpp). It says on which side of
// the owner a slip the Mac sees was made.
//
// With --chan-holes N (diagnostic, off by default) the loop watches channels
// 1..N of the host's return (the 16 channels the selector picked, as Inferno delivered them) for runs of 16 to 4800 zero frames that end in
// signal, on any subset of channels (back_holes counts only all-sixteen runs),
// and the telemetry thread prints a CHANHOLE line, with the wall clock, for each
// (chan_holes.hpp). It is the trigger for the 96 kHz catch (RATE96_PLAN.md):
// it works with a preset running, where the SEQ check cannot.
// With --chan-holes-out N (diagnostic, 2026-12-12, off by default and separate
// from --chan-holes) the same check runs on channels 1..N of the outgoing
// direction as read_gadget delivers it, before the stage and Inferno, with its
// own trace and cursor; its lines are CHANHOLE ... point=out, numbered on their
// own. Its frame count restarts at each host session (the first block after
// idle) and includes the block a prime discards. history/experiments/usb32/
// chanhole-match.py pairs them with the point=back lines offline.
//
// With --open-phase (diagnostic, off by default) the loop counts, from the
// start of each stream, the frames the host has sent (gadget capture) and the
// frames it has taken (gadget playback), and once both directions have flowed
// for two seconds it averages their difference over a second, every ten
// seconds; the telemetry thread prints each as an OPENPHASE line with the wall clock. If the
// host numbers its samples from the first frame of each stream, the round
// trip it measures is this difference plus the owner's own path, so the line
// says whether the level drawn at each host open can be seen from the Pi.
// Nothing is changed in the audio path.
//
// With --prime-drop D (experiment, off by default) the outgoing prime drops a
// constant D of the host's first block's oldest frames and commits the rest at
// the Inferno pointer where it stands, instead of landing the block's newest
// frame exactly --tx-lead ahead of the clock. Without it the prime drops
// (depth found - lead + block) frames, which varies with the Dante clock's phase
// against the loop's idle grid, and every frame dropped comes off the round
// trip the host counts: share = 466 - depth found over 18 opens (the host-driver
// spike, SPIKE_PLAN.md, "Phase B, step 3"). With it the host frame to Dante
// position offset is the same at every prime, so the round trip is too. The
// servo then takes the depth to --tx-lead without changing that offset. A prime
// that would leave less than one block plus the transmit read-ahead and the
// resync margin skips silence as before and counts as unanchored.
//
// With --capture-drain (experiment, off by default) the outgoing direction,
// when it goes idle because the host stopped sending, stops the gadget capture
// PCM and starts it again, so the next host session starts from an empty ring
// at a period boundary. u_audio reports capture frames to ALSA only at period
// boundaries and the loop reads with snd_pcm_avail_update, so the host's last
// frames short of a period stayed hidden and were read as the first frames of
// the next host session, which then counted them as its own: 0 to 42 frames,
// different at every open (the kernel's Playback Start Offset control,
// SPIKE_PLAN.md, "Phase C results"). Discarding them alone (snd_pcm_forward,
// candidate e676ed97) left the ring part way into a period, and the owner's
// share moved by that much; the restart puts u_audio's ring position back to 0
// (uac_pcm_trigger). tx_drained is what was left, as snd_pcm_avail saw it.
//
// With --tie-pitch (experiment, off by default) one PitchPi drives both of the
// gadget's pitch controls, so Capture Pitch and Playback Pitch are always the
// same integer. Two servos with their own targets move the sum of the two
// depths whenever they disagree, and every frame the sum gains comes out of
// the host's output buffer; tied, the sum stays where the primes left it and
// the loop steers the difference (servo.hpp, tied_error). Both controls hold
// the one value while either direction flows and go to nominal only when
// neither does. Each depth rests at its target plus half of (sum - target
// sum). docs/design/dante/TIED_PITCH_DESIGN.md.
//
// With --starve-floor N (experiment, off by default) a flowing host that sends
// nothing on a wake counts as stopped only when the Inferno playback depth is
// under N frames, not under one gadget period plus the resync margin. At 96
// kHz the depth before a commit is about 70 after an ordinary prime against
// 96 + 16 = 112, so one block a little late went idle and the open primed a
// second time at a depth nobody chose (handoff, FOUND 2026-12-11 22:05-22:20
// UTC: the host's two-microframe stall 1 s into each open, the block 233 us
// after the empty wake). At N or over the direction stays in flow, the wake
// counts toward kIdleWakes as before, and the next wait for the gadget capture
// ends when the Dante clock has brought the depth down to N (at least 50 us,
// at most the 1 ms tick; starve.hpp), so a late block is committed as usual
// and a stopped host is still caught before the transmit thread's read-ahead
// runs out. Under N it is today's path (idle, the capture drain). Only that
// one wait is shortened; every other wait is the tick. With --starve-wait38
// (experiment, off by default; only at 96 kHz with --starve-floor 41) the stop
// test is the same but that wait is aimed at a depth of 38, with no 50 us
// minimum (starve.hpp, starve_decide_wait38).
//
// With --impulse-trace (diagnostic, off by default) the loop finds impulse
// onsets on channel 1 (above a quarter of half scale, as the host-driver
// spike sends them) in both directions: each one the host sends, with its
// host frame index k and the Inferno playback position p it was committed
// at, and each one Dante returns, with its Inferno capture position q and
// the index w it was written at in the gadget queue. The telemetry thread
// prints the latest pair once a second as an IMPULSE line: q - p is the far
// loop in Inferno positions, w - k the owner's own share of the round trip
// the host measures (the rest is the gadget's, constant if the host numbers
// its IN frames from the first). Nothing is changed in the audio path.
//
// With --flow-trace (diagnostic, off by default) the loop notes, for each
// direction, the moments its frames did not arrive as usual, and the
// telemetry thread prints each as a FLOWTRACE line within 100 ms, with t on
// the EVENT lines' clock and the wall clock. Out (gadget capture to Dante),
// from the first block of a session until it goes idle: every state change
// (armed, prime, a re-prime and why, idle and why: starved, idle_wakes, a
// fault or a detach), and every block whose size is not the gadget's period
// or that came more than 1.5 or less than 0.5 periods after the last. Back
// (Dante to gadget playback), while primed: the return starting and stopping
// to flow (idle wakes, slack limit, fault, detach), and every pull by the host
// more than 1.5 or less than 0.5 periods after the last, or larger than 1.5
// periods. It was written for the 32-channel / 96 kHz fault of 2026-12-11,
// where the host's outgoing stream breaks 1 to 3 s into each open. The loop
// only stores into two fixed rings; without the option it takes one branch.
//
// The Control Room's Dante sources (milestone A5; net_mix.hpp, MONITOR-FILES.md
// version 2). The Inferno capture is always taken into the owner, host or no
// host, metered (dante-capture) and, with a preset whose monitor section has a
// source on the Dante side, written into a ring by the playback position it is
// to be played at (NetSourceRing, calibrated once on the first wake that
// captures anything). While the monitor control says a Dante source is
// audible (net_sources_active) the outgoing direction renders from that ring:
// with the host idle, the silence that keeps the lead up becomes the stage's
// output with the USB side silent; with the host streaming, each block is the
// stage's output of the host's block and the ring's frames for the same
// positions, and a prime keeps the stage running (no reset, the USB side
// fading in over 10 ms) so the Dante side does not dip when the computer
// starts. With no Dante source active every path is exactly what it was. The
// return to the host never passes through any of this. --dante-rx-channels and
// --dante-tx-channels (default 16, up to 32) are the Inferno PCMs' widths: the
// host's return is 16 of the receive channels, and a transmit side wider
// than 16 carries the stage's 16 and silence above them.
//
// The host's return selector (Milestone D2, usb_return.hpp): which receive
// channel each of the 16 USB capture channels carries. A thread made before
// the device is opened (rule 3), never real-time, polls --usb-return-file
// (default /var/lib/usb16x16-apply/usb-return, written by root's applier)
// every 50 ms and writes what is in force to --usb-return-status (default
// /run/usb16x16-dante/usb-return.status). A missing file is receive channels
// 1-16, as before; with that map and a 16-wide capture the return is passed in
// place, exactly the path it always was. Otherwise the loop gathers the 16
// channels after the print strips and the dante-capture tap, so a printed
// channel reaches the computer printed. --no-usb-return: no thread, no status,
// receive channels 1-16.
//
// --usb-channels 32 (default 16): a 32 x 32 gadget, "pass-through". The
// processor stays 16 wide. USB capture channels 1-16 are the programme exactly
// as at 16 (stage, monitor, meters, sources, prime, prime drop, capture drain,
// idle phase). USB 17-32 bypass the stage and the monitor entirely and are 16
// "direct" sources for the Dante TX map (dante_tx.hpp, sources 17-32): they are
// NOT delay-compensated against the processed 16 (the stage's delays and
// filters are not applied to them), and they are silence whenever the
// outgoing direction is not committing a host block (idle, the silence or ring
// render a prime skips over, and a Dante-source render with the host idle);
// the frames a prime drops are dropped from both. The return is 32 USB
// channels (usb_return.hpp, Map::high for USB 17-32). The diagnostics stay on
// the first 16 channels of each direction: --seq-check, --chan-holes,
// --impulse-trace (channel 1), the out/back peaks and the out_holes /
// back_holes counters. The usb-capture meter tap stays 16 wide (the
// programme); dante-playback shows the direct sources where the map sends
// them. At 16 nothing here changes: the same command line, log lines, files.
//
// Build on the Pi (the bridge core is the one source file DspStage lives in):
//   g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I ../../phase4-bridge/include
//       -o usb16x16-dante-owner main.cpp ../../phase4-bridge/src/bridge_core.cpp -lasound -lpthread
// (one line)
// (the headers beside it; servo_test.cpp, dsp_path_test.cpp, dsp_live_test.cpp,
// meter_tap_test.cpp, monitor_ctl_test.cpp, net_mix_test.cpp, rate_check_test.cpp, chan_holes_test.cpp,
// starve_test.cpp and usb_return_test.cpp are their
// tests and build anywhere; monitor_sim.cpp runs the monitor control and the stage without ALSA)

#include <alsa/asoundlib.h>

#include "atomic_file.hpp"
#include "dsp_live.hpp"
#include "dsp_path.hpp"
#include "meter_tap.hpp"
#include "monitor_ctl.hpp"
#include "net_mix.hpp"
#include "chan_holes.hpp"
#include "usb_return.hpp"
#include "dante_tx.hpp"
#include "rate_check.hpp"
#include "seq_check.hpp"
#include "servo.hpp"
#include "starve.hpp"
#include "prime_anchor.hpp"
#include "prime_pair.hpp"
#include "prime_return.hpp"

#include <dirent.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>

namespace {

constexpr unsigned kChannels = 16;
constexpr unsigned kMaxUsbChannels = 32;           // --usb-channels: 16 or 32
constexpr std::int64_t kTickNs = 1000000;          // the loop's grid while no gadget drives it
constexpr snd_pcm_uframes_t kResyncMargin = 16;    // the clock moves 4 to 5 frames during a forward (RESULTS.md)
constexpr std::int64_t kPacketFrames = 32;         // the transmit thread reads this far ahead of the clock
constexpr std::size_t kScratchFrames = 1024;
static_assert(kScratchFrames <= usb16x16::StripBank::kMaxBlockFrames,
              "kScratchFrames must not exceed StripBank::kMaxBlockFrames");
constexpr unsigned kIdleWakes = 100;               // wakes without movement before a direction counts as stopped

// --idle-phase: the first tick after `now` of the grid that passes through `anchor + phase` every
// kTickNs. `anchor` is the wake the host's last block arrived on, so the grid keeps that block's
// phase however long the wakes since then spent working. (Without the option the grid starts one
// tick after the last timed-out wait, which began when that wake's work ended: with a preset the
// stage's time, about 50 us at 96 kHz, is in it, and the next host session's prime is found that
// much nearer the lead; handoff, FOUND 2026-11-20.)
constexpr std::int64_t idle_grid_next(std::int64_t anchor, std::int64_t phase, std::int64_t now) noexcept {
    const std::int64_t base = anchor + phase;
    if (now < base) return base;
    return base + ((now - base) / kTickNs + 1) * kTickNs;
}
static_assert(idle_grid_next(0, 40000, 0) == 40000);
static_assert(idle_grid_next(0, 40000, 39999) == 40000);
static_assert(idle_grid_next(0, 40000, 40000) == 1040000);
static_assert(idle_grid_next(0, 40000, 2100000) == 3040000);
static_assert(idle_grid_next(5000000, 0, 5999999) == 6000000);
static_assert(idle_grid_next(5000000, 0, 6000000) == 7000000);
constexpr unsigned kFaultHoldoffWakes = 50;        // after a gadget PCM error, leave that direction alone this long
constexpr std::int64_t kHostRateChanged = -ERANGE; // the detach code when the host's rate moved under an open gadget
constexpr int kNominalPitch = 1000000;
// How often the steward reads the host's rate while the loop owns the gadget. A
// Mac-side change does not close the gadget PCM, and until it is seen the USB
// half re-primes at the wrong rate: about 57 times at 1 s (2026-10-28). One
// control open and two reads on the steward thread, never the loop's.
constexpr std::int64_t kOpenRateCheckNs = 100000000;

std::atomic<bool> stop_requested{false};
// Set by main once the loop has returned: only then may the steward close what the loop was using.
std::atomic<bool> loop_finished{false};
void on_signal(int) { stop_requested.store(true, std::memory_order_relaxed); }

std::int64_t now_ns() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

struct Options {
    std::string pcm{"inferno"};
    // The rate both PCMs are opened at and the DSP preset must be compiled for.
    unsigned rate{usb16x16::owner::kDefaultRate};
    snd_pcm_uframes_t period{64};
    snd_pcm_uframes_t buffer{1024};
    snd_pcm_uframes_t tx_lead{128};
    snd_pcm_uframes_t guard{256};
    int priority{79};
    unsigned seconds{0};
    unsigned log_every{10};
    bool no_usb{false};
    std::string usb{"hw:CARD=UAC2Gadget,DEV=0"};
    snd_pcm_uframes_t usb_period{48};
    snd_pcm_uframes_t usb_buffer{480};
    // The gadget's width each way: 16, or 32 with USB 17-32 passed through (pass-through).
    unsigned usb_channels{kChannels};
    snd_pcm_uframes_t rx_queue{144};
    snd_pcm_uframes_t rx_slack{96};
    double kp{0.5};
    double ki{0.003};
    double seed_ppm{0.0};
    bool seed_given{false};
    std::string ppm_file;
    // Coefficient artifact from `usb16x16-dsp-compile --bridge`. Empty means no
    // DSP stage at all: the outgoing direction stays an integer copy.
    std::string dsp_preset;
    // A file polled every 50 ms for a same-shape artifact to publish into the
    // running stage. Empty means the stage's numbers never change. Needs --dsp-preset.
    std::string dsp_live_file;
    std::string dsp_live_status;
    // Level meter snapshot file. Empty means no tap: nothing is converted or measured for it.
    std::string meter_file;
    // The monitor block's files (docs/web/MONITOR-FILES.md). Compiled-in defaults, so the
    // installed start wrapper does not change; --no-monitor turns the whole block off.
    std::string monitor_state{"/run/usb-aoip-monitor/state"};
    std::string monitor_saved{"/var/lib/usb-aoip-monitor/state"};
    std::string monitor_limits{"/var/lib/usb16x16-apply/monitor-limits"};
    std::string monitor_status{"/run/usb16x16-dante/monitor.status"};
    bool no_monitor{false};
    // The host's return selector (usb_return.hpp). Compiled-in defaults, as the monitor's.
    std::string usb_return_file{"/var/lib/usb16x16-apply/usb-return"};
    std::string usb_return_status{"/run/usb16x16-dante/usb-return.status"};
    bool no_usb_return{false};
    // Dante transmit channel map (dante_tx.hpp). Compiled-in defaults, as the return's.
    std::string dante_tx_file{"/var/lib/usb16x16-apply/dante-tx"};
    std::string dante_tx_status{"/run/usb16x16-dante/dante-tx.status"};
    bool no_dante_tx{false};
    // The Inferno PCMs' widths (1..32; 16 is every installed config).
    unsigned dante_rx_channels{16};
    unsigned dante_tx_channels{16};
    // Where a host at another rate is turned into a request for the arbiter
    // (usb16x16-apply --rate-request). Empty: the refusal is only logged.
    std::string rate_request_file;
    // Test only: the loop sleeps once for stall_ms at stall_at seconds, to
    // exercise the paths a stall takes (resync, gadget overrun, re-prime).
    unsigned stall_at{0};
    unsigned stall_ms{0};
    // Diagnostic: report every wake this many microseconds or more after the last. 0 is off.
    unsigned gap_trace_us{0};
    // Diagnostic: EVENT and SERVO lines with the wall clock (telemetry thread only).
    bool event_trace{false};
    // Diagnostic: check channels 1..seq_check against `bitexact`'s sequence at both points. 0 is off.
    unsigned seq_check{0};
    // Diagnostic: CHANHOLE lines for zero runs on channels 1..chan_holes of the return. 0 is off.
    unsigned chan_holes{0};
    // Diagnostic: CHANHOLE point=out lines for zero runs on channels 1..N as the gadget delivers them. 0 is off.
    unsigned chan_holes_out{0};
    // Diagnostic: an OPENPHASE line per host session (frames taken minus frames sent).
    bool open_phase{false};
    // Diagnostic: IMPULSE lines (channel 1 onsets both ways, with positions and indices).
    bool impulse_trace{false};
    // Diagnostic: FLOWTRACE lines (state changes and irregular blocks and pulls, both ways).
    bool flow_trace{false};
    // Experiment: frames of the first block the outgoing prime drops, constant. -1 is off.
    long prime_drop{-1};
    // Experiment: restart the gadget capture PCM when the outgoing direction goes idle.
    bool capture_drain{false};
    // Experiment (2026-11-20): the idle grid's phase after the host's last block, microseconds. -1 is off.
    long idle_phase_us{-1};
    // Experiment (2026-12-11): one PitchPi on both pitch controls (TIED_PITCH_DESIGN.md).
    bool tie_pitch{false};
    // Experiment (2026-12-11): an empty wake is starved only under this Inferno depth (starve.hpp). 0 is off.
    long starve_floor{0};
    // Experiment (2026-12-12): with --starve-floor 41 at 96 kHz, aim the ride-through wait at 38 (starve.hpp).
    bool starve_wait38{false};
    // Experiment (2026-12-12): defer a prime taken on a close pair once (prime_pair.hpp).
    bool prime_pair{false};
    bool prime_return{false};
    // Experiment (2026-12-12): the return's start and the outgoing prime each land on their own figure (prime_anchor.hpp).
    bool prime_anchor{false};
    bool wait_tx_summary{false};
    // Touch this many kilobytes of the loop thread's stack before it turns real-time, so the
    // loop never grows its stack (a page fault that can sleep). Experiment of 2026-10-13; on by
    // default (64 KiB) since 2026-12-10, the optimization plan's phase 4. 0 is off.
    unsigned stack_prefault_kb{64};
    bool mlock{true};
    bool realtime{true};
};

[[noreturn]] void usage(const char* message = nullptr) {
    if (message != nullptr) {
        std::fprintf(stderr, "%s\n", message);
    }
    std::fputs("usb16x16-dante-owner [--no-usb] [--pcm inferno] [--rate 48000] [--period 64] [--buffer 1024] [--tx-lead 128]\n"
               "                     [--guard 256] [--priority 79] [--seconds 0] [--log-every 10]\n"
               "                     [--usb hw:CARD=UAC2Gadget,DEV=0] [--usb-period 48] [--usb-buffer 480] [--usb-channels 16]\n"
               "                     [--rx-queue 144] [--rx-slack 96] [--kp 0.5] [--ki 0.003] [--seed-ppm 0]\n"
               "                     [--ppm-file PATH] [--dsp-preset FILE]\n"
               "                     [--dsp-live-file PATH] [--dsp-live-status PATH]\n"
               "                     [--meter-file PATH] [--rate-request-file PATH] [--stall-at SECONDS --stall-ms MS]\n"
               "                     [--monitor-state PATH] [--monitor-saved PATH] [--monitor-limits PATH]\n"
               "                     [--monitor-status PATH] [--no-monitor]\n"
               "                     [--usb-return-file PATH] [--usb-return-status PATH] [--no-usb-return]\n"
               "                     [--dante-tx-file PATH] [--dante-tx-status PATH] [--no-dante-tx]\n"
               "                     [--dante-rx-channels 16] [--dante-tx-channels 16]\n"
               "                     [--gap-trace MICROSECONDS] [--event-trace] [--seq-check N] [--chan-holes N] [--chan-holes-out N] [--open-phase] [--impulse-trace] [--prime-drop D]\n"
               "                     [--flow-trace] [--capture-drain] [--tie-pitch] [--starve-floor FRAMES] [--starve-wait38]\n"
               "                     [--stack-prefault KILOBYTES]\n"
               "                     [--no-mlock] [--no-rt]\n"
               "  --no-usb    network half only: silence out, capture discarded, the gadget never opened\n"
               "  --usb-channels  the gadget's width each way, 16 (default) or 32; at 32 USB 1-16 are the\n"
               "              programme as at 16, USB 17-32 go to the Dante TX map as sources 17-32 past the\n"
               "              DSP stage and the monitor (not delay-compensated), and the return is 32 wide\n"
               "  --rate      the sample rate of both halves and of the DSP preset (a Dante rate; default\n"
               "              48000); the gadget is not joined while the host runs at another\n"
               "  --tx-lead   Inferno playback depth held after each gadget block (and the silent lead)\n"
               "  --rx-queue  gadget playback queue held after each write\n"
               "  --rx-slack  how far over --rx-queue the queue may go before incoming frames are dropped\n"
               "  --seed-ppm  the host's clock against Dante's, to start both servos from (0: learn it)\n"
               "  --ppm-file  where the learned offset is kept between runs; read at start unless\n"
               "              --seed-ppm is given, rewritten once a minute and at exit\n"
               "  --dsp-preset  DSP coefficients on the outgoing direction, gadget to Dante (default: no DSP)\n"
               "  --dsp-live-file    poll PATH (50 ms) for a same-shape artifact and publish its numbers\n"
               "                     into the running stage; needs --dsp-preset\n"
               "  --dsp-live-status  where the outcome of each live file is written (default: the\n"
               "                     live file with .status appended)\n"
               "  --rate-request-file  when the host runs at another rate, ask the arbiter for it by writing\n"
               "                     one line to PATH (by rename); without it the refusal is only logged\n"
               "  --meter-file       publish per-channel levels (usb-capture, dante-playback, dante-capture)\n"
               "                     to PATH, about twenty times a second while audio moves\n"
               "  --monitor-state    the monitor state the web service writes (default /run/usb-aoip-monitor/state)\n"
               "  --monitor-saved    its remembered copy, read for the start rule at the first poll\n"
               "                     (default /var/lib/usb-aoip-monitor/state)\n"
               "  --monitor-limits   root's monitor limits (default /var/lib/usb16x16-apply/monitor-limits)\n"
               "  --monitor-status   where what the monitor has in force is written\n"
               "                     (default /run/usb16x16-dante/monitor.status)\n"
               "  --no-monitor       no monitor thread, no status file, monitor gains never published\n"
               "  --usb-return-file  which receive channel each USB capture channel carries\n"
               "                     (default /var/lib/usb16x16-apply/usb-return; missing: channels 1-16,\n"
               "                     1-32 at --usb-channels 32; USB_RETURN v=1 or v=2)\n"
               "  --usb-return-status  where the selector in force is written\n"
               "                     (default /run/usb16x16-dante/usb-return.status)\n"
               "  --no-usb-return    no selector thread or status: the return is receive channels 1-16\n"
               "  --dante-tx-file    which transmit channel carries each of the 16 outputs (and, at\n"
               "                     --usb-channels 32, USB 17-32 as sources 17-32; DANTE_TX v=1 or v=2)\n"
               "                     (default /var/lib/usb16x16-apply/dante-tx; missing: channels 1-16)\n"
               "  --dante-tx-status  where the Dante TX map in force is written\n"
               "                     (default /run/usb16x16-dante/dante-tx.status)\n"
               "  --no-dante-tx      no Dante TX map thread or status: outputs go to transmit channels 1-16\n"
               "  --dante-rx-channels, --dante-tx-channels   the Inferno capture and playback widths (1 to 32,\n"
               "                     default 16, as the Inferno config has them); the host's return is the 16\n"
               "                     receive channels the selector names, and the Dante TX map places the\n"
               "                     16 outputs across the transmit channels (unmapped slots carry silence)\n"
               "  --guard     frames behind the clock that are not cleared yet\n"
               "  --seconds   stop after this long; 0 runs until a signal\n"
               "  --stall-at, --stall-ms   test only: stall the loop once, MS long, SECONDS after it starts\n"
               "  --gap-trace   diagnostic: print a LOOPGAP line for every wake this late or later\n"
               "  --event-trace diagnostic: an EVENT line at each step counter change, a SERVO line a second\n"
               "  --seq-check   diagnostic: check channels 1..N against bitexact's sequence, gadget and Inferno side\n"
               "                (N at most 16: the first 16 channels of each direction, at --usb-channels 32 too)\n"
               "  --chan-holes  diagnostic: a CHANHOLE line for each 16+ frame zero run on channels 1..N of the return\n"
               "                (N at most 16, as --seq-check)\n"
               "  --chan-holes-out  diagnostic: the same, point=out, on channels 1..N as the gadget delivers them\n"
               "                (before the stage and Inferno; N at most 16; independent of --chan-holes)\n"
               "  --open-phase  diagnostic: an OPENPHASE line per host session, frames taken minus frames sent\n"
               "  --impulse-trace  diagnostic: IMPULSE lines, channel 1 onsets both ways with positions and indices\n"
               "  --flow-trace  diagnostic: FLOWTRACE lines, each direction's state changes and irregular blocks\n"
               "                and pulls, with the time since the prime and the depths\n"
               "  --prime-drop  experiment: the outgoing prime drops this many of the first block's frames, always\n"
               "  --capture-drain  experiment: restart the gadget capture PCM when the host stops sending\n"
               "  --idle-phase  experiment: the idle grid ticks this many microseconds (0..999) after the phase the\n"
               "                host's blocks last arrived on, whatever the wakes in between spent working\n"
               "  --tie-pitch   experiment: one servo drives Capture Pitch and Playback Pitch to the same value,\n"
               "                so the sum of the two depths stays where the primes left it\n"
               "  --starve-floor  experiment: a host that sends nothing counts as stopped only under this Inferno\n"
               "                depth (32..1024 frames; 0 or absent: under one gadget period + 16); over it the next\n"
               "                wait ends when the clock brings the depth down to it\n"
               "  --starve-wait38  experiment: with --starve-floor 41 at --rate 96000 only, that wait ends when the\n"
               "                clock brings the depth down to 38 (no 50 us minimum); the stop test stays under 41\n"
               "  --prime-return  experiment: align the outgoing prime to USB return frames (32 channels, 88.2 kHz direct)\n"
               "  --wait-tx-summary  wait up to 250 ms after playback drop for the Inferno TX thread to exit\n"
               "  --prime-pair  experiment: a prime on the second block of a close pair (depth within 8 of the\n"
               "                lead, the return queue high) is deferred once to the next block; only at --rate 96000\n"
               "                --usb-period 96 --prime-drop 96 --tx-lead 256 --rx-queue 192 --capture-drain --tie-pitch\n"
               "  --prime-anchor  experiment: the return's first flowing wake writes only what the host pulled, and the\n"
               "                outgoing prime lands at the lead whatever --prime-drop says; needs --capture-drain\n"
               "  --stack-prefault   touch this much of the loop's stack (KiB) before it turns real-time;\n"
               "                     default 64, 0 is off\n"
               "  --no-mlock, --no-rt   for an unprivileged trial only\n",
               stderr);
    std::exit(2);
}

unsigned long parse_number(const char* text, const char* name) {
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        usage((std::string("bad value for ") + name).c_str());
    }
    return value;
}

Options parse_options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a(argv[i]);
        if (a == "--no-usb") { o.no_usb = true; continue; }
        if (a == "--no-mlock") { o.mlock = false; continue; }
        if (a == "--no-rt") { o.realtime = false; continue; }
        if (a == "--event-trace") { o.event_trace = true; continue; }
        if (a == "--open-phase") { o.open_phase = true; continue; }
        if (a == "--impulse-trace") { o.impulse_trace = true; continue; }
        if (a == "--flow-trace") { o.flow_trace = true; continue; }
        if (a == "--capture-drain") { o.capture_drain = true; continue; }
        if (a == "--tie-pitch") { o.tie_pitch = true; continue; }
        if (a == "--prime-return") { o.prime_return = true; continue; }
        if (a == "--wait-tx-summary") { o.wait_tx_summary = true; continue; }
        if (a == "--prime-pair") { o.prime_pair = true; continue; }
        if (a == "--prime-anchor") { o.prime_anchor = true; continue; }
        if (a == "--starve-wait38") { o.starve_wait38 = true; continue; }
        if (a == "--no-monitor") { o.no_monitor = true; continue; }
        if (a == "--no-usb-return") { o.no_usb_return = true; continue; }
        if (a == "--no-dante-tx") { o.no_dante_tx = true; continue; }
        if (a == "--help" || i + 1 >= argc) { usage(); }
        const char* v = argv[++i];
        if (a == "--pcm") o.pcm = v;
        else if (a == "--rate") o.rate = static_cast<unsigned>(parse_number(v, "--rate"));
        else if (a == "--usb") o.usb = v;
        else if (a == "--usb-period") o.usb_period = parse_number(v, "--usb-period");
        else if (a == "--usb-buffer") o.usb_buffer = parse_number(v, "--usb-buffer");
        else if (a == "--usb-channels") o.usb_channels = static_cast<unsigned>(parse_number(v, "--usb-channels"));
        else if (a == "--rx-queue") o.rx_queue = parse_number(v, "--rx-queue");
        else if (a == "--rx-slack") o.rx_slack = parse_number(v, "--rx-slack");
        else if (a == "--kp") o.kp = std::strtod(v, nullptr);
        else if (a == "--ki") o.ki = std::strtod(v, nullptr);
        else if (a == "--seed-ppm") { o.seed_ppm = std::strtod(v, nullptr); o.seed_given = true; }
        else if (a == "--ppm-file") o.ppm_file = v;
        else if (a == "--dsp-preset") o.dsp_preset = v;
        else if (a == "--dsp-live-file") o.dsp_live_file = v;
        else if (a == "--dsp-live-status") o.dsp_live_status = v;
        else if (a == "--meter-file") o.meter_file = v;
        else if (a == "--monitor-state") o.monitor_state = v;
        else if (a == "--monitor-saved") o.monitor_saved = v;
        else if (a == "--monitor-limits") o.monitor_limits = v;
        else if (a == "--monitor-status") o.monitor_status = v;
        else if (a == "--usb-return-file") o.usb_return_file = v;
        else if (a == "--usb-return-status") o.usb_return_status = v;
        else if (a == "--dante-tx-file") o.dante_tx_file = v;
        else if (a == "--dante-tx-status") o.dante_tx_status = v;
        else if (a == "--rate-request-file") o.rate_request_file = v;
        else if (a == "--dante-rx-channels") o.dante_rx_channels = static_cast<unsigned>(parse_number(v, "--dante-rx-channels"));
        else if (a == "--dante-tx-channels") o.dante_tx_channels = static_cast<unsigned>(parse_number(v, "--dante-tx-channels"));
        else if (a == "--stall-at") o.stall_at = static_cast<unsigned>(parse_number(v, "--stall-at"));
        else if (a == "--stall-ms") o.stall_ms = static_cast<unsigned>(parse_number(v, "--stall-ms"));
        else if (a == "--seq-check") o.seq_check = static_cast<unsigned>(parse_number(v, "--seq-check"));
        else if (a == "--chan-holes") o.chan_holes = static_cast<unsigned>(parse_number(v, "--chan-holes"));
        else if (a == "--chan-holes-out") o.chan_holes_out = static_cast<unsigned>(parse_number(v, "--chan-holes-out"));
        else if (a == "--prime-drop") o.prime_drop = static_cast<long>(parse_number(v, "--prime-drop"));
        else if (a == "--idle-phase") {
            o.idle_phase_us = static_cast<long>(parse_number(v, "--idle-phase"));
            if (o.idle_phase_us > 999) usage();
        }
        else if (a == "--starve-floor") {
            o.starve_floor = static_cast<long>(parse_number(v, "--starve-floor"));
            if (o.starve_floor != 0 && (o.starve_floor < usb16x16::owner::kStarveFloorMin ||
                                        o.starve_floor > usb16x16::owner::kStarveFloorMax)) {
                usage("--starve-floor must be 0 (off) or 32 to 1024");
            }
        }
        else if (a == "--gap-trace") o.gap_trace_us = static_cast<unsigned>(parse_number(v, "--gap-trace"));
        else if (a == "--stack-prefault") o.stack_prefault_kb = static_cast<unsigned>(parse_number(v, "--stack-prefault"));
        else if (a == "--period") o.period = parse_number(v, "--period");
        else if (a == "--buffer") o.buffer = parse_number(v, "--buffer");
        else if (a == "--tx-lead") o.tx_lead = parse_number(v, "--tx-lead");
        else if (a == "--guard") o.guard = parse_number(v, "--guard");
        else if (a == "--priority") o.priority = static_cast<int>(parse_number(v, "--priority"));
        else if (a == "--seconds") o.seconds = static_cast<unsigned>(parse_number(v, "--seconds"));
        else if (a == "--log-every") o.log_every = static_cast<unsigned>(parse_number(v, "--log-every"));
        else usage((std::string("unknown option ") + std::string(a)).c_str());
    }
    if (!usb16x16::owner::is_dante_rate(o.rate)) usage("--rate must be a Dante rate: 44100, 48000, 88200, 96000, 176400 or 192000");
    if (o.usb_period < 16 || o.usb_period > 96) usage("--usb-period must be 16 to 96");
    if (o.usb_channels != kChannels && o.usb_channels != kMaxUsbChannels) usage("--usb-channels must be 16 or 32");
    if (o.rx_queue < 2 * o.usb_period || o.rx_queue + o.rx_slack + o.usb_period > o.usb_buffer || o.usb_buffer > 2048) {
        usage("--rx-queue, --rx-slack and --usb-buffer do not fit");
    }
    if (!(o.kp > 0.0 && o.kp <= 5.0) || !(o.ki >= 0.0 && o.ki <= 1.0) || !(o.seed_ppm >= -250.0 && o.seed_ppm <= 250.0)) {
        usage("--kp, --ki or --seed-ppm out of range");
    }
    if (o.buffer != 1024 && o.buffer != 2048) usage("--buffer must be 1024 or 2048");
    if (o.period != 32 && o.period != 64) usage("--period must be 32 or 64");
    // The transmit thread reads up to one packet (32 frames) ahead of the clock.
    if (o.tx_lead < 48 || o.tx_lead + o.guard + o.period > o.buffer) usage("--tx-lead and --guard do not fit the buffer");
    if (o.priority < 1 || o.priority > 98) usage("--priority must be 1 to 98");
    if (o.log_every < 1) usage("--log-every must be at least 1");
    if ((o.stall_at == 0) != (o.stall_ms == 0) || o.stall_ms > 500) usage("--stall-at and --stall-ms go together; at most 500 ms");
    if (o.stack_prefault_kb > 4096) usage("--stack-prefault is at most 4096");
    if (o.dante_rx_channels < 1 || o.dante_rx_channels > usb16x16::kMaxDanteRx ||
        o.dante_tx_channels < 1 || o.dante_tx_channels > usb16x16::kMaxDanteTx) {
        usage("--dante-rx-channels and --dante-tx-channels must be 1 to 32");
    }
    if (o.starve_wait38 && !usb16x16::owner::starve_wait38_config_ok(o.rate, static_cast<std::int64_t>(o.starve_floor))) {
        usage("--starve-wait38 needs --rate 96000 --starve-floor 41");
    }
    if (o.prime_return && (o.rate != 88200 || o.usb_channels != 32 || o.usb_period != 96 || o.prime_drop != 72 ||
                           o.tx_lead != 256 || o.rx_queue != 192 || o.idle_phase_us != 60 || !o.capture_drain ||
                           !o.tie_pitch || !o.dsp_preset.empty())) {
        usage("--prime-return needs direct 32 USB channels, 88200 Hz, period 96, drop 72, TX lead 256, "
              "RX queue 192, idle phase 60, capture drain and tied pitch");
    }
    if (o.prime_pair && !usb16x16::owner::prime_pair_config_ok(o.rate, static_cast<std::int64_t>(o.usb_period), o.prime_drop,
                                                               static_cast<std::int64_t>(o.tx_lead),
                                                               static_cast<std::int64_t>(o.rx_queue), o.capture_drain,
                                                               o.tie_pitch)) {
        usage("--prime-pair needs --rate 96000 --usb-period 96 --prime-drop 96 --tx-lead 256 --rx-queue 192 "
              "--capture-drain --tie-pitch");
    }
    if (o.prime_anchor && (o.prime_pair || o.prime_return)) usage("--prime-anchor goes with neither --prime-pair nor --prime-return");
    // The landing relies on the prime being taken on a capture wake.
    if (o.prime_anchor && !o.capture_drain) usage("--prime-anchor needs --capture-drain");
    if (o.dsp_preset.empty() && (!o.dsp_live_file.empty() || !o.dsp_live_status.empty())) {
        usage("--dsp-live-file needs --dsp-preset: there is no stage to update");
    }
    if (o.dsp_live_file.empty() && !o.dsp_live_status.empty()) usage("--dsp-live-status needs --dsp-live-file");
    if (o.dsp_live_status.empty() && !o.dsp_live_file.empty()) o.dsp_live_status = o.dsp_live_file + ".status";
    return o;
}

// ---- thread inventory (the probe's THREADS line) -----------------------------------

unsigned thread_inventory(const char* stage, bool print, unsigned* tx_tid = nullptr) {
    DIR* directory = opendir("/proc/self/task");
    if (directory == nullptr) return 0;
    unsigned signature = 0;
    unsigned count = 0;
    char text[4096];
    std::size_t used = 0;
    text[0] = '\0';
    while (dirent* entry = readdir(directory)) {
        if (entry->d_name[0] == '.') continue;
        const unsigned tid = static_cast<unsigned>(std::strtoul(entry->d_name, nullptr, 10));
        signature = signature * 31U + tid;
        ++count;
        if (!print) continue;
        char path[96];
        char name[64] = "?";
        char stat[1024];
        std::snprintf(path, sizeof path, "/proc/self/task/%u/comm", tid);
        if (FILE* f = std::fopen(path, "r")) {
            if (std::fgets(name, sizeof name, f) != nullptr) name[std::strcspn(name, "\n")] = '\0';
            std::fclose(f);
        }
        if (tx_tid && std::strcmp(name, "flows TX") == 0) *tx_tid = tid;
        long priority = -1;
        long policy = -1;
        std::snprintf(path, sizeof path, "/proc/self/task/%u/stat", tid);
        if (FILE* f = std::fopen(path, "r")) {
            if (std::fgets(stat, sizeof stat, f) != nullptr) {
                char* cursor = std::strrchr(stat, ')');   // fields after the name; state is field 3
                int field = 2;
                char* save = nullptr;
                for (char* token = cursor != nullptr ? strtok_r(cursor + 1, " ", &save) : nullptr; token != nullptr;
                     token = strtok_r(nullptr, " ", &save)) {
                    ++field;
                    if (field == 40) priority = std::strtol(token, nullptr, 10);
                    if (field == 41) { policy = std::strtol(token, nullptr, 10); break; }
                }
            }
            std::fclose(f);
        }
        const char* policy_name = policy == 0 ? "OTHER" : policy == 1 ? "FIFO" : policy == 2 ? "RR" : "?";
        if (used < sizeof text - 128) {
            used += static_cast<std::size_t>(
                std::snprintf(text + used, sizeof text - used, " [%u %s %s/%ld]", tid, name, policy_name, priority));
        }
    }
    closedir(directory);
    if (print) {
        std::printf("THREADS stage=%s count=%u%s\n", stage, count, text);
        std::fflush(stdout);
    }
    return signature ^ (count << 24);
}

// Inferno queues StopTransmitter asynchronously. Keep the PCM buffers alive
// until the observed thread exits. Only the plugin's TXORDER line proves
// that the summary was emitted.
const char* wait_for_tx_exit(unsigned tid) {
    if (!tid) return "missing";
    char path[64];
    std::snprintf(path, sizeof path, "/proc/self/task/%u", tid);
    const std::int64_t deadline = now_ns() + 250000000;
    while (access(path, F_OK) == 0) {
        const std::int64_t left = deadline - now_ns();
        if (left <= 0) return "timeout";
        const timespec nap{0, static_cast<long>(std::min<std::int64_t>(left, 1000000))};
        nanosleep(&nap, nullptr);
    }
    return errno == ENOENT ? "exited" : "error";
}

// True once a thread of this process carries the name. The plugin's transmit
// thread is made by its runtime after the opens have returned: under the
// memory lock it appeared after the loop had started (2026-10-09, the hour
// run), so start-up waits for it rather than assume it.
bool wait_for_thread(const char* wanted, int milliseconds) {
    for (int waited = 0; waited <= milliseconds; waited += 10) {
        if (DIR* directory = opendir("/proc/self/task")) {
            bool found = false;
            while (dirent* entry = readdir(directory)) {
                if (entry->d_name[0] == '.') continue;
                char path[96];
                char name[64] = "";
                const unsigned tid = static_cast<unsigned>(std::strtoul(entry->d_name, nullptr, 10));
                std::snprintf(path, sizeof path, "/proc/self/task/%u/comm", tid);
                if (FILE* f = std::fopen(path, "r")) {
                    if (std::fgets(name, sizeof name, f) != nullptr) name[std::strcspn(name, "\n")] = '\0';
                    std::fclose(f);
                }
                if (std::strcmp(name, wanted) == 0) found = true;
            }
            closedir(directory);
            if (found) return true;
        }
        timespec nap{0, 10000000};
        nanosleep(&nap, nullptr);
    }
    return false;
}

// ---- what the loop publishes --------------------------------------------------------

enum class UsbOwner : int { steward_absent = 0, loop = 1, steward_closing = 2 };
enum class TxState : int { idle = 0, armed = 1, flow = 2 };

// --gap-trace: what one late wake was made of. Written by the loop, printed by the telemetry thread.
struct GapEvent {
    std::int64_t at_ns{0};
    std::int64_t gap_us{0};
    std::int64_t wait_us{0};      // inside ppoll or clock_nanosleep
    int woke{0};                  // 0 the 1 ms grid, 1 ppoll with frames, 2 ppoll timed out
    std::int64_t stage_us[5]{};   // the wake before: Inferno capture, Inferno playback, gadget tx, gadget rx, the rest
    std::int64_t other_us{0};     // between service() returning and the wait beginning
    int cpu_before{0};
    int cpu_after{0};
    long voluntary{0};            // the loop thread's context switches and page faults over the gap
    long involuntary{0};
    long minor_faults{0};
    long major_faults{0};
};
struct GapTrace {
    std::array<GapEvent, 16> events{};
    std::atomic<std::uint64_t> written{0};
};

// --flow-trace: one ring per direction, written only by the loop and read
// only by the telemetry thread. The loop never waits for the reader: it
// writes the next slot and moves `written` on, so a reader more than a ring
// behind has lost entries and says how many. Every field is an atomic, and
// the reader checks `written` again after copying an entry, so an entry the
// loop was overwriting meanwhile is counted lost rather than printed torn.
enum class FlowKind : int {
    // Out.
    armed = 0,          // idle -> armed: the session's first block (discarded)
    prime,              // armed -> flow
    reprime_resync,     // flow -> armed: the Inferno pointer was resynced
    reprime_low,        // flow -> armed: depth under a packet
    reprime_high,       // flow -> armed: this block would pass the ceiling
    idle_starved,       // -> idle: no block with the depth within a wake of the clock
    idle_wakes,         // -> idle: kIdleWakes wakes without a block
    idle_fault,         // -> idle: a gadget capture error
    idle_detach,        // -> idle: the gadget was handed back
    block_frames,       // a block not of the gadget's period
    block_late,         // a block more than 1.5 periods after the last
    block_early,        // a block less than 0.5 periods after the last
    // Back.
    flowing,            // the host started pulling
    stop_idle,          // kIdleWakes wakes without a pull
    stop_slack,         // no pull with the queue at the slack limit
    stop_fault,         // a gadget playback error
    stop_detach,        // the gadget was handed back
    pull_late,          // a pull more than 1.5 periods after the last
    pull_early,         // a pull less than 0.5 periods after the last
    pull_big,           // a pull of more than 1.5 periods
    // Out, appended so the names above keep their values.
    wait_short,         // --starve-floor: an empty wake over the floor, the direction stays in flow
    pair_defer,         // --prime-pair: a close pair with the return queue high, this block discarded
    pair_pass,          // --prime-pair: a close pair by depth, the return queue not high, primed as usual
    return_prime,       // frames: drop, count: IN written, rx_queue: withheld silence; --prime-anchor:
                        // frames: correction, count: return queue, rx_queue (held=): us since its last write
};
constexpr const char* kFlowKindNames[] = {
    "armed", "prime", "reprime_resync", "reprime_low", "reprime_high", "idle_starved", "idle_wakes", "idle_fault",
    "idle_detach", "block_frames", "block_late", "block_early", "flowing", "stop_idle", "stop_slack", "stop_fault",
    "stop_detach", "pull_late", "pull_early", "pull_big", "wait_short", "pair_defer", "pair_pass", "return_prime"};
static_assert(std::size(kFlowKindNames) == static_cast<std::size_t>(FlowKind::return_prime) + 1,
              "every FlowKind has a name");
struct FlowEntry {
    std::atomic<std::int64_t> kind{0};
    std::atomic<std::int64_t> at_ns{0};        // the wake's loop time (now_ns)
    std::atomic<std::int64_t> since_ns{0};     // out: since the prime (or arming); back: since it began to flow
    std::atomic<std::int64_t> frames{0};       // out: read this wake; back: pulled since the last write
    std::atomic<std::int64_t> depth{0};        // out: Inferno depth before this wake's commit; back: gadget queue before the write
    std::atomic<std::int64_t> interval_ns{0};  // since the last non-zero block or pull (0: none yet)
    std::atomic<std::int64_t> count{0};        // out: host frames this session; back: frames written since the prime
    std::atomic<std::int64_t> rx_queue{0};     // pair_*: the gadget playback queue the wake before left
};
struct FlowTrace {
    static constexpr std::uint64_t kEntries = 256;
    std::array<FlowEntry, kEntries> entries{};
    std::atomic<std::uint64_t> written{0};
};

// The loop's side. The release fence orders the last entry's `written` before
// this entry's fields, so a reader that sees any of them sees that `written`.
void flow_record(FlowTrace& ring, FlowKind kind, std::int64_t at_ns, std::int64_t since_ns, std::int64_t frames,
                 std::int64_t depth, std::int64_t interval_ns, std::int64_t count, std::int64_t rx_queue = 0) noexcept {
    const std::uint64_t slot = ring.written.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    FlowEntry& e = ring.entries[slot % FlowTrace::kEntries];
    e.kind.store(static_cast<std::int64_t>(kind), std::memory_order_relaxed);
    e.at_ns.store(at_ns, std::memory_order_relaxed);
    e.since_ns.store(since_ns, std::memory_order_relaxed);
    e.frames.store(frames, std::memory_order_relaxed);
    e.depth.store(depth, std::memory_order_relaxed);
    e.interval_ns.store(interval_ns, std::memory_order_relaxed);
    e.count.store(count, std::memory_order_relaxed);
    e.rx_queue.store(rx_queue, std::memory_order_relaxed);
    ring.written.store(slot + 1, std::memory_order_release);
}

// Grouped by writer, each writer's group on its own cache lines, so a store by
// the steward or the control thread never takes a line the loop is writing:
// the loop's counters, the gadget handshake (steward and loop), the steward's
// pitch error count, and the control thread's live-coefficient counts.
struct Telemetry {
    alignas(64) std::atomic<std::uint64_t> wakes{0};
    std::atomic<std::int64_t> gap_us_max{0};
    // Inferno playback depth as found on each wake, before anything is written.
    std::atomic<std::int64_t> tx_depth_min{INT64_MAX};
    std::atomic<std::int64_t> tx_depth_max{INT64_MIN};
    std::atomic<std::int64_t> rx_avail_max{0};
    std::atomic<std::uint64_t> tx_frames{0};
    std::atomic<std::uint64_t> rx_frames{0};
    std::atomic<std::uint64_t> tx_resyncs{0};
    std::atomic<std::uint64_t> tx_lost{0};
    std::atomic<std::uint64_t> rx_resyncs{0};
    std::atomic<std::uint64_t> rx_lost{0};
    std::atomic<std::uint64_t> cleared{0};
    std::atomic<std::uint64_t> offset_mismatches{0};
    std::atomic<std::uint64_t> net_errors{0};
    std::atomic<std::int64_t> last_error{0};
    // One pending resync report at a time; the loop never prints.
    std::atomic<std::int64_t> resync_report{0};   // frames, negative for capture
    std::atomic<bool> running{false};

    // The USB half.
    alignas(64) std::atomic<int> usb_owner{static_cast<int>(UsbOwner::steward_absent)};
    // Set by the steward when the host's rate moved while the loop owns the gadget;
    // taken by the loop, which hands the gadget back (kHostRateChanged).
    std::atomic<bool> usb_rate_changed{false};
    alignas(64) std::atomic<int> tx_state{static_cast<int>(TxState::idle)};
    std::atomic<bool> rx_flowing{false};
    std::atomic<int> wanted_capture_pitch{kNominalPitch};
    std::atomic<int> wanted_playback_pitch{kNominalPitch};
    // --tie-pitch: bumped when a direction starts to flow. u_audio puts a stream's pitch back to
    // nominal when the host starts it, and tied, the wanted value need not have changed since the
    // steward last wrote it; the steward then writes both again whatever it remembers.
    std::atomic<unsigned> pitch_epoch{0};
    // Depths after each write, as the servos see them: the last one-second means, in milliframes.
    std::atomic<std::int64_t> tx_mean_milli{0};
    std::atomic<std::int64_t> rx_mean_milli{0};
    std::atomic<std::int64_t> rx_depth_min{INT64_MAX};   // gadget queue as found, before the write
    std::atomic<std::int64_t> rx_depth_max{INT64_MIN};
    std::atomic<std::int64_t> tx_integral_milli{0};
    std::atomic<std::int64_t> rx_integral_milli{0};
    std::atomic<std::uint64_t> usb_tx_frames{0};          // gadget capture frames sent to Dante
    std::atomic<std::uint64_t> usb_rx_frames{0};          // Dante frames queued to the gadget
    std::atomic<std::uint64_t> tx_links{0};               // times the outgoing direction was primed
    std::atomic<std::uint64_t> tx_reprimes{0};            // of those, forced while it was flowing
    std::atomic<std::int64_t> tx_prime_block{0};          // the last prime: frames in the block it used
    std::atomic<std::int64_t> tx_prime_found{0};          //   and the Inferno depth it found
    std::atomic<std::int64_t> tx_prime_dropped{0};        //   and the frames of the block it dropped
    std::atomic<std::uint64_t> tx_unanchored{0};          // --prime-drop primes that had to skip silence
    std::atomic<std::int64_t> tx_drained{0};              // --capture-drain: frames discarded at the last idle
    std::atomic<std::int64_t> tx_first_block{0};          // the last session: frames in its first block (discarded)
    std::atomic<std::uint64_t> tx_pair_deferred{0};       // --prime-pair: primes deferred a block
    std::atomic<std::uint64_t> tx_pair_passed{0};         // --prime-pair: close pairs primed as usual (return queue not high)
    // Diagnostic: the wakes from the first block to the prime of the last session (PRIMETRACE).
    static constexpr int kPrimeTrace = 8;
    std::atomic<int> prime_trace_n{0};
    std::atomic<std::uint64_t> prime_trace_seq{0};
    std::atomic<std::int64_t> prime_trace_c0{0};               // the Inferno clock at the first block
    std::atomic<std::int64_t> prime_trace[kPrimeTrace][5]{};   // us, frames, depth, clock, host IN taken
    std::atomic<std::int64_t> tx_prime_start{0};          //   and the host index of its prime block's first frame
    std::atomic<std::uint64_t> rx_primes{0};
    std::atomic<std::uint64_t> rx_overflow{0};            // Dante frames dropped with the host pulling
    std::atomic<std::uint64_t> rx_idle_discards{0};       // Dante frames dropped with no host pulling
    std::atomic<std::uint64_t> usb_capture_faults{0};
    std::atomic<std::uint64_t> usb_playback_faults{0};
    std::atomic<std::int64_t> usb_last_fault{0};
    std::atomic<std::uint64_t> usb_detaches{0};
    alignas(64) std::atomic<std::uint64_t> pitch_write_errors{0};
    alignas(64) std::atomic<std::uint64_t> servo_rejected{0};         // seconds the depth filter held back
    // Largest |sample| (24-bit units) on channels 1 and 2 since the last USB line:
    // what the host sent, and what Dante returned. Tells a silent host from a silent loop.
    std::atomic<std::int32_t> out_peak_1{0};
    std::atomic<std::int32_t> out_peak_2{0};
    std::atomic<std::int32_t> back_peak_1{0};
    std::atomic<std::int32_t> back_peak_2{0};
    // Holes: runs of frames with all sixteen channels zero, between frames that carry signal,
    // 8 frames to 100 ms long. Count and longest, on what the host sent and on what Dante
    // returned. A hole in the first is the host's or USB's; in the second only, the network's.
    std::atomic<std::uint64_t> out_holes{0};
    std::atomic<std::uint32_t> out_hole_max{0};
    std::atomic<std::uint64_t> back_holes{0};
    std::atomic<std::uint32_t> back_hole_max{0};
    std::atomic<std::int64_t> ppm_estimate_milli{0};
    std::atomic<bool> ppm_known{false};
    // The DSP stage's cost on the loop thread, conversions included. Zero calls without a preset.
    std::atomic<std::int64_t> dsp_ns_max{0};
    std::atomic<std::uint64_t> dsp_ns_total{0};
    std::atomic<std::uint64_t> dsp_calls{0};
    std::atomic<std::uint64_t> dsp_resets{0};
    // Live coefficients: publishes the loop has taken, and the control thread's counts.
    alignas(64) std::atomic<std::uint64_t> dsp_live_generation{0};
    std::atomic<std::uint64_t> dsp_live_applied{0};
    std::atomic<std::uint64_t> dsp_live_refused{0};
    // The meter taps' cost on the loop thread, conversions for them included.
    alignas(64) std::atomic<std::int64_t> meter_ns_max{0};
    std::atomic<std::uint64_t> meter_ns_total{0};
    std::atomic<std::uint64_t> meter_calls{0};
    std::atomic<unsigned> stall_injected_ms{0};   // --stall-at fired; reported once
    // The Dante source ring (net_mix.hpp): on only with a preset that has a Dante source.
    alignas(64) std::atomic<bool> net_ring_enabled{false};
    std::atomic<bool> net_ring_calibrated{false};
    std::atomic<std::int64_t> net_ring_offset{0};
    std::atomic<std::uint64_t> net_ring_underruns{0};
    std::atomic<std::uint64_t> net_ring_overruns{0};
    std::atomic<std::uint64_t> net_ring_late{0};
    std::atomic<std::uint64_t> net_render_frames{0};      // frames rendered from the ring with the host idle
    std::atomic<std::uint64_t> net_mix_frames{0};         // host frames mixed with the ring's
    // --open-phase: the last session's frames taken minus frames sent, over one second.
    std::atomic<std::uint64_t> open_phase_count{0};
    std::atomic<std::int64_t> open_phase_mean_milli{0};
    std::atomic<std::int64_t> open_phase_min{0};
    std::atomic<std::int64_t> open_phase_max{0};
    std::atomic<std::int64_t> open_phase_since_ns{0};     // both directions flowing since
    // --impulse-trace: the latest matched pair (sent k at playback p, returned at capture q, written w).
    std::atomic<std::uint64_t> impulse_count{0};
    std::atomic<std::int64_t> impulse_k{0};
    std::atomic<std::int64_t> impulse_p{0};
    std::atomic<std::int64_t> impulse_q{0};
    std::atomic<std::int64_t> impulse_w{0};
    GapTrace gaps;
    // --flow-trace: out (gadget capture to Dante) and back (Dante to gadget playback).
    alignas(64) FlowTrace flow_out;
    alignas(64) FlowTrace flow_back;
    usb16x16::owner::SeqTrace seq;
    usb16x16::owner::ChanHoleTrace chan_holes;
    // --chan-holes-out: its own ring, written by the loop, read by the telemetry thread.
    usb16x16::owner::ChanHoleTrace chan_holes_out;
};

void store_max(std::atomic<std::int64_t>& target, std::int64_t value) noexcept {
    if (value > target.load(std::memory_order_relaxed)) target.store(value, std::memory_order_relaxed);
}
void store_min(std::atomic<std::int64_t>& target, std::int64_t value) noexcept {
    if (value < target.load(std::memory_order_relaxed)) target.store(value, std::memory_order_relaxed);
}

struct TelemetryContext {
    Telemetry* telemetry;
    unsigned log_every;
    bool no_usb;
    bool event_trace;
    bool flow_trace;
};

double wall_seconds() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

// --event-trace: the counters that only move when frames are dropped, skipped or primed.
struct StepCounters {
    std::uint64_t values[11]{};
    static constexpr const char* names[11] = {"tx_reprimes", "tx_links", "rx_primes", "rx_overflow", "rx_idle_discards",
                                              "tx_resyncs", "tx_lost", "rx_resyncs", "rx_lost", "capture_faults",
                                              "playback_faults"};
};

const char* tx_state_name(int state) noexcept {
    return state == static_cast<int>(TxState::flow) ? "flow" : state == static_cast<int>(TxState::armed) ? "armed" : "idle";
}
const char* usb_owner_name(int owner) noexcept {
    return owner == static_cast<int>(UsbOwner::loop) ? "open" : owner == static_cast<int>(UsbOwner::steward_closing) ? "closing" : "absent";
}

// --flow-trace: the telemetry thread's side, one ring. `started` is the EVENT lines' origin.
void print_flow(FlowTrace& ring, const char* dir, std::uint64_t& printed, std::int64_t started) noexcept {
    const std::uint64_t written = ring.written.load(std::memory_order_acquire);
    if (written == printed) return;
    std::uint64_t lost = 0;
    if (written - printed > FlowTrace::kEntries) {
        lost = written - printed - FlowTrace::kEntries;
        printed = written - FlowTrace::kEntries;
    }
    const double wall = wall_seconds();
    const std::int64_t now = now_ns();
    for (; printed < written; ++printed) {
        const FlowEntry& e = ring.entries[printed % FlowTrace::kEntries];
        const std::int64_t kind = e.kind.load(std::memory_order_relaxed);
        const std::int64_t at = e.at_ns.load(std::memory_order_relaxed);
        const std::int64_t since = e.since_ns.load(std::memory_order_relaxed);
        const std::int64_t frames = e.frames.load(std::memory_order_relaxed);
        const std::int64_t depth = e.depth.load(std::memory_order_relaxed);
        const std::int64_t interval = e.interval_ns.load(std::memory_order_relaxed);
        const std::int64_t count = e.count.load(std::memory_order_relaxed);
        const std::int64_t rx_queue = e.rx_queue.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        // The loop may be writing this slot again (it is a whole ring ahead): not printed.
        if (ring.written.load(std::memory_order_relaxed) - printed >= FlowTrace::kEntries) {
            ++lost;
            continue;
        }
        const bool out = dir[0] == 'o';
        const bool pair = kind == static_cast<std::int64_t>(FlowKind::pair_defer) ||
                          kind == static_cast<std::int64_t>(FlowKind::pair_pass);
        char pair_text[40] = "";
        if (kind == static_cast<std::int64_t>(FlowKind::return_prime))
            std::snprintf(pair_text, sizeof pair_text, " held=%" PRId64, rx_queue);
        if (pair) std::snprintf(pair_text, sizeof pair_text, " rx_queue=%" PRId64, rx_queue);
        std::printf("FLOWTRACE dir=%s kind=%s t=%.6f wall=%.6f %s=%.3f frames=%" PRId64 " %s=%" PRId64
                    " interval_us=%" PRId64 " count=%" PRId64 "%s\n",
                    dir, kind >= 0 && kind < static_cast<std::int64_t>(std::size(kFlowKindNames)) ? kFlowKindNames[kind] : "?",
                    static_cast<double>(at - started) / 1e9, wall - static_cast<double>(now - at) / 1e9,
                    out ? "since_prime_ms" : "since_flow_ms", static_cast<double>(since) / 1e6, frames,
                    out ? "depth" : "queue", depth, interval / 1000, count, pair_text);
    }
    if (lost != 0) std::printf("FLOWTRACE dir=%s kind=lost entries=%" PRIu64 "\n", dir, lost);
    std::fflush(stdout);
}

void* telemetry_entry(void* argument) {
    const TelemetryContext context = *static_cast<TelemetryContext*>(argument);
    Telemetry& t = *context.telemetry;
    const std::int64_t started = now_ns();
    std::int64_t next_line = started + static_cast<std::int64_t>(context.log_every) * 1000000000LL;
    std::int64_t next_inventory = started + 60000000000LL;
    unsigned signature = 0;
    std::uint64_t last_tx = 0;
    std::uint64_t last_rx = 0;
    std::uint64_t reported_errors = 0;
    std::uint64_t gaps_printed = 0;
    std::uint64_t seq_printed = 0;
    std::uint64_t holes_printed = 0;
    std::uint64_t holes_out_printed = 0;
    std::uint64_t phases_printed = 0;
    std::uint64_t prime_trace_printed = 0;
    std::uint64_t flow_out_printed = 0;
    std::uint64_t flow_back_printed = 0;
    std::uint64_t impulses_printed = 0;
    std::int64_t next_impulse_line = started;
    int link_owner = -1;
    int link_tx = -1;
    int link_rx = -1;
    StepCounters steps;
    std::int64_t next_servo_line = started;
    if (context.event_trace) std::printf("EVENTTRACE started wall=%.6f t=0\n", wall_seconds());
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 100000000};
        nanosleep(&nap, nullptr);
        if (!t.running.load(std::memory_order_acquire)) continue;
        const std::int64_t now = now_ns();
        const double seconds = static_cast<double>(now - started) / 1e9;
        if (const std::int64_t report = t.resync_report.exchange(0, std::memory_order_relaxed); report != 0) {
            std::printf("NETRESYNC dir=%s frames=%" PRId64 " t=%.3f\n", report < 0 ? "capture" : "playback",
                        report < 0 ? -report : report, seconds);
            signature = thread_inventory("after-resync", true);
        }
        if (const unsigned stall = t.stall_injected_ms.exchange(0, std::memory_order_relaxed); stall != 0) {
            std::printf("STALL injected ms=%u t=%.3f\n", stall, seconds);
        }
        const std::uint64_t gaps_written = t.gaps.written.load(std::memory_order_acquire);
        if (gaps_written - gaps_printed > t.gaps.events.size()) gaps_printed = gaps_written - t.gaps.events.size();
        for (; gaps_printed < gaps_written; ++gaps_printed) {
            const GapEvent& g = t.gaps.events[gaps_printed % t.gaps.events.size()];
            std::printf("LOOPGAP n=%" PRIu64 " t=%.6f gap_us=%" PRId64 " wait_us=%" PRId64 " woke=%s other_us=%" PRId64
                        " capture_us=%" PRId64 " playback_us=%" PRId64 " usb_tx_us=%" PRId64 " usb_rx_us=%" PRId64
                        " rest_us=%" PRId64 " cpu=%d>%d voluntary=%ld involuntary=%ld minor_faults=%ld major_faults=%ld\n",
                        gaps_printed + 1, static_cast<double>(g.at_ns - started) / 1e9, g.gap_us, g.wait_us,
                        g.woke == 0 ? "grid" : g.woke == 1 ? "frames" : "timeout", g.other_us, g.stage_us[0],
                        g.stage_us[1], g.stage_us[2], g.stage_us[3], g.stage_us[4], g.cpu_before, g.cpu_after,
                        g.voluntary, g.involuntary, g.minor_faults, g.major_faults);
            std::fflush(stdout);
        }
        if (context.event_trace) {
            const std::uint64_t current[11] = {
                t.tx_reprimes.load(std::memory_order_relaxed), t.tx_links.load(std::memory_order_relaxed),
                t.rx_primes.load(std::memory_order_relaxed), t.rx_overflow.load(std::memory_order_relaxed),
                t.rx_idle_discards.load(std::memory_order_relaxed), t.tx_resyncs.load(std::memory_order_relaxed),
                t.tx_lost.load(std::memory_order_relaxed), t.rx_resyncs.load(std::memory_order_relaxed),
                t.rx_lost.load(std::memory_order_relaxed), t.usb_capture_faults.load(std::memory_order_relaxed),
                t.usb_playback_faults.load(std::memory_order_relaxed)};
            for (int i = 0; i < 11; ++i) {
                if (current[i] == steps.values[i]) continue;
                std::printf("EVENT wall=%.6f t=%.3f %s=%" PRIu64 " (+%" PRIu64 ")\n", wall_seconds(), seconds,
                            StepCounters::names[i], current[i], current[i] - steps.values[i]);
                steps.values[i] = current[i];
            }
            if (now >= next_servo_line) {
                next_servo_line += 1000000000LL;
                std::printf("SERVO wall=%.6f t=%.3f pitch_c=%d pitch_p=%d tx_mean=%.3f rx_mean=%.3f tx_i=%.3f rx_i=%.3f\n",
                            wall_seconds(), seconds, t.wanted_capture_pitch.load(std::memory_order_relaxed),
                            t.wanted_playback_pitch.load(std::memory_order_relaxed),
                            static_cast<double>(t.tx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.rx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.tx_integral_milli.load(std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.rx_integral_milli.load(std::memory_order_relaxed)) / 1000.0);
            }
            std::fflush(stdout);
        }
        if (context.flow_trace) {
            print_flow(t.flow_out, "out", flow_out_printed, started);
            print_flow(t.flow_back, "back", flow_back_printed, started);
        }
        if (const std::uint64_t seq = t.prime_trace_seq.load(std::memory_order_acquire); seq != prime_trace_printed) {
            prime_trace_printed = seq;
            std::printf("PRIMETRACE n=%" PRIu64 " wall=%.6f c0=%" PRId64 " (us frames depth clock taken):", seq, wall_seconds(),
                        t.prime_trace_c0.load(std::memory_order_relaxed));
            for (int i = 0; i < std::min(t.prime_trace_n.load(std::memory_order_relaxed), Telemetry::kPrimeTrace); ++i) {
                std::printf(" [%" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 "]", t.prime_trace[i][0].load(),
                            t.prime_trace[i][1].load(), t.prime_trace[i][2].load(), t.prime_trace[i][3].load(),
                            t.prime_trace[i][4].load());
            }
            std::printf("\n");
            std::fflush(stdout);
        }
        if (const std::uint64_t phases = t.open_phase_count.load(std::memory_order_acquire); phases != phases_printed) {
            phases_printed = phases;
            std::printf("OPENPHASE n=%" PRIu64 " wall=%.6f t=%.3f since=%.3f x_mean=%.3f x_min=%" PRId64 " x_max=%" PRId64
                        " tx_mean=%.3f rx_mean=%.3f tx_links=%" PRIu64 " rx_primes=%" PRIu64 "\n",
                        phases, wall_seconds(), seconds,
                        static_cast<double>(t.open_phase_since_ns.load(std::memory_order_relaxed) - started) / 1e9,
                        static_cast<double>(t.open_phase_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                        t.open_phase_min.load(std::memory_order_relaxed), t.open_phase_max.load(std::memory_order_relaxed),
                        static_cast<double>(t.tx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                        static_cast<double>(t.rx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                        t.tx_links.load(std::memory_order_relaxed), t.rx_primes.load(std::memory_order_relaxed));
            std::fflush(stdout);
        }
        if (const std::uint64_t impulses = t.impulse_count.load(std::memory_order_acquire);
            impulses != impulses_printed && now >= next_impulse_line) {
            impulses_printed = impulses;
            next_impulse_line = now + 1000000000LL;
            const std::int64_t k = t.impulse_k.load(std::memory_order_relaxed), p = t.impulse_p.load(std::memory_order_relaxed);
            const std::int64_t q = t.impulse_q.load(std::memory_order_relaxed), w = t.impulse_w.load(std::memory_order_relaxed);
            std::printf("IMPULSE n=%" PRIu64 " wall=%.6f t=%.3f k=%" PRId64 " p=%" PRId64 " q=%" PRId64 " w=%" PRId64
                        " loop=%" PRId64 " w_minus_k=%" PRId64 "\n",
                        impulses, wall_seconds(), seconds, k, p, q, w, q - p, w - k);
            std::fflush(stdout);
        }
        const std::uint64_t seq_written = t.seq.written.load(std::memory_order_acquire);
        if (seq_written - seq_printed > t.seq.events.size()) seq_printed = seq_written - t.seq.events.size();
        for (; seq_printed < seq_written; ++seq_printed) {
            const usb16x16::owner::SeqEvent& e = t.seq.events[seq_printed % t.seq.events.size()];
            static constexpr const char* kinds[] = {"dropped", "repeated", "other"};
            std::printf("SEQ n=%" PRIu64 " wall=%.6f point=%s ch=%d frame=%" PRIu64 " %s %d\n", seq_printed + 1,
                        static_cast<double>(e.wall_ns) / 1e9, e.point == 0 ? "out" : "back", e.channel, e.frame,
                        kinds[static_cast<int>(e.kind)], e.count);
            std::fflush(stdout);
        }
        const std::uint64_t holes_written = t.chan_holes.written.load(std::memory_order_acquire);
        if (holes_written - holes_printed > t.chan_holes.events.size()) holes_printed = holes_written - t.chan_holes.events.size();
        for (; holes_printed < holes_written; ++holes_printed) {
            const usb16x16::owner::ChanHoleEvent& e = t.chan_holes.events[holes_printed % t.chan_holes.events.size()];
            std::printf("CHANHOLE n=%" PRIu64 " wall=%.6f point=back ch=%d frame=%" PRIu64 " frames=%u\n", holes_printed + 1,
                        static_cast<double>(e.wall_ns) / 1e9, e.channel, e.frame, e.frames);
            std::fflush(stdout);
        }
        const std::uint64_t out_written = t.chan_holes_out.written.load(std::memory_order_acquire);
        if (out_written - holes_out_printed > t.chan_holes_out.events.size()) {
            holes_out_printed = out_written - t.chan_holes_out.events.size();
        }
        for (; holes_out_printed < out_written; ++holes_out_printed) {
            const usb16x16::owner::ChanHoleEvent& e = t.chan_holes_out.events[holes_out_printed % t.chan_holes_out.events.size()];
            std::printf("CHANHOLE n=%" PRIu64 " wall=%.6f point=out ch=%d frame=%" PRIu64 " frames=%u\n", holes_out_printed + 1,
                        static_cast<double>(e.wall_ns) / 1e9, e.channel, e.frame, e.frames);
            std::fflush(stdout);
        }
        if (const std::uint64_t errors = t.net_errors.load(std::memory_order_relaxed); errors != reported_errors) {
            const auto code = static_cast<int>(t.last_error.load(std::memory_order_relaxed));
            std::printf("NETERROR count=%" PRIu64 " last=%d (%s) t=%.3f\n", errors, code, snd_strerror(code), seconds);
            reported_errors = errors;
            std::fflush(stdout);
        }
        const int owner = t.usb_owner.load(std::memory_order_relaxed);
        const int tx = t.tx_state.load(std::memory_order_relaxed);
        const int rx = t.rx_flowing.load(std::memory_order_relaxed) ? 1 : 0;
        if (!context.no_usb && (owner != link_owner || tx != link_tx || rx != link_rx)) {
            link_owner = owner;
            link_tx = tx;
            link_rx = rx;
            std::printf("USBLINK usb=%s tx=%s rx=%s tx_links=%" PRIu64 " rx_primes=%" PRIu64 " capture_faults=%" PRIu64
                        " playback_faults=%" PRIu64 " last_fault=%" PRId64 " tx_prime_block=%" PRId64 " tx_prime_found=%" PRId64
                        " tx_prime_dropped=%" PRId64 " tx_unanchored=%" PRIu64 " tx_drained=%" PRId64
                        " tx_first_block=%" PRId64 " tx_prime_start=%" PRId64 " t=%.3f\n",
                        usb_owner_name(owner), tx_state_name(tx), rx != 0 ? "flow" : "idle",
                        t.tx_links.load(std::memory_order_relaxed), t.rx_primes.load(std::memory_order_relaxed),
                        t.usb_capture_faults.load(std::memory_order_relaxed),
                        t.usb_playback_faults.load(std::memory_order_relaxed),
                        t.usb_last_fault.load(std::memory_order_relaxed),
                        t.tx_prime_block.load(std::memory_order_relaxed),
                        t.tx_prime_found.load(std::memory_order_relaxed),
                        t.tx_prime_dropped.load(std::memory_order_relaxed),
                        t.tx_unanchored.load(std::memory_order_relaxed),
                        t.tx_drained.load(std::memory_order_relaxed),
                        t.tx_first_block.load(std::memory_order_relaxed),
                        t.tx_prime_start.load(std::memory_order_relaxed), seconds);
            signature = thread_inventory("usblink", true);
        }
        if (signature == 0) signature = thread_inventory("", false);
        if (now >= next_inventory) {
            next_inventory += 60000000000LL;
            const unsigned current = thread_inventory("", false);
            if (current != signature) {
                signature = thread_inventory("CHANGED-while-running", true);
            }
        }
        if (now >= next_line) {
            next_line += static_cast<std::int64_t>(context.log_every) * 1000000000LL;
            const std::uint64_t txf = t.tx_frames.load(std::memory_order_relaxed);
            const std::uint64_t rxf = t.rx_frames.load(std::memory_order_relaxed);
            std::printf("OWNER t=%.1f wakes=%" PRIu64 " gap_us_max=%" PRId64 " tx_depth=%" PRId64 "..%" PRId64
                        " rx_avail_max=%" PRId64 " tx_frames=%" PRIu64 " rx_frames=%" PRIu64 " tx_resyncs=%" PRIu64
                        " tx_lost=%" PRIu64 " rx_resyncs=%" PRIu64 " rx_lost=%" PRIu64 " cleared=%" PRIu64
                        " offset_mismatches=%" PRIu64 " net_errors=%" PRIu64 "\n",
                        seconds, t.wakes.exchange(0, std::memory_order_relaxed),
                        t.gap_us_max.exchange(0, std::memory_order_relaxed),
                        t.tx_depth_min.exchange(INT64_MAX, std::memory_order_relaxed),
                        t.tx_depth_max.exchange(INT64_MIN, std::memory_order_relaxed),
                        t.rx_avail_max.exchange(0, std::memory_order_relaxed), txf - last_tx, rxf - last_rx,
                        t.tx_resyncs.load(std::memory_order_relaxed), t.tx_lost.load(std::memory_order_relaxed),
                        t.rx_resyncs.load(std::memory_order_relaxed), t.rx_lost.load(std::memory_order_relaxed),
                        t.cleared.load(std::memory_order_relaxed), t.offset_mismatches.load(std::memory_order_relaxed),
                        t.net_errors.load(std::memory_order_relaxed));
            if (!context.no_usb) {
                std::printf("USB t=%.1f usb=%s tx=%s rx=%s tx_mean=%.1f rx_mean=%.1f rx_depth=%" PRId64 "..%" PRId64
                            " pitch_c=%d pitch_p=%d tx_i=%.2f rx_i=%.2f usb_tx=%" PRIu64 " usb_rx=%" PRIu64
                            " tx_links=%" PRIu64 " tx_reprimes=%" PRIu64 " rx_primes=%" PRIu64 " rx_overflow=%" PRIu64
                            " rx_idle_discards=%" PRIu64 " capture_faults=%" PRIu64 " playback_faults=%" PRIu64
                            " detaches=%" PRIu64 " pitch_write_errors=%" PRIu64 " servo_rejected=%" PRIu64
                            " out_peak=%d,%d back_peak=%d,%d out_holes=%" PRIu64 "/%u back_holes=%" PRIu64 "/%u\n",
                            seconds, usb_owner_name(owner), tx_state_name(tx), rx != 0 ? "flow" : "idle",
                            static_cast<double>(t.tx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.rx_mean_milli.load(std::memory_order_relaxed)) / 1000.0,
                            t.rx_depth_min.exchange(INT64_MAX, std::memory_order_relaxed),
                            t.rx_depth_max.exchange(INT64_MIN, std::memory_order_relaxed),
                            t.wanted_capture_pitch.load(std::memory_order_relaxed),
                            t.wanted_playback_pitch.load(std::memory_order_relaxed),
                            static_cast<double>(t.tx_integral_milli.load(std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.rx_integral_milli.load(std::memory_order_relaxed)) / 1000.0,
                            t.usb_tx_frames.load(std::memory_order_relaxed), t.usb_rx_frames.load(std::memory_order_relaxed),
                            t.tx_links.load(std::memory_order_relaxed), t.tx_reprimes.load(std::memory_order_relaxed),
                            t.rx_primes.load(std::memory_order_relaxed), t.rx_overflow.load(std::memory_order_relaxed),
                            t.rx_idle_discards.load(std::memory_order_relaxed),
                            t.usb_capture_faults.load(std::memory_order_relaxed),
                            t.usb_playback_faults.load(std::memory_order_relaxed),
                            t.usb_detaches.load(std::memory_order_relaxed),
                            t.pitch_write_errors.load(std::memory_order_relaxed),
                            t.servo_rejected.load(std::memory_order_relaxed),
                            t.out_peak_1.exchange(0, std::memory_order_relaxed),
                            t.out_peak_2.exchange(0, std::memory_order_relaxed),
                            t.back_peak_1.exchange(0, std::memory_order_relaxed),
                            t.back_peak_2.exchange(0, std::memory_order_relaxed),
                            t.out_holes.load(std::memory_order_relaxed), t.out_hole_max.load(std::memory_order_relaxed),
                            t.back_holes.load(std::memory_order_relaxed), t.back_hole_max.load(std::memory_order_relaxed));
            }
            if (const std::uint64_t calls = t.dsp_calls.exchange(0, std::memory_order_relaxed); calls != 0) {
                std::printf("DSP t=%.1f dsp_us_max=%.1f dsp_us_mean=%.1f dsp_calls=%" PRIu64 " dsp_resets=%" PRIu64
                            " dsp_live_gen=%" PRIu64 " dsp_live_applied=%" PRIu64 " dsp_live_refused=%" PRIu64 "\n",
                            seconds, static_cast<double>(t.dsp_ns_max.exchange(0, std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.dsp_ns_total.exchange(0, std::memory_order_relaxed)) / 1000.0 /
                                static_cast<double>(calls),
                            calls, t.dsp_resets.load(std::memory_order_relaxed),
                            t.dsp_live_generation.load(std::memory_order_relaxed),
                            t.dsp_live_applied.load(std::memory_order_relaxed),
                            t.dsp_live_refused.load(std::memory_order_relaxed));
            }
            if (const std::uint64_t calls = t.meter_calls.exchange(0, std::memory_order_relaxed); calls != 0) {
                std::printf("METER t=%.1f meter_us_max=%.1f meter_us_mean=%.1f meter_calls=%" PRIu64 "\n", seconds,
                            static_cast<double>(t.meter_ns_max.exchange(0, std::memory_order_relaxed)) / 1000.0,
                            static_cast<double>(t.meter_ns_total.exchange(0, std::memory_order_relaxed)) / 1000.0 /
                                static_cast<double>(calls),
                            calls);
            }
            if (t.net_ring_enabled.load(std::memory_order_relaxed)) {
                std::printf("NETRING t=%.1f calibrated=%d offset=%" PRId64 " net_ring_underruns=%" PRIu64
                            " net_ring_overruns=%" PRIu64 " net_ring_late=%" PRIu64 " net_render=%" PRIu64
                            " net_mix=%" PRIu64 "\n",
                            seconds, t.net_ring_calibrated.load(std::memory_order_relaxed) ? 1 : 0,
                            t.net_ring_offset.load(std::memory_order_relaxed),
                            t.net_ring_underruns.load(std::memory_order_relaxed),
                            t.net_ring_overruns.load(std::memory_order_relaxed),
                            t.net_ring_late.load(std::memory_order_relaxed),
                            t.net_render_frames.load(std::memory_order_relaxed),
                            t.net_mix_frames.load(std::memory_order_relaxed));
            }
            std::fflush(stdout);
            last_tx = txf;
            last_rx = rxf;
        }
    }
    return nullptr;
}

// ---- live coefficients -----------------------------------------------------------------

struct DspLiveContext {
    usb16x16::owner::DspLive* live;
    const usb16x16::DspStage* stage;
    Telemetry* telemetry;
};

// Never the loop thread and never real-time: it reads files and allocates.
void* dsp_live_entry(void* argument) {
    const DspLiveContext context = *static_cast<DspLiveContext*>(argument);
    usb16x16::owner::DspLive& live = *context.live;
    Telemetry& t = *context.telemetry;
    bool announced = false;
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 50000000};
        nanosleep(&nap, nullptr);
        if (!t.running.load(std::memory_order_acquire)) continue;
        if (!announced) {
            announced = true;
            live.announce();
        }
        const usb16x16::owner::DspLive::Event event = live.poll();
        t.dsp_live_generation.store(context.stage->generation(), std::memory_order_relaxed);
        using Outcome = usb16x16::owner::DspLive::Outcome;
        if (event.outcome == Outcome::none) continue;
        if (event.outcome == Outcome::applied) {
            t.dsp_live_applied.fetch_add(1, std::memory_order_relaxed);
            std::printf("DSPLIVE applied sha256=%s\n", event.sha.c_str());
        } else {
            if (event.outcome == Outcome::refused) t.dsp_live_refused.fetch_add(1, std::memory_order_relaxed);
            std::printf("DSPLIVE %s sha256=%s reason=\"%s\"\n", event.outcome == Outcome::refused ? "refused" : "ignored",
                        event.sha.c_str(), event.reason.c_str());
        }
        std::fflush(stdout);
    }
    std::printf("DSPLIVE stopped applied=%" PRIu64 " refused=%" PRIu64 " ignored=%" PRIu64 " status_failures=%" PRIu64
                " last=%s\n",
                live.applied(), live.refused(), live.ignored(), live.status_failures(),
                live.last_sha().empty() ? "none" : live.last_sha().c_str());
    return nullptr;
}

// ---- level meters ----------------------------------------------------------------------

struct MeterContext {
    usb16x16::owner::MeterPublisher* publisher;
    Telemetry* telemetry;
};

// Never the loop thread and never real-time: it formats text and writes a file.
void* meter_entry(void* argument) {
    const MeterContext context = *static_cast<MeterContext*>(argument);
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 25000000};
        nanosleep(&nap, nullptr);
        if (!context.telemetry->running.load(std::memory_order_acquire)) continue;
        context.publisher->poll();
    }
    std::printf("METERS stopped writes=%" PRIu64 " failures=%" PRIu64 "\n", context.publisher->writes(),
                context.publisher->failures());
    return nullptr;
}

// ---- the monitor block -----------------------------------------------------------------

struct MonitorContext {
    usb16x16::owner::monitor::MonitorControl* control;
};

// One MONITOR line, from a thread that is never the loop.
void print_monitor(const char* what, const usb16x16::owner::monitor::MonitorControl& control) {
    const auto seq = control.seq();
    std::printf("MONITOR %s state=%s seq=%s gen=%" PRIu64 " applied=%" PRIu64 " refused=%" PRIu64 " publishes=%" PRIu64
                " status_failures=%" PRIu64 " limits=%s reason=\"%s\"\n",
                what, usb16x16::owner::monitor::mode_name(control.idle() ? usb16x16::owner::monitor::Mode::idle : control.mode()),
                seq ? std::to_string(*seq).c_str() : "none", control.status_gen(), control.applied(), control.refused(),
                control.publishes(), control.status_failures(), control.limits_valid() ? "file" : "defaults",
                control.reason().c_str());
    std::fflush(stdout);
}

// Never the loop thread and never real-time: it reads files, allocates and writes the status.
// Its first poll was made by main before the loop started.
void* monitor_entry(void* argument) {
    const MonitorContext context = *static_cast<MonitorContext*>(argument);
    usb16x16::owner::monitor::MonitorControl& control = *context.control;
    auto last = std::make_tuple(control.mode(), control.seq(), control.applied(), control.refused(), control.status_gen());
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 10000000};
        nanosleep(&nap, nullptr);
        control.poll(now_ns());
        const auto now = std::make_tuple(control.mode(), control.seq(), control.applied(), control.refused(), control.status_gen());
        if (now != last) {
            last = now;
            print_monitor("changed", control);
        }
    }
    print_monitor("stopped", control);
    return nullptr;
}

struct UsbReturnContext {
    usb16x16::owner::usb_return::UsbReturnControl* control;
};

void print_usb_return(const char* why, const usb16x16::owner::usb_return::UsbReturnControl& control) {
    // USB 17-32 only with a 32-wide gadget. One printf, so the line is never split by another thread's.
    const std::string high = control.outputs() != usb16x16::owner::usb_return::kOutputs
                                 ? " high=" + usb16x16::owner::usb_return::map_text(control.current().high)
                                 : std::string();
    std::printf("USBRETURN %s state=%s map=%s clamped=%zu reason=%s%s\n", why,
                usb16x16::owner::usb_return::state_name(control.state()),
                usb16x16::owner::usb_return::map_text(control.current().source).c_str(), control.clamped(),
                control.reason().empty() ? "-" : control.reason().c_str(), high.c_str());
}

// Never real-time: polls the selector's file every 50 ms (usb_return.hpp).
void* usb_return_entry(void* argument) {
    const UsbReturnContext context = *static_cast<UsbReturnContext*>(argument);
    usb16x16::owner::usb_return::UsbReturnControl& control = *context.control;
    std::uint64_t writes = control.status_writes();
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 50000000};
        nanosleep(&nap, nullptr);
        control.poll();
        if (control.status_writes() != writes) {
            writes = control.status_writes();
            print_usb_return("changed", control);
        }
    }
    return nullptr;
}

struct DanteTxContext {
    usb16x16::owner::dante_tx::DanteTxControl* control;
};

void print_dante_tx(const char* why, const usb16x16::owner::dante_tx::DanteTxControl& control) {
    // The direct sources (USB 17-32) only with a 32-wide gadget. One printf, as print_usb_return.
    const std::string direct = control.sources() != usb16x16::owner::dante_tx::kInputs
                                   ? " direct=" + usb16x16::owner::dante_tx::map_text(control.current().direct)
                                   : std::string();
    std::printf("DANTETX %s state=%s map=%s clamped=%zu reason=%s%s\n", why,
                usb16x16::owner::dante_tx::state_name(control.state()),
                usb16x16::owner::dante_tx::map_text(control.current().dest).c_str(), control.clamped(),
                control.reason().empty() ? "-" : control.reason().c_str(), direct.c_str());
}

// Never real-time: polls the Dante TX map file every 50 ms (dante_tx.hpp).
void* dante_tx_entry(void* argument) {
    const DanteTxContext context = *static_cast<DanteTxContext*>(argument);
    usb16x16::owner::dante_tx::DanteTxControl& control = *context.control;
    std::uint64_t writes = control.status_writes();
    while (!stop_requested.load(std::memory_order_relaxed)) {
        timespec nap{0, 50000000};
        nanosleep(&nap, nullptr);
        control.poll();
        if (control.status_writes() != writes) {
            writes = control.status_writes();
            print_dante_tx("changed", control);
        }
    }
    return nullptr;
}

// ---- the Inferno PCMs ------------------------------------------------------------------

[[noreturn]] void fail(const std::string& what, int code) {
    std::printf("FATAL %s: %s (%d)\n", what.c_str(), snd_strerror(code), code);
    std::fflush(stdout);
    std::exit(1);
}

struct NetPcm {
    snd_pcm_t* handle{nullptr};
    snd_pcm_uframes_t period{0};
    snd_pcm_uframes_t buffer{0};
    // The whole ring: one interleaved block of buffer * stride bytes.
    char* base{nullptr};
    std::size_t stride{0};
    // Interleaved channels (--dante-rx-channels / --dante-tx-channels).
    std::size_t channels{kChannels};
};

// Opens and configures one direction. hw_params leaves an ioplug prepared and
// has already created its network thread; prepare is deliberately not called,
// because on this plugin a second prepare stops that thread and makes another.
NetPcm open_net(const Options& o, snd_pcm_stream_t stream) {
    const char* direction = stream == SND_PCM_STREAM_CAPTURE ? "capture" : "playback";
    NetPcm pcm;
    int rc = snd_pcm_open(&pcm.handle, o.pcm.c_str(), stream, SND_PCM_NONBLOCK);
    if (rc < 0) fail(std::string("open ") + direction, rc);

    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_sw_params_t* sw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    unsigned rate = o.rate;
    int dir = 0;
    pcm.period = o.period;
    pcm.buffer = o.buffer;
    pcm.channels = stream == SND_PCM_STREAM_CAPTURE ? o.dante_rx_channels : o.dante_tx_channels;
    if ((rc = snd_pcm_hw_params_any(pcm.handle, hw)) < 0 ||
        (rc = snd_pcm_hw_params_set_access(pcm.handle, hw, SND_PCM_ACCESS_MMAP_INTERLEAVED)) < 0 ||
        (rc = snd_pcm_hw_params_set_format(pcm.handle, hw, SND_PCM_FORMAT_S32_LE)) < 0 ||
        (rc = snd_pcm_hw_params_set_channels(pcm.handle, hw, static_cast<unsigned>(pcm.channels))) < 0 ||
        (rc = snd_pcm_hw_params_set_rate_near(pcm.handle, hw, &rate, &dir)) < 0 ||
        (rc = snd_pcm_hw_params_set_period_size_near(pcm.handle, hw, &pcm.period, &dir)) < 0 ||
        (rc = snd_pcm_hw_params_set_buffer_size_near(pcm.handle, hw, &pcm.buffer)) < 0) {
        fail(std::string("hw_params setup ") + direction, rc);
    }
    const std::int64_t before = now_ns();
    if ((rc = snd_pcm_hw_params(pcm.handle, hw)) < 0) fail(std::string("hw_params ") + direction, rc);
    const std::int64_t hw_us = (now_ns() - before) / 1000;
    snd_pcm_hw_params_get_period_size(hw, &pcm.period, &dir);
    snd_pcm_hw_params_get_buffer_size(hw, &pcm.buffer);
    if (rate != o.rate || pcm.period != o.period || pcm.buffer != o.buffer) {
        std::printf("FATAL %s negotiated rate=%u period=%lu buffer=%lu, asked %u/%lu/%lu\n", direction, rate,
                    static_cast<unsigned long>(pcm.period), static_cast<unsigned long>(pcm.buffer), o.rate,
                    static_cast<unsigned long>(o.period), static_cast<unsigned long>(o.buffer));
        std::exit(1);
    }

    // Both streams are started explicitly, once; nothing may start or stop them by itself.
    snd_pcm_uframes_t boundary = 0;
    if ((rc = snd_pcm_sw_params_current(pcm.handle, sw)) < 0 ||
        (rc = snd_pcm_sw_params_get_boundary(sw, &boundary)) < 0 ||
        (rc = snd_pcm_sw_params_set_avail_min(pcm.handle, sw, pcm.period)) < 0 ||
        (rc = snd_pcm_sw_params_set_start_threshold(pcm.handle, sw, boundary)) < 0 ||
        (rc = snd_pcm_sw_params_set_stop_threshold(pcm.handle, sw, boundary)) < 0 ||
        (rc = snd_pcm_sw_params(pcm.handle, sw)) < 0) {
        fail(std::string("sw_params ") + direction, rc);
    }

    // The ring's address: frame 0 of the mmap area. Nothing is committed here.
    const snd_pcm_channel_area_t* areas = nullptr;
    snd_pcm_uframes_t offset = 0;
    snd_pcm_uframes_t frames = 1;
    if ((rc = snd_pcm_mmap_begin(pcm.handle, &areas, &offset, &frames)) < 0) fail(std::string("mmap_begin ") + direction, rc);
    pcm.stride = areas[0].step / 8;
    pcm.base = static_cast<char*>(areas[0].addr) + areas[0].first / 8;
    if (pcm.stride != pcm.channels * sizeof(std::int32_t) || offset != 0) {
        std::printf("FATAL %s buffer layout: stride=%zu offset=%lu\n", direction, pcm.stride,
                    static_cast<unsigned long>(offset));
        std::exit(1);
    }
    // A fresh buffer is not silence on this plugin (RESULTS.md, part 3).
    std::memset(pcm.base, 0, pcm.buffer * pcm.stride);
    std::printf("NETOPEN dir=%s period=%lu buffer=%lu hw_params_us=%" PRId64 " state=%s", direction,
                static_cast<unsigned long>(pcm.period), static_cast<unsigned long>(pcm.buffer), hw_us,
                snd_pcm_state_name(snd_pcm_state(pcm.handle)));
    // The width only when it is not the 16 every earlier line implied.
    if (pcm.channels != kChannels) std::printf(" channels=%zu", pcm.channels);
    std::printf("\n");
    return pcm;
}

// Zero `frames` frames of the playback ring starting at ring index `index`.
void clear_ring(const NetPcm& pcm, snd_pcm_uframes_t index, snd_pcm_uframes_t frames) noexcept {
    while (frames > 0) {
        const snd_pcm_uframes_t run = std::min(frames, pcm.buffer - index);
        std::memset(pcm.base + index * pcm.stride, 0, run * pcm.stride);
        frames -= run;
        index = (index + run) % pcm.buffer;
    }
}

// ---- the network half ------------------------------------------------------------------

using Scratch = std::array<std::int32_t, kScratchFrames * kChannels>;

struct NetHalf {
    NetPcm capture;
    NetPcm playback;
    snd_pcm_uframes_t lead{0};
    snd_pcm_uframes_t guard{0};
    // Frames the playback application pointer has moved since start (commits
    // and forwards), and the position below which the ring has been cleared.
    std::uint64_t appl{0};
    std::uint64_t cleared_to{0};
    // Frames the capture pointer has moved since start (taken, discarded or lost).
    std::uint64_t taken{0};
    // What each wake took from the capture, at its own width (net_mix.hpp's
    // ring and the dante-capture tap read it; the host's return its first 16).
    std::array<std::int32_t, kScratchFrames * usb16x16::kMaxDanteRx> rx_scratch{};
    // The Dante source ring, on only with a preset that has a Dante source, and
    // the wake's scratch for reading it and for the block rendered from it.
    bool ring_enabled{false};
    usb16x16::owner::NetSourceRing ring;
    snd_pcm_uframes_t ring_margin{0};
    std::array<std::int32_t, kScratchFrames * usb16x16::kMaxDanteRx> ring_block{};
    Scratch render{};
    // The Dante TX channel map: updated before each wake from the control thread's TxMap.
    usb16x16::owner::dante_tx::TxMap* tx_ring{nullptr};
    usb16x16::owner::dante_tx::Map tx_map{usb16x16::owner::dante_tx::identity_map()};
    std::array<std::int32_t, kScratchFrames * usb16x16::kMaxDanteTx> tx_meter_s32{};
    std::array<float, kScratchFrames * usb16x16::kMaxDanteTx> tx_meter_float{};
    // --usb-channels 32: the direct sources (USB 17-32) as floats, for the dante-playback tap.
    std::array<float, kScratchFrames * kChannels> tx_direct_float{};
};

void net_error(Telemetry& t, std::int64_t code) noexcept {
    t.last_error.store(code, std::memory_order_relaxed);
    t.net_errors.fetch_add(1, std::memory_order_relaxed);
}

// Commit `frames` at the Inferno application pointer: interleaved S32 from
// `source`, or silence when it is null. (The ring ahead of the pointer is
// already zero by the clearing rule; silence is written anyway so the rule is
// not what correctness of the lead rests on.) `direct`, with --usb-channels 32,
// is the same frames' USB 17-32 (16 a frame) for the TX map's sources 17-32;
// null is silence on them.
bool commit_playback(NetHalf& net, const std::int32_t* source, snd_pcm_uframes_t frames, Telemetry& t,
                     const std::int32_t* direct = nullptr) noexcept {
    while (frames > 0) {
        const snd_pcm_channel_area_t* areas = nullptr;
        snd_pcm_uframes_t offset = 0;
        snd_pcm_uframes_t run = frames;
        const int begin = snd_pcm_mmap_begin(net.playback.handle, &areas, &offset, &run);
        if (begin < 0 || run == 0) {
            net_error(t, begin);
            return false;
        }
        if (offset != net.appl % net.playback.buffer) {
            t.offset_mismatches.fetch_add(1, std::memory_order_relaxed);
        }
        if (source != nullptr && net.playback.channels == kChannels && net.tx_map.identity) {
            // (identity: no direct source is sent, so `direct` is not read.)
            std::memcpy(net.playback.base + offset * net.playback.stride, source, run * net.playback.stride);
            source += run * kChannels;
            if (direct != nullptr) direct += run * kChannels;
        } else if (source != nullptr) {
            // Mapped or widened playback: scatter the 16 outputs (and the direct sources) into the TX
            // slots; unmapped slots carry silence.
            usb16x16::owner::dante_tx::scatter(
                source, direct, run, net.playback.channels, net.tx_map,
                reinterpret_cast<std::int32_t*>(net.playback.base + offset * net.playback.stride));
            source += run * kChannels;
            if (direct != nullptr) direct += run * kChannels;
        } else {
            std::memset(net.playback.base + offset * net.playback.stride, 0, run * net.playback.stride);
        }
        const snd_pcm_sframes_t done = snd_pcm_mmap_commit(net.playback.handle, offset, run);
        if (done <= 0) {
            net_error(t, done);
            return false;
        }
        net.appl += static_cast<std::uint64_t>(done);
        frames -= static_cast<snd_pcm_uframes_t>(done);
        t.tx_frames.fetch_add(static_cast<std::uint64_t>(done), std::memory_order_relaxed);
    }
    return true;
}

// Move the Inferno application pointer forward without writing. What it skips
// is zero already (the clearing rule), so this is how silence of an exact
// length is inserted.
void skip_playback(NetHalf& net, snd_pcm_uframes_t frames) noexcept {
    if (frames == 0) return;
    const snd_pcm_sframes_t moved = snd_pcm_forward(net.playback.handle, frames);
    if (moved > 0) net.appl += static_cast<std::uint64_t>(moved);
}

// Take what the Inferno capture has. With `keep` null everything is discarded;
// otherwise the newest frames (at most kScratchFrames, at the capture's width)
// are copied out and their count returned; the newest copied is capture
// position net.taken - 1. Above the buffer size the ring has been lapped, which the
// plugin does not report: it is counted and only the newest period is kept.
// Returns -1 on a PCM error.
long take_capture(NetHalf& net, std::int32_t* keep, Telemetry& t) noexcept {
    snd_pcm_sframes_t captured = snd_pcm_avail_update(net.capture.handle);
    if (captured < 0) {
        net_error(t, captured);
        return -1;
    }
    if (captured == 0) return 0;
    net.taken += static_cast<std::uint64_t>(captured);
    store_max(t.rx_avail_max, captured);
    t.rx_frames.fetch_add(static_cast<std::uint64_t>(captured), std::memory_order_relaxed);
    if (static_cast<snd_pcm_uframes_t>(captured) > net.capture.buffer) {
        const auto lost = static_cast<std::uint64_t>(captured) - net.capture.period;
        t.rx_resyncs.fetch_add(1, std::memory_order_relaxed);
        t.rx_lost.fetch_add(lost, std::memory_order_relaxed);
        t.resync_report.store(-static_cast<std::int64_t>(lost), std::memory_order_relaxed);
        snd_pcm_forward(net.capture.handle, static_cast<snd_pcm_uframes_t>(lost));
        captured = static_cast<snd_pcm_sframes_t>(net.capture.period);
    }
    if (keep != nullptr && static_cast<std::size_t>(captured) > kScratchFrames) {
        // More than the scratch holds (a stall on a 2048-frame buffer): the oldest go.
        const auto excess = static_cast<snd_pcm_uframes_t>(static_cast<std::size_t>(captured) - kScratchFrames);
        snd_pcm_forward(net.capture.handle, excess);
        captured = static_cast<snd_pcm_sframes_t>(kScratchFrames);
    }
    if (keep == nullptr) {
        snd_pcm_forward(net.capture.handle, static_cast<snd_pcm_uframes_t>(captured));
        return 0;
    }
    long kept = 0;
    auto remaining = static_cast<snd_pcm_uframes_t>(captured);
    while (remaining > 0) {
        const snd_pcm_channel_area_t* areas = nullptr;
        snd_pcm_uframes_t offset = 0;
        snd_pcm_uframes_t run = remaining;
        const int begin = snd_pcm_mmap_begin(net.capture.handle, &areas, &offset, &run);
        if (begin < 0 || run == 0) {
            net_error(t, begin);
            return -1;
        }
        std::memcpy(keep + static_cast<std::size_t>(kept) * net.capture.channels,
                    net.capture.base + offset * net.capture.stride, run * net.capture.stride);
        const snd_pcm_sframes_t done = snd_pcm_mmap_commit(net.capture.handle, offset, run);
        if (done <= 0) {
            net_error(t, done);
            return -1;
        }
        kept += done;
        remaining -= static_cast<snd_pcm_uframes_t>(done);
    }
    return kept;
}

// Where the Dante clock stands against the playback application pointer, with
// the resync and the clearing rule applied. Sets `depth` (frames the pointer is
// ahead of the clock) and `resynced`. False on a PCM error.
bool observe_playback(NetHalf& net, std::int64_t& depth, bool& resynced, Telemetry& t) noexcept {
    resynced = false;
    snd_pcm_sframes_t available = snd_pcm_avail_update(net.playback.handle);
    if (available < 0) {
        net_error(t, available);
        return false;
    }
    depth = static_cast<std::int64_t>(net.playback.buffer) - available;
    store_min(t.tx_depth_min, depth);
    store_max(t.tx_depth_max, depth);
    if (depth < 0) {
        // The clock has passed the pointer. Move the pointer past the clock by
        // a margin (the clock keeps moving while this runs). No prepare, and no
        // thread is touched.
        skip_playback(net, static_cast<snd_pcm_uframes_t>(-depth) + kResyncMargin);
        t.tx_resyncs.fetch_add(1, std::memory_order_relaxed);
        t.tx_lost.fetch_add(static_cast<std::uint64_t>(-depth), std::memory_order_relaxed);
        t.resync_report.store(-depth, std::memory_order_relaxed);
        resynced = true;
        available = snd_pcm_avail_update(net.playback.handle);
        if (available < 0) {
            net_error(t, available);
            return false;
        }
        depth = static_cast<std::int64_t>(net.playback.buffer) - available;
    }

    // Clear behind the clock, less the guard: positions [cleared_to, clock - guard).
    const std::int64_t clock = static_cast<std::int64_t>(net.appl) - depth;
    const std::int64_t clear_until = clock - static_cast<std::int64_t>(net.guard);
    if (clear_until > static_cast<std::int64_t>(net.cleared_to)) {
        const auto span = static_cast<std::uint64_t>(clear_until) - net.cleared_to;
        if (span >= net.playback.buffer) {
            // A stall longer than a lap: nothing in the ring is current.
            std::memset(net.playback.base, 0, net.playback.buffer * net.playback.stride);
        } else {
            clear_ring(net.playback, static_cast<snd_pcm_uframes_t>(net.cleared_to % net.playback.buffer),
                       static_cast<snd_pcm_uframes_t>(span));
        }
        t.cleared.fetch_add(span, std::memory_order_relaxed);
        net.cleared_to = static_cast<std::uint64_t>(clear_until);
    }
    return true;
}

// ---- the USB half: handles ---------------------------------------------------------

struct UsbPcm {
    snd_pcm_t* handle{nullptr};
    snd_pcm_uframes_t period{0};
    snd_pcm_uframes_t buffer{0};
    // Interleaved channels (--usb-channels).
    std::size_t channels{kChannels};
};

// Written by the steward before it hands the gadget to the loop, read by the
// loop only while it is the owner (Telemetry::usb_owner).
struct UsbHandles {
    UsbPcm capture;
    UsbPcm playback;
    pollfd capture_poll[4]{};
    int capture_poll_count{0};
};

// Opens and configures one gadget PCM as the bridge does (packed 24-bit, mmap,
// nonblocking), except that nothing starts by itself. Returns 0 or the ALSA error.
int open_usb(const Options& o, snd_pcm_stream_t stream, UsbPcm& pcm, std::string& stage) {
    int rc = snd_pcm_open(&pcm.handle, o.usb.c_str(), stream, SND_PCM_NONBLOCK);
    if (rc < 0) { pcm.handle = nullptr; stage = "open"; return rc; }
    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_sw_params_t* sw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    unsigned rate = o.rate;
    int dir = 0;
    pcm.period = o.usb_period;
    pcm.buffer = o.usb_buffer;
    pcm.channels = o.usb_channels;
    snd_pcm_uframes_t boundary = 0;
    stage = "hw_params";
    if ((rc = snd_pcm_hw_params_any(pcm.handle, hw)) < 0 ||
        (rc = snd_pcm_hw_params_set_access(pcm.handle, hw, SND_PCM_ACCESS_MMAP_INTERLEAVED)) < 0 ||
        (rc = snd_pcm_hw_params_set_format(pcm.handle, hw, SND_PCM_FORMAT_S24_3LE)) < 0 ||
        (rc = snd_pcm_hw_params_set_channels(pcm.handle, hw, static_cast<unsigned>(pcm.channels))) < 0 ||
        (rc = snd_pcm_hw_params_set_rate_near(pcm.handle, hw, &rate, &dir)) < 0 ||
        (rc = snd_pcm_hw_params_set_period_size_near(pcm.handle, hw, &pcm.period, &dir)) < 0 ||
        (rc = snd_pcm_hw_params_set_buffer_size_near(pcm.handle, hw, &pcm.buffer)) < 0 ||
        (rc = snd_pcm_hw_params(pcm.handle, hw)) < 0) {
        return rc;
    }
    snd_pcm_hw_params_get_period_size(hw, &pcm.period, &dir);
    snd_pcm_hw_params_get_buffer_size(hw, &pcm.buffer);
    if (rate != o.rate || pcm.buffer < o.rx_queue + o.rx_slack + pcm.period) {
        stage = "negotiated sizes";
        return -EINVAL;
    }
    stage = "sw_params";
    if ((rc = snd_pcm_sw_params_current(pcm.handle, sw)) < 0 ||
        (rc = snd_pcm_sw_params_get_boundary(sw, &boundary)) < 0 ||
        (rc = snd_pcm_sw_params_set_avail_min(pcm.handle, sw, pcm.period)) < 0 ||
        (rc = snd_pcm_sw_params_set_start_threshold(pcm.handle, sw, boundary)) < 0 ||
        (rc = snd_pcm_sw_params(pcm.handle, sw)) < 0) {
        return rc;
    }
    return 0;
}

// The gadget's two pitch controls. Steward thread only.
struct PitchControl {
    snd_ctl_t* ctl{nullptr};
    snd_ctl_elem_value_t* capture{nullptr};
    snd_ctl_elem_value_t* playback{nullptr};
    int written_capture{0};
    int written_playback{0};

    static void name(snd_ctl_elem_value_t* value, const char* text) {
        snd_ctl_elem_id_t* id = nullptr;
        snd_ctl_elem_id_alloca(&id);
        snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_PCM);
        snd_ctl_elem_id_set_name(id, text);
        snd_ctl_elem_value_set_id(value, id);
    }
    int open(const std::string& pcm_device) {
        const auto comma = pcm_device.find(',');
        const std::string device = comma == std::string::npos ? pcm_device : pcm_device.substr(0, comma);
        int rc = snd_ctl_open(&ctl, device.c_str(), 0);
        if (rc < 0) { ctl = nullptr; return rc; }
        snd_ctl_elem_value_malloc(&capture);
        snd_ctl_elem_value_malloc(&playback);
        name(capture, "Capture Pitch 1000000");
        name(playback, "Playback Pitch 1000000");
        // Read once so a missing control fails here, not on the first write.
        if ((rc = snd_ctl_elem_read(ctl, capture)) < 0 || (rc = snd_ctl_elem_read(ctl, playback)) < 0) {
            close();
            return rc;
        }
        written_capture = static_cast<int>(snd_ctl_elem_value_get_integer(capture, 0));
        written_playback = static_cast<int>(snd_ctl_elem_value_get_integer(playback, 0));
        return 0;
    }
    // What write() remembers is no longer what the gadget holds: the next write goes through.
    void forget() noexcept { written_capture = written_playback = 0; }
    int write(int capture_pitch, int playback_pitch) {
        if (ctl == nullptr) return 0;
        int first = 0;
        int second = 0;
        if (capture_pitch != written_capture) {
            snd_ctl_elem_value_set_integer(capture, 0, capture_pitch);
            first = snd_ctl_elem_write(ctl, capture);
            if (first >= 0) written_capture = capture_pitch;
        }
        if (playback_pitch != written_playback) {
            snd_ctl_elem_value_set_integer(playback, 0, playback_pitch);
            second = snd_ctl_elem_write(ctl, playback);
            if (second >= 0) written_playback = playback_pitch;
        }
        return first < 0 ? first : (second < 0 ? second : 0);
    }
    void close() {
        if (ctl == nullptr) return;
        // Never leave the gadget pitched for whatever runs next.
        (void)write(kNominalPitch, kNominalPitch);
        snd_ctl_elem_value_free(capture);
        snd_ctl_elem_value_free(playback);
        snd_ctl_close(ctl);
        ctl = nullptr;
    }
};

// The host's rate as the gadget shows it: the controls "Capture Rate" and
// "Playback Rate" on its card, 0 while the host has that interface down. A
// control that cannot be read is its negative ALSA error (a kernel without
// them, or no gadget). Steward thread only: it opens the control device.
// On a control device already open (the pitch control's, while the loop owns
// the gadget: the 100 ms check then costs two reads, not an open and a close).
void read_gadget_rates(snd_ctl_t* const ctl, long& capture, long& playback) {
    const auto read = [ctl](const char* text) -> long {
        snd_ctl_elem_value_t* value = nullptr;
        snd_ctl_elem_value_alloca(&value);
        PitchControl::name(value, text);
        const int rc = snd_ctl_elem_read(ctl, value);
        return rc < 0 ? rc : snd_ctl_elem_value_get_integer(value, 0);
    };
    capture = read("Capture Rate");
    playback = read("Playback Rate");
}
void read_gadget_rates(const std::string& pcm_device, long& capture, long& playback) {
    capture = -ENODEV;
    playback = -ENODEV;
    const auto comma = pcm_device.find(',');
    const std::string device = comma == std::string::npos ? pcm_device : pcm_device.substr(0, comma);
    snd_ctl_t* ctl = nullptr;
    if (snd_ctl_open(&ctl, device.c_str(), 0) < 0) return;
    read_gadget_rates(ctl, capture, playback);
    snd_ctl_close(ctl);
}

// The learned clock offset between runs: one number in a small file, replaced
// whole. Never called on the loop thread.
bool read_ppm_file(const std::string& path, double& ppm) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return false;
    double value = 0.0;
    const bool ok = std::fscanf(f, "%lf", &value) == 1 && value >= -250.0 && value <= 250.0;
    std::fclose(f);
    if (ok) ppm = value;
    return ok;
}

void write_ppm_file(const std::string& path, const Telemetry& t) {
    if (path.empty() || !t.ppm_known.load(std::memory_order_acquire)) return;
    const std::string temporary = path + ".tmp";
    FILE* f = std::fopen(temporary.c_str(), "w");
    if (f == nullptr) return;
    std::fprintf(f, "%.2f\n", static_cast<double>(t.ppm_estimate_milli.load(std::memory_order_relaxed)) / 1000.0);
    std::fclose(f);
    std::rename(temporary.c_str(), path.c_str());
}

struct StewardContext {
    const Options* options;
    Telemetry* telemetry;
    UsbHandles* handles;
};

// Opens, closes and pitches the gadget, so that none of it happens on the
// loop thread: opening a PCM parses ALSA configuration from the SD card. It
// owns the handles while the owner word says so and never otherwise.
void* steward_entry(void* argument) {
    const StewardContext context = *static_cast<StewardContext*>(argument);
    const Options& o = *context.options;
    Telemetry& t = *context.telemetry;
    UsbHandles& usb = *context.handles;
    PitchControl pitch;
    unsigned pitch_epoch_seen{0};
    std::int64_t next_try = 0;
    int last_reported = 1;   // not an ALSA error, so the first failure is printed
    // The host rates last reported as refused, so a refusal is printed once and its end once.
    long refused_capture = 0;
    long refused_playback = 0;
    // When to ask the arbiter again while that refusal stands, and the wait before it (0: never).
    std::int64_t next_request = 0;
    std::int64_t request_wait = 0;
    std::int64_t next_ppm_write = now_ns() + 60000000000LL;
    std::int64_t next_rate_check = 0;
    const auto close_all = [&]() {
        pitch.close();
        if (usb.playback.handle != nullptr) { snd_pcm_close(usb.playback.handle); usb.playback.handle = nullptr; }
        if (usb.capture.handle != nullptr) { snd_pcm_close(usb.capture.handle); usb.capture.handle = nullptr; }
    };
    while (!loop_finished.load(std::memory_order_acquire)) {
        timespec nap{0, 20000000};
        nanosleep(&nap, nullptr);
        if (!t.running.load(std::memory_order_acquire)) continue;
        if (now_ns() >= next_ppm_write) {
            next_ppm_write = now_ns() + 60000000000LL;
            write_ppm_file(o.ppm_file, t);
        }
        const auto owner = static_cast<UsbOwner>(t.usb_owner.load(std::memory_order_acquire));
        if (owner == UsbOwner::loop) {
            const unsigned epoch = t.pitch_epoch.load(std::memory_order_acquire);
            if (epoch != pitch_epoch_seen) {
                pitch_epoch_seen = epoch;
                pitch.forget();
            }
            const int rc = pitch.write(t.wanted_capture_pitch.load(std::memory_order_relaxed),
                                       t.wanted_playback_pitch.load(std::memory_order_relaxed));
            if (rc < 0) t.pitch_write_errors.fetch_add(1, std::memory_order_relaxed);
            // The host's rate, while open too: with the multi-rate gadget a rate
            // change on the Mac never closes the gadget PCM, so the check before
            // opening never ran again and the owner ran a 44.1 kHz host at 48
            // (2026-10-28). A mismatch hands the gadget back, and the check
            // before the next open refuses it and asks the arbiter.
            if (now_ns() >= next_rate_check && !t.usb_rate_changed.load(std::memory_order_acquire)) {
                next_rate_check = now_ns() + kOpenRateCheckNs;
                long host_capture = 0;
                long host_playback = 0;
                // The pitch control's handle is on the same card; open one only without it.
                if (pitch.ctl != nullptr) read_gadget_rates(pitch.ctl, host_capture, host_playback);
                else read_gadget_rates(o.usb, host_capture, host_playback);
                if (usb16x16::owner::judge_gadget_rate(host_capture, host_playback, o.rate) ==
                    usb16x16::owner::GadgetRate::mismatch) {
                    std::printf("USBRATE changed host_capture=%ld host_playback=%ld rate=%u while open; "
                                "handing the USB half back\n", host_capture, host_playback, o.rate);
                    std::fflush(stdout);
                    t.usb_rate_changed.store(true, std::memory_order_release);
                }
            }
            continue;
        }
        if (owner == UsbOwner::steward_closing) {
            close_all();
            std::printf("USBCLOSE reason=%" PRId64 " (%s)\n", t.usb_last_fault.load(std::memory_order_relaxed),
                        snd_strerror(static_cast<int>(t.usb_last_fault.load(std::memory_order_relaxed))));
            std::fflush(stdout);
            next_try = now_ns() + 1000000000LL;
            last_reported = 1;
            t.usb_owner.store(static_cast<int>(UsbOwner::steward_absent), std::memory_order_release);
            continue;
        }
        if (now_ns() < next_try) continue;
        next_try = now_ns() + 1000000000LL;
        // The host's rate first: a host at another rate is never joined (rate_check.hpp).
        long host_capture = 0;
        long host_playback = 0;
        read_gadget_rates(o.usb, host_capture, host_playback);
        const auto host_rate = usb16x16::owner::judge_gadget_rate(host_capture, host_playback, o.rate);
        if (host_rate == usb16x16::owner::GadgetRate::mismatch) {
            const bool changed = host_capture != refused_capture || host_playback != refused_playback;
            // Asked again while the same refusal stands: the arbiter refuses a
            // reversal within 30 s of its last move, and a Mac that went straight
            // back was otherwise left closed until something else asked
            // (2026-10-28). 10 s, doubling to 5 minutes, so a refusal that never
            // lifts costs one arbiter run every 5 minutes.
            const bool again = !changed && request_wait != 0 && now_ns() >= next_request;
            if (changed || again) {
                if (changed) {
                    std::printf("USBRATE refused host_capture=%ld host_playback=%ld rate=%u; the USB half stays closed\n",
                                host_capture, host_playback, o.rate);
                    request_wait = 10000000000LL;
                } else {
                    std::printf("USBRATE still refused host_capture=%ld host_playback=%ld rate=%u; asking again\n",
                                host_capture, host_playback, o.rate);
                    request_wait = std::min<std::int64_t>(request_wait * 2, 300000000000LL);
                }
                next_request = now_ns() + request_wait;
                // Ask the arbiter for the host's rate.
                if (!o.rate_request_file.empty()) {
                    const std::string line = usb16x16::owner::usb_rate_request_line(
                        host_capture, host_playback, o.rate, static_cast<long long>(::time(nullptr)));
                    if (line.empty()) {
                        std::printf("USBRATE no request: the host's rate is not one rate the endpoint could run at\n");
                        request_wait = 0;   // nothing to ask, so nothing to ask again
                    } else if (usb16x16::owner::write_file_atomically(o.rate_request_file, line)) {
                        std::printf("USBRATE requested %.*s from the arbiter in %s\n", static_cast<int>(line.size() - 1),
                                    line.c_str(), o.rate_request_file.c_str());
                    } else {
                        std::printf("USBRATE could not write %s: %s\n", o.rate_request_file.c_str(), std::strerror(errno));
                    }
                } else {
                    request_wait = 0;   // no arbiter to ask
                }
                std::fflush(stdout);
                refused_capture = host_capture;
                refused_playback = host_playback;
            }
            continue;
        }
        if (refused_capture != 0 || refused_playback != 0) {
            std::printf("USBRATE cleared host_capture=%ld host_playback=%ld rate=%u\n", host_capture, host_playback, o.rate);
            std::fflush(stdout);
            refused_capture = 0;
            refused_playback = 0;
            request_wait = 0;
        }
        std::string stage;
        int rc = open_usb(o, SND_PCM_STREAM_CAPTURE, usb.capture, stage);
        if (rc == 0) rc = open_usb(o, SND_PCM_STREAM_PLAYBACK, usb.playback, stage);
        if (rc == 0) {
            stage = "pitch controls";
            rc = pitch.open(o.usb);
        }
        if (rc == 0) {
            stage = "poll descriptors";
            usb.capture_poll_count = snd_pcm_poll_descriptors(usb.capture.handle, usb.capture_poll, 4);
            if (usb.capture_poll_count <= 0) rc = usb.capture_poll_count < 0 ? usb.capture_poll_count : -EIO;
        }
        if (rc < 0) {
            close_all();
            if (rc != last_reported) {
                std::printf("USBOPEN failed stage=%s code=%d (%s); retrying every second\n", stage.c_str(), rc,
                            snd_strerror(rc));
                std::fflush(stdout);
                last_reported = rc;
            }
            continue;
        }
        (void)pitch.write(kNominalPitch, kNominalPitch);
        // The width (channels=32) only when it is not the 16 every earlier line implied.
        std::printf("USBOPEN device=%s capture period=%lu buffer=%lu playback period=%lu buffer=%lu rate=%u host_rate=%s "
                    "host_capture=%ld host_playback=%ld%s\n",
                    o.usb.c_str(), static_cast<unsigned long>(usb.capture.period),
                    static_cast<unsigned long>(usb.capture.buffer), static_cast<unsigned long>(usb.playback.period),
                    static_cast<unsigned long>(usb.playback.buffer), o.rate, usb16x16::owner::gadget_rate_name(host_rate),
                    host_capture, host_playback, usb.capture.channels != kChannels ? " channels=32" : "");
        std::fflush(stdout);
        last_reported = 1;
        // A change seen under the last open was dealt with by the check above.
        t.usb_rate_changed.store(false, std::memory_order_release);
        next_rate_check = now_ns() + kOpenRateCheckNs;
        t.usb_owner.store(static_cast<int>(UsbOwner::loop), std::memory_order_release);
    }
    // The loop has returned; whatever is open is ours to close.
    close_all();
    return nullptr;
}

// ---- the USB half: on the loop thread ------------------------------------------------

struct UsbHalf {
    bool attached{false};
    // Out: gadget capture to Dante.
    TxState tx{TxState::idle};
    unsigned tx_idle_wakes{0};
    unsigned tx_holdoff{0};
    bool tx_restart_due{false};   // the gadget capture is stopped and is started again when the holdoff ends
    usb16x16::owner::DepthFilter tx_filter;
    // Back: Dante to gadget playback.
    bool rx_primed{false};
    bool rx_flowing{false};
    unsigned rx_idle_wakes{0};
    unsigned rx_holdoff{0};
    std::int64_t rx_last_after{0};
    usb16x16::owner::DepthFilter rx_filter;
    std::int64_t next_servo_ns{0};
    usb16x16::owner::PitchPi tx_servo;
    usb16x16::owner::PitchPi rx_servo;
    // --tie-pitch: tx_servo is the one servo, in the outgoing sense; rx_servo mirrors its integral.
    bool tie_pitch{false};
    Scratch tx_scratch{};
    // --usb-channels 32: USB 17-32 of the same frames as tx_scratch (16 a frame), the direct sources.
    Scratch tx_direct{};
    // The return as the gadget takes it: up to 32 a frame.
    std::array<std::int32_t, kScratchFrames * kMaxUsbChannels> rx_scratch{};
    // The gadget's width (--usb-channels).
    std::size_t usb_channels{kChannels};
    std::uint32_t out_zero_run{0};
    std::uint32_t back_zero_run{0};
    // --seq-check: the outgoing direction as the gadget delivers it, the return as Inferno delivers it.
    usb16x16::owner::SeqCheck<kChannels> seq_out;
    usb16x16::owner::SeqCheck<kChannels> seq_back;
    // --chan-holes: zero runs per channel in the return as Inferno delivers it.
    usb16x16::owner::ChanHoles<kChannels> holes_back;
    // --chan-holes-out: zero runs per channel as the gadget delivers them (tx_scratch, 16 wide).
    usb16x16::owner::ChanHoles<kChannels> holes_out;
    // The DSP stage on the outgoing direction; null without --dsp-preset.
    usb16x16::owner::OutDsp* dsp{nullptr};
    // The level meters; null without --meter-file.
    usb16x16::owner::OwnerMeters* meters{nullptr};
    // The monitor-in tap: meters and a preset with a monitor section.
    bool monitor_tap{false};
    // The fade from silence at each prime (10 ms at --rate); used only with a monitor section.
    std::uint32_t monitor_prime_frames{480};
    // The monitor control, for net_sources_active(); null with --no-monitor.
    const usb16x16::owner::monitor::MonitorControl* monitor_ctl{nullptr};
    // The host's return selector: the map in force (the loop's copy) and where new ones come from.
    usb16x16::owner::usb_return::ReturnMap* return_ring{nullptr};
    usb16x16::owner::usb_return::Map return_map{usb16x16::owner::usb_return::identity_map()};
    // The last block committed to Dante was the stage's output with the Dante
    // side mixed in (an idle render or a mixed host block): the stage is
    // running on the Dante side, so a prime keeps it going rather than reset it.
    bool net_rendering{false};
    // --open-phase: frames the host sent since the outgoing direction left idle,
    // frames queued to the gadget since the last prime, and the sampling window.
    bool open_phase{false};
    std::int64_t out_count{0};
    std::int64_t in_written{0};
    std::int64_t phase_since_ns{0};
    std::int64_t phase_window_ns{0};
    std::int64_t phase_sum{0};
    std::int64_t phase_n{0};
    std::int64_t phase_min{0};
    std::int64_t phase_max{0};
    // --prime-drop: frames of the first block the outgoing prime drops; -1 lands it at the lead.
    long prime_drop{-1};
    // --capture-drain: the capture PCM is restarted when the outgoing direction goes idle.
    bool capture_drain{false};
    // --starve-floor: the floor (0 off), the owner's rate, this wake's loop time (set in service()
    // only when on), and the end of the next wait for the gadget capture after a ride-through
    // (0: the tick). The loop takes the deadline at each wait, so it shortens that one wait only.
    std::int64_t starve_floor{0};
    bool starve_wait38{false};   // --starve-wait38: the ride-through wait aimed at 38 (starve_decide_wait38)
    unsigned starve_rate{48000};
    std::int64_t starve_now{0};
    std::int64_t tx_wait_deadline{0};
    // --prime-pair: on; the next armed block is the first since idle -> armed; the frames idle
    // discarded; and this wake deferred a prime, so the end-of-wake idle top-up is skipped.
    bool prime_pair{false};
    bool prime_return{false};
    bool prime_anchor{false};   // --prime-anchor (prime_anchor.hpp)
    // --prime-anchor: the start of this wake, and of the last wake on which service_rx wrote. Wake
    // starts, not the times of the queue reads: the work between a wake and its read varies by tens
    // of microseconds (four frames at 96 kHz, 2026-12-13), and the frames written are a wake's newest.
    std::int64_t wake_ns{0};
    std::int64_t rx_write_ns{0};
    usb16x16::owner::ReturnPrime return_prime;
    bool tx_pair_first{false};
    std::int64_t tx_idle_block{0};
    bool tx_hold_pointer{false};
    std::int64_t rx_target{0};   // --rx-queue, for the rule
    // PRIMETRACE: the wakes from the first block to the prime (us, frames, depth, clock, IN taken).
    int trace_n{0};
    std::int64_t trace_t0{0}, trace_c0{0}, trace_k0{0};
    std::int64_t trace[Telemetry::kPrimeTrace][5]{};
    // --impulse-trace: the latest onset sent (host index, playback position) and the edge states.
    bool impulse_trace{false};
    std::int64_t sent_k{-1};
    std::int64_t sent_p{0};
    bool out_above{false};
    bool back_above{false};
    // --flow-trace: the wake's loop time (set first thing in service()), the rate the
    // periods are timed at, and each direction's reference times (0: none yet).
    bool flow_trace{false};
    unsigned flow_rate{48000};
    std::int64_t flow_now{0};
    std::int64_t flow_out_ref{0};        // the session's last prime, or its arming before the first
    std::int64_t flow_out_block{0};      // the session's last non-zero block
    std::int64_t flow_out_interval{0};   // this wake's block after the one before
    std::int64_t flow_back_ref{0};       // the return began to flow
    std::int64_t flow_back_pull{0};      // the last non-zero pull since the prime
};

// --flow-trace: the time since `ref`, or 0 if there is none yet.
std::int64_t flow_since(const UsbHalf& usb, std::int64_t ref) noexcept { return ref != 0 ? usb.flow_now - ref : 0; }

// --flow-trace, the loop's side of each direction. Out entries carry the host
// frames of the session so far; back entries the frames written since the prime.
void flow_out(UsbHalf& usb, Telemetry& t, FlowKind kind, std::int64_t frames, std::int64_t depth,
              std::int64_t interval_ns) noexcept {
    flow_record(t.flow_out, kind, usb.flow_now, usb.flow_now - usb.flow_out_ref, frames, depth, interval_ns, usb.out_count);
}
void flow_back(UsbHalf& usb, Telemetry& t, FlowKind kind, std::int64_t frames, std::int64_t queue,
               std::int64_t interval_ns) noexcept {
    flow_record(t.flow_back, kind, usb.flow_now, usb.rx_flowing ? usb.flow_now - usb.flow_back_ref : 0, frames, queue,
                interval_ns, usb.in_written);
}

// --flow-trace: a non-zero block out, before the state machine acts on it. The
// loop waits on the gadget capture (avail_min one period) while a session is
// armed or flowing, so each block is read on the wake the period completes: a
// period apart, give or take the wake's latency. Hence 1.5 and 0.5 periods:
// a block the host never sent shows as two periods, and a late wake shows as a
// long interval followed by a short one, or as a double block.
void flow_block(UsbHalf& usb, const UsbHandles& handles, Telemetry& t, long frames, std::int64_t depth) noexcept {
    const std::int64_t now = usb.flow_now;
    if (usb.tx == TxState::idle) {
        usb.flow_out_ref = now;
        usb.flow_out_block = now;
        usb.flow_out_interval = 0;
        flow_out(usb, t, FlowKind::armed, frames, depth, 0);
        return;
    }
    const std::int64_t interval = now - usb.flow_out_block;
    usb.flow_out_block = now;
    usb.flow_out_interval = interval;
    const auto period = static_cast<std::int64_t>(handles.capture.period);
    const std::int64_t nominal = period * 1000000000LL / static_cast<std::int64_t>(usb.flow_rate);
    FlowKind kind;
    if (frames != period) kind = FlowKind::block_frames;
    else if (2 * interval > 3 * nominal) kind = FlowKind::block_late;
    else if (2 * interval < nominal) kind = FlowKind::block_early;
    else return;
    flow_out(usb, t, kind, frames, depth, interval);
}

// --flow-trace: a non-zero pull by the host back, before the state is changed for it.
// The loop wakes about a gadget period apart, and the host pulls a period's
// frames a period, so the pulls are timed like the blocks out.
void flow_pull(UsbHalf& usb, const UsbHandles& handles, Telemetry& t, std::int64_t pulled, std::int64_t queue) noexcept {
    const std::int64_t now = usb.flow_now;
    const std::int64_t interval = usb.flow_back_pull != 0 ? now - usb.flow_back_pull : 0;
    usb.flow_back_pull = now;
    if (!usb.rx_flowing) {
        usb.flow_back_ref = now;
        flow_back(usb, t, FlowKind::flowing, pulled, queue, interval);
        return;
    }
    const auto period = static_cast<std::int64_t>(handles.playback.period);
    const std::int64_t nominal = period * 1000000000LL / static_cast<std::int64_t>(usb.flow_rate);
    FlowKind kind;
    if (interval != 0 && 2 * interval > 3 * nominal) kind = FlowKind::pull_late;
    else if (interval != 0 && 2 * interval < nominal) kind = FlowKind::pull_early;
    else if (2 * pulled > 3 * period) kind = FlowKind::pull_big;
    else return;
    flow_back(usb, t, kind, pulled, queue, interval);
}

// --impulse-trace: channel 1 above a quarter of the spike's half-scale impulse (S32 units).
constexpr std::int32_t kImpulseThreshold = 0x10000000;

// Onsets in `n` frames the host sent, frame i being host index k0 + i at playback position p0 + i.
void trace_sent(UsbHalf& usb, const std::int32_t* frames, long n, std::int64_t k0, std::int64_t p0) noexcept {
    for (long i = 0; i < n; ++i) {
        const std::int32_t s = frames[static_cast<std::size_t>(i) * kChannels];
        const bool above = s >= kImpulseThreshold || s <= -kImpulseThreshold;
        if (above && !usb.out_above) {
            usb.sent_k = k0 + i;
            usb.sent_p = p0 + i;
        }
        usb.out_above = above;
    }
}

// Onsets in `n` frames Dante returned, frame i at capture position q0 + i; frames from `first`
// on are written to the gadget queue at index w0 + (i - first), the others dropped.
// `stride`: channels a frame (the gadget's width).
void trace_returned(UsbHalf& usb, const std::int32_t* frames, long n, std::int64_t q0, long first, std::int64_t w0,
                    std::size_t stride, Telemetry& t) noexcept {
    for (long i = 0; i < n; ++i) {
        const std::int32_t s = frames[static_cast<std::size_t>(i) * stride];
        const bool above = s >= kImpulseThreshold || s <= -kImpulseThreshold;
        if (above && !usb.back_above && i >= first && usb.sent_k >= 0) {
            const std::int64_t q = q0 + i;
            if (q > usb.sent_p && q - usb.sent_p < 4800) {
                t.impulse_k.store(usb.sent_k, std::memory_order_relaxed);
                t.impulse_p.store(usb.sent_p, std::memory_order_relaxed);
                t.impulse_q.store(q, std::memory_order_relaxed);
                t.impulse_w.store(w0 + (i - first), std::memory_order_relaxed);
                t.impulse_count.fetch_add(1, std::memory_order_release);
            }
        }
        usb.back_above = above;
    }
}

void set_tx_state(UsbHalf& usb, TxState state, Telemetry& t) noexcept {
    usb.tx = state;
    if (state == TxState::idle) usb.out_count = 0;
    if (state != TxState::armed) usb.return_prime = {};
    t.tx_state.store(static_cast<int>(state), std::memory_order_relaxed);
    usb.tx_filter.restart();
    if (usb.tie_pitch) {
        // Tied: both controls keep the one value while the return flows; nominal when neither flows.
        if (state != TxState::flow && !usb.rx_flowing) {
            t.wanted_capture_pitch.store(kNominalPitch, std::memory_order_relaxed);
            t.wanted_playback_pitch.store(kNominalPitch, std::memory_order_relaxed);
        }
        return;
    }
    if (state != TxState::flow) t.wanted_capture_pitch.store(kNominalPitch, std::memory_order_relaxed);
}

void set_rx_flowing(UsbHalf& usb, bool flowing, Telemetry& t) noexcept {
    usb.rx_flowing = flowing;
    t.rx_flowing.store(flowing, std::memory_order_relaxed);
    usb.rx_filter.restart();
    if (usb.tie_pitch) {
        if (!flowing && usb.tx != TxState::flow) {
            t.wanted_capture_pitch.store(kNominalPitch, std::memory_order_relaxed);
            t.wanted_playback_pitch.store(kNominalPitch, std::memory_order_relaxed);
        }
        return;
    }
    if (!flowing) t.wanted_playback_pitch.store(kNominalPitch, std::memory_order_relaxed);
}

// --tie-pitch: both controls from the one servo's output, and the mirror kept.
void store_tied_pitch(UsbHalf& usb, Telemetry& t) noexcept {
    usb.rx_servo.restart(-usb.tx_servo.integral());
    t.wanted_capture_pitch.store(usb16x16::owner::pitch_value(usb.tx_servo.output(), -1), std::memory_order_relaxed);
    t.wanted_playback_pitch.store(usb16x16::owner::pitch_value(-usb.tx_servo.output(), +1), std::memory_order_relaxed);
}

// Hand the gadget back to the steward to be closed and looked for again.
void detach_usb(UsbHalf& usb, std::int64_t code, Telemetry& t) noexcept {
    if (usb.flow_trace) {
        if (usb.tx != TxState::idle) flow_out(usb, t, FlowKind::idle_detach, code, 0, flow_since(usb, usb.flow_out_block));
        if (usb.rx_flowing) flow_back(usb, t, FlowKind::stop_detach, code, 0, flow_since(usb, usb.flow_back_pull));
    }
    usb.attached = false;
    usb.rx_primed = false;
    set_tx_state(usb, TxState::idle, t);
    set_rx_flowing(usb, false, t);
    t.usb_last_fault.store(code, std::memory_order_relaxed);
    t.usb_detaches.fetch_add(1, std::memory_order_relaxed);
    t.usb_owner.store(static_cast<int>(UsbOwner::steward_closing), std::memory_order_release);
}

// A gadget capture error: the outgoing direction stops, and the PCM is
// stopped now and started again when the holdoff ends (service_tx). Started
// here, as it was until 2026-10-11, it ran unread through a holdoff five
// times as long as its buffer, overran, and faulted again at the first read,
// for ever: one loop stall with a host sending and the outgoing direction
// never came back (2,500 faults in two minutes, RESULTS.md). Nothing here
// touches an Inferno handle.
void capture_fault(UsbHalf& usb, UsbHandles& handles, std::int64_t code, Telemetry& t) noexcept {
    t.usb_capture_faults.fetch_add(1, std::memory_order_relaxed);
    t.usb_last_fault.store(code, std::memory_order_relaxed);
    set_tx_state(usb, TxState::idle, t);
    usb.tx_idle_wakes = 0;
    usb.tx_holdoff = kFaultHoldoffWakes;
    usb.tx_restart_due = true;
    snd_pcm_drop(handles.capture.handle);
    // A gadget that has gone is handed back at once, as before, not after the holdoff.
    if (code == -ENODEV) detach_usb(usb, code, t);
}

void playback_fault(UsbHalf& usb, UsbHandles& handles, std::int64_t code, Telemetry& t) noexcept {
    if (usb.flow_trace && usb.rx_flowing) flow_back(usb, t, FlowKind::stop_fault, code, 0, flow_since(usb, usb.flow_back_pull));
    t.usb_playback_faults.fetch_add(1, std::memory_order_relaxed);
    t.usb_last_fault.store(code, std::memory_order_relaxed);
    set_rx_flowing(usb, false, t);
    usb.rx_primed = false;
    usb.rx_idle_wakes = 0;
    usb.rx_holdoff = kFaultHoldoffWakes;
    snd_pcm_drop(handles.playback.handle);
    const int rc = snd_pcm_prepare(handles.playback.handle);
    if (rc < 0) detach_usb(usb, rc, t);
}

// Gadget capture (packed 24-bit) into interleaved S32, newest frames last:
// channels 1-16 into `destination`, and at 32 channels 17-32 into `direct`
// (16 a frame, the same frames). Returns frames read, 0 for none, or a
// negative ALSA error.
long read_gadget(UsbPcm& pcm, std::int32_t* destination, std::int32_t* direct) noexcept {
    snd_pcm_sframes_t available = snd_pcm_avail_update(pcm.handle);
    if (available <= 0) return available == -EAGAIN ? 0 : static_cast<long>(available);
    if (static_cast<std::size_t>(available) > kScratchFrames) {
        // More than the scratch holds can only follow a long stall: keep the newest.
        const snd_pcm_sframes_t skipped = snd_pcm_forward(pcm.handle, static_cast<snd_pcm_uframes_t>(available) - kScratchFrames);
        if (skipped < 0) return static_cast<long>(skipped);
        available = static_cast<snd_pcm_sframes_t>(kScratchFrames);
    }
    long total = 0;
    auto remaining = static_cast<snd_pcm_uframes_t>(available);
    while (remaining > 0) {
        const snd_pcm_channel_area_t* areas = nullptr;
        snd_pcm_uframes_t offset = 0;
        snd_pcm_uframes_t run = remaining;
        const int begin = snd_pcm_mmap_begin(pcm.handle, &areas, &offset, &run);
        if (begin < 0) return begin == -EAGAIN ? total : begin;
        if (run == 0) break;
        // Frame-outer, so each frame's sixteen outputs are written contiguously.
        const std::size_t width = pcm.channels;
        const std::uint8_t* source[kMaxUsbChannels];
        std::size_t step[kMaxUsbChannels];
        for (unsigned channel = 0; channel < width; ++channel) {
            source[channel] = static_cast<const std::uint8_t*>(areas[channel].addr) +
                              (areas[channel].first + offset * areas[channel].step) / 8;
            step[channel] = areas[channel].step / 8;
        }
        std::int32_t* out = destination + static_cast<std::size_t>(total) * kChannels;
        for (snd_pcm_uframes_t frame = 0; frame < run; ++frame, out += kChannels) {
            for (unsigned channel = 0; channel < kChannels; ++channel) {
                const std::uint8_t* const in = source[channel] + frame * step[channel];
                // 24 bits into the top of 32, low byte zero: what the Dante side carries.
                out[channel] = static_cast<std::int32_t>((static_cast<std::uint32_t>(in[0]) << 8) |
                                                         (static_cast<std::uint32_t>(in[1]) << 16) |
                                                         (static_cast<std::uint32_t>(in[2]) << 24));
            }
        }
        if (width > kChannels) {
            // USB 17-32, the direct sources, the same way into their own 16-wide block.
            std::int32_t* high = direct + static_cast<std::size_t>(total) * kChannels;
            for (snd_pcm_uframes_t frame = 0; frame < run; ++frame, high += kChannels) {
                for (unsigned channel = kChannels; channel < width; ++channel) {
                    const std::uint8_t* const in = source[channel] + frame * step[channel];
                    high[channel - kChannels] = static_cast<std::int32_t>((static_cast<std::uint32_t>(in[0]) << 8) |
                                                                          (static_cast<std::uint32_t>(in[1]) << 16) |
                                                                          (static_cast<std::uint32_t>(in[2]) << 24));
                }
            }
        }
        const snd_pcm_sframes_t done = snd_pcm_mmap_commit(pcm.handle, offset, run);
        if (done < 0) return static_cast<long>(done);
        total += done;
        remaining -= static_cast<snd_pcm_uframes_t>(done);
    }
    return total;
}

// Interleaved S32 (or silence when null), pcm.channels a frame, into the gadget
// playback queue as packed 24-bit. Returns frames written or a negative ALSA error.
long write_gadget(UsbPcm& pcm, const std::int32_t* source, snd_pcm_uframes_t frames) noexcept {
    const std::size_t width = pcm.channels;
    long total = 0;
    while (frames > 0) {
        const snd_pcm_channel_area_t* areas = nullptr;
        snd_pcm_uframes_t offset = 0;
        snd_pcm_uframes_t run = frames;
        const int begin = snd_pcm_mmap_begin(pcm.handle, &areas, &offset, &run);
        if (begin < 0) return begin;
        if (run == 0) return -ENOSPC;
        std::uint8_t* out[kMaxUsbChannels];
        std::size_t step[kMaxUsbChannels];
        // Packed interleaved (the gadget's layout): every channel in one buffer, three bytes
        // apart, frames 3 * width bytes apart, so a run is one contiguous span.
        bool packed = true;
        for (unsigned channel = 0; channel < width; ++channel) {
            out[channel] = static_cast<std::uint8_t*>(areas[channel].addr) +
                           (areas[channel].first + offset * areas[channel].step) / 8;
            step[channel] = areas[channel].step / 8;
            packed = packed && areas[channel].addr == areas[0].addr && areas[channel].step == width * 24 &&
                     areas[channel].first == areas[0].first + channel * 24 && areas[0].first % 8 == 0;
        }
        if (source == nullptr && packed) {
            // Silence: zeros over the whole span at once.
            std::memset(out[0], 0, static_cast<std::size_t>(run) * width * 3);
        } else if (source == nullptr) {
            for (snd_pcm_uframes_t frame = 0; frame < run; ++frame) {
                for (unsigned channel = 0; channel < width; ++channel) {
                    std::uint8_t* const o = out[channel] + frame * step[channel];
                    o[0] = 0;
                    o[1] = 0;
                    o[2] = 0;
                }
            }
        } else {
            // Frame-outer, so each frame's inputs are read contiguously.
            const std::int32_t* in = source + static_cast<std::size_t>(total) * width;
            for (snd_pcm_uframes_t frame = 0; frame < run; ++frame, in += width) {
                for (unsigned channel = 0; channel < width; ++channel) {
                    const auto sample = static_cast<std::uint32_t>(in[channel]);
                    std::uint8_t* const o = out[channel] + frame * step[channel];
                    o[0] = static_cast<std::uint8_t>(sample >> 8);
                    o[1] = static_cast<std::uint8_t>(sample >> 16);
                    o[2] = static_cast<std::uint8_t>(sample >> 24);
                }
            }
        }
        const snd_pcm_sframes_t done = snd_pcm_mmap_commit(pcm.handle, offset, run);
        if (done < 0) return static_cast<long>(done);
        total += done;
        frames -= static_cast<snd_pcm_uframes_t>(done);
    }
    return total;
}

// Peak of channels 1 and 2 over a block of interleaved S32 (`stride` a frame), into two atomics.
void observe_peaks(const std::int32_t* block, long frames, std::size_t stride, std::atomic<std::int32_t>& first,
                   std::atomic<std::int32_t>& second) noexcept {
    std::int32_t peak_1 = 0;
    std::int32_t peak_2 = 0;
    for (long frame = 0; frame < frames; ++frame) {
        const std::int32_t a = block[static_cast<std::size_t>(frame) * stride] >> 8;
        const std::int32_t b = block[static_cast<std::size_t>(frame) * stride + 1] >> 8;
        peak_1 = std::max(peak_1, a < 0 ? -a : a);
        peak_2 = std::max(peak_2, b < 0 ? -b : b);
    }
    if (peak_1 > first.load(std::memory_order_relaxed)) first.store(peak_1, std::memory_order_relaxed);
    if (peak_2 > second.load(std::memory_order_relaxed)) second.store(peak_2, std::memory_order_relaxed);
}

void add_meter_cost(Telemetry& t, std::int64_t spent) noexcept {
    store_max(t.meter_ns_max, spent);
    t.meter_ns_total.fetch_add(static_cast<std::uint64_t>(spent), std::memory_order_relaxed);
    t.meter_calls.fetch_add(1, std::memory_order_relaxed);
}

// `direct` (both): USB 17-32 of the same frames with --usb-channels 32, or null.
// The usb-capture tap stays the 16 programme channels.
void observe_tx_direct_s32(UsbHalf& usb, NetHalf& net, const std::int32_t* block, std::size_t frames,
                           const std::int32_t* direct = nullptr) noexcept {
    if (usb.meters == nullptr || frames == 0 || frames > kScratchFrames) return;
    const std::size_t width = usb.meters->dante_playback.channels();
    if (net.tx_map.identity && width == kChannels) {
        usb.meters->observe(block, frames, usb.meters->usb_capture, &usb.meters->dante_playback);
        return;
    }
    usb.meters->observe(block, frames, usb.meters->usb_capture);
    usb16x16::owner::dante_tx::scatter(block, direct, frames, width, net.tx_map, net.tx_meter_s32.data());
    usb.meters->observe(net.tx_meter_s32.data(), frames, usb.meters->dante_playback);
}

void observe_dante_playback_float(UsbHalf& usb, NetHalf& net, const float* block, std::size_t frames,
                                  const std::int32_t* direct = nullptr) noexcept {
    if (usb.meters == nullptr || frames == 0 || frames > kScratchFrames) return;
    const std::size_t width = usb.meters->dante_playback.channels();
    if (net.tx_map.identity && width == kChannels) {
        usb.meters->dante_playback.observe(block, frames);
        return;
    }
    const float* direct_float = nullptr;
    if (direct != nullptr) {
        // The direct sources never pass the stage: the same conversion it uses, for the tap only.
        for (std::size_t i = 0; i < frames * kChannels; ++i) net.tx_direct_float[i] = usb16x16::s32_to_float(direct[i]);
        direct_float = net.tx_direct_float.data();
    }
    usb16x16::owner::dante_tx::scatter_float(block, direct_float, frames, width, net.tx_map, net.tx_meter_float.data());
    usb.meters->dante_playback.observe(net.tx_meter_float.data(), frames);
}

// The outgoing block through the DSP stage, in place, and past the two
// outgoing meters, each with what it cost. Without a preset the block is not
// changed and both meters see the same samples. `direct` (--usb-channels 32)
// is not processed; it is only shown to the dante-playback tap.
void run_dsp(UsbHalf& usb, NetHalf& net, std::int32_t* block, std::int64_t frames, Telemetry& t,
             const std::int32_t* direct = nullptr) noexcept {
    const auto count = static_cast<std::size_t>(frames);
    if (usb.dsp == nullptr || !usb.dsp->ready(count)) {
        if (usb.meters != nullptr) {
            const std::int64_t before = now_ns();
            observe_tx_direct_s32(usb, net, block, count, direct);
            add_meter_cost(t, now_ns() - before);
        }
        return;
    }
    if (usb.meters == nullptr) {
        // No taps: one span, two clock reads (monitor_tap needs meters, so none here).
        const std::int64_t t0 = now_ns();
        usb.dsp->to_float(block, count);
        usb.dsp->filter(count);
        usb.dsp->monitor_gains(count);
        usb.dsp->from_float(block, count);
        const std::int64_t spent = now_ns() - t0;
        store_max(t.dsp_ns_max, spent);
        t.dsp_ns_total.fetch_add(static_cast<std::uint64_t>(spent), std::memory_order_relaxed);
        t.dsp_calls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const std::int64_t t0 = now_ns();
    usb.dsp->to_float(block, count);
    const std::int64_t t1 = now_ns();
    usb.meters->usb_capture.observe(usb.dsp->floats(), count);
    const std::int64_t t2 = now_ns();
    usb.dsp->filter(count);
    if (!usb.dsp->stage().monitor_strips().empty()) {
        const std::size_t n_mon = usb.dsp->stage().monitor_strips().count();
        for (std::size_t i = 0; i < n_mon; ++i) {
            usb.meters->observe_monitor_gr(i, usb.dsp->stage().monitor_strip_gr(i), count);
        }
    }
    // The monitor-in tap (pre-fader) between the stage and the monitor gains,
    // timed on its own so it counts as meter cost, not DSP cost; two clock
    // reads more a block, and only with a monitor section and meters.
    std::int64_t tap = 0;
    if (usb.monitor_tap) {
        const std::int64_t before = now_ns();
        usb.meters->monitor_in.observe(usb.dsp->floats(), count);
        tap = now_ns() - before;
    }
    // The monitor block after the stage, inside the timed span, so its cost
    // is part of dsp_us_max.
    usb.dsp->monitor_gains(count);
    const std::int64_t t3 = now_ns();
    observe_dante_playback_float(usb, net, usb.dsp->floats(), count, direct);
    const std::int64_t t4 = now_ns();
    usb.dsp->from_float(block, count);
    // dsp_us = to_float + filter + monitor_gains + from_float; the taps are meter cost.
    const std::int64_t spent = (t1 - t0) + (t3 - t2 - tap) + (now_ns() - t4);
    store_max(t.dsp_ns_max, spent);
    t.dsp_ns_total.fetch_add(static_cast<std::uint64_t>(spent), std::memory_order_relaxed);
    t.dsp_calls.fetch_add(1, std::memory_order_relaxed);
    add_meter_cost(t, (t2 - t1) + tap + (t4 - t3));
}

// Whether this wake mixes the Dante side: a preset with a Dante source, the
// ring calibrated, and the monitor control saying one is audible (or still
// ramping down). Without it every path is the one it always was.
bool net_mixing(const UsbHalf& usb, const NetHalf& net) noexcept {
    return net.ring_enabled && usb.dsp != nullptr && usb.monitor_ctl != nullptr && net.ring.calibrated() &&
           usb.monitor_ctl->net_sources_active();
}

// The wide path (dsp_path.hpp, process_wide): `frames` of the host's block
// (`usb`, or null with the host idle) and the ring's frames for the same
// playback positions (`ring`, net.ring.channels() wide) through the stage and
// the monitor gains into 16 channels at `out` (which may be `usb`), past the
// taps as run_dsp passes them. Only when usb.dsp->ready(frames). `direct` as run_dsp's.
void run_dsp_wide(UsbHalf& usb, NetHalf& net, const std::int32_t* usb_block, const std::int32_t* ring,
                  std::int32_t* out, std::size_t frames, Telemetry& t, const std::int32_t* direct = nullptr) noexcept {
    usb16x16::owner::OutDsp& dsp = *usb.dsp;
    const std::int64_t t0 = now_ns();
    std::int64_t taps = 0;
    if (usb.meters != nullptr && usb_block != nullptr) {
        usb.meters->observe(usb_block, frames, usb.meters->usb_capture);
        taps += now_ns() - t0;
    }
    dsp.to_float_wide(usb_block, ring, net.ring.channels(), frames);
    dsp.filter_wide(frames);
    if (usb.meters != nullptr && !dsp.stage().monitor_strips().empty()) {
        const std::size_t n_mon = dsp.stage().monitor_strips().count();
        for (std::size_t i = 0; i < n_mon; ++i) {
            usb.meters->observe_monitor_gr(i, dsp.stage().monitor_strip_gr(i), frames);
        }
    }
    if (usb.monitor_tap) {
        const std::int64_t before = now_ns();
        usb.meters->monitor_in.observe(dsp.wide_floats(), frames);
        taps += now_ns() - before;
    }
    dsp.talkback_wide(ring, net.ring.channels(), frames);
    dsp.monitor_gains_wide(frames);
    if (usb.meters != nullptr) {
        const std::int64_t before = now_ns();
        observe_dante_playback_float(usb, net, dsp.wide_floats(), frames, direct);
        taps += now_ns() - before;
    }
    dsp.from_float_wide(out, frames);
    const std::int64_t spent = now_ns() - t0 - taps;
    store_max(t.dsp_ns_max, spent);
    t.dsp_ns_total.fetch_add(static_cast<std::uint64_t>(spent), std::memory_order_relaxed);
    t.dsp_calls.fetch_add(1, std::memory_order_relaxed);
    if (usb.meters != nullptr) add_meter_cost(t, taps);
}

// Commit `frames` at the Inferno pointer rendered from the ring with the host
// silent (an idle top-up, or a prime's skip while the Dante side plays), in
// blocks the stage takes. False only on an Inferno error.
bool render_net(NetHalf& net, UsbHalf& usb, snd_pcm_uframes_t frames, Telemetry& t) noexcept {
    const std::size_t most = std::min<std::size_t>(kScratchFrames, usb16x16::owner::OutDsp::kMaxFrames);
    while (frames > 0) {
        const std::size_t n = std::min<std::size_t>(frames, most);
        net.ring.read(net.appl, net.ring_block.data(), n);
        run_dsp_wide(usb, net, nullptr, net.ring_block.data(), net.render.data(), n, t);
        if (!commit_playback(net, net.render.data(), static_cast<snd_pcm_uframes_t>(n), t)) return false;
        t.net_render_frames.fetch_add(n, std::memory_order_relaxed);
        frames -= static_cast<snd_pcm_uframes_t>(n);
    }
    usb.net_rendering = true;
    return true;
}

constexpr std::uint32_t kHoleMinFrames = 8;
constexpr std::uint32_t kHoleMaxFrames = 4800;

// Count runs of all-zero frames that end in signal (see Telemetry::out_holes). `run` carries
// the open run from block to block; a run longer than kHoleMaxFrames is silence, not a hole.
// Channels 1-16 of frames `stride` wide.
void observe_holes(const std::int32_t* block, long frames, std::size_t stride, std::uint32_t& run,
                   std::atomic<std::uint64_t>& count, std::atomic<std::uint32_t>& longest) noexcept {
    for (long frame = 0; frame < frames; ++frame) {
        const std::int32_t* samples = block + static_cast<std::size_t>(frame) * stride;
        std::int32_t any = 0;
        for (unsigned channel = 0; channel < kChannels; ++channel) any |= samples[channel];
        if (any == 0) {
            if (run <= kHoleMaxFrames) ++run;
            continue;
        }
        if (run >= kHoleMinFrames && run <= kHoleMaxFrames) {
            count.fetch_add(1, std::memory_order_relaxed);
            if (run > longest.load(std::memory_order_relaxed)) longest.store(run, std::memory_order_relaxed);
        }
        run = 0;
    }
}

// PRIMETRACE (with --impulse-trace): one wake of the outgoing direction from the first block to the prime.
void trace_wake(UsbHalf& usb, const NetHalf& net, long frames, std::int64_t depth, bool first) noexcept {
    if (!usb.impulse_trace) return;
    const std::int64_t now = now_ns();
    const std::int64_t clock = static_cast<std::int64_t>(net.appl) - depth;
    const std::int64_t taken = usb.in_written - usb.rx_last_after;
    if (first) {
        usb.trace_n = 0;
        usb.trace_t0 = now;
        usb.trace_c0 = clock;
        usb.trace_k0 = taken;
    }
    if (usb.trace_n >= Telemetry::kPrimeTrace) return;
    std::int64_t* e = usb.trace[usb.trace_n++];
    e[0] = (now - usb.trace_t0) / 1000;
    e[1] = frames;
    e[2] = depth;
    e[3] = clock - usb.trace_c0;
    e[4] = taken - usb.trace_k0;
}

void publish_trace(const UsbHalf& usb, Telemetry& t) noexcept {
    if (!usb.impulse_trace) return;
    for (int i = 0; i < usb.trace_n; ++i) {
        for (int f = 0; f < 5; ++f) t.prime_trace[i][f].store(usb.trace[i][f], std::memory_order_relaxed);
    }
    t.prime_trace_n.store(usb.trace_n, std::memory_order_relaxed);
    t.prime_trace_c0.store(usb.trace_c0, std::memory_order_relaxed);
    t.prime_trace_seq.fetch_add(1, std::memory_order_release);
}

// Out, one wake. `depth` is the Inferno playback depth as observed this wake
// and is updated by what is written. False only on an Inferno error.
bool service_tx(UsbHalf& usb, UsbHandles& handles, NetHalf& net, std::int64_t& depth, bool resynced,
                Telemetry& t) noexcept {
    if (usb.tx_holdoff > 0) {
        if (--usb.tx_holdoff == 0 && usb.tx_restart_due) {
            usb.tx_restart_due = false;
            int rc = snd_pcm_prepare(handles.capture.handle);
            if (rc == 0) rc = snd_pcm_start(handles.capture.handle);
            if (rc < 0) detach_usb(usb, rc, t);
        }
        return true;
    }
    const long frames = read_gadget(handles.capture, usb.tx_scratch.data(), usb.tx_direct.data());
    // USB 17-32 of the same frames, or null at 16.
    const std::int32_t* const direct = usb.usb_channels > kChannels ? usb.tx_direct.data() : nullptr;
    if (frames < 0) {
        if (usb.flow_trace && usb.tx != TxState::idle) {
            flow_out(usb, t, FlowKind::idle_fault, frames, depth, flow_since(usb, usb.flow_out_block));
        }
        capture_fault(usb, handles, frames, t);
        return true;
    }
    if (frames == 0) {
        if (usb.tx == TxState::armed) trace_wake(usb, net, 0, depth, false);
        // A flowing host that sends nothing while the pointer is within a wake
        // of the clock has stopped (a block that is merely late leaves the
        // depth a wake higher): it counts as stopped now, so the lead is kept
        // up with silence from this wake on. Waiting out kIdleWakes here let
        // the clock pass the pointer on every wake, 98 resyncs in 100 ms.
        // --starve-floor: in flow, the depth against the floor decides instead (starve.hpp).
        const bool floor_rule = usb.starve_floor != 0 && usb.tx == TxState::flow;
        const usb16x16::owner::StarveDecision floor_decision =
            !floor_rule         ? usb16x16::owner::StarveDecision{}
            : usb.starve_wait38 ? usb16x16::owner::starve_decide_wait38(depth, usb.starve_rate, kTickNs)
                                : usb16x16::owner::starve_decide(depth, usb.starve_floor, usb.starve_rate, kTickNs);
        const bool starved = floor_rule ? floor_decision.starved
                                        : usb.tx == TxState::flow &&
                                              depth < static_cast<std::int64_t>(handles.capture.period + kResyncMargin);
        if (starved || (usb.tx != TxState::idle && ++usb.tx_idle_wakes >= kIdleWakes)) {
            if (usb.flow_trace) {
                flow_out(usb, t, starved ? FlowKind::idle_starved : FlowKind::idle_wakes, 0, depth,
                         flow_since(usb, usb.flow_out_block));
            }
            set_tx_state(usb, TxState::idle, t);
            if (usb.capture_drain) {
                // snd_pcm_avail asks the driver, so the frames short of a period show too.
                t.tx_drained.store(snd_pcm_avail(handles.capture.handle), std::memory_order_relaxed);
                snd_pcm_drop(handles.capture.handle);
                int rc = snd_pcm_prepare(handles.capture.handle);
                if (rc == 0) rc = snd_pcm_start(handles.capture.handle);
                if (rc < 0) detach_usb(usb, rc, t);
            }
        } else if (floor_rule) {
            // Still in flow: use the selected wait target for this wake only.
            usb.tx_wait_deadline = usb.starve_now + floor_decision.timeout_ns;
            if (usb.flow_trace) flow_out(usb, t, FlowKind::wait_short, 0, depth, flow_since(usb, usb.flow_out_block));
        }
        return true;
    }
    usb.tx_idle_wakes = 0;
    usb.out_count += frames;
    if (usb.flow_trace) flow_block(usb, handles, t, frames, depth);
    observe_peaks(usb.tx_scratch.data(), frames, kChannels, t.out_peak_1, t.out_peak_2);
    observe_holes(usb.tx_scratch.data(), frames, kChannels, usb.out_zero_run, t.out_holes, t.out_hole_max);
    if (usb.seq_out.channels != 0) usb.seq_out.observe(usb.tx_scratch.data(), frames, t.seq);
    if (usb.holes_out.channels != 0) {
        // A new host session: a run open across the idle gap is not a hole.
        if (usb.tx == TxState::idle) {
            usb.holes_out.reset();
            usb.holes_out.frames = 0;
        }
        usb.holes_out.observe(usb.tx_scratch.data(), frames, t.chan_holes_out);
    }
    const auto lead = static_cast<std::int64_t>(net.lead);
    const std::int64_t ceiling = static_cast<std::int64_t>(net.playback.buffer) - static_cast<std::int64_t>(net.guard) -
                                 static_cast<std::int64_t>(net.playback.period);
    if (usb.tx == TxState::idle) {
        // The first block after silence is whatever the gadget had queued: discard it and prime on the next.
        t.tx_first_block.store(frames, std::memory_order_relaxed);
        trace_wake(usb, net, frames, depth, true);
        usb.tx_pair_first = usb.prime_pair;
        usb.tx_idle_block = frames;
        usb.return_prime.armed = usb.prime_return && usb.rx_primed && usb.rx_flowing && frames == 99;
        set_tx_state(usb, TxState::armed, t);
        return true;
    }
    if (usb.tx == TxState::flow && (resynced || depth < kPacketFrames || depth + frames > ceiling)) {
        // The pointer is no longer where the prime put it (a stall, or the
        // servo lost the depth): set it again rather than run on at a depth
        // nobody chose. This block is discarded like the first after silence.
        if (usb.flow_trace) {
            flow_out(usb, t, resynced ? FlowKind::reprime_resync : depth < kPacketFrames ? FlowKind::reprime_low
                                                                                         : FlowKind::reprime_high,
                     frames, depth, usb.flow_out_interval);
        }
        t.tx_reprimes.fetch_add(1, std::memory_order_relaxed);
        usb.tx_pair_first = false;
        set_tx_state(usb, TxState::armed, t);
        return true;
    }
    if (usb.tx == TxState::armed) {
        trace_wake(usb, net, frames, depth, false);
        // --prime-pair: only the first block since idle -> armed can be deferred, whatever happens to it.
        const bool pair_first = usb.tx_pair_first;
        usb.tx_pair_first = false;
        // Still above the lead: let the clock take it down. With --capture-drain (whose
        // session starts on a period boundary) a depth one short of the lead waits too: the
        // first block was then read on the grid's tick a frame before the second landed,
        // the same race as a depth at the lead, which waits and lands right (362), while a
        // prime at 127 put the session one block later (410; PRIMETRACE, 2026-10-30).
        const std::int64_t wait_from = usb.capture_drain ? lead - 1 : lead;
        if (depth >= wait_from) return true;
        // Prime only on an ordinary block. A larger one means frames the host
        // sent earlier are still arriving (after a stall the gadget delivers
        // its backlog over more than one wake), and a prime made then is deeper
        // than the lead by whatever arrives next: 37 frames on 2026-10-09.
        if (static_cast<snd_pcm_uframes_t>(frames) > handles.capture.period + handles.capture.period / 2) return true;
        if (pair_first) {
            // --prime-pair: this block came with the one idle discarded. rx_last_after is still the
            // previous wake's (service_rx runs after this).
            usb16x16::owner::PrimePairWake w;
            w.first_after_idle = true;
            w.idle_block = usb.tx_idle_block;
            w.frames = frames;
            w.period = static_cast<std::int64_t>(handles.capture.period);
            w.depth = depth;
            w.lead = lead;
            w.rx_primed = usb.rx_primed;
            w.rx_flowing = usb.rx_flowing;
            w.rx_last_after = usb.rx_last_after;
            w.rx_target = usb.rx_target;
            const usb16x16::owner::PrimePairVerdict verdict = usb16x16::owner::prime_pair_decide(w);
            if (verdict != usb16x16::owner::PrimePairVerdict::none) {
                const bool defer = verdict == usb16x16::owner::PrimePairVerdict::defer;
                (defer ? t.tx_pair_deferred : t.tx_pair_passed).fetch_add(1, std::memory_order_relaxed);
                if (usb.flow_trace) {
                    flow_record(t.flow_out, defer ? FlowKind::pair_defer : FlowKind::pair_pass, usb.flow_now,
                                usb.flow_now - usb.flow_out_ref, frames, depth, usb.flow_out_interval, usb.out_count,
                                usb.rx_last_after);
                }
                if (defer) {
                    // Discarded like the first; the pointer stays where this wake found it.
                    usb.tx_hold_pointer = true;
                    return true;
                }
            }
        }
        // Land this block so that the pointer ends exactly `lead` ahead of the
        // clock: skip forward over silence, or drop the block's oldest frames.
        const std::int64_t room = lead - depth;
        std::int64_t take = std::min<std::int64_t>(frames, room);
        std::int64_t skip = room - take;
        if (usb.prime_anchor) {
            // --prime-anchor: the same landing from the tested rule; the constant drop is not used.
            // With the return flowing, moved by its remainder: this capture wake is on the host's
            // microframes, so the queue read now shows the fraction the first-pull wake could not.
            std::int64_t land_at = lead;
            if (usb.rx_primed && usb.rx_flowing && !resynced) {
                const snd_pcm_sframes_t available = snd_pcm_avail(handles.playback.handle);
                // An error is left to service_rx, which meets it on this wake: no correction.
                if (available >= 0) {
                    const std::int64_t since_write = usb.wake_ns - usb.rx_write_ns;
                    const std::int64_t queue_now = static_cast<std::int64_t>(handles.playback.buffer) - available;
                    const std::int64_t correction = usb16x16::owner::anchor_return_correction(
                        queue_now, since_write, static_cast<std::int64_t>(usb.flow_rate), usb.rx_target,
                        static_cast<std::int64_t>(handles.playback.period));
                    land_at = lead + correction;
                    if (usb.flow_trace) {
                        flow_record(t.flow_out, FlowKind::return_prime, usb.flow_now, usb.flow_now - usb.flow_out_ref,
                                    correction, depth, usb.flow_out_interval, queue_now, since_write / 1000);
                    }
                }
            }
            const usb16x16::owner::AnchorLanding land = usb16x16::owner::anchor_land(frames, depth, land_at);
            take = land.take;
            skip = land.skip;
        } else if (usb.prime_drop >= 0) {
            // A constant drop, committed at the pointer as it stands; silence only if that
            // would leave too little before the next block arrives.
            const bool align = usb.return_prime.armed && usb.rx_flowing && usb.rx_primed && !resynced &&
                               frames == 99 && usb.out_count == 198;
            const auto drop = align ? usb.return_prime.drop(usb.in_written) : usb.prime_drop;
            take = frames - std::min<std::int64_t>(drop, frames);
            if (usb.prime_return && usb.flow_trace) {
                flow_record(t.flow_out, FlowKind::return_prime, usb.flow_now, usb.flow_now - usb.flow_out_ref,
                            drop, depth, usb.flow_out_interval, usb.in_written, usb.return_prime.held);
            }
            const std::int64_t floor = static_cast<std::int64_t>(handles.capture.period) + kPacketFrames +
                                       static_cast<std::int64_t>(kResyncMargin);
            skip = std::max<std::int64_t>(0, floor - (depth + take));
            if (skip > 0) t.tx_unanchored.fetch_add(1, std::memory_order_relaxed);
        }
        // With a Dante source playing through a running stage (the host was idle and the
        // ring was being rendered), the stage keeps running: no reset and no fade of the
        // monitor from silence, which the Dante side would hear as a dip at every host
        // start. The skip is rendered from the ring rather than skipped as silence, and
        // the host's side rises over 10 ms instead.
        const bool mixing = usb.dsp != nullptr && net_mixing(usb, net) && usb.dsp->ready(static_cast<std::size_t>(take));
        const bool keep_running = mixing && usb.net_rendering;
        if (keep_running && skip > 0) {
            if (!render_net(net, usb, static_cast<snd_pcm_uframes_t>(skip), t)) return false;
        } else {
            skip_playback(net, static_cast<snd_pcm_uframes_t>(skip));
        }
        std::int32_t* const primed = usb.tx_scratch.data() + static_cast<std::size_t>(frames - take) * kChannels;
        // The direct sources drop the same frames; the skip before them is silence on them.
        const std::int32_t* const primed_direct =
            direct != nullptr ? direct + static_cast<std::size_t>(frames - take) * kChannels : nullptr;
        if (keep_running) {
            usb.dsp->stage().fade_in_domain(usb16x16::SourceDomain::usb, usb.monitor_prime_frames);
        } else if (usb.dsp != nullptr) {
            // A prime follows a gap: the filters start from silence, not from the tail of what played before it.
            usb.dsp->reset();
            // And, with a monitor section, the monitor gains: they take the published targets and
            // rise to them from silence, so this block never goes out at MonitorGains' default unity.
            usb.dsp->prime_monitor(usb.monitor_prime_frames);
            // And, with sources, their gains: straight to where they were last asked to be.
            usb.dsp->snap_sources();
            t.dsp_resets.fetch_add(1, std::memory_order_relaxed);
        }
        if (usb.impulse_trace) {
            trace_sent(usb, primed, take, usb.out_count - take, static_cast<std::int64_t>(net.appl));
        }
        if (mixing) {
            net.ring.read(net.appl, net.ring_block.data(), static_cast<std::size_t>(take));
            run_dsp_wide(usb, net, primed, net.ring_block.data(), primed, static_cast<std::size_t>(take), t, primed_direct);
            t.net_mix_frames.fetch_add(static_cast<std::uint64_t>(take), std::memory_order_relaxed);
        } else {
            run_dsp(usb, net, primed, take, t, primed_direct);
        }
        usb.net_rendering = mixing;
        if (!commit_playback(net, primed, static_cast<snd_pcm_uframes_t>(take), t, primed_direct)) {
            return false;
        }
        if (usb.flow_trace) {
            // since_prime_ms here is the time spent armed; later entries count from this prime.
            flow_out(usb, t, FlowKind::prime, frames, depth, usb.flow_out_interval);
            usb.flow_out_ref = usb.flow_now;
        }
        depth += skip + take;
        t.usb_tx_frames.fetch_add(static_cast<std::uint64_t>(take), std::memory_order_relaxed);
        t.tx_links.fetch_add(1, std::memory_order_relaxed);
        t.tx_prime_block.store(frames, std::memory_order_relaxed);
        t.tx_prime_found.store(lead - room, std::memory_order_relaxed);
        t.tx_prime_dropped.store(frames - take, std::memory_order_relaxed);
        t.tx_prime_start.store(usb.out_count - frames, std::memory_order_relaxed);
        publish_trace(usb, t);
        if (usb.tie_pitch) {
            // Tied: joining a flowing return keeps the servo as it is; the first to flow restarts it.
            if (!usb.rx_flowing) usb.tx_servo.restart(usb.tx_servo.integral());
            set_tx_state(usb, TxState::flow, t);
            store_tied_pitch(usb, t);
            t.pitch_epoch.fetch_add(1, std::memory_order_release);
            return true;
        }
        // Both directions see the same two clocks with opposite sign.
        usb.tx_servo.restart(usb.rx_flowing && usb.rx_servo.settled() ? -usb.rx_servo.integral() : usb.tx_servo.integral());
        set_tx_state(usb, TxState::flow, t);
        t.wanted_capture_pitch.store(usb16x16::owner::pitch_value(usb.tx_servo.output(), -1), std::memory_order_relaxed);
        return true;
    }
    if (usb.impulse_trace) {
        trace_sent(usb, usb.tx_scratch.data(), frames, usb.out_count - frames, static_cast<std::int64_t>(net.appl));
    }
    if (usb.dsp != nullptr && net_mixing(usb, net) && usb.dsp->ready(static_cast<std::size_t>(frames))) {
        // The ring's frames for the positions this block lands on, mixed in.
        net.ring.read(net.appl, net.ring_block.data(), static_cast<std::size_t>(frames));
        run_dsp_wide(usb, net, usb.tx_scratch.data(), net.ring_block.data(), usb.tx_scratch.data(),
                     static_cast<std::size_t>(frames), t, direct);
        t.net_mix_frames.fetch_add(static_cast<std::uint64_t>(frames), std::memory_order_relaxed);
        usb.net_rendering = true;
    } else {
        run_dsp(usb, net, usb.tx_scratch.data(), frames, t, direct);
        usb.net_rendering = false;
    }
    if (!commit_playback(net, usb.tx_scratch.data(), static_cast<snd_pcm_uframes_t>(frames), t, direct)) return false;
    depth += frames;
    t.usb_tx_frames.fetch_add(static_cast<std::uint64_t>(frames), std::memory_order_relaxed);
    usb.tx_filter.add(static_cast<int>(depth));
    return true;
}

// Back, one wake: `frames` of Dante audio at `back` (the gadget's width, 16 or 32), newest last.
// `net_taken`: the Inferno capture position after this wake's frames (NetHalf::taken).
void service_rx(UsbHalf& usb, UsbHandles& handles, const Options& o, const std::int32_t* back, long frames,
                std::uint64_t net_taken, Telemetry& t) noexcept {
    if (usb.rx_holdoff > 0) {
        --usb.rx_holdoff;
        return;
    }
    UsbPcm& pcm = handles.playback;
    // snd_pcm_avail, not avail_update: on a kernel PCM the mmap'd pointer only
    // moves when the driver reports a period, so avail_update can be most of a
    // period stale, by an amount that slides with the host's packet phase. That
    // staleness is the queue that "read 37 frames high" for seconds at a time on
    // 2026-10-09. snd_pcm_avail asks the driver where the pointer is now.
    const snd_pcm_sframes_t available = snd_pcm_avail(pcm.handle);
    if (available < 0) {
        playback_fault(usb, handles, available, t);
        return;
    }
    const std::int64_t queue = static_cast<std::int64_t>(pcm.buffer) - available;
    const auto target = static_cast<std::int64_t>(o.rx_queue);
    if (!usb.rx_primed) {
        // The queue is set to exactly the target: silence, then the newest Dante frames, then start.
        const std::int64_t real = std::min<std::int64_t>(frames, target);
        long rc = write_gadget(pcm, nullptr, static_cast<snd_pcm_uframes_t>(target - real));
        if (rc >= 0 && real > 0) {
            rc = write_gadget(pcm, back + static_cast<std::size_t>(frames - real) * pcm.channels,
                              static_cast<snd_pcm_uframes_t>(real));
        }
        if (rc >= 0) rc = snd_pcm_start(pcm.handle);
        if (rc < 0) {
            playback_fault(usb, handles, rc, t);
            return;
        }
        // (No host pulls before the start, so the queue is the target as of now.)
        if (usb.prime_anchor) usb.rx_write_ns = usb.wake_ns;
        usb.rx_primed = true;
        usb.rx_last_after = target;
        usb.in_written = target;
        usb.flow_back_pull = 0;
        usb.rx_idle_wakes = 0;
        t.rx_primes.fetch_add(1, std::memory_order_relaxed);
        t.usb_rx_frames.fetch_add(static_cast<std::uint64_t>(real), std::memory_order_relaxed);
        return;
    }
    store_min(t.rx_depth_min, queue);
    store_max(t.rx_depth_max, queue);
    // --prime-anchor: this wake found the host's first pull.
    bool first_pull = false;
    // The host is pulling when the queue went down since the last write.
    if (usb.rx_last_after - queue > 0) {
        first_pull = !usb.rx_flowing;
        if (usb.flow_trace) flow_pull(usb, handles, t, usb.rx_last_after - queue, queue);
        usb.rx_idle_wakes = 0;
        if (!usb.rx_flowing && usb.tie_pitch) {
            if (usb.tx != TxState::flow) usb.tx_servo.restart(usb.tx_servo.integral());
            set_rx_flowing(usb, true, t);
            store_tied_pitch(usb, t);
            t.pitch_epoch.fetch_add(1, std::memory_order_release);
        } else if (!usb.rx_flowing) {
            usb.rx_servo.restart(usb.tx == TxState::flow && usb.tx_servo.settled() ? -usb.tx_servo.integral()
                                                                                   : usb.rx_servo.integral());
            set_rx_flowing(usb, true, t);
            t.wanted_playback_pitch.store(usb16x16::owner::pitch_value(usb.rx_servo.output(), +1), std::memory_order_relaxed);
        }
    } else if (usb.rx_flowing && (++usb.rx_idle_wakes >= kIdleWakes ||
                                  queue >= target + static_cast<std::int64_t>(o.rx_slack))) {
        // The host has stopped pulling. In the hundred wakes it took to be sure,
        // the queue filled to the slack limit (240 on 2026-10-10), and a queue
        // cannot be emptied from this side: left alone, the host would resume
        // 96 frames deeper than the target, and no pitch setting takes frames
        // out of the round trip again. So the queue is thrown away and primed
        // afresh, to sit at exactly the target until a host pulls.
        // A queue already at the limit with no pull is a stop too, without the
        // hundred wakes: a host that paused for less (0.1 s between `bitexact`'s
        // gain steps and its run, 2026-10-27) came back to a full queue, and the
        // limit then dropped Dante frames on every wake that brought more than
        // the host had taken (all of them at 44.1, blocks of 44 to 50), while the
        // depth filter held the step back for five seconds: slips on every channel.
        if (usb.flow_trace) {
            flow_back(usb, t, usb.rx_idle_wakes >= kIdleWakes ? FlowKind::stop_idle : FlowKind::stop_slack,
                      usb.rx_last_after - queue, queue, flow_since(usb, usb.flow_back_pull));
        }
        set_rx_flowing(usb, false, t);
        usb.rx_primed = false;
        usb.rx_idle_wakes = 0;
        snd_pcm_drop(pcm.handle);
        const int rc = snd_pcm_prepare(pcm.handle);
        if (rc < 0) detach_usb(usb, rc, t);
        return;
    }
    // With the host pulling, the queue may run over the target by the slack
    // before anything is dropped. With no host it is held at the target, so
    // that the depth is the chosen one at the moment a host starts.
    // --prime-anchor: the wake that found the first pull is held at the target too, so only
    // what the host pulled is written; what it does not take was never in a flowing queue.
    const bool anchored = usb.prime_anchor && first_pull;
    const std::int64_t limit = usb16x16::owner::anchor_return_limit(anchored, usb.rx_flowing, target,
                                                                    static_cast<std::int64_t>(o.rx_slack));
    const std::int64_t room = std::max<std::int64_t>(0, limit - queue);
    const std::int64_t take = std::min<std::int64_t>(frames, room);
    if (frames > take) {
        (usb.rx_flowing && !anchored ? t.rx_overflow : t.rx_idle_discards)
            .fetch_add(static_cast<std::uint64_t>(frames - take), std::memory_order_relaxed);
    }
    if (usb.impulse_trace && usb.rx_flowing) {
        trace_returned(usb, back, frames, static_cast<std::int64_t>(net_taken) - frames, frames - take,
                       usb.in_written, pcm.channels, t);
    }
    if (take > 0) {
        const long rc = write_gadget(pcm, back + static_cast<std::size_t>(frames - take) * pcm.channels,
                                     static_cast<snd_pcm_uframes_t>(take));
        if (rc < 0) {
            playback_fault(usb, handles, rc, t);
            return;
        }
        t.usb_rx_frames.fetch_add(static_cast<std::uint64_t>(take), std::memory_order_relaxed);
        usb.in_written += take;
        if (usb.prime_anchor) usb.rx_write_ns = usb.wake_ns;
    }
    usb.rx_last_after = queue + take;
    if (usb.rx_flowing) {
        usb.rx_filter.add(static_cast<int>(usb.rx_last_after));
    }
}

// --open-phase, one wake: frames the host has taken minus frames it has sent,
// both counted from the start of their streams, averaged over one second and
// published every ten while both directions flow (from the third second on),
// so the figure can be read before and after the servos settle.
void sample_open_phase(UsbHalf& usb, std::int64_t now, Telemetry& t) noexcept {
    if (usb.tx != TxState::flow || !usb.rx_flowing) {
        usb.phase_since_ns = 0;
        return;
    }
    if (usb.phase_since_ns == 0) {
        usb.phase_since_ns = now;
        usb.phase_window_ns = now + 2000000000LL;
        usb.phase_sum = usb.phase_n = 0;
    }
    if (now < usb.phase_window_ns) return;
    const std::int64_t taken = usb.in_written - usb.rx_last_after;
    const std::int64_t x = taken - usb.out_count;
    if (usb.phase_n == 0 || x < usb.phase_min) usb.phase_min = x;
    if (usb.phase_n == 0 || x > usb.phase_max) usb.phase_max = x;
    usb.phase_sum += x;
    ++usb.phase_n;
    if (now < usb.phase_window_ns + 1000000000LL) return;
    usb.phase_window_ns += 10000000000LL;
    const std::int64_t sum = usb.phase_sum;
    usb.phase_sum = 0;
    const std::int64_t n = usb.phase_n;
    usb.phase_n = 0;
    t.open_phase_mean_milli.store(sum * 1000 / n, std::memory_order_relaxed);
    t.open_phase_min.store(usb.phase_min, std::memory_order_relaxed);
    t.open_phase_max.store(usb.phase_max, std::memory_order_relaxed);
    t.open_phase_since_ns.store(usb.phase_since_ns, std::memory_order_relaxed);
    t.open_phase_count.fetch_add(1, std::memory_order_release);
}

// --tie-pitch, once a second: one PI law on both controls. It moves only in a
// second when every flowing direction's filter closed, so a second one filter
// held back as an artefact (at most five in a row) holds the pitch rather than
// switching the error's form for a second; the telemetry is what it is untied.
void run_tied_servo(UsbHalf& usb, const Options& o, double interval, Telemetry& t) noexcept {
    double tx_figure = 0.0;
    double rx_figure = 0.0;
    const bool tx_closed = usb.tx_filter.finish(tx_figure);
    t.tx_mean_milli.store(std::llround(usb.tx_filter.last_figure() * 1000.0), std::memory_order_relaxed);
    const bool rx_closed = usb.rx_filter.finish(rx_figure);
    t.rx_mean_milli.store(std::llround(usb.rx_filter.last_figure() * 1000.0), std::memory_order_relaxed);
    t.servo_rejected.store(usb.tx_filter.rejected() + usb.rx_filter.rejected(), std::memory_order_relaxed);
    const bool tx_flowing = usb.tx == TxState::flow;
    const bool rx_flowing = usb.rx_flowing;
    if (!tx_flowing && !rx_flowing) return;
    if ((!tx_flowing || tx_closed) && (!rx_flowing || rx_closed)) {
        usb.tx_servo.update(usb16x16::owner::tied_error(tx_flowing, tx_figure, static_cast<double>(o.tx_lead), rx_flowing,
                                                        rx_figure, static_cast<double>(o.rx_queue)),
                            interval);
        store_tied_pitch(usb, t);
        t.tx_integral_milli.store(std::llround(usb.tx_servo.integral() * 1000.0), std::memory_order_relaxed);
        t.rx_integral_milli.store(std::llround(usb.rx_servo.integral() * 1000.0), std::memory_order_relaxed);
    }
    // The host's clock against Dante's: the one integral, once it has had time to mean something.
    if (usb.tx_servo.settled()) {
        t.ppm_estimate_milli.store(std::llround(usb.tx_servo.integral() * 1000.0), std::memory_order_relaxed);
        t.ppm_known.store(true, std::memory_order_release);
    }
}

// Once a second: each flowing direction's mean depth through its PI law.
void run_servos(UsbHalf& usb, const Options& o, std::int64_t now, Telemetry& t) noexcept {
    if (now < usb.next_servo_ns) return;
    const double interval = usb.next_servo_ns == 0 ? 1.0 : 1.0 + static_cast<double>(now - usb.next_servo_ns) / 1e9;
    usb.next_servo_ns = now + 1000000000LL;
    if (usb.tie_pitch) {
        run_tied_servo(usb, o, interval, t);
        return;
    }
    double figure = 0.0;
    const bool tx_closed = usb.tx_filter.finish(figure);
    if (usb.tx == TxState::flow && tx_closed) {
        const double offset = usb.tx_servo.update(figure - static_cast<double>(o.tx_lead), interval);
        t.wanted_capture_pitch.store(usb16x16::owner::pitch_value(offset, -1), std::memory_order_relaxed);
        t.tx_integral_milli.store(std::llround(usb.tx_servo.integral() * 1000.0), std::memory_order_relaxed);
    }
    t.tx_mean_milli.store(std::llround(usb.tx_filter.last_figure() * 1000.0), std::memory_order_relaxed);
    const bool rx_closed = usb.rx_filter.finish(figure);
    if (usb.rx_flowing && rx_closed) {
        const double offset = usb.rx_servo.update(figure - static_cast<double>(o.rx_queue), interval);
        t.wanted_playback_pitch.store(usb16x16::owner::pitch_value(offset, +1), std::memory_order_relaxed);
        t.rx_integral_milli.store(std::llround(usb.rx_servo.integral() * 1000.0), std::memory_order_relaxed);
    }
    t.rx_mean_milli.store(std::llround(usb.rx_filter.last_figure() * 1000.0), std::memory_order_relaxed);
    t.servo_rejected.store(usb.tx_filter.rejected() + usb.rx_filter.rejected(), std::memory_order_relaxed);
    // The host's clock against Dante's, as far as either loop has learned it:
    // what the next start is seeded with.
    const bool tx_knows = usb.tx == TxState::flow && usb.tx_servo.settled();
    const bool rx_knows = usb.rx_flowing && usb.rx_servo.settled();
    if (tx_knows || rx_knows) {
        const double estimate = tx_knows && rx_knows ? 0.5 * (usb.tx_servo.integral() - usb.rx_servo.integral())
                                : tx_knows ? usb.tx_servo.integral() : -usb.rx_servo.integral();
        t.ppm_estimate_milli.store(std::llround(estimate * 1000.0), std::memory_order_relaxed);
        t.ppm_known.store(true, std::memory_order_release);
    }
}

// One wake of the whole owner. False on an Inferno error, which the design has
// no answer to short of the prepare it forbids.
// `marks`, when given (--gap-trace), takes the time after each of the first four stages.
bool service(NetHalf& net, UsbHalf& usb, UsbHandles& handles, const Options& o, std::int64_t now, Telemetry& t,
             std::int64_t* marks) noexcept {
    if (usb.flow_trace) usb.flow_now = now;
    if (usb.starve_floor != 0) usb.starve_now = now;
    if (usb.prime_anchor) usb.wake_ns = now;
    // The gadget arrives and leaves through the owner word.
    const bool loop_owns = t.usb_owner.load(std::memory_order_acquire) == static_cast<int>(UsbOwner::loop);
    if (loop_owns && !usb.attached) {
        usb.attached = true;
        usb.holes_back.reset();
        usb.rx_primed = false;
        usb.tx_holdoff = 0;
        usb.tx_restart_due = false;
        usb.rx_holdoff = 0;
        const int rc = snd_pcm_start(handles.capture.handle);
        if (rc < 0) detach_usb(usb, rc, t);
    }
    if (usb.attached && t.usb_rate_changed.load(std::memory_order_acquire)) detach_usb(usb, kHostRateChanged, t);

    // The capture is always taken, host or no host: the Dante side is metered and,
    // with a Dante source in the preset, played from the ring.
    const long received = take_capture(net, net.rx_scratch.data(), t);
    if (received < 0) return false;
    // Bank B: Dante RX print strips run in place BEFORE NetSourceRing,
    // dante_capture metering, and service_rx (Dante->USB), so both DAW
    // recording and Control Room monitoring hear what is printed. When all
    // print strips are settled bypassed, process_print() skips S32<->double
    // conversion completely so Dante->USB stays bit-exact.
    if (usb.dsp != nullptr && usb.dsp->has_print_strips()) {
        if (received > 0) {
            const std::int64_t p0 = now_ns();
            const bool ran = usb.dsp->process_print(net.rx_scratch.data(), net.capture.channels,
                                                    static_cast<std::size_t>(received));
            if (ran) {
                const std::int64_t spent = now_ns() - p0;
                store_max(t.dsp_ns_max, spent);
                t.dsp_ns_total.fetch_add(static_cast<std::uint64_t>(spent), std::memory_order_relaxed);
                t.dsp_calls.fetch_add(1, std::memory_order_relaxed);
            }
            if (usb.meters != nullptr) {
                const std::size_t n_print = usb.dsp->print_strips().count();
                for (std::size_t i = 0; i < n_print; ++i) {
                    usb.meters->observe_print_gr(i, usb.dsp->print_strips().block_gr(i),
                                                 static_cast<std::size_t>(received));
                }
            }
        } else {
            usb.dsp->take_print();
        }
    }
    if (marks != nullptr) marks[0] = now_ns();

    std::int64_t depth = 0;
    bool resynced = false;
    if (!observe_playback(net, depth, resynced, t)) return false;
    if (marks != nullptr) marks[1] = now_ns();

    if (net.ring_enabled) {
        // Everything below the pointer was played by whatever path committed it.
        net.ring.advance(net.appl);
        if (!net.ring.calibrated() && received > 0) {
            const std::uint64_t clock = static_cast<std::uint64_t>(static_cast<std::int64_t>(net.appl) - depth);
            if (net.ring.calibrate(net.taken, clock, net.lead, net.ring_margin)) {
                t.net_ring_offset.store(net.ring.offset_frames(), std::memory_order_relaxed);
                t.net_ring_calibrated.store(true, std::memory_order_relaxed);
            }
        }
        if (received > 0) {
            net.ring.write(net.taken - static_cast<std::uint64_t>(received), net.rx_scratch.data(),
                           static_cast<std::size_t>(received));
        }
    }

    // The newest Dante TX map, taken whether or not a host is there, so the writer is never kept waiting.
    if (net.tx_ring != nullptr) net.tx_ring->take(net.tx_map);
    if (usb.attached && !service_tx(usb, handles, net, depth, resynced, t)) return false;
    if (marks != nullptr) marks[2] = now_ns();
    if (usb.meters != nullptr && received > 0) {
        const std::int64_t before = now_ns();
        usb.meters->observe(net.rx_scratch.data(), static_cast<std::size_t>(received), usb.meters->dante_capture);
        add_meter_cost(t, now_ns() - before);
    }
    // The newest selector map, taken whether or not a host is there, so the writer is never kept waiting.
    if (usb.return_ring != nullptr) usb.return_ring->take(usb.return_map);
    if (usb.attached) {
        // The host's return: the 16 (or 32) receive channels the selector names, after the print
        // strips and the dante-capture tap. The identity over a capture as wide as the gadget passes in place.
        const std::int32_t* back = net.rx_scratch.data();
        if (received > 0 && !(usb.return_map.identity && net.capture.channels == usb.usb_channels)) {
            usb16x16::owner::usb_return::gather(net.rx_scratch.data(), net.capture.channels,
                                                static_cast<std::size_t>(received), usb.return_map, usb.usb_channels,
                                                usb.rx_scratch.data());
            back = usb.rx_scratch.data();
        }
        if (received > 0) {
            observe_peaks(back, received, usb.usb_channels, t.back_peak_1, t.back_peak_2);
            observe_holes(back, received, usb.usb_channels, usb.back_zero_run, t.back_holes, t.back_hole_max);
        }
        if (usb.seq_back.channels != 0) usb.seq_back.observe(back, received, t.seq);
        if (usb.holes_back.channels != 0) usb.holes_back.observe(back, received, t.chan_holes);
        service_rx(usb, handles, o, back, received, net.taken, t);
    }
    if (marks != nullptr) marks[3] = now_ns();
    if (usb.attached) run_servos(usb, o, now, t);
    if (usb.attached && usb.open_phase) sample_open_phase(usb, now, t);

    // No block went through the stage on this wake: take any coefficient set
    // published meanwhile, so the next live update is not left waiting for a host.
    if (usb.dsp != nullptr && usb.tx != TxState::flow) usb.dsp->take();

    if (net.ring_enabled) {
        t.net_ring_underruns.store(net.ring.underruns(), std::memory_order_relaxed);
        t.net_ring_overruns.store(net.ring.overruns(), std::memory_order_relaxed);
        t.net_ring_late.store(net.ring.late(), std::memory_order_relaxed);
    }

    // With nothing flowing out, the lead is kept up with silence; or, while a
    // Dante source is audible, with the stage's output of the ring's frames.
    // --prime-pair: a deferred prime leaves the pointer where the wake found it, this wake only.
    const bool hold_pointer = usb.tx_hold_pointer;
    usb.tx_hold_pointer = false;
    if (usb.tx != TxState::flow && !hold_pointer && depth < static_cast<std::int64_t>(net.lead)) {
        auto top_up = static_cast<snd_pcm_uframes_t>(static_cast<std::int64_t>(net.lead) - depth);
        if (usb.return_prime.armed) {
            if (!usb.rx_primed || !usb.rx_flowing || resynced || usb.out_count != 99) usb.return_prime = {};
            usb.return_prime.top_up(usb.in_written, static_cast<std::int64_t>(top_up));
            top_up -= static_cast<snd_pcm_uframes_t>(usb.return_prime.held);
            if (top_up == 0) return true;
        }
        if (net_mixing(usb, net)) {
            if (!usb.net_rendering) {
                // Starting from silence: no tail of the last host session, and the monitor rises from silence.
                usb.dsp->reset();
                usb.dsp->prime_monitor(usb.monitor_prime_frames);
                t.dsp_resets.fetch_add(1, std::memory_order_relaxed);
            }
            return render_net(net, usb, top_up, t);
        }
        usb.net_rendering = false;
        return commit_playback(net, nullptr, top_up, t);
    }
    return true;
}

// Writes to every page of `bytes` of stack below the caller. With the memory lock the pages stay.
[[gnu::noinline]] void prefault_stack(std::size_t bytes) noexcept {
    volatile char* block = static_cast<volatile char*>(__builtin_alloca(bytes));
    for (std::size_t at = 0; at < bytes; at += 1024) block[at] = 0;
}

pthread_t start_thread(void* (*entry)(void*), void* argument, const char* what) {
    pthread_t thread{};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, 256 * 1024);
    const int created = pthread_create(&thread, &attributes, entry, argument);
    pthread_attr_destroy(&attributes);
    if (created != 0) {
        std::printf("FATAL %s thread: %s\n", what, std::strerror(created));
        std::exit(1);
    }
    return thread;
}

}  // namespace

int main(int argc, char** argv) {
    // The wall clock this process began at: a live file older than this is a preview left behind.
    timespec process_started{};
    clock_gettime(CLOCK_REALTIME, &process_started);
    Options options = parse_options(argc, argv);
    bool seed_from_file = false;
    if (!options.seed_given && !options.ppm_file.empty()) seed_from_file = read_ppm_file(options.ppm_file, options.seed_ppm);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    char starve_floor_text[64] = "";
    if (options.starve_floor != 0) std::snprintf(starve_floor_text, sizeof starve_floor_text, " starve_floor=%ld", options.starve_floor);
    // And the 38-frame wait, only when on (appended likewise).
    if (options.starve_wait38) {
        const std::size_t used = std::strlen(starve_floor_text);
        std::snprintf(starve_floor_text + used, sizeof starve_floor_text - used, " starve_wait38=1");
    }
    // And the paired prime, only when on (appended to the same text, so the format is unchanged).
    if (options.prime_pair) {
        const std::size_t used = std::strlen(starve_floor_text);
        std::snprintf(starve_floor_text + used, sizeof starve_floor_text - used, " prime_pair=1");
    }
    // And the anchored prime (never with prime_pair, so the text stays inside its 64 bytes).
    if (options.prime_anchor) {
        const std::size_t used = std::strlen(starve_floor_text);
        std::snprintf(starve_floor_text + used, sizeof starve_floor_text - used, " prime_anchor=1");
    }
    std::printf("START usb16x16-dante-owner mode=%s pcm=%s rate=%u period=%lu buffer=%lu tx_lead=%lu guard=%lu priority=%d "
                "mlock=%d rt=%d seconds=%u usb=%s usb_period=%lu usb_buffer=%lu rx_queue=%lu rx_slack=%lu kp=%g ki=%g "
                "seed_ppm=%g seed_from_file=%d prime_drop=%ld capture_drain=%d idle_phase_us=%ld%s%s%s%s\n",
                options.no_usb ? "no-usb" : "usb", options.pcm.c_str(), options.rate, static_cast<unsigned long>(options.period),
                static_cast<unsigned long>(options.buffer), static_cast<unsigned long>(options.tx_lead),
                static_cast<unsigned long>(options.guard), options.priority, options.mlock ? 1 : 0,
                options.realtime ? 1 : 0, options.seconds, options.usb.c_str(),
                static_cast<unsigned long>(options.usb_period), static_cast<unsigned long>(options.usb_buffer),
                static_cast<unsigned long>(options.rx_queue), static_cast<unsigned long>(options.rx_slack), options.kp,
                options.ki, options.seed_ppm, seed_from_file ? 1 : 0, options.prime_drop, options.capture_drain ? 1 : 0,
                options.idle_phase_us,
                // The gadget's width only when it is not the 16 every earlier line implied.
                options.usb_channels != kChannels ? " usb_channels=32" : "",
                // Likewise the tied pitch, only when it is on.
                options.tie_pitch ? " tie_pitch=1" : "",
                // And the flow trace.
                options.flow_trace ? " flow_trace=1" : "",
                // And the starve floor.
                starve_floor_text);

    // 0. The preset, before anything is opened: an owner asked for DSP that ran
    // without it would be measured as if it had filtered.
    static usb16x16::owner::OutDsp dsp;
    if (!options.dsp_preset.empty()) {
        if (options.no_usb) usage("--dsp-preset needs the USB half: the stage is on the gadget-to-Dante direction");
        std::ifstream preset_file(options.dsp_preset, std::ios::binary);
        std::stringstream preset_text;
        preset_text << preset_file.rdbuf();
        if (!preset_file) {
            std::printf("FATAL DSP preset %s cannot be read\n", options.dsp_preset.c_str());
            return 2;
        }
        try {
            dsp.load(preset_text.str(), options.rate);
        } catch (const std::exception& error) {
            std::printf("FATAL DSP preset %s: %s\n", options.dsp_preset.c_str(), error.what());
            return 2;
        }
        std::printf("DSP loaded file=%s rate=%u preset=\"%s\" internal=%zu biquads=%zu delay_frames=%zu shape=%s\n",
                    options.dsp_preset.c_str(), dsp.stage().rate(), dsp.stage().preset().c_str(), dsp.stage().internal_channels(),
                    dsp.stage().biquad_count(), dsp.stage().delay_samples(), dsp.stage().shape_key().c_str());
        if (!options.dsp_live_file.empty()) {
            std::printf("DSPLIVE following file=%s status=%s\n", options.dsp_live_file.c_str(),
                        options.dsp_live_status.c_str());
        }
    }

    // 1. Memory lock first, so every stack made below is populated when it is made.
    if (options.mlock && mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        std::printf("FATAL mlockall: %s\n", std::strerror(errno));
        return 1;
    }

    // 2. The owner's own threads, before the device exists. They idle until `running`.
    static Telemetry telemetry;
    static UsbHandles handles;
    static UsbHalf usb;
    usb.tx_servo = usb16x16::owner::PitchPi({options.kp, options.ki, 250.0});
    usb.rx_servo = usb16x16::owner::PitchPi({options.kp, options.ki, 250.0});
    usb.tx_servo.restart(options.seed_ppm);
    usb.rx_servo.restart(-options.seed_ppm);
    usb.tie_pitch = options.tie_pitch;
    if (dsp.enabled()) usb.dsp = &dsp;
    usb.seq_out.point = 0;
    usb.seq_back.point = 1;
    usb.seq_out.channels = usb.seq_back.channels = std::min(options.seq_check, kChannels);
    usb.holes_back.channels = std::min(options.chan_holes, kChannels);
    usb.holes_out.channels = std::min(options.chan_holes_out, kChannels);
    // The return is the gadget's width; both checks read its first 16 channels.
    usb.usb_channels = options.usb_channels;
    usb.seq_back.stride = usb.holes_back.stride = options.usb_channels;
    usb.open_phase = options.open_phase;
    usb.impulse_trace = options.impulse_trace;
    usb.flow_trace = options.flow_trace;
    usb.flow_rate = options.rate;
    usb.prime_drop = options.prime_drop;
    usb.capture_drain = options.capture_drain;
    usb.starve_floor = options.starve_floor;
    usb.starve_wait38 = options.starve_wait38;
    usb.starve_rate = options.rate;
    usb.prime_pair = options.prime_pair;
    usb.prime_return = options.prime_return;
    usb.prime_anchor = options.prime_anchor;
    usb.rx_target = static_cast<std::int64_t>(options.rx_queue);
    TelemetryContext telemetry_context{&telemetry, options.log_every, options.no_usb, options.event_trace,
                                       options.flow_trace};
    StewardContext steward_context{&options, &telemetry, &handles};
    const pthread_t telemetry_thread = start_thread(telemetry_entry, &telemetry_context, "telemetry");
    pthread_t steward_thread{};
    if (!options.no_usb) steward_thread = start_thread(steward_entry, &steward_context, "steward");
    usb16x16::owner::DspLive dsp_live(dsp.stage(), options.dsp_live_file, options.dsp_live_status, process_started,
                                      dsp.has_print_strips() ? &dsp.print_strips() : nullptr);
    DspLiveContext dsp_live_context{&dsp_live, &dsp.stage(), &telemetry};
    pthread_t dsp_live_thread{};
    const bool live_enabled = dsp.enabled() && !options.dsp_live_file.empty();
    if (live_enabled) dsp_live_thread = start_thread(dsp_live_entry, &dsp_live_context, "dsp live");
    static usb16x16::owner::OwnerMeters meters(options.rate);
    usb16x16::owner::MeterPublisher meter_publisher(meters, options.meter_file);
    MeterContext meter_context{&meter_publisher, &telemetry};
    pthread_t meter_thread{};
    // With or without the USB half: the Dante capture tap is always observed.
    const bool meters_enabled = !options.meter_file.empty();
    meters.dante_capture.set_channels(options.dante_rx_channels);
    meters.dante_playback.set_channels(options.dante_tx_channels);
    if (dsp.enabled() && dsp.stage().has_strips()) {
        meters.configure_strips(dsp.stage().strip_specs());
    }
    if (meters_enabled) {
        usb.meters = &meters;
        meter_thread = start_thread(meter_entry, &meter_context, "meters");
        std::printf("METERS publishing file=%s window_frames=%zu\n", options.meter_file.c_str(),
                    meters.usb_capture.window_frames());
    }
    usb.monitor_tap = meters_enabled && dsp.enabled() && dsp.stage().has_monitor();
    usb.monitor_prime_frames = usb16x16::monitor_ramp_frames_fast(options.rate);
    // The monitor: its first poll here, on this thread, after the preset is loaded and before
    // the loop exists, so a monitor-section preset's targets are published before any block
    // can go out; the thread then owns every later poll. With or without the USB half.
    static usb16x16::owner::monitor::MonitorControl monitor_control(
        dsp.stage(), dsp.monitor(),
        {options.monitor_state, options.monitor_saved, options.monitor_limits, options.monitor_status}, options.rate,
        &dsp.talkback(), options.dante_rx_channels, process_started);
    MonitorContext monitor_context{&monitor_control};
    pthread_t monitor_thread{};
    const bool monitor_enabled = !options.no_monitor && !options.no_usb;
    if (monitor_enabled) {
        usb.monitor_ctl = &monitor_control;
        monitor_control.poll(now_ns());
        std::printf("MONITOR following state=%s saved=%s limits=%s status=%s sets=%zu mark=\"%s\"\n",
                    options.monitor_state.c_str(), options.monitor_saved.c_str(), options.monitor_limits.c_str(),
                    options.monitor_status.c_str(), dsp.stage().has_monitor() ? dsp.stage().monitor().sets.size() : std::size_t{0},
                    usb16x16::owner::monitor::kTalkbackMark);
        print_monitor("first", monitor_control);
        monitor_thread = start_thread(monitor_entry, &monitor_context, "monitor");
    }
    // The host's return selector: first poll here, so the map is in force before the loop;
    // the thread owns every later poll. Only with the USB half.
    static usb16x16::owner::usb_return::ReturnMap return_ring;
    static usb16x16::owner::usb_return::UsbReturnControl return_control(
        return_ring, {options.usb_return_file, options.usb_return_status}, options.dante_rx_channels,
        options.usb_channels);
    UsbReturnContext return_context{&return_control};
    pthread_t return_thread{};
    const bool return_enabled = !options.no_usb_return && !options.no_usb;
    // Without the selector: receive channel n on USB n over the gadget's width (at 16, as always).
    usb.return_map = usb16x16::owner::usb_return::identity_map(options.usb_channels);
    if (return_enabled) {
        usb.return_ring = &return_ring;
        return_control.poll();
        return_ring.take(usb.return_map);
        std::printf("USBRETURN following file=%s status=%s capture=%u%s\n", options.usb_return_file.c_str(),
                    options.usb_return_status.c_str(), options.dante_rx_channels,
                    options.usb_channels != kChannels ? " usb=32" : "");
        print_usb_return("first", return_control);
        return_thread = start_thread(usb_return_entry, &return_context, "usb return");
    }
    // The Dante TX channel map: first poll here, so the map is in force before the loop;
    // the thread owns every later poll. Only with the USB half.
    static usb16x16::owner::dante_tx::TxMap tx_ring;
    static usb16x16::owner::dante_tx::DanteTxControl tx_control(
        tx_ring, {options.dante_tx_file, options.dante_tx_status}, options.dante_tx_channels, options.usb_channels);
    DanteTxContext tx_context{&tx_control};
    pthread_t tx_thread{};
    const bool tx_enabled = !options.no_dante_tx && !options.no_usb;
    if (tx_enabled) {
        tx_control.poll();
        std::printf("DANTETX following file=%s status=%s playback=%u%s\n", options.dante_tx_file.c_str(),
                    options.dante_tx_status.c_str(), options.dante_tx_channels,
                    options.usb_channels != kChannels ? " usb=32" : "");
        print_dante_tx("first", tx_control);
        tx_thread = start_thread(dante_tx_entry, &tx_context, "dante tx");
    }
    if (dsp.enabled() && dsp.has_print_strips()) {
        for (const auto& spec : dsp.print_strips().specs()) {
            for (std::size_t c = 0; c < spec.width; ++c) {
                if (spec.channels[c] >= options.dante_rx_channels) {
                    std::printf("PRINT warning: strip %s reads Dante input %zu and the capture has %u; that strip does not run\n",
                                spec.source_id.c_str(), spec.channels[c] + 1, options.dante_rx_channels);
                    break;
                }
            }
        }
    }
    thread_inventory("before-open", true);

    // 3. The Inferno device, at normal priority: its control threads inherit the opener's policy.
    // Static: its scratch and the Dante source ring are too large for the loop's stack.
    static NetHalf net;
    if (tx_enabled) {
        net.tx_ring = &tx_ring;
        tx_ring.take(net.tx_map);
    } else if (options.usb_channels != kChannels) {
        // Without the map at 32: source n to transmit channel n, the direct half clamped to the width.
        net.tx_map = usb16x16::owner::dante_tx::identity_map(options.usb_channels);
        usb16x16::owner::dante_tx::clamp(net.tx_map.direct, options.dante_tx_channels);
        net.tx_map.identity = usb16x16::owner::dante_tx::is_identity(net.tx_map.dest, net.tx_map.direct);
    }
    net.capture = open_net(options, SND_PCM_STREAM_CAPTURE);
    net.playback = open_net(options, SND_PCM_STREAM_PLAYBACK);
    net.lead = options.tx_lead;
    net.guard = options.guard;
    // The Dante source ring: for a preset with a Dante source or headphones (Talkback). Its margin
    // over the lead covers a capture period of delivery and two host blocks of read-ahead.
    if (dsp.enabled() && (dsp.has_net_sources() || dsp.has_headphones())) {
        net.ring_enabled = net.ring.set_channels(net.capture.channels);
        net.ring_margin = net.capture.period + 2 * options.usb_period + kResyncMargin;
        telemetry.net_ring_enabled.store(net.ring_enabled, std::memory_order_relaxed);
        std::printf("NETRING enabled=%d channels=%zu margin=%lu stage_net_inputs=%zu monitor=%d\n", net.ring_enabled ? 1 : 0,
                    net.ring.channels(), static_cast<unsigned long>(net.ring_margin), dsp.stage().topology().inputs_net,
                    monitor_enabled ? 1 : 0);
        if (dsp.stage().topology().inputs_net > net.capture.channels) {
            std::printf("NETRING warning: the preset reads %zu Dante inputs and the capture has %zu; the rest are silence\n",
                        dsp.stage().topology().inputs_net, net.capture.channels);
        }
        if (net.lead + net.ring_margin >= usb16x16::owner::NetSourceRing::kCapacityFrames / 2) {
            std::printf("NETRING warning: lead (%lu) + margin (%lu) >= %zu; ring calibration will fail and Dante sources will stay silent\n",
                        static_cast<unsigned long>(net.lead), static_cast<unsigned long>(net.ring_margin),
                        usb16x16::owner::NetSourceRing::kCapacityFrames / 2);
        }
    }
    const std::int64_t opened = now_ns();
    const bool have_rx = wait_for_thread("flows RX", 3000);
    const bool have_tx = wait_for_thread("flows TX", 3000);
    std::printf("NETTHREADS flows_rx=%d flows_tx=%d waited_ms=%" PRId64 "\n", have_rx ? 1 : 0, have_tx ? 1 : 0,
                (now_ns() - opened) / 1000000);
    if (!have_rx || !have_tx) {
        std::printf("FATAL the plugin's network threads did not appear\n");
        return 1;
    }
    thread_inventory("after-open", true);

    // 4. The lead as silence, then the one start of each stream.
    if (!commit_playback(net, nullptr, net.lead, telemetry)) {
        fail("first lead", static_cast<int>(telemetry.last_error.load()));
    }
    int rc = snd_pcm_start(net.capture.handle);
    if (rc < 0) fail("start capture", rc);
    rc = snd_pcm_start(net.playback.handle);
    if (rc < 0) fail("start playback", rc);
    std::printf("NETSTART capture=%s playback=%s\n", snd_pcm_state_name(snd_pcm_state(net.capture.handle)),
                snd_pcm_state_name(snd_pcm_state(net.playback.handle)));

    // 5. Only now does the loop thread turn real-time.
    if (options.stack_prefault_kb != 0) {
        prefault_stack(static_cast<std::size_t>(options.stack_prefault_kb) * 1024);
        std::printf("STACK prefaulted kb=%u\n", options.stack_prefault_kb);
    }
    if (options.realtime) {
        sched_param parameters{};
        parameters.sched_priority = options.priority;
        const int result = pthread_setschedparam(pthread_self(), SCHED_FIFO, &parameters);
        if (result != 0) {
            std::printf("FATAL SCHED_FIFO: %s\n", std::strerror(result));
            return 1;
        }
    }
    thread_inventory("running", true);
    // 6. Release the telemetry and, with it, the steward to look for the gadget.
    telemetry.running.store(true, std::memory_order_release);

    const std::int64_t started = now_ns();
    std::int64_t next = started + kTickNs;
    std::int64_t last_wake = started;
    // --idle-phase: the wake the host's last block arrived on.
    std::int64_t block_wake = started;
    const std::int64_t idle_phase_ns = options.idle_phase_us < 0 ? -1 : static_cast<std::int64_t>(options.idle_phase_us) * 1000;
    int exit_code = 0;
    bool stalled = false;
    const bool tracing = options.gap_trace_us != 0;
    std::int64_t marks[4]{started, started, started, started};
    std::int64_t service_ended = started;
    rusage usage_before{};
    int cpu_before = 0;
    if (tracing) {
        getrusage(RUSAGE_THREAD, &usage_before);
        cpu_before = sched_getcpu();
    }
    while (!stop_requested.load(std::memory_order_relaxed)) {
        int woke = 0;
        const std::int64_t wait_began = tracing ? now_ns() : 0;
        std::int64_t now = 0;
        // --starve-floor: set by the last wake only if it rode through an empty wake; taken here,
        // so only the wait that follows it is shortened.
        const std::int64_t wait_deadline = usb.tx_wait_deadline;
        usb.tx_wait_deadline = 0;
        // While a host is sending, its frames time the loop; otherwise a 1 ms grid does.
        if (usb.attached && usb.tx != TxState::idle && usb.tx_holdoff == 0) {
            timespec timeout{0, static_cast<long>(kTickNs)};
            if (wait_deadline != 0) {
                // Measured from the wake the depth was found on, so the service's own time is in it.
                timeout.tv_nsec = static_cast<long>(std::clamp<std::int64_t>(wait_deadline - now_ns(), 0, kTickNs));
            }
            woke = ppoll(handles.capture_poll, static_cast<nfds_t>(handles.capture_poll_count), &timeout, nullptr) > 0 ? 1 : 2;
            const std::int64_t returned = now_ns();
            if (woke == 1) block_wake = returned;
            next = idle_phase_ns < 0 ? returned + kTickNs : idle_grid_next(block_wake, idle_phase_ns, returned);
            // The wake's time: nothing ran since the read above.
            now = returned;
        } else {
            timespec target{};
            target.tv_sec = static_cast<time_t>(next / 1000000000LL);
            target.tv_nsec = static_cast<long>(next % 1000000000LL);
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, nullptr);
            next += kTickNs;
            now = now_ns();
        }
        store_max(telemetry.gap_us_max, (now - last_wake) / 1000);
        if (tracing) {
            rusage usage{};
            getrusage(RUSAGE_THREAD, &usage);
            const int cpu = sched_getcpu();
            if ((now - last_wake) / 1000 >= static_cast<std::int64_t>(options.gap_trace_us)) {
                const std::uint64_t slot = telemetry.gaps.written.load(std::memory_order_relaxed);
                GapEvent& g = telemetry.gaps.events[slot % telemetry.gaps.events.size()];
                g.at_ns = now;
                g.gap_us = (now - last_wake) / 1000;
                g.wait_us = (now - wait_began) / 1000;
                g.woke = woke;
                g.stage_us[0] = (marks[0] - last_wake) / 1000;
                g.stage_us[1] = (marks[1] - marks[0]) / 1000;
                g.stage_us[2] = (marks[2] - marks[1]) / 1000;
                g.stage_us[3] = (marks[3] - marks[2]) / 1000;
                g.stage_us[4] = (service_ended - marks[3]) / 1000;
                g.other_us = (wait_began - service_ended) / 1000;
                g.cpu_before = cpu_before;
                g.cpu_after = cpu;
                g.voluntary = usage.ru_nvcsw - usage_before.ru_nvcsw;
                g.involuntary = usage.ru_nivcsw - usage_before.ru_nivcsw;
                g.minor_faults = usage.ru_minflt - usage_before.ru_minflt;
                g.major_faults = usage.ru_majflt - usage_before.ru_majflt;
                telemetry.gaps.written.store(slot + 1, std::memory_order_release);
            }
            usage_before = usage;
            cpu_before = cpu;
        }
        last_wake = now;
        telemetry.wakes.fetch_add(1, std::memory_order_relaxed);
        if (!service(net, usb, handles, options, now, telemetry, tracing ? marks : nullptr)) {
            // Not recoverable by design: a prepare here is the six-second dropout.
            exit_code = 3;
            break;
        }
        if (tracing) service_ended = now_ns();
        if (options.stall_at != 0 && !stalled && now - started >= static_cast<std::int64_t>(options.stall_at) * 1000000000LL) {
            stalled = true;
            timespec stall{0, static_cast<long>(options.stall_ms) * 1000000L};
            nanosleep(&stall, nullptr);
            telemetry.stall_injected_ms.store(options.stall_ms, std::memory_order_relaxed);
        }
        if (next < now) next = now + kTickNs;   // a stall: do not run a burst of catch-up wakes
        if (options.seconds != 0 && now - started >= static_cast<std::int64_t>(options.seconds) * 1000000000LL) break;
    }
    stop_requested.store(true, std::memory_order_relaxed);
    loop_finished.store(true, std::memory_order_release);
    if (!options.no_usb) pthread_join(steward_thread, nullptr);   // closes the gadget and puts the pitch back
    write_ppm_file(options.ppm_file, telemetry);
    if (live_enabled) pthread_join(dsp_live_thread, nullptr);
    if (meters_enabled) pthread_join(meter_thread, nullptr);
    if (monitor_enabled) pthread_join(monitor_thread, nullptr);
    if (return_enabled) pthread_join(return_thread, nullptr);
    if (tx_enabled) pthread_join(tx_thread, nullptr);
    pthread_join(telemetry_thread, nullptr);

    const double elapsed = static_cast<double>(now_ns() - started) / 1e9;
    std::printf("SUMMARY seconds=%.2f exit=%d tx_frames=%" PRIu64 " rx_frames=%" PRIu64 " tx_resyncs=%" PRIu64
                " tx_lost=%" PRIu64 " rx_resyncs=%" PRIu64 " rx_lost=%" PRIu64 " cleared=%" PRIu64
                " offset_mismatches=%" PRIu64 " net_errors=%" PRIu64 " last_error=%" PRId64 " capture=%s playback=%s\n",
                elapsed, exit_code, telemetry.tx_frames.load(), telemetry.rx_frames.load(), telemetry.tx_resyncs.load(),
                telemetry.tx_lost.load(), telemetry.rx_resyncs.load(), telemetry.rx_lost.load(), telemetry.cleared.load(),
                telemetry.offset_mismatches.load(), telemetry.net_errors.load(), telemetry.last_error.load(),
                snd_pcm_state_name(snd_pcm_state(net.capture.handle)),
                snd_pcm_state_name(snd_pcm_state(net.playback.handle)));
    if (!options.no_usb) {
        std::printf("USBSUMMARY usb_tx=%" PRIu64 " usb_rx=%" PRIu64 " tx_links=%" PRIu64 " tx_reprimes=%" PRIu64
                    " rx_primes=%" PRIu64 " rx_overflow=%" PRIu64 " rx_idle_discards=%" PRIu64 " capture_faults=%" PRIu64
                    " playback_faults=%" PRIu64 " detaches=%" PRIu64 " pitch_write_errors=%" PRIu64
                    " servo_rejected=%" PRIu64 " tx_integral_ppm=%.2f rx_integral_ppm=%.2f out_holes=%" PRIu64
                    "/%u back_holes=%" PRIu64 "/%u\n",
                    telemetry.usb_tx_frames.load(), telemetry.usb_rx_frames.load(), telemetry.tx_links.load(),
                    telemetry.tx_reprimes.load(), telemetry.rx_primes.load(), telemetry.rx_overflow.load(),
                    telemetry.rx_idle_discards.load(), telemetry.usb_capture_faults.load(),
                    telemetry.usb_playback_faults.load(), telemetry.usb_detaches.load(),
                    telemetry.pitch_write_errors.load(), telemetry.servo_rejected.load(), usb.tx_servo.integral(),
                    usb.rx_servo.integral(), telemetry.out_holes.load(), telemetry.out_hole_max.load(),
                    telemetry.back_holes.load(), telemetry.back_hole_max.load());
    }
    if (!options.no_usb && options.prime_pair) {
        std::printf("PRIMEPAIRSUMMARY deferred=%" PRIu64 " passed=%" PRIu64 "\n", telemetry.tx_pair_deferred.load(),
                    telemetry.tx_pair_passed.load());
    }
    if (net.ring_enabled) {
        std::printf("NETRINGSUMMARY calibrated=%d offset=%" PRId64 " net_ring_underruns=%" PRIu64 " net_ring_overruns=%" PRIu64
                    " net_ring_late=%" PRIu64 " net_render=%" PRIu64 " net_mix=%" PRIu64 "\n",
                    net.ring.calibrated() ? 1 : 0, net.ring.offset_frames(), net.ring.underruns(), net.ring.overruns(),
                    net.ring.late(), telemetry.net_render_frames.load(), telemetry.net_mix_frames.load());
    }
    if (exit_code == 3) {
        std::printf("FATAL the Inferno PCM reported an error; with the stock plugin this is an underrun "
                    "(run the plugin built from patches/0001 with XRUN_REPORT \"0\")\n");
    }
    unsigned tx_tid = 0;
    thread_inventory("before-close", true, options.wait_tx_summary ? &tx_tid : nullptr);
    const int drop_result = snd_pcm_drop(net.playback.handle);
    if (options.wait_tx_summary) {
        const auto start = now_ns();
        const char* state = drop_result < 0 ? "drop_failed" : wait_for_tx_exit(tx_tid);
        std::printf("TXWAIT tid=%u state=%s drop=%d waited_us=%" PRId64 "\n",
                    tx_tid, state, drop_result, (now_ns() - start) / 1000);
        std::fflush(stdout);
    }
    snd_pcm_close(net.playback.handle);
    snd_pcm_drop(net.capture.handle);
    snd_pcm_close(net.capture.handle);
    return exit_code;
}
