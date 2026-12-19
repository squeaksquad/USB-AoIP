# The monitor block's three files

The shared contract between the web service (`web-control/usb16x16-web`,
Python), the applier (`web-control/usb16x16-apply`, Python) and the audio
engine (the Dante owner, C++), for phase 3 of `REDESIGN-2026-11.md`, the
monitor block. Written 2026-11-18 from the phase 3 design; where that design
left something open, the resolution is here and marked **Resolved**. A
parser on either side follows this file, not the other side's code.
`ACCESS.md`, "The monitor path", says why the files are where they are.

**Two versions.** Version 1 is the format of 2026-11-18 and is what every
installed part reads and writes. Version 2 (2026-12-10, the Control Room's
sources; a contract, nothing built yet) adds what a set listens to: the
sources of the running preset, which of them each set has selected, and how
they combine. Each section below gives version 1 first, as it was, and then
what version 2 adds; "Versions 1 and 2 side by side", at the end, says who
writes which and when. Everything said of version 1 stays true of it.

| File | Written by | Read by | Path |
|---|---|---|---|
| State | the web service (unprivileged) | the owner, polled every 10 ms; the web service at its start | `/run/usb-aoip-monitor/state`, and a remembered copy in `/var/lib/usb-aoip-monitor/state` |
| Limits | the applier (root), as request kinds `monitor-limits` and `monitor-reference` | the owner, polled; the web service | `/var/lib/usb16x16-apply/monitor-limits` |
| Status | the owner | the web service | `/run/usb16x16-dante/monitor.status` |

## Rules all three share

- **Text, ASCII only**, one record per line, each line ended by `\n` (no
  `\r`, no tab). Fields are separated by exactly one space; there is no
  leading or trailing space. The last line is `end` followed by `\n`, and
  nothing comes after it. A reader refuses anything else, including a byte
  outside ASCII.
- **Fixed order.** The lines and the fields within a line come in exactly
  the order shown below. A reader does not accept them in another order,
  repeated, or with unknown keys. (**Resolved**: the design gave the lines
  but not whether their order was free. It is not; that keeps both parsers
  a sequence of exact matches.)
- **Numbers** (`<db>` below) are written with one decimal: an optional `-`,
  one to three digits, a `.`, one digit (`-20.0`, `0.0`, `-0.0`). Nothing
  else is a number: no `+`, no exponent, no `nan`, no `inf` (one exception,
  `gain_db` in the status), no missing decimal. Each field's range is given
  below; a number outside it makes the file invalid, not clamped.
  (**Resolved**: "printed with one decimal" is also the only form a reader
  accepts.)
- **Flags** are `0` or `1`. **Arrays of sixteen** are sixteen flags joined
  by commas, output 1 first.
