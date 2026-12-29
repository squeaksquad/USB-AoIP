# `usb16x16-web` — control service, and `usb16x16-apply` — its privileged half

> **Access changed on 2026-11-10 (web 1.7.0, applier 1.9.0).** Where this file
> disagrees with the list below, the list is right; `docs/web/ACCESS.md` has
> the design and its reasons. The rest of this file is older and still
> describes the single `web-apply/` spool, plain HTTP and the author's paths.
>
> - Requests go into `/var/spool/usb-aoip/inbox` (root's, group the web
>   account's, mode 1730) as `<id>.request`, with any artifact beside it as
>   `<id>.dsp` or `<id>-<rate>.dsp`. There is no `request.json`.
> - The applier's `current.json`, `receipts/`, lock and rate history are in
>   `/var/lib/usb16x16-apply`, which only root writes. The service reads
>   `current.json` there. `USB16X16_APPLY_INBOX` and `USB16X16_APPLY_STATE`
>   replace `USB16X16_APPLY_DIR`.
> - Every POST, PUT and DELETE needs the header `X-USB-AoIP: 1`, a JSON
>   content type when it has a body, and an `Origin` that matches `Host` when
>   one is sent. Otherwise 403.
> - `--tls-cert` and `--tls-key` turn on TLS; the installer supplies them
>   from `WEB_TLS` in `install.conf`.
> - Without `--bind`, an interface with no address makes the service exit 75
>   and be restarted, not listen on 127.0.0.1.
> - The login file is `/etc/usb-aoip/web-auth`, root's, readable by the web
>   account's group. Add a login as root with `sudo usb16x16-web --auth-file
>   /etc/usb-aoip/web-auth --add-user NAME` (since 1.7.1 it keeps the file's
>   owner, group and mode, so the service can still read it); `sudo
>   install/install.sh set-password NAME` does the same and restarts the
>   service, on a unit the new installer built.
> - `/api/health` on the Dante stack also carries `device.name`, the real
>   `audio.sampleRate`, `startCheck` and `clock`. `clock.state` is `unknown`
>   whenever Statime is running: at its configured log level it reports
>   nothing that shows whether it has a leader.
> - Routes this file's API table omits: `POST /api/apply/preset`,
>   `/api/apply/live`, `/api/apply/commit`, `/api/apply/shutdown`, and
>   `DELETE /api/apply/preset/<slug>`.

The backend the web UI talks to. It serves `web-ui` and a small JSON API
describing the running stack: service states, bridge telemetry, PTP, AoIP
streams, network and thermal state, the journal, durable presets, and, since
2026-09-11, the live service profile and one staged operation: a switch
between accepted profiles (step 5 of `web-ui/README.md`, "staged Apply").

The web service itself still changes no device state. Apply is two halves
with a file between them:

- `usb16x16-web` (unprivileged, `NoNewPrivileges`) validates the request
  against its cached snapshot and writes **one file**,
  `~/usb-16x16-work/web-apply/request.json`, atomically. That is its only
  write outside the preset store.
- `usb16x16-apply` (root, run by `usb16x16-apply.path` when that file
  changes) re-validates against the live `/etc/usb16x16/aes67.conf`, refuses
  anything but a profile whose block says `STATUS=accepted`, refuses a stale
  page (the browser names the profile it believes is live), then runs
  `systemctl stop`, the supervisor's own `switch-profile`, `systemctl start`,
  waits for `STAGE running`, checks the bridge line (fresh, zero direction
  restarts), the RECOVER count and the `DSP loaded` / `DSP engaged` lines the
  profile calls for, holds 30 s, and rolls back to the previous profile
  through the same steps if any of that fails. Every step lands in
  `web-apply/current.json` as it happens and the final state in
  `web-apply/receipts/<id>.json`. It never edits a block, installs a preset,
  or touches the gadget, daemon or module.

A profile switch restarts the AES67 service: audio stops for about a minute
and the latency level is drawn afresh (the record's standing rule). The UI
says so before it asks, and the applier's receipt records the bridge's start
lines so the draw can be read afterwards.

## Two stacks, one service (2026-10-11)

The Pi runs either the AES67 service or the Dante service, and both programs
here serve whichever it is. The rule is the same in each: `USB16X16_STACK`
(`dante` or `aes67`) if set, else Dante when `usb16x16-dante.service` is the
unit enabled at boot, else AES67. Everything below was written for AES67 and
still describes it; on the Dante stack the differences are these.

| | AES67 | Dante |
|---|---|---|
| What a profile is | a block in `/etc/usb16x16/aes67.conf` | `direct`, or `dante-<slug>` = `/etc/usb16x16/dsp/dante-<slug>.dsp` |
| What a switch does | the supervisor's `switch-profile`, restart of `usb16x16-aes67` | rewrites `/etc/usb16x16/dante/owner.conf` (checked by `usb16x16-dante-start --print` on a copy), restart of `usb16x16-dante` |
| Verified by | `/run/usb16x16/stage`, the BRIDGE line, RECOVERs, the bridge log | the unit staying up on one start and that start's journal: `DSP loaded`, `DSPLIVE following`, `NETSTART`, nothing fatal, 15 s settle |
| User presets | `user-<slug>`, a profile block each | `dante-<slug>`, the file alone; any installed preset can be switched to |
| Live file and status | `/run/usb16x16/dsp-live.dsp`, `.status` | `/run/usb16x16-dante/dsp-live.dsp`, `dsp-live.status` |
| Meters | `/run/usb16x16/meters`, four taps | `/run/usb16x16-dante/meters.txt`, three taps (`usb-capture`, `dante-playback`, `dante-capture`), and `monitor-in` with a monitor-section preset |
| Telemetry in `/api/health` | `bridge`, `stage`, `recovers`, `ptp`, `streams` | `owner` (the endpoint's once-a-minute `OWNER` / `USB` / `DSP` / `METER` lines, read from the journal every 10 s); no clock or stream table: routing is Dante Controller's |
| Logs | `usb16x16-aes67`, `usb-16x16` | `usb16x16-dante`, `usb16x16-statime`, `usb-16x16` (`service=stack` names the network service on either) |

`/api/health` carries `"stack"`, and the page takes every stack-naming word
from it (`stackTerms` in `web-ui/backend.mjs`): on a Dante Pi it does
not say AES67, bridge, PTP or supervisor. An AoIP DSP source is not offered
there; the endpoint filters what the USB host sends. Tests:
`test_dante_apply.py`, `test_dante_web.py`, and the Dante cases in
`web-ui/backend.test.mjs` and `workflows.test.mjs`.

## User presets (browser-compiled)

Since 2026-09-11 evening the page can send its own draft. The compiler is the
verified one in `dsp-compiler`, served beside the UI as
`web-ui/compiler/*.mjs` (symlinks in the repo, copies on the Pi), so the
browser compiles the draft to the bridge artifact and posts the text. The Pi
never trusts it: the applier recomputes the hash, parses the artifact with the
bridge loader's own bounds, requires every biquad section to be stable and the
total to stay at or under 308 (the count the loaded soak passed), then loads it
through the bridge's own code (`usb16x16-dsp-offline --bench 1`, installed by
this package from the dsp-verify build of the accepted source), installs it as
`/etc/usb16x16/dsp/user-<slug>.dsp` (root, 0644), writes a profile block
`user-<slug>` whose transport fields are dsp-direct's copied verbatim plus the
preset path and hash, has the supervisor's parser validate the whole file on a
temporary copy, replaces the live conf atomically, and only then runs the
switch. Such a block is `STATUS=experimental` (the supervisor's own word: it
refuses to switch to anything but accepted or experimental) and is a user
preset by its `user-<slug>` name; it is never `accepted`: the guards stand in
for a soak and the panel says so. Eight user presets at most; a re-apply of the
same name replaces its block and file; a slug may not be another's dash-prefix.

```
POST   /api/apply/preset            {"name", "artifact", "artifactSha256"?, "expectedProfile", "rateArtifacts"?} -> 202 {id, profile, slug, replacing}
DELETE /api/apply/preset/<slug>     queue removal of a user preset that is not live -> 202 {id}
POST   /api/apply/live              {"artifact", "artifactSha256"?, "expectedProfile", "expectedLiveSha256"?} -> 202 {id, profile, artifactSha256}
POST   /api/apply/commit            {"expectedProfile", "expectedLiveSha256"?, "rateArtifacts"?} -> 202 {id, profile, sha256}
POST   /api/apply/shutdown          {"confirm": "shutdown", "expectedProfile"?} -> 202 {id, profile}
```

### One artifact per rate (2026-10-17, web 1.6.0, applier 1.5.0)

`rateArtifacts` is `{rate: artifact text}`: the same draft compiled at the
other Dante rates (44100, 88200, 96000, 176400, 192000 for a preset; any rate
for a commit). The page sends it on the Dante stack only
(`compileOtherRates` in `web-ui/backend.mjs`). This process checks form
and size and writes each beside the request as `<id>-<rate>.dsp`. The Dante
applier checks each at its own rate (hash, guards, the offline runner with
`--rate`) and installs them as `/etc/usb16x16/dsp/dante-<slug>@<rate>.dsp`
beside the 48 kHz `dante-<slug>.dsp`, removing a rate a newer version does
not carry. `owner.conf` may carry `RATE=`; the applier then switches to and
pins the file for that rate, and refuses a preset that has none. A commit
rewrites the rates it carries and removes the others as stale. A request
without `rateArtifacts`, and an `owner.conf` without `RATE`, behave exactly
as before. The AES67 applier ignores the field. SAMPLE_RATE_DESIGN.md, step
4d. Staged in the repository, not installed.

### Shut down the Pi (2026-09-14)

The page's Power box (System overview) sends `POST /api/apply/shutdown`. The
body must carry `"confirm": "shutdown"` (a stray POST is 400) and passes the
same gate as every Apply request: the path unit active, no operation queued
or running, and the page's expected profile the live one. The applier's
`shutdown` kind takes the envelope checks only (id, unseen, fresh), stops
`usb16x16-aes67.service` so the bridge and daemon tear down in order, writes
its receipt (state `done`, steps `validating`, `stopping`, `powering-off`),
and then runs `systemctl poweroff --no-block`. The receipt is written before
poweroff on purpose: it is the last thing the page can read. A stop that
fails is recorded as a failed step and the poweroff still happens; a
poweroff that fails overwrites the receipt as `failed`. Nothing edits the
conf, and the USB gadget service is left to systemd's own shutdown order.
The page then loses its connection and says so; the operator unplugs the USB
data cable, then PoE (the handoff's clean shutdown), and PoE brings it back.

### The System actions (2026-11-17, web 1.8.0, applier 1.10.0)

Phase 2 of `docs/web/REDESIGN-2026-11.md`. Five more request kinds, each
taking the envelope checks only, as `shutdown` does. The web service stays
unprivileged: it drops a request in the inbox and reads root's state
directory. `docs/web/ACCESS.md` ("What the page can ask for") has the
reasons.

```
POST /api/apply/reboot         {"confirm": "reboot"}         -> 202 {id, kind, note}
POST /api/apply/restart-audio  {"confirm": "restart-audio"}
POST /api/apply/restart-clock  {"confirm": "restart-clock"}   409 on the AES67 stack
POST /api/apply/bundle         {}
POST /api/apply/password       {"password": "8 to 256 characters"}   409 under --no-auth
GET  /api/support/<id>         the bundle of request <id>, as usb-aoip-support.json; 404 otherwise
```

| Kind | Steps | What the applier does |
|---|---|---|
| `reboot` | validating, stopping, rebooting | `shutdown` with `systemctl reboot --no-block`; the receipt is written first. |
| `restart-audio` | validating, stopping, starting, verifying, settling | Stops and starts the audio unit on the configuration as it is. No file is written; on the Dante stack `owner.conf` must first pass the start wrapper's parser, so a configuration that cannot start is refused with audio untouched. Then the switch's verify and settle. A bad start is `failed`: there is nothing to roll back to. |
| `restart-clock` | validating, restarting-clock, verifying, settling | Dante only. `systemctl restart usb16x16-statime.service`, waits for it and for the endpoint (the installed endpoint unit is `PartOf=` the clock's, so systemd restarts it too), then verifies the endpoint as `restart-audio` does. The receipt's `endpointRestarted` says whether the endpoint got a new start; it is read, not assumed. |
| `bundle` | validating, collecting, writing | Writes `bundles/<id>.json` in the state directory (directory 0750, file 0640, group the inbox's; the newest two kept) and names it in the receipt (`bundle: {file, bytes}`). One JSON document, `format: "usb-aoip-support/1"`: versions, hashes of the installed programs, the running profile and rate, the start check's line, unit states, the stack's configuration files, `current.json` and the last ten receipts, uname, uptime and temperature, and 400 journal lines a unit; over 4 MiB the oldest journal lines go and `truncated` says so. It never reads the login file, anything under `/etc/usb-aoip` or a `.key` / `.pem` (`withheld` lists what was skipped). |
| `password` | validating, writing | Replaces one existing user's line in the login file (`USB16X16_WEB_AUTH`, `/etc/usb-aoip/web-auth`) with the hash in the request. The web service makes the hash (`PasswordFile.hash_password`) for the signed-in user; the applier checks its form and iteration count, refuses a user with no line, and rewrites the file through an exclusive temporary and a rename, keeping owner, group, mode and every other line. The hash is in no receipt, step, error or log; the receipt names the user. |

A drain goes on to the next request after `bundle` and `password`, which
restart nothing, and ends after the other three. `/api/health` lists what the
unit can do now in `control.apply.actions` (none when Apply is unavailable,
no `restart-clock` on AES67, no `password` under `--no-auth`); the page draws
those and no others. The web service drops its cache of verified logins when
the login file changes (one `stat` per request), so the old password stops
working on the next request.

### The monitor (2026-11-18, web 1.9.0, applier 1.11.0)

Phase 3 of `docs/web/REDESIGN-2026-11.md`, the service half: the monitor
block's volume, dim, mute, solo, speaker set and fold-downs. A knob is not
an Apply: the web service writes the owner's state file itself, and only the
limits go through the applier. `docs/web/MONITOR-FILES.md` is the contract
for the three files (state, limits, status); `docs/web/ACCESS.md`, "The
monitor path", says why the third writable place is safe. Built and tested
on the Mac; the owner's half is a separate step, and nothing is installed.

```
GET  /api/monitor        {ok, available, state, effective, topology, limits, seq}
                         available:false (with reason and limits) unless the Dante service is active and
                         /run/usb16x16-dante/monitor.status reads whole
POST /api/monitor        a patch, any subset of:
                           {"set": id, "levelDb": -96..0, "trimDb": -12..12, "dim": b, "mute": b, "fold": name}
                           {"sets": [id, ...], <the same fields>}  the same change to several sets, one write
                                                                   (the page's Main volume); not with "set"
                           {"active": id | "all"}  {"dimDb": -40..0}  {"subs": b}
                           {"solo": [16 b]}  {"outMute": [16 b]}  {"clearSolo": true}
                         -> 200 {ok, seq, state}; 400 bad form or unknown key (4 KiB body at most);
                            409 a set, fold or active set the running preset lacks; 503 no monitor
                            (the reserved fold `off` is never one it has: the status's folds leave it out)
POST /api/apply/monitor-limits     {"maxDb": -30..0, "start": "last"|"reference"|"fixed", "startDb": -96..0,
                                    "lock": b}, at least one     -> 202 {id, kind, note}
POST /api/apply/monitor-reference  {"set": id, "levelDb": -96..0, "note": "<= 64 ASCII, no \" or \\"}
                                   409 while the limits say lock=1
```

- **The state** lives in memory and in `/run/usb-aoip-monitor/state`
  (`--monitor-run-dir`), rewritten on every POST (seq one more each time),
  and in a remembered copy in `/var/lib/usb-aoip-monitor/state`
  (`--monitor-state-dir`), written 2 s after the last change, with solo
  cleared, and on SIGTERM if a change is unwritten. A level above the
  limits' `max_db` is lowered to it before it is written (the owner enforces
  the limit; this is so the page shows what plays). The POST has the sign-in
  and cross-site checks of every change but not `apply_gate`: a knob works
  while an Apply runs.
- **At start** the service reads the run file back (a bad one is discarded
  with a log line), else the remembered copy, which it does not write to the
  run file. While no run file exists and the owner's status says
  `state=start`, the owner's active set and per-set level, trim, dim, mute
  and fold are taken as the state, so after a boot the owner's start rule
  decides the first levels, and the run file is written from them at once
  (the monitor thread looks every 0.5 s, and every GET and POST does), so an
  owner restart before any knob move does not apply its start rule again.
  Otherwise the run file is written on a POST.
- **The status** is read fresh on each GET and POST, parsed once per file
  version (stat, then a read on a change), as `/api/meters` is. Its age
  means nothing: the owner writes it only on a change.
- **The limits** are read from `monitor-limits` in the applier's state
  directory (absent or invalid: the defaults, `limits.file` says which).
  The two kinds take their fields only (envelope checks as the System
  actions), restart nothing (a drain goes on after them), and are refused
  by the web service on the AES67 stack. The applier implements them in its
  base class, so either stack takes them; the receipt carries the limits as
  written and `limitsReplaced` when a file that did not parse was replaced
  by the defaults.
- `/api/health` has `control.monitor = {available, reason, endpoint, kinds, engine}`;
  `kinds` lists the two limits kinds when Apply is available on the Dante
  stack, and is empty otherwise. `control.apply.actions` is unchanged.
  `engine` says whether this unit's engine knows the bridge artifact's
  `monitor` section: the owner of phase 3 writes its monitor status at every
  start, even with no preset (`state=idle`, no sets), and an older owner never
  does, so `engine` is true when `/run/usb16x16-dante/monitor.status` exists
  and reads whole, whatever the unit's state, or, since the file is in the
  unit's RuntimeDirectory and goes when it stops, when the installed owner
  binary (`/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner`,
  `USB16X16_DANTE_OWNER`) carries the section loader's literal
  `dsp artifact: monitor: `, the applier's own test, read once per binary
  (cached by inode, size and mtime; unreadable is false). So a preset applied
  while the endpoint is stopped keeps its section. False on the AES67 stack.
  `available` is unchanged. The page compiles the section only when `engine`
  is true.
- **The monitor section and an older engine.** `POST /api/apply/preset`,
  `/api/apply/live` and `/api/apply/commit` answer 400 when an artifact they
  carry (the 48 kHz one or any `rateArtifacts`) has a `monitor` section and
  `engine` is false, so a page compiled for another unit fails at once
  instead of an endpoint that does not start. The applier holds the same line
  on its own (`check_monitor_engine`): on a preset, a profile switch, a rate
  change and a live edit it refuses an artifact with the section unless the
  binary that will load it (the owner, or the AES67 bridge) carries the
  section's loader (the literal `dsp artifact: monitor: `). That covers the
  one case the offline runner's load check cannot: a new runner beside an
  owner rolled back alone. The applier's `parse_artifact` and both programs'
  `artifact_shape` read the section as `DspStage::load` does, check for check;
  fold gains take part in the applier's +40 dB gain bound; the shape key is
  pinned with and without the section (`dsp-compiler/fixtures/pinned-monitor-vector.dsp`,
  `test_monitor_section.py`).

In passing (applier 1.11.0): the support bundle's `usb_f_uac2` hash calls
`modinfo` as `/usr/sbin/modinfo`, then `/sbin/modinfo`, then from `PATH`;
when none answers, `hashes.usb_f_uac2_error` says what each attempt said
rather than leaving a bare null.

### Open monitor access (2026-12-05, web 1.10.0)

Off by default. With `--open-monitor` (the installer adds it to
`/etc/usb-aoip/web.env` when `install.conf` says `MONITOR_OPEN=1`), a
request that sends no `Authorization` header is let through on the page's
static files, `GET`/`HEAD /api/health`, `/api/meters` and `/api/monitor`, and
`POST /api/monitor`, whose cross-site checks still apply. Every other route
answers it with the Basic challenge (401), as without the flag, so a browser
offers its sign-in. A request that does send credentials is verified as on
every route; a wrong password is never treated as none. The applier is not
involved and did not change.

`/api/health` carries, per request, `access: {role, openMonitor}`: `role` is
`monitor` for a request let in without a login, `operator` otherwise
(including `--no-auth`). The page reads it and, as `monitor`, shows the
Control Room alone. `GET /signin` always needs a login and answers `303` to
`/` once it has one: it is the page's Sign in link, the way an operator gets
the browser to send credentials. It exists with the flag off too.
`docs/web/ACCESS.md`, "Open monitor access", has what this opens and to
whom; `test_open_monitor.py` the route table.

### The Control Room's sources (2026-12-10, web 1.14.0, applier 1.14.0; not installed)

Version 2 of the monitor (`docs/web/MONITOR-FILES.md`), built in milestones
A2 and A4 and given its own version numbers with the page that uses it
(milestone A6): the unit already runs other bytes as 1.13.0 of both.
`GET /api/monitor` says `version` (2 while the owner's status is version 2)
and then adds the sources to `topology`, per set `sum`, `follow` and `sumDb`
and the selections (`sel`), trims (`sources`) and `netActive` to `effective`,
and `srcMaxDb` to `limits`. `POST /api/monitor` takes `sum`, `follow`,
`source`, `select` and `cueDb` with a set and `srcTrimDb` without one;
`POST /api/apply/monitor-limits` takes `srcMaxDb`. Health's
`control.monitor.sources` says whether the engine loads version 2 of the
artifact's monitor section; the page compiles version 2 only then. The
applier reads and checks that section and refuses it for an owner that
would not load it. Tests in `test_monitor.py`, `test_monitor_section.py`
and `test_web.py`.

### USB 32 x 32: the two maps at 32 (2026-12-11, web 1.17.0, applier 1.17.0; not installed)

The host's return selector (`POST /api/apply/usb-return`, kind `usb-return`,
root's `usb-return`) and the Dante TX map (`POST /api/apply/dante-tx`, kind
`dante-tx`, root's `dante-tx`) take 16 entries as before. When the owner runs
`--usb-channels 32` (start wrapper key `USB_CHANNELS=32`) its status files
(`usb-return.status`, `dante-tx.status`) add `usb 32` and `high` / `direct`
lines, and then both take 32 entries too: USB 1-32 for the return; for the
TX map the 16 processed outputs and USB 17-32 sent direct (past the
processor, not delay-aligned), each transmit channel at most once across all
32. The applier reads the width from that status, writes a 32-entry map as
`USB_RETURN v=2` / `DANTE_TX v=2` (the formats in `dante/owner/usb_return.hpp`
and `dante_tx.hpp`) and only for an owner binary holding that header; a
16-entry map is still written as v=1 byte for byte (USB 17-32 then silent,
the direct sources unassigned), so an older page keeps working. A 32-entry map
for a 16-channel device is refused by both halves. A preset or profile
request's `usbReturn` / `danteTx` follow the same rules.

Health adds fields only at 32, under `control.usbReturn`: `usb: 32` and
`high` (16 entries, USB 17-32), and under `control.danteTx`: `usb: 32` and
`direct` (16 entries, USB 17-32); `map` stays entries 1-16 in both. Each
`status` adds `usb` and `high` / `direct` the same way. At 16 health is as
before. Tests in `test_usb32.py`.

### The clock leader's name (2026-12-10, web 1.13.0)

With a Statime that publishes its port state, `clock` said `following leader
001dc11d27dc00000001`. The service now asks the network who that is: one mDNS
`PTR` question for `_netaudio-cmc._udp.local` (pure standard library, unicast
reply asked for), sent to the leader's own address when `/proc/net/arp` has an
entry for the MAC in the clock identity, and to `224.0.0.251` otherwise. From
the group only a reply whose `TXT` record carries the leader's Dante device ID
(`id=`, the identity's first sixteen digits) is believed. `clock` then reads
`{"state": "locked", "detail": "following FF-PULSE-16-DX", "leader": "<identity>",
"leaderName": "FF-PULSE-16-DX"}`; with no answer it is what it was before.

The question is asked in the 5 s tier, never in the 1 s one, since it can wait
0.5 s per path; a name is kept 300 s, a silence 30 s, and a silence does not
take away a name already learned. The reply is untrusted input: the parser
bounds every read and every compression pointer, and the name is cut to 64
printable characters. The unit's sandbox needed no change (`AF_INET` is
allowed, `/proc/net/arp` is readable, nothing restricts addresses). Tests in
`test_dante_web.py`, with one Ferrofish reply as captured.

### Live coefficient updates (2026-09-13, step 4 of LIVE_COEFFICIENTS_DESIGN.md)

`live` is a same-shape update of the running user preset with **no restart**.
The page compiles its draft in the fixed shape and posts the artifact; the
applier runs the preset guards (hash, loader bounds, stable sections, the
308 cap, the offline runner's load check) and additionally requires the
live profile to be a user preset whose block carries `DSP_LIVE=1` (every
block this program writes since this change; older user blocks are refused
with "Compile & apply it again") and the artifact's **shape key** to equal
the installed file's: the artifact with every gain, delay and coefficient
blanked, hashed with SHA-256, computed the same way by
`bridge-artifact.mjs`, this applier and the bridge, all pinned to one
vector. It then writes the artifact to `/run/usb16x16/dsp-live.dsp` by
rename and waits up to 3 s for the bridge's `dsp-live.status` line to
change and report that hash `applied`; a bridge refusal or silence is a
`failed` receipt (the file is left for the bridge), never a rollback,
since nothing was restarted. A live update is not installed: a restart
comes back on the installed file, by the bridge's own rule that a live
file older than its process is ignored. `commit` copies the applied live
file over `user-<slug>.dsp` and rewrites the block's `DSP_SHA256` through
the same validate-on-a-copy and atomic replace, with no restart. Neither
kind touches an accepted profile. `expectedLiveSha256` is what the page
believes the bridge last applied (`health.dspLive.sha256`); a mismatch is
409 here and `refused` there. Receipts for `live` carry `liveUpdate`
(`gen`, `sha256`, the bridge's line), `stats` and `shape`; for `commit`,
`committed` (`sha256`, `changed`).

`/api/health` carries `dspLive` (`available`, `gen`, `sha256`, `state`,
`reason`, `ageSeconds`) from the status file, read at the fast tier, and
the BRIDGE line's `dspLiveGen` / `dspLiveRefused`; profile rows carry
`dspLive`.

Receipts for a preset carry `kind: "preset"`, `stats` (biquads, internal
channels, max delay) and `loaderLine` (what the runner printed). The supervisor
accepts `user-<slug>.dsp` paths since its 2026-09-11 change; the applier
refuses to install anything if the runner is missing.

## Apply API and states

```
GET  /api/apply/status           {current, pending, inFlight}: the applier's current.json plus whether a request waits
POST /api/apply/profile          {"profile": NAME, "expectedProfile": LIVE|null} -> 202 {id} | 400 | 409 | 503
```

`409` when the page's expected profile is not the live one, when the target is
already live, or when an operation is queued or running; `503` when
`usb16x16-apply.path` is not active (Apply not installed or disarmed). The
health snapshot carries `profile` (`selected`, `profiles[]` with status,
description, measured, cover, preset) and `control.apply` (`available`,
`reason`, `scope`).

States, in order: `validating`, `stopping`, `switching`, `starting`,
`verifying`, `settling`, then `done` (a `shutdown` receipt has `validating`,
`stopping`, `powering-off`, then `done`); or `rolling-back` then `rolled-back`,
`failed` (the rollback failed too: read the receipt and the journal,
`journalctl -u usb16x16-apply -u usb16x16-aes67`), or `refused` (nothing was
touched). A `current.json` left in a non-terminal state for ten minutes is
treated as abandoned so a new request is not blocked for ever; the applier's
unit times out at 480 s.

Tests: `python3 -m unittest web-control/test_apply.py web-control/test_web.py`
(the applier's state machine against a scripted stack, the artifact parser on
the shipped transparent artifact and on broken copies, the preset install /
replace / cap / conflict / remove flows; the request writer and state reader). `sudo /usr/local/bin/usb16x16-apply --check` validates a pending
request without acting.

## Meters

The bridge (`--meter-file`, passed by the supervisor when the conf's `METERS`
is 1, its default) publishes per-channel levels of its four stages every
50 ms window to `/run/usb16x16/meters`, rewritten atomically: a `METERS`
header line and one `TAP` line per stage in the BRIDGE line's key=value form,
with comma-separated per-channel lists. `GET /api/meters` returns it parsed:

```
{ok, available: true, ageSeconds, windowMs: 50, windowFrames: 2400, bridgeTimeUs, writes,
 taps: {"usb-capture": {stage, where, sequence, frames, position,
                        peakDb[16], rmsDb[16], clipped[16]}, "ravenna-playback": ..., "ravenna-capture": ..., "usb-playback": ...}}
```

`peakDb` is the window's largest magnitude in dBFS (floored at -144),
`rmsDb` the window's RMS, `clipped` the count of samples the integer
converters clamp, cumulative since the bridge started so a client polling
slower than a window still sees every overload. The stages: `usb-capture`
is what the host sends over USB, before the DSP stage; `ravenna-playback`
what leaves on AES67, after it (the UI's output bank); `ravenna-capture` and
`usb-playback` the return leg. The Dante owner writes three taps,
`usb-capture`, `dante-playback` (after the stage and the monitor gains: what
the wire carries) and `dante-capture`, and a fourth, `monitor-in` (after the
stage, before the monitor's level, dim, mute and solo: pre-fader), only while
a preset with a monitor section runs; the page's Control Room offers its
Pre / Post meter switch only when that tap is there. The page reads this at up to 10 Hz while its
Outputs tab is visible and stops otherwise. A file older than 1 s (the bridge
stopped, or the profile runs `METERS=0`) reads `available: false` with the
reason; the health snapshot's `meters` block carries the same flag, the
endpoint, the stages and the window. The bridge reports the tap's own cost
on its BRIDGE line (`meter_us_max`, `meter_us_mean`), surfaced as
`bridge.meterUsMax` beside `bridge.dspUsMax`.

## What it deliberately cannot do

| Not implemented | Why |
| --- | --- |
| Restart a service, switch to a non-accepted profile | Owning a PCM device and interrupting audio belongs to the privileged applier, which takes only the request kinds listed above (a profile switch, a user preset, a live update, a commit, a power-off). This process is unprivileged and its only write outside the preset store is that request file. |
| Edit a profile's transport fields, install a preset under any other path, run an engine | User presets are the one write to `/etc/usb16x16/dsp` and to the conf, and it is the applier's, with the guards above; transport fields are always dsp-direct's. No CamillaDSP runs; the bridge's stage is the engine. |
| Open a device to meter | Levels come from the bridge's own tap (`--meter-file`, see "Meters"); this service only reads the file the bridge writes. It never opens an ALSA stream: a second one would compete with the audio path. With the file absent or stale, `/api/health` reports `meters.available: false` and the UI's meters stay labelled as display activity. |
| Read `/api/sink/status/N` | That endpoint's arrival-lead minimum **resets when read**. The latency harness owns it; a polling dashboard would silently invalidate every lead comparison. |

`POST` to `/api/service/*`, `/api/dsp/*` or any other `/api/apply/*` route
answers `501` with that explanation rather than 404, so the boundary is
visible from the API.

## Load against the audio stack

One collector thread owns every read and publishes a cached snapshot; HTTP
handlers only copy it. Ten browsers therefore cost the Pi exactly what one
does. Three tiers:

| Tier | Period | Reads |
| --- | --- | --- |
| fast | 1 s | `/run/usb16x16/last-bridge`, `stage`, `recovers`, `meters` (freshness only), `web-apply/current.json` |
| per request | up to 10 Hz per page on the Outputs tab | `/run/usb16x16/meters`: one `stat`, and a parse only when the file has changed |
| slow | 5 s | `systemctl is-active` (the units and `usb16x16-apply.path`), `/etc/usb16x16/aes67.conf` (profile blocks), `/sys/class/net`, `/sys/class/udc`, `vcgencmd`, loadavg |
| daemon | 10 s | `aes67-daemon` `/api/ptp/status`, `/api/config`, `/api/sinks`, `/api/sources` |

The browser polls `/api/health` every 2 s and stops while its tab is hidden.
The unit runs at `Nice=15`, `IOSchedulingClass=idle` and `CPUWeight=20`.

## Authentication

Every route is behind HTTP Basic auth, static files included (with
`--open-monitor`, every route but the Control Room's few, for a request
without credentials: "Open monitor access"). The service
**refuses to start with no users**, so a missing or unreadable credentials file
fails closed rather than quietly serving open; `--no-auth` is the only way to
serve without it and it says so on stderr at every start.

Credentials live in `~/usb-16x16-work/web-auth`, one line per user, mode 0600:

```
name:pbkdf2_sha256$<iterations>$<salt b64>$<hash b64>
```

PBKDF2-HMAC-SHA256 at 210,000 iterations, 16-byte random salt, compared with
`hmac.compare_digest`. Add or replace a user — as `bdimaio`, not root, so the
file stays owned by the service's user:

```sh
/usr/local/bin/usb16x16-web --auth-file ~/usb-16x16-work/web-auth --add-user bryan
sudo systemctl restart usb16x16-web.service
```

It prompts twice and never takes the password on the command line, so it stays
out of argv, `/proc`, the shell history and the journal. `--remove-user NAME`
deletes one and refuses to delete the last.

### Cost and rate limiting

A KDF is the point of a password hash, but the UI polls `/api/health` every 2 s.
Paying PBKDF2 per request would put a permanent load on the machine running the
audio, so a credential that has just verified is remembered for 300 s, keyed by
the SHA-256 of its header: about 0.4 ms on the cached path against ~30 ms for a
full verify. Only a credential that already passed is ever cached.

Failed sign-ins are limited to 10 per minute per client address, after which
that address gets `429` with `Retry-After` and does not reach the KDF. Three
details matter:

- A request with **no** `Authorization` header is the Basic auth handshake, not
  a failed sign-in. Every browser makes one per session; counting it would let
  normal use throttle itself.
- The free cache is consulted **before** the limiter, so someone flooding wrong
  passwords from an address cannot lock out a user already signed in from it.
- An unknown user is hashed anyway, so a wrong name and a wrong password take
  the same time and the reply never says which was wrong.

### What Basic auth over plain HTTP does and does not give you

It stops casual access from other machines on the management LAN, and it means
preset writes have a named author. It does **not** protect the password from
anyone who can watch the traffic: Basic auth is base64, not encryption, and
there is no TLS here. Treat this as a lock on the door of a network you already
trust, not as protection against someone on the wire. Use a password you do not
use anywhere else. TLS is the next step if this ever leaves the management LAN.

## API

All routes require credentials, except with `--open-monitor` (see "Open
monitor access"): then the page, health, meters and the two monitor routes
answer a request without them.

```
GET    /api/health              cached snapshot, plus this request's access {role, openMonitor}; ok:false means the collector failed
GET    /api/meters              the bridge's latest level window (see "Meters"); available:false with a reason otherwise
GET    /api/logs?service=&lines= journalctl for a fixed unit allowlist, 1..2000 lines
GET    /api/apply/status        the applier's state (see above)
POST   /api/apply/profile       queue a switch between accepted profiles (see above)
POST   /api/apply/shutdown      queue a power-off of the Pi (see "Shut down the Pi")
POST   /api/apply/reboot, restart-audio, restart-clock, bundle, password   (see "The System actions")
GET    /api/support/<id>        a support bundle the applier wrote
GET    /api/monitor             the monitor's state, what is in force, the sets, the limits (see "The monitor")
POST   /api/monitor             a knob move: written to the state file at once, no applier
POST   /api/apply/monitor-limits, monitor-reference   root's limits, through the applier (see "The monitor")
GET    /api/presets             names and mtimes
GET    /api/presets/<name>      one preset document
PUT    /api/presets/<name>      atomic write (tmp + fsync + rename), 1 MB / 200 presets
DELETE /api/presets/<name>      remove one
GET    /signin                  always needs a login; 303 to / once given one (the page's Sign in link)
GET    /<path>                  the web UI, confined to the static directory
```

A preset is UI configuration, the same document the browser exports. Saving one
processes no audio and configures no device.

## Install

Stage `usb16x16-web`, `usb16x16-web.service`, `usb16x16-apply`,
`usb16x16-apply.service`, `usb16x16-apply.path` and `install-web-control.sh`
into `~/usb-16x16-work/web-control/`, and the UI into
`~/usb-16x16-work/web-ui/`. Then, on the Pi:

```sh
sudo ~/usb-16x16-work/web-control/install-web-control.sh
/usr/local/bin/usb16x16-web --auth-file ~/usb-16x16-work/web-auth --add-user bryan
sudo systemctl enable --now usb16x16-web.service     # or restart, if already running
sudo systemctl enable --now usb16x16-apply.path      # arms Apply
```

The path unit is the switch: disabled, the UI reports Apply as not installed
and `POST /api/apply/profile` answers 503; nothing else changes.

Create the user before starting: with no users the service exits 2 rather than
serving open. The installer says so if the file is missing.

The installer verifies all five staged files against pinned SHA-256 hashes
and refuses otherwise. It reloads systemd and creates the spool
(`~/usb-16x16-work/web-apply`, owned by bdimaio, with a root-owned
`receipts/`); it does not touch `usb-16x16.service`, `usb16x16-aes67.service`
or the governor.

Pinned hashes are recorded in the installer. Recompute with `sha256sum` after
any edit and update the `expected_*_sha256` lines.

Rollback:

```sh
sudo systemctl disable --now usb16x16-apply.path usb16x16-web.service
sudo rm -f /etc/systemd/system/usb16x16-web.service /usr/local/bin/usb16x16-web \
  /etc/systemd/system/usb16x16-apply.path /etc/systemd/system/usb16x16-apply.service \
  /usr/local/bin/usb16x16-apply
sudo systemctl daemon-reload
```

Removing it leaves the audio stack untouched, and the UI keeps working as a
local prototype with presets back in browser storage.

## Running it without installing

```sh
~/usb-16x16-work/web-control/usb16x16-web \
  --static ~/usb-16x16-work/web-ui --presets ~/usb-16x16-work/web-presets \
  --auth-file ~/usb-16x16-work/web-auth --port 8088
```

No root, no unit, nothing persistent. Ctrl-C stops it.

## Binding and exposure

With no `--bind`, the service binds the address of `--management-interface`
(default `wlan0`), so it is reachable on the management LAN and **not** on the
AoIP interface. Requests are authenticated but not encrypted; see
Authentication above for what that is and is not worth. Port 8088 by default,
so it does not collide with the AES67 daemon on 8080.

## Environment overrides

`USB16X16_RUN_DIR`, `USB16X16_DAEMON_API`, `USB16X16_AOIP_IF`,
`USB16X16_MGMT_IF`, `USB16X16_CAMILLA`, `USB16X16_APPLY_DIR`,
`USB16X16_AES67_CONF` (the applier reads the last two as well, plus
`USB16X16_SUPERVISOR` and `USB16X16_BRIDGE`). Paths and auth come from flags,
not the environment. Useful for running the service on a
workstation, where every Pi-specific read simply reports unavailable rather
than failing.

### Intech Grid VSN1R (web 1.18.0)

Use the VSN1R MIO Monitor Controller profile. Connect the Grid to a Pi USB-A
port. In System → Grid VSN1R, enable USB MIDI control and save assignments
or choose Use preset order. The web service account needs read/write access
to the raw MIDI device (on this Pi it belongs to the audio group). The worker
opens the first Grid (303a:8123, MIDI port 0), retries after unplugging and
uses the same validated monitor patches and limits as the Control Room.
The web service must be running. No Mac software or network API login is
needed for the knob.

The knob controls the active speaker set in 1 dB steps from −96 to 0 dB,
subject to the configured ceiling. Press to toggle mute. The four top keys
select one offered source exclusively, or toggle sources in and out when
sum mode is on. The bottom keys select three speaker sets and toggle dim
(tap to toggle dim; hold 3 seconds to toggle sum mode). Headphones stay independent.
With several speaker sets active together, select one before adjusting it.
Unassigned buttons and missing preset IDs are inactive. The bar is gain,
not a signal meter. Names refresh every 30 seconds and state every second
in addition to updates on change.

Operator-only GET and POST /api/grid use the persisted grid.json beside the
remembered monitor state. The default is {"enabled":false,"sources":[],"outputs":[]}.
An empty list follows preset order. Custom lists have four source IDs and
three speaker set IDs, with null for unused slots. Save applies without an
audio restart. Disable here before using the MIDI port with another program.

### Dante network (web 1.19.0)

System → Dante network → Scan network starts one four-second snapshot.
The operator-only POST /api/dante/discover accepts an empty JSON object.
It uses the configured audio interface and the current Statime leader,
rejects overlapping requests and never accepts a target from the browser.
The snapshot shows heartbeat rates and, when available, external word-clock
status. Rate agreement alone does not establish synchronization. No discovery
runs on page load or during health polls. See ../dante/discovery/README.md.

### Dante rate control (web 1.20.0)

After **System → Dante network → Scan network**, preview 44.1, 48, 88.2 or
96 kHz locally in the browser. Preview never sends a request. With no managed
list the disabled preview illustrates all remote devices. The current Pi rate
remains the only real sync target. Changing rate bands can reduce channel
counts, disrupt subscriptions and interrupt audio.

The default is disabled. Do not arm on a MADI or word-clock driven system.
The external word-clock flag does not identify the clock source. Confirm the
hardware clock source is Dante, the expected hardware leader leads PTP, all
managed units support the rates and routing, and other automatic switchers
are off before any live commissioning.

Configuration is operator-provisioned in the web service environment, outside
the browser. No settings are installed by default.

* USB_AOIP_DANTE_CLOCK must equal `dante` to attest to the physical clock setup.
* USB_AOIP_DANTE_MANAGED is a space-separated list of unique 16-digit hex
  heartbeat IDs, leader first, followed by remote hardware followers. Omit
  this Pi, DVS and any unmanaged devices. Only standard hardware port 8700
  is supported. An absent or invalid list keeps writes disabled.
* USB_AOIP_DANTE_FOLLOW_USB is the starting value of the page's switch
  (System, Sample rate, "Dante devices follow", web 1.24.0) and defaults off.
  Once the switch is used, `dante-follow.json` in the monitor state directory
  decides instead and this setting is ignored; an unreadable file means off.
  POST /api/dante/follow `{"enabled": bool}` sets it, operator only, at once
  and with no restart, and is refused without both prerequisites above. Off
  does not stop a sync already running. When on, a worker acts on newly
  completed USB- and page-origin rate changes. It ignores
  the existing receipt on startup, rollbacks, Dante changes and stale events.
  Results go to the web journal. Manual sync is available after a missed
  event. Removing the clock setting and restarting web disables both paths.

Manual sync requires operator authentication and confirmation. POST
/api/dante/sync takes the confirmed Pi rate, leader and managed IDs. A new
scan validates the request. Misidentified, missing, shared-address and local
targets are refused. The leader changes first. Fresh heartbeats must show its
new rate and the Pi must be following that PTP leader before the followers
change. The same preconditions apply to automatic following. Each device is
sent at most one change per run. Errors may leave mixed rates. Inspect the
per-device results and scan again before intervening. There is no automatic
rollback, unlocking, routing change or CoreAudio control.

### Monitor level range (web 1.21.0, applier 1.18.0)

Speaker and headphone set levels, references and fixed startup levels accept
−96 through 0 dB, subject to the existing maximum. The Grid keeps its 1 dB
steps. CC40 values 0 and 1 both select −96 dB and CC82 returns 1 at the
floor. Mute remains separate. The meter display and individual headphone
source cues keep their −60 dB floors.

Upgrade the owner, web, Grid adapter, page and applier together. The installer
applies the pinned monitor-level96 patch to a build copy of the accepted USB32
source. Before downgrading, bring saved levels, references and startup levels
back into the old range. An older reader can reject a whole file containing
a level below −60 dB, including its other monitor settings.

### Monitor event stream and 20 Hz meters (web 1.22.0)

`GET /api/monitor/events` is a Server-Sent Events stream for the Control
Room. Its first `monitor` event is sent on connect, with the same body as
`GET /api/monitor`. Another is sent when that body changes. The causes are a
knob move from any browser or the Grid (MonitorStore notifies at once), a
change to the owner's `monitor.status`, a change to root's limits, or the
Dante unit going up or down. A watcher thread stats those files every 100 ms,
and only while a stream is open. A file is read only after it changes. A
`: keepalive` comment follows 15 s of quiet. At most 8 streams may be open,
each on one of the 32 connection threads; a ninth gets 503 and that page
polls instead. Stopping the service ends every stream. The route has the same
access as `GET /api/monitor`: open in the monitor role under `--open-monitor`,
behind a login otherwise.

The page opens the stream while the Control Room is on screen and the tab is
visible. It closes the stream otherwise. It polls `GET /api/monitor` every
500 ms only while the stream is not healthy, for example when EventSource is
missing, the stream is reconnecting or the service refused it. A refused
stream is tried again after 30 s. Pushed and polled answers go through the
same handler.

Meters are still polled, now at 50 ms (`pollMsMin` 50, `METER_POLL_MS` 50).
That matches the owner's 20 Hz tap. Static files were already sent with
`Cache-Control: no-cache` and an ETag, so a reload revalidates every module.

### USB host volume and mute (opt-in)

Set `Environment=USB_AOIP_USB_VOLUME=1` under `[Service]` in a
`usb16x16-web.service` drop-in and reload systemd and restart that service
to enable. Remove the setting and repeat to disable. No PCM stream is opened.
Any attached USB host can then control Main, including while listening to a
non-USB source. The last change persists like a Grid or web edit.

The Pi's UAC2Gadget **PCM Capture** mixer is the Mac's output. The worker
reads it every 50 ms. After two seconds of configured USB at startup or
reconnect, Control Room sets the initial level and mute. Later host changes
apply to all speaker sets through the monitor store, subject to the −96 dB
floor and configured ceiling. Main reports the active speaker level (first
speaker under All) and mute when all speakers are muted. Fractional levels
round down to whole dB for USB feedback only. Headphones, trims and DIM
stay independent. Host changes arriving after the startup interval are
treated as intentional, including any delayed host restore.

Offline tests: `cd web-control && python3 -m unittest test_usb_volume`.
For hardware validation, use a quiet speaker setting with playback stopped.
Verify the Mac follows the initial level, one volume step and mute in each
direction, Grid feedback, and reconnect with a different saved Mac level.
