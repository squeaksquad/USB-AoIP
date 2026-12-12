# OUT completion trace (experiment, never installed)

`uac2-out-trace-6.18.34.patch` (GPL-2.0-only, `LICENSING.md`) adds a
read-only trace of the gadget's OUT endpoint (host to gadget, the capture side)
to `u_audio`. It goes on top of either high-bandwidth patch
(`uac2-high-bandwidth-6.18.34.patch` or `-624-`; their `u_audio.c` hunks are
the same), with the same `patch -p5` as the others, and changes `u_audio.ko`
only. The completion handler also copies a few words into a preallocated array.
This adds work to every OUT completion and can affect timing.

Preimage: `u_audio.c` after the four installed patches, `uac2-channels32` and a
high-bandwidth patch, sha256 `7120b26e...b0a6`; after this patch `e4a8e7ec...fb07`.
Both builds on the Pi gave `u_audio.ko` `bd7537f8`. Keep the trace reader's
headers after the last export. Including them at the top changed the symbol
CRCs and hence the dependent module. With the headers at the end,
`usb_f_uac2.ko` matches the control byte for byte for both packet sizes.

## What it records

At every `u_audio_start_capture()` (the host setting OUT alt 1) the trace is
reset and a new generation starts. The first 40,000 OUT completions (about
5 s at one per microframe) are kept; later ones are only counted. The trace
stays after `u_audio_stop_capture()` until the next start, including the
completions of the teardown itself (dequeued requests). One trace for the
module: with two gadgets loaded they would share it.

Per completion, taken at entry, before any early exit:

| column | meaning |
|---|---|
| `gen` | generation (one per start) |
| `idx` | index in this generation |
| `mono_ns` | `ktime_get_ns()` (CLOCK_MONOTONIC) at entry to the completion |
| `frame` | `req->frame_number` as the UDC left it (dwc2: target microframe, 14 bits) |
| `length`, `actual` | `req->length`, `req->actual` in bytes |
| `status` | `req->status`, signed (e.g. -18 EXDEV, -104 ECONNRESET, -108 ESHUTDOWN) |
| `qret` | `usb_ep_queue()`'s result when the request was queued again |
| `req` | the request's slot (0 to req_number-1), -1 unknown |
| `hw_ptr` | capture ring byte offset after the copy, -1 if nothing was copied |
| `flags` | 0x1 ep_disabled (freed), 0x2 shutdown (not queued again), 0x4 no substream, 0x8 not running, 0x10 copied, 0x20 period elapsed, 0x40 requeued |

No audio bytes. In the completion: one spinlock (irqsave) around a 40-byte
copy, no allocation, no printk, no sleeping. The 1.6 MB array is allocated at
module load (`vzalloc`); the module refuses to load if it cannot be.

## Reading it

`/proc/usb_aoip_out_trace`, mode 0444, readable by the normal user over ssh:

```bash
# while the stream runs, ~7 s after the open (the 40,000 are in by ~5 s)
ssh -o HostKeyAlias=audio-dev.local bdimaio@192.168.1.201 \
  cat /proc/usb_aoip_out_trace > out-trace-$(date -u +%Y%m%dT%H%M%SZ).tsv
```

Use the wlan0 address during a measurement: the file is about 1.8 MB and eth0
carries the Dante flows. The header and the row count are taken when the file
is opened, so an early read is a consistent prefix. If a new start resets the
trace while it is being read, the read ends with `# end truncated gen=N
reset_by_gen=M` instead of `# end complete`; read again.

Format (TSV after `#` header lines):

```
# usb_aoip_out_trace v1
# gen=3 cap=40000 count=40000 total=56012 errors=0 qerrors=0
# start_mono_ns=... start_real_ns=... stop_mono_ns=0
# read_mono_ns=... read_real_ns=...
# srate=96000 maxpacket=624 mult=2 req_bytes=1248 req_number=4 binterval=1 ssize=3 channels=32 speed=3
# flags: 0x1 ep_disabled ...
gen	idx	mono_ns	frame	length	actual	status	qret	req	hw_ptr	flags
3	0	123456789	4711	1248	1152	0	0	0	1152	0x50
...
# end complete gen=3 count=40000
```

