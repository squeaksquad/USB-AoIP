# One rate for both directions: the owner's tied pitch

2026-12-11. Option A is BUILT as `--tie-pitch` (off by default) and was run once at
32 channels / 96 kHz: see "Result" at the end. Not installed. For the 96 kHz fault on the 32-channel
gadget (handoff, FOUND 2026-12-11 20:46-21:07 UTC). Read `owner/servo.hpp` and
`run_servos` in `owner/main.cpp` beside it.

## What the two servos do today

The gadget has one clock. `Capture Pitch` (`pitch_c`) is the feedback the Mac's
output follows; `Playback Pitch` (`pitch_p`) is the rate of the stream the Mac
receives and times its IO from. The owner holds two depths, the outgoing lead
`tx` (target `--tx-lead`) and the return queue `rx` (target `--rx-queue`), each
with its own `PitchPi`. In frames a second, with U the host's rate and D Dante's:

    d(tx)/dt = U * pitch_c - D
    d(rx)/dt = D - U * pitch_p
    d(tx + rx)/dt = U * (pitch_c - pitch_p)

So the sum of the two depths moves only when the pitches differ, and every
frame it gains was taken out of the Mac's own output buffer (the Mac produced
frames at `pitch_p` and was asked for them at `pitch_c`). The round trip the
host counts does not change, which is why this was never seen as a level.

The two targets fix the sum (96 kHz: 256 + 192 = 448). The primes do not land
on it, and the two servos then drive the sum to 448 whatever the primes left,
at the Mac's expense. From the owner logs of 2026-12-11 (`tx_mean + rx_mean`,
first settled second of an open, then 20 to 30 s later):

| Case | Sum after the open | Later | Out of the Mac | `pitch_c - pitch_p` |
|---|---|---|---|---|
| 16 ch, 96 kHz (`hb16`) | 437-439 | 443-444 | about 7 frames | 3-7 ppm |
| 32 ch, 96 kHz (`req_number` 4 and 8) | 412-415 | 435-442 | 23-30 frames | 7-23 ppm |
| 32 ch, 48 kHz (target 224) | 234 | 228-230 | -5 (given to the Mac) | -4 to -9 ppm |

The no-owner test broke the Mac's output about 3 s into +80 ppm at 96 kHz,
which is about 23 frames; +10 ppm for 10 s is 1 frame. That fits a margin of
a few tens of frames in the Mac's output path, spent by the integral of the
difference, as well as it fits a rate threshold. Which of the two it is does
not matter to this design; it is one no-owner run to tell (+20 ppm for 60 s).

At 32 channels and 96 kHz the sum starts 24 frames lower than at 16 because
`tx` drops 22-23 frames in the second second of the open while `rx` does not
move (`diag96-owner.log`: 220.1 -> 198.5, 201.0 -> 177.9). That drop is not
made by the servos (the pitches are 6 ppm apart then) and is one of the two
open questions; the servos' part is that they then take those frames back from
the Mac.

## Options

**A. One rate (recommended).** `pitch_c = pitch_p` always, from one `PitchPi`.
With both directions flowing its error is half the differential depth error,

    e = ((tx - tx_lead) - (rx - rx_queue)) / 2

which moves at the same frames per ppm-second as one depth does today, so `kp`
and `ki` keep their meaning and the 83 s time constant. With one direction
flowing the error is that direction's own. The sum is then constant from the
primes on: the Mac's buffer is never drawn on or filled, at any width or rate,
by construction and not by a bound. Each depth rests at its target plus half
of (sum - target sum): at 16 / 96 about 2 to 5 frames under each target, at
32 / 96 about 17 under each until the start drop is fixed, at 32 / 48 5 over.

**B. Two servos, the difference clamped to the harmless side**
(`pitch_c <= pitch_p`). Depths reach their targets when the primes left a
surplus (the Mac takes it) and behave as A when they left a shortfall. It
keeps a mechanism whose only effect is to move frames between the Mac's buffer
and the owner's, on the strength of one 10 s test at -80 ppm; how much the Mac
will hold before it does something is not known. Not recommended.

**C. A plus a slow bounded bias** (the bridge's mode 2: common rate, 2 ppm
per-direction biases). Same objection as B at a smaller scale, and the handoff
of 2026-09-03 shows a 2 ppm loop cannot move a depth usefully anyway.