- **Identifiers.** A set id matches `^[a-z][a-z0-9-]{0,31}$`, and so does a
  source id (version 2). A fold name
  matches `^[a-z0-9.]{1,16}$` (`full`, `5.1`, `stereo`, `mono`). Quoted text
  (`note`, `label`, `reason`) is printable ASCII (0x20-0x7E) without `"` and
  `\`, inside double quotes, and may be empty.
- **Size.** A reader refuses a state or limits file over 8192 bytes and a
  status file over 16384 bytes. A reader of version 2 refuses a state or
  status file over 32768 bytes; the limits file stays at 8192. A reader that
  takes both versions uses the larger cap for either. (**Resolved**: the
  design raised the status cap only. Sixteen sets with twelve sources
  selected in each do not fit a state file of 8192 bytes either, so both
  rise; a version 1 file is far under either cap.)
- **Writing.** Every writer creates a temporary file in the same directory
  with `O_CREAT | O_EXCL | O_NOFOLLOW` under a name starting with `.`, sets
  its mode to 0644 with `fchmod` (whatever the umask), writes it whole,
  `fsync`s it and renames it over the file. A reader therefore sees the old
  file or the new one, never part of one.
- **Reading.** A reader opens the file with `O_NOFOLLOW | O_NONBLOCK`,
  requires a regular file, and reads at most its cap plus one byte. A link,
  a directory, a FIFO or a file over the cap is invalid.
- **Invalid is absent.** A reader that finds a file invalid treats it as if
  it were not there (and may say so in its own log or status). It does not
  use part of it.

## (a) State: `/run/usb-aoip-monitor/state`

What the page asks for. Written by the web service on every change the page
posts; read by the owner, which treats it as untrusted: it validates it by
the rules above and clamps every level to the limits before it uses it.

```
MONITOR-STATE v=1 seq=<n>
active=<setid>|all
dim_db=<db>
subs=on|off
set id=<setid> level_db=<db> trim_db=<db> dim=0|1 mute=0|1 fold=<fold>
...
solo=<16 flags>
mute=<16 flags>
end
```

| Field | Range | Meaning |
|---|---|---|
| `seq` | 1-18 decimal digits | One more on every write. The web service continues from the file it reads back at its start (the run file, else the remembered copy). |
| `active` | `all` or a set id listed below | The speaker set that plays; `all` plays every set. **Resolved**: a set id here must be one of this file's `set` lines. |
| `dim_db` | -40.0 to 0.0 | The dim amount. **Resolved**: the design gave the page's range (-40..0) and not the file's; they are the same. |
| `subs` | `on`, `off` | The subwoofers of every set. |
| `set` lines | 0 to 16, distinct ids | One per set the web service knows: the running preset's, and any it remembers from an earlier one. |
| `level_db` | -96.0 to 0.0 | The set's volume. The owner clamps it to `max_db` of the limits. |
| `trim_db` | -12.0 to 12.0 | The set's trim. |
| `dim`, `mute` | 0, 1 | The set's dim and mute. |
| `fold` | a fold name | The set's fold-down. The owner ignores a fold the running set does not offer (it plays `full`), and `off` (reserved, below) likewise. |
| `solo` | 16 flags | Output solo. |
| `mute` (line) | 16 flags | Output mute. Not the same field as a set's `mute=`: this one is a line of its own. |

### State, version 2

```
MONITOR-STATE v=2 seq=<n>
active=<setid>|all
dim_db=<db>
subs=on|off
set id=<setid> level_db=<db> trim_db=<db> dim=0|1 mute=0|1 fold=<fold> sum=0|1 follow=0|1
...
src id=<srcid> trim_db=<db>
...
sel set=<setid> src=<srcid> cue_db=<db>
...
solo=<16 flags>
mute=<16 flags>
end
```

Every line and field of version 1 keeps its place, range and meaning. New:

| Field | Range | Meaning |
|---|---|---|
| `sum` (on a `set` line) | 0, 1 | 0, exclusive: the set plays one source, the first in source order of those it has selected. 1, additive: it plays every source it has selected, summed. |
| `follow` (on a `set` line) | 0, 1 | For headphones. 1: the set plays what the active speaker set plays, the same sources combined the same way, and its own `sel` lines and `sum` wait unused; under `active=all` it follows the first speakers set of the running preset. 0: its own. The owner ignores it on a speakers set; the web service writes 0 there. |
| `src` lines | 0 to 12, distinct ids | One per source the web service knows, after every `set` line: the running preset's in the preset's order, then any it remembers from an earlier one. The order of these lines is "source order" everywhere below. |
| `trim_db` (on a `src` line) | -24.0 to 12.0 | The source's trim, the same in every set that plays it. The owner clamps it to `src_max_db` of the limits. |
| `sel` lines | 0 to 192 | One per selection: this set has this source selected. Sparse: a pair with no line is not selected. After every `src` line, sorted by the order of the `set` lines and, within a set, by source order. `set` must be a `set` line of this file and `src` a `src` line of it; no two lines have the same pair. |
| `cue_db` | -60.0 to 12.0 | The source's level in this set alone, for a headphone mix. It applies only on a headphones set with `follow=0` and `sum=1`, where the owner clamps it to `src_max_db`; everywhere else the owner ignores it and the web service writes 0.0. |

**What plays.** For a set of the running preset the owner takes the set's
`sel` lines, drops any whose source is not in the running preset or is not
offered to that set (the artifact says which are), and plays the first left
(`sum=0`) or all left (`sum=1`). Nothing left is silence: a set with nothing
selected is a state the page can ask for, and the web service, not the
owner, selects a set's first offered source when it first meets the set. A
source's gain in a set is its `trim_db`, with `cue_db` added where that
applies, each clamped first. A change of selection crossfades over 10 ms.
(**Resolved**: the design gave the lines and not what a selection of a
source the preset does not have, or does not offer, means. It is ignored,
like a fold the set does not offer; the file stays valid.)

**Not in the file.** A set of the running preset with no `set` line starts
as version 1 starts it, with its first offered source selected, `sum=0`,
and `follow=1` on headphones. A source of the running preset with no `src`
line has trim 0.0.

#### A version 2 file

```
MONITOR-STATE v=2 seq=43
active=mains
dim_db=-20.0
subs=on
set id=mains level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0
set id=nearfield level_db=-24.0 trim_db=-1.5 dim=0 mute=0 fold=stereo sum=1 follow=0
set id=phones level_db=-30.0 trim_db=0.0 dim=0 mute=0 fold=full sum=1 follow=0
src id=usb trim_db=0.0
src id=stage trim_db=-3.0
src id=talkback trim_db=0.0
sel set=mains src=usb cue_db=0.0
sel set=nearfield src=usb cue_db=0.0
sel set=nearfield src=stage cue_db=0.0
sel set=phones src=usb cue_db=-6.0
sel set=phones src=talkback cue_db=3.0
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1
end
```

### The remembered copy: `/var/lib/usb-aoip-monitor/state`

The same format, written by the web service at most once every 2 s, 2 s
after the last change (a knob drag is one write, not hundreds, on the SD
card), and on a clean stop if a change is unwritten. `solo` is all zeros in
it. Its `seq` is the run file's at the time of writing. The owner may read it
at its first start since boot for the start rule `last`; nothing else reads
it but the web service at its own start.

### When the run file does not exist

After a boot `/run/usb-aoip-monitor` is empty. The web service then takes
the remembered copy as what it remembers, and does **not** write it to the
run file: the owner's start rule decides the first levels. While the run
file does not exist and the owner's status says `state=start`, the web
service takes from that status the active set and every set's `level_db`,
`trim_db`, `dim`, `mute` and `fold` as its own and **writes the run file
from it at once** (its `seq` one more than the remembered copy's), whether
or not a page is open: it looks every 0.5 s, and on every GET and POST.
So "no run file" means "the owner's first start since boot", and an owner
restart before any knob move reads the run file (the levels it started
with) instead of applying its start rule again. When that write fails the
web service keeps the adopted state in memory and tries again. (**Resolved**:
it takes those five fields and the active set, as the design says, and not
`dim_db`, `subs` or the output arrays, which keep their remembered values.
A run file that exists but fails to parse is discarded at the web service's
start with a log line, and counts as not existing until the next write
replaces it. **Decided 2026-11-18**: the run file is written on adopting,
not only on the first change; before, an owner restart before any knob move
applied the start rule a second time.)

### Example

```
MONITOR-STATE v=1 seq=42
active=mains
dim_db=-20.0
subs=on
set id=mains level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full
set id=nearfield level_db=-24.0 trim_db=-1.5 dim=0 mute=0 fold=stereo
set id=phones level_db=-30.0 trim_db=0.0 dim=0 mute=0 fold=full
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1
end
```

## (b) Limits: `/var/lib/usb16x16-apply/monitor-limits`

What may be asked for, and the reference levels. root:root 0644 in the
applier's state directory, written only by the applier, on the request
kinds `monitor-limits` and `monitor-reference`. The owner reads and
enforces it; the web service reads it to refuse early and to show it.

```
MONITOR-LIMITS v=1
max_db=<db>
start=last|reference|fixed
start_db=<db>
lock=0|1
ref id=<setid> level_db=<db> note="<text>"
...
end
```

| Field | Range | Meaning |
|---|---|---|
| `max_db` | -30.0 to 0.0 | No set's level goes above it. |
| `start` | `last`, `reference`, `fixed` | The levels at the first start since boot: the remembered ones, each set's reference, or `start_db` for every set. |
| `start_db` | -96.0 to 0.0 | The level for `start=fixed`. |
| `lock` | 0, 1 | 1: the reference levels cannot be changed (`monitor-reference` is refused) until a `monitor-limits` request sets it to 0. |
| `ref` lines | 0 to 16, distinct ids | A set's reference level (-96.0 to 0.0) and a note (up to 64 characters). An id need not be a set of the running preset. |

**Absent or invalid**: `max_db=0.0`, `start=last`, `start_db=-30.0`,
`lock=0`, no `ref` lines. A set with no `ref` line has the reference -10.0
and an empty note.

**Clamping.** The applier writes `start_db` and every `ref` level clamped
to `max_db`, so lowering `max_db` lowers them in the file. A reader clamps
again (`min(x, max_db)`), and clamps a set's default reference the same way.
(**Resolved**: the design said the writer clamps; a reader clamping too
costs nothing and means a file written by hand cannot start a set above its
maximum.)

**Corrupt file.** The applier replaces an invalid file with the defaults
merged with the request, and its receipt says so (`limitsReplaced`).

### Limits, version 2

```
MONITOR-LIMITS v=2
max_db=<db>
src_max_db=<db>
start=last|reference|fixed
start_db=<db>
lock=0|1
ref id=<setid> level_db=<db> note="<text>"
...
end
```

One line more, after `max_db`; the rest is version 1's.

| Field | Range | Meaning |
|---|---|---|
| `src_max_db` | 0.0 to 12.0 | No source's `trim_db` goes above it, and no `cue_db`. Each is clamped by itself, so a cued source can stand at twice this above its preset level. |

**Absent or invalid**: `src_max_db=12.0`, and version 1's defaults for the
rest. A version 1 file read by a version 2 reader has `src_max_db=12.0`.
(**Resolved**: the design gave the default and not what it bounds; it
bounds both of a source's two live gains, and not `level_db`, which
`max_db` bounds, nor the level the preset gives the source.)

### Example

```
MONITOR-LIMITS v=1
max_db=-6.0
start=reference
start_db=-30.0
lock=1
ref id=mains level_db=-18.0 note="79 dB SPL C at the desk"
ref id=nearfield level_db=-20.0 note=""
end
```

## (c) Status: `/run/usb16x16-dante/monitor.status`

What the owner is doing and the shape of the running preset. Written by the
owner whenever it changes; read by the web service.

```
MONITOR v=1 gen=<n> seq=<n>|none state=idle|start|applied|refused reason="<text>" t_us=<n>
active=<setid>|all
dim_db=<db> subs=on|off
set id=<setid> kind=speakers|headphones level_db=<db> trim_db=<db> dim=0|1 mute=0|1 fold=<fold> folds=<fold>,... gain_db=<db>|-inf
...
out n=<0..15> set=<setid> role=speaker|sub label="<text>"
...
solo=<16 flags> mute=<16 flags>
end
```

| Field | Range | Meaning |
|---|---|---|
| `gen` | 1-18 digits | One more on every write of this file. |
| `seq` | 1-18 digits, or `none` | The `seq` of the state file the owner last read whole and valid; `none` when it has read none since it started. |
| `state` | `idle`, `start`, `applied`, `refused` | `start`: the owner computed its starting state itself (its first start since boot, no state file) and the levels below are authoritative. `applied`: the state file `seq` is in force. `refused`: the last state file was invalid (the previous state stays in force); `reason` says why. `idle`: no monitor in the running preset. |
| `reason` | quoted text, up to 128 characters | Why, for `refused`; may be empty otherwise. |
| `t_us` | 1-20 digits | The owner's time of this write, microseconds (any clock; for ordering only). |
| `active`, `dim_db`, `subs` | as in the state file | In force. `dim_db` and `subs` share one line here. |
| `set` lines | 0 to 16, distinct ids | One per set of the running preset, in the preset's order. |
| `kind` | `speakers`, `headphones` | |
| `level_db` ... `fold` | as in the state file | In force (after clamping). |
| `folds` | 1 to 8 distinct fold names, comma separated | What the set offers; always includes `full`, and includes `fold`. Never `off`. |
| `gain_db` | a number (-999.9 to 999.9), or `-inf` | The set's effective total gain; `-inf` when muted. The web service passes `-inf` to the page as `null`. |
| `out` lines | 0 to 64 | One per output that belongs to a set, after every `set` line. `set` must be a set listed above; an output shared by sets (a sub) has one line per set; no two lines have the same `n` and `set`. |
| `role` | `speaker`, `sub` | |
| `label` | quoted text, up to 64 characters | The output's name in the preset. **Resolved**: the design did not bound it; it follows the note's rule. |
| `solo`, `mute` | 16 flags each, one line | In force. |

### Status, version 2

```
MONITOR v=2 gen=<n> seq=<n>|none state=idle|start|applied|refused reason="<text>" t_us=<n>
active=<setid>|all
dim_db=<db> subs=on|off net=active|idle
set id=<setid> kind=speakers|headphones level_db=<db> trim_db=<db> dim=0|1 mute=0|1 fold=<fold> folds=<fold>,... gain_db=<db>|-inf sum=0|1 follow=0|1 sum_db=<db>|-inf
...
src id=<srcid> from=usb|dante first=<n> width=<n> label="<text>" trim_db=<db> offer=all|<setid>,...
...
sel set=<setid> src=<srcid> cue_db=<db>
...
out n=<0..15> set=<setid> role=speaker|sub label="<text>"
...
solo=<16 flags> mute=<16 flags>
end
```

Every line and field of version 1 keeps its place, range and meaning; the
`src` and `sel` lines come between the last `set` line and the first `out`
line. The file may be up to 32768 bytes (16384 in version 1). New:

| Field | Range | Meaning |
|---|---|---|
| `net` | `active`, `idle` | `active` while any Dante source plays or is fading in any set, so the owner renders from the network whether or not the computer is streaming; `idle` otherwise. |
| `sum`, `follow` (on a `set` line) | 0, 1 | In force, as in the state file. `follow` is 0 on a speakers set. |
| `sum_db` | a number (-999.9 to 999.9), or `-inf` | The coherent bound of what the set plays: `20*log10(sum g)`, `g` the linear gain of each source playing in the set (its `trim_db`, with `cue_db` where that applies, after clamping). One source at 0.0 gives 0.0; two give 6.0; nothing playing gives `-inf`. It is the headroom the sources take before the set's own level, not a measurement, and it leaves out the level the preset gives each source. A following set reports what it follows. The web service passes `-inf` to the page as `null`. |
| `src` lines | 0 to 12, distinct ids | One per source of the running preset, in the preset's order. |
| `from` | `usb`, `dante` | The side of the device the source comes from. |
| `first` | 0 to 31 | Its first channel on that side, counted from 0. |
| `width` | 1 to 32 | How many channels it has. `first + width` is at most that side's width. |
| `label` (on a `src` line) | quoted text, up to 64 characters | The source's name in the preset. |
| `trim_db` (on a `src` line) | -24.0 to 12.0 | In force (after clamping). |
| `offer` | `all`, or 1 to 8 distinct set ids, comma separated | The sets that may select it; each id is a `set` line above. **Resolved**: the design did not put this in the status. A page let in without a login has no preset to read it from, and draws a set's source buttons from here. |
| `sel` lines | 0 to 96 | The selections in force, in the state file's order: only pairs whose set and source are lines above and whose set is offered the source. A following set's own selections are listed, though they do not play. |
| `cue_db` | -60.0 to 12.0 | In force (after clamping); 0.0 where it does not apply. |

A preset with no monitor section (`state=idle`) has no `src` or `sel`
lines and `net=idle`.

#### A version 2 file

```
MONITOR v=2 gen=18 seq=43 state=applied reason="" t_us=81234999000
active=mains
dim_db=-20.0 subs=on net=active
set id=mains kind=speakers level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full folds=full,stereo,mono gain_db=-18.5 sum=0 follow=0 sum_db=0.0
set id=nearfield kind=speakers level_db=-24.0 trim_db=-1.5 dim=0 mute=0 fold=stereo folds=full,stereo,mono gain_db=-25.5 sum=1 follow=0 sum_db=4.6
set id=phones kind=headphones level_db=-30.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full,mono gain_db=-30.0 sum=1 follow=0 sum_db=5.6
src id=usb from=usb first=0 width=16 label="Computer" trim_db=0.0 offer=all
src id=stage from=dante first=0 width=6 label="Stage 5.1" trim_db=-3.0 offer=mains,nearfield
src id=talkback from=dante first=14 width=1 label="Talkback" trim_db=0.0 offer=phones
sel set=mains src=usb cue_db=0.0
sel set=nearfield src=usb cue_db=0.0
sel set=nearfield src=stage cue_db=0.0
sel set=phones src=usb cue_db=-6.0
sel set=phones src=talkback cue_db=3.0
out n=0 set=mains role=speaker label="L"
out n=1 set=mains role=speaker label="R"
out n=4 set=nearfield role=speaker label="NF L"
out n=5 set=nearfield role=speaker label="NF R"
out n=14 set=phones role=speaker label="Phones L"
out n=15 set=phones role=speaker label="Phones R"
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
end
```

(`nearfield`: 1 + 10^(-3/20) = 1.708, 4.6 dB. `phones`: 10^(-6/20) +
10^(3/20) = 1.914, 5.6 dB.)

### Status, both versions

**Resolved**: the web service reads the whole file by these rules; a file
that fails anywhere is treated as absent, not only one whose first line
fails. The file being old is not a sign that it is stale (the owner writes
it only on a change): the monitor is available when the file exists and is
valid and the Dante service is active.

**The engine flag.** The owner writes this file at every start, also when
its preset has no monitor section (`state=idle`, no `set` lines, `active=all`),
and an owner older than phase 3 never writes it. The web service therefore
reports `control.monitor.engine` (`/api/health`) as: this file exists and is
valid, whatever the unit's state, or the installed owner binary contains the
section loader's literal `dsp artifact: monitor: ` (the applier's
`check_monitor_engine` test; read once per binary, cached by inode, size and
mtime; unreadable is no). It means "this unit's engine loads an artifact
with a monitor section", and the page compiles the section only when it is
true. The file is in the endpoint unit's RuntimeDirectory, so it goes when
the unit stops; the binary then decides, so a preset applied while the
endpoint is stopped keeps its section. (**Decided 2026-11-18**: before, the
file alone decided and such a preset was compiled without it.)

### Example

```
MONITOR v=1 gen=17 seq=42 state=applied reason="" t_us=81234567890
active=mains
dim_db=-20.0 subs=on
set id=mains kind=speakers level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full folds=full,stereo,mono gain_db=-18.5
set id=nearfield kind=speakers level_db=-24.0 trim_db=-1.5 dim=0 mute=0 fold=stereo folds=full,stereo,mono gain_db=-25.5
set id=phones kind=headphones level_db=-30.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full,mono gain_db=-30.0
out n=0 set=mains role=speaker label="L"
out n=1 set=mains role=speaker label="R"
out n=2 set=mains role=speaker label="C"
out n=3 set=mains role=sub label="Sub"
out n=4 set=nearfield role=speaker label="NF L"
out n=5 set=nearfield role=speaker label="NF R"
out n=3 set=nearfield role=sub label="Sub"
out n=14 set=phones role=speaker label="Phones L"
out n=15 set=phones role=speaker label="Phones R"
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1
end
```

## The reserved fold `off`

Added 2026-11-18 (phase 3, step 6: several speaker sets). The compiler gives
every speakers set of a preset with more than one an extra fold named `off`,
last among the set's folds: one row `0 0 0`, so the set's whole view of the
inputs is silent. The owner engages it on every speakers set that is not
selected (`active` names another set; never under `all`, never on
headphones), so a set that is not playing stops feeding the bass of a
subwoofer it shares with the set that is. Muting a set does not engage it:
mute is the output gains' job, and the meters before the gains keep reading.

`off` is not a fold anyone listens in. The status never lists it in `folds=`
and its `fold=` is the fold the set plays when selected; a state file asking
for `off` plays `full`; the web service refuses it in `POST /api/monitor`
and the page draws no "Listen as" button for it even if a status listed it.

At a set switch the fold changes (the old set to `off`, the new one to its
fold) go to the stage with the switch's first publish, and the stage
crossfades each over 10 ms. A sub the two sets share is in both sets: its
first-step gain is min(old set's, new set's), so with the two sets at the same
level it holds its gain while its content crossfades over 10 ms from the old
set's bass to the new one's; the second step then brings it to the new set's
gain (unchanged when equal). A preset with one speakers set has no `off`, and
an artifact compiled before it behaves as before: a set that is not selected
keeps its fold.

## Versions 1 and 2 side by side

Added 2026-12-10 with version 2. The three parts are installed one at a
time and rolled back one at a time, so each must live beside an older one.

- **The owner's status says which it is.** An owner that knows sources
  writes `MONITOR v=2` while the loaded artifact has a `monitor 2` section
  (also when that section has only the default source), and byte for byte
  `MONITOR v=1` while it has a `monitor 1` section or none. An owner before
  sources writes `MONITOR v=1` and refuses every version 2 file as invalid.
- **A version 2 owner reads both.** It takes a version 1 state as the
  version 2 state with these added: on every `set` line `sum=0`, and
  `follow=1` on a headphones set, 0 on a speakers set; one `src` line per
  source of the running preset with `trim_db=0.0`; and the source `usb`
  selected in every set at `cue_db=0.0`. With a preset that has only the
  default source that is exactly what version 1 played. It takes a
  version 1 limits file as version 2 with `src_max_db=12.0`.
- **The web service writes what the owner reads.** It writes
  `MONITOR-STATE v=2` only while the last valid status it read says
  `MONITOR v=2`; otherwise it writes version 1, and keeps what it knows of
  sources to itself. It reads both versions of every file. The remembered
  copy follows the same rule at the time it is written, so a remembered
  version 2 file may meet a version 1 owner after a rollback: the web
  service then writes the run file as version 1 from it, dropping the
  `src` and `sel` lines, `sum` and `follow`.
- **The applier likewise.** It writes `MONITOR-LIMITS v=2` only while the
  status says `MONITOR v=2`, and version 1 otherwise, since an older owner
  would take a version 2 limits file for absent and fall back to
  `max_db=0.0`. A `src_max_db` asked for while the owner is version 1 is
  refused, not dropped. Rewriting a version 2 file as version 1 drops the
  line; the receipt says so.
- **A parser of both** matches the first line, then follows that version's
  sequence exactly: a version 1 file with a `src` line is invalid, and so
  is a version 2 file whose `set` lines lack `sum=` and `follow=`.
- **No status** (the endpoint is stopped, or an owner before phase 3): the
  web service and the applier write version 1.

## Version 3 (Talkback)

Added 2026-12-11 with Control Room Talkback. An owner carrying `usb16x16 talkback v1`
writes `MONITOR v=3` while the loaded preset has a `monitor 2` section with at least
one `headphones` set; otherwise it stays at `MONITOR v=2` (or `v=1`) byte for byte.

- **One added line in both files:** right before `end`,
  `talk on=<0|1> in=<0..31> db=<tenths>` where:
  - `on`: `0` (idle) or `1` (active).
  - `in`: zero-based Dante receive channel (`0..31`) supplying the mono talkback mic.
  - `db`: send trim in tenths of dB (`-24.0` to `12.0`, default `0.0`).
- **Speaker dim interaction:** when `talk on=1` (with a headphones set), every
  `speakers` set is dimmed by `dim_db` (`-20 dB` default), without stacking on
  top of manual `dim=1`: effective dim is `(dim || talk_on) ? dim_db : 0`.
  Headphones sets are never dimmed by talkback.
- **Headphone injection:** the mono Dante receive channel `in` at gain `10^(db/20)`
  sums equally into L and R of every headphones set before its volume knob and
  mute (smooth 10 ms fade on engage, disengage, and mic change). `monitor-in` (Pre)
  stays before talkback dimming and injection; `dante-playback` (Post) reflects both.
- **Hot-mic safety:** `talk on=1` never persists across restarts or reboots.
  The web service clears `talk=0` when loading `/run/usb-aoip-monitor/state` and
  always writes `talk on=0` to `/var/lib/usb-aoip-monitor/state` (keeping `in`
  and `db`). The owner forces `on=0` when starting without a valid current run
  file (including any state file older than process start).

#### A version 3 file

```
MONITOR-STATE v=3 seq=12
active=mains
dim_db=-20.0
subs=on
set id=mains level_db=-18.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0
set id=phones level_db=-20.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=1
src id=usb trim_db=0.0
sel set=mains src=usb cue_db=0.0
sel set=phones src=usb cue_db=0.0
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
talk on=1 in=31 db=0.0
end
```

#### A version 3 file

```
MONITOR v=3 gen=4 seq=12 state=applied reason="" t_us=18402000
active=mains
dim_db=-20.0 subs=on net=idle
set id=mains kind=speakers level_db=-18.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full,mono gain_db=-38.0 sum=0 follow=0 sum_db=0.0
set id=phones kind=headphones level_db=-20.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full gain_db=-20.0 sum=0 follow=1 sum_db=0.0
src id=usb from=usb first=0 width=16 label="Computer" trim_db=0.0 offer=all
sel set=mains src=usb cue_db=0.0
sel set=phones src=usb cue_db=0.0
out n=0 set=mains role=speaker label="Left"
out n=1 set=mains role=speaker label="Right"
out n=2 set=phones role=speaker label="Phones L"
out n=3 set=phones role=speaker label="Phones R"
solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
talk on=1 in=31 db=0.0
end
```