`total`, `errors` and `qerrors` count the whole generation, past the cap too.
`stop_mono_ns` is 0 while the stream runs. `start_real_ns` is the wall clock
taken with `start_mono_ns`: wall = start_real + (mono - start_mono), which is
how the analyzer lines the trace up with the owner's `wall=` lines.

## Analyzer

```bash
python3 out-trace.py out-trace-....tsv [--owner-log owner.log] [--json] [--list N] \
  [--maxpacket B] [--frame-mod M] [--window S]
python3 test_out_trace.py      # its tests
```

It reports status, requeue and flag counts and the `actual` distribution (in
frames), then frame gaps (consecutive completions whose `frame` differs by
other than the service interval, modulo 16384 at high speed; wraps are not
gaps) and time gaps (more than 1.5 intervals apart), and tests the
full-transaction hypothesis: a packet whose last transaction is full
(`actual > 0` and `actual % maxpacket == 0`, so 624 or 1248 on 2 x 624, 672 or
1344 on 2 x 672; `--maxpacket` overrides the header). H1: every frame gap
follows such a packet. H2: every such packet is followed by a frame gap. Each
is HOLDS / FAILS with counterexamples, beside the 2 x 2 counts. With
`--owner-log`, the owner's FLOWTRACE lines within `--window` s (default 0.05)
of each gap are printed under it. Teardown completions and those after the
stop are counted but kept out of the gap analysis.

In the Pi's 6.18.34 dwc2 gadget driver, the non-descriptor DMA path
assigns `target_frame` to both successful and expired requests. Consecutive
numbers can include failed transfers. Inspect signed status and actual bytes
as well as the gap report. The driver sets `actual` to zero when completing
expired requests with `-ENODATA`. These records alone cannot establish what
the host sent on the wire. Timing gaps can also include interrupt latency.

## Span (second diagnostic, `uac2-out-span-6.18.34.patch`)

The dwc2 driver forces `actual` to 0 on an expired (`-ENODATA`) OUT request,
so the trace cannot say whether data landed in its buffer. The span patch
(GPL-2.0-only, incremental, `patch -p5` after the trace patch; preimage
`e4a8e7ec...fb07`, postimage `8e9eeddc...42ba`; changes `u_audio.ko` only)
measures that from the buffer itself. OUT only; IN is untouched.

While the CPU owns an OUT request, the request's `length` bytes are filled
with a repeating 4-byte marker (`0xa55ac33c` as a native word): before the
first `usb_ep_queue()` of each start, and in the completion after the copy
into the capture ring, just before the request is queued again. At the next
completion, at entry and before any early exit, the last byte that differs
from the marker gives `span` = its offset + 1 (0: no byte differs). It is a
lower bound on how far the UDC wrote: written bytes that happen to equal the
marker at the end are not counted. Only `span` leaves the kernel; no audio
and no marker bytes.

- Only for `length` 1248 (2 x 624) or 1344 (2 x 672), within the slot's
  allocation, word-aligned. Fill and scan are word loops (at most 336
  words each), no allocation, no lock.
- A completion is measured only if its slot was armed for that same
  request, length and generation; the slot is cleared on read. Anything
  else (never armed, an earlier start, a stale request sharing the slot,
  more than 64 slots) reports `span` -1 rather than reading an old buffer.
- Cache: the buffer is mapped `DMA_FROM_DEVICE` at queue time, which on
  arm64 cleans the marker to memory, and unmapped before the completion,
  which invalidates the CPU's lines. If the UDC bounced the transfer
  through its own buffer, or the map did not clean for `FROM_DEVICE`, the
  span would be meaningless. DMA in 4-byte units can round a span up to a
  multiple of 4.