A depth that is wrong under A is corrected where it is made, at the prime:
`PRIME_DROP`, `TX_LEAD`, `RX_QUEUE` per rate in `transport.conf`. Changing the
sum there changes the round trip, which is the honest cost; today the same
frames are hidden in the Mac.

## A as built

- `--tie-pitch`, off by default. Without it the two-servo code runs as it
  does now and the command line, log lines and behaviour are unchanged.
- `servo.hpp`: a pure function for the tied error from (tx flowing, tx
  figure, rx flowing, rx figure, targets), unit-tested in `servo_test.cpp`
  with a two-depth plant: the sum is constant to the frame, the differential
  settles as one depth does today, one direction alone settles on its target.
- `run_servos`: one `PitchPi` (`usb.tx_servo` is reused; `rx_servo` mirrors
  it so `tx_i`, `rx_i` and the ppm file read as before). It updates only in a
  second when every flowing direction's `DepthFilter` closed; otherwise the
  pitch is held (a held-back second lasts at most five).
- Both controls are written from the one value in every state where either
  direction flows; both go to nominal only when neither does. Today each goes
  to nominal with its own direction, so a host that has stopped playing but
  still records sees `pitch_c` at nominal and `pitch_p` at the learned offset,
  tens of ppm apart, harmless only because nothing is being sent.
- A direction that joins changes the error's form (own -> half differential):
  a step of at most `kp` times a few tens of frames in the common rate, which
  the Mac follows as it follows any clock; the integral is kept, not reseeded.
- Unchanged: both primes, the prime drop, capture drain, idle phase, the
  re-prime rules (`depth < kPacketFrames`, the ceiling, the return queue's
  slack limit), the steward, the audio path.

## What changes at 16 channels with the option on

Nothing in the audio path or, by the arithmetic above, in the round trip. The
depths rest a few frames off their targets instead of on them (96 kHz: 2 to 5
under; 48 kHz to be read from the installed set's log, 32 / 48 suggests about
5 over). The return queue's floor and the lead's margin move by the same few
frames. It is a timing change to the audio path: the full battery at every
rate before it is accepted.

## What it does not address

The drop of `tx` in the second second of a 32-channel 96 kHz open, and the
8-frame step in the harness level early in each open, both happen with the
pitches within 6 ppm. If they are the Mac's start-up and not the difference,
tying will remove the storms and the late-run faults (which grow as the sum
is pulled up) and leave the early step. The test order says which: 32 / 96
tied, ten opens then 800 impulses; then `hb16` at 96; then 32 / 48.

## Result (2026-12-11 21:23-21:39 UTC, 32 channels / 96 kHz only)

Candidate `3ca3aa4a` with `--tie-pitch`, `hb` gadget (2 x 672), `req_number` 4:
`pitch_c = pitch_p` on every line, and the fault is still there. All ten opens
have the 8-frame step and the level is 612 to 728 from open to open. The
inference that the pitch difference is the whole 32-channel fault was wrong.
The `hb16` and 32 / 48 runs were not made. Handoff, MEASURED of that time.

What the tied run did show:

- The arithmetic holds: after the first seconds the sum is constant to 0.2
  frames for the rest of each open, and the level is the sum plus 220.4
  (+-0.2) on all ten opens. The Mac's share is a constant once the sum cannot
  move, so the level's draw is the sum's draw.
- The first prime is anchored at 32 channels too: sum 435.4 to 436.0 on every
  open (16 channels: 437 to 439). One to three seconds later the host's
  outgoing stream is interrupted: either the lead loses 24 frames and the
  level rises 8 at the same moment, or the direction starves, goes idle and
  primes a second time at a depth nobody chose (5 opens of 11; `tx_links` +2).
  That event, not the servos and not the prime, is the lower `tx_mean` and the
  8-frame step of the FOUND entry. What interrupts the stream is not known.
- One addition to "A as built", found in review: `u_audio` puts a stream's
  pitch back to nominal when the host starts it, and tied, the wanted value
  need not change across that, so the steward is told to write both controls
  again whenever a direction starts to flow (`pitch_epoch`).

Later the same day (handoff, FOUND 22:05-22:20 UTC): the interruption is a
two-microframe stall of the host's outgoing stream, there with the pitches at
nominal too, and the second prime is the owner's `starved` rule firing on the
one empty wake it makes. Neither is the servo's.