- The marker fill adds a ~1.3 kB write per completion beside the trace's
  own cost.

Format: the first line is `# usb_aoip_out_trace v2`, a header line
`# span marker_bytes=... lengths=1248,1344 measured=N unarmed=N expired=N
expired_written=N` (whole generation, past the cap: measured spans, known
lengths not armed, expired completions measured, and of them span > 0), the
flags line, and a `span` column after `flags`. `out-trace.py` reads both v1
and v2. For v2 it also prints the expired spans' distribution (does 672 land
on an expired 48 kHz request?), success span against `actual` (equal, over,
under, as `actual->span` counts; what arrived at 96 kHz), and the spans of
each expired run beside its count.

## Active-rate OUT length

Apply `uac2-out-rate-6.18.34.patch` with `patch -p5` in the function
source directory after either high-bandwidth patch. For measurement apply
the v1 trace first, then the rate patch. Omit the span patch. In a trace,
read the row's `length` for the armed bytes. The header's `req_bytes`
still describes the endpoint capacity.

At 32 channels and 48 kHz, seven frames fit in one 672-byte transaction.
Arming two leaves dwc2 waiting for a second transaction when the first
one fills exactly. The patch arms one here and two on 624. It uses the
active rate plus the descriptor's feedback allowance, cached until the
rate changes. Requests already queued retain their length until requeued.
The 96 kHz case still needs two transactions on both splits.

Run `OUT_RATE_BASE=/path/to/highband/u_audio.c python3 test_out_rate.py`
from this directory. Without the base source the application checks skip.

## Removing it

Stop the candidate owner, run `sudo -n /usr/local/sbin/setup-usb-aoip-32 rollback`
and start the studio service again. Verify that the proc file is gone, both
installed module versions are back and the service start check passes.

## Feedback queue and IRQ timing (2026-12-12)

Run `sudo ./trace-irq.sh` on audio-dev with the candidate active and the
host idle. Start one host open on READY. Redirect stdout to a trace and
stderr to a separate stats file. The private tracefs instance records five
seconds of CPU 0 USB IRQ entry/exit and gadget givebacks. Verify the IRQ
affinity and zero overruns. The two handlers share IRQ 34, so pair each
entry with its own exit, including unhandled calls. No payload is recorded.
The helper waits 15 seconds after capture before dumping the trace for a
50-impulse open. Use the management interface for the dump, or redirect
it locally on the Pi and retrieve it once the host closes the stream.

The control's longest handler took 216 us. Its only giveback was ep2in
(4-byte feedback), 2 us after entry. The next handled IRQ expired two
ep1out and two ep3in requests. The OUT-only trace misses the preceding
feedback callback and both IN expiries.

In the Pi's 6.18.34 dwc2 gadget driver, the initial IN NAK loop gives
back an expired head before advancing its target. With one request,
the callback queues onto an empty endpoint. The queue path advances the
elapsed target, then the outer loop advances it again. At feedback interval
8, this leaves the target one interval ahead. At current frame 16376 the
target has already wrapped to 0. Successful IN completion advances it to
8, clearing frame_overrun. The empty-queue loop now sees 8 as elapsed
and advances 2047 times to wrap again. Subsequent cycles are aligned.
This is a source-based model (`python3 test_feedback_pair.py`), not an
instrumented count of iterations.

Apply `uac2-feedback-pair-6.18.34.patch` with `patch -p5` in a copy of
the highband624 function build directory, without the trace, span or
active-rate patches. Rebuild both modules with build-channels32.sh's
make command. Only u_audio should change. Keep the original four audio
requests. The second feedback request keeps the queue nonempty at the
first giveback. Each request owns its buffer until disable or a queue
failure. Feedback changes can reach the host one poll later. Check both
pitch tracking and repeated shutdown/startup before considering promotion.
