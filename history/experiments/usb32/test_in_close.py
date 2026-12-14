#!/usr/bin/env python3
"""Tests for uac2-in-close-6.18.34.patch: python3 test_in_close.py (from this directory).
IN_CLOSE_PATCH=uac2-in-close20-6.18.34.patch runs the same tests on the 20 ms guard.

Decision: compiles the patch's own block (between "BEGIN uac_in_close" and
"END uac_in_close") and the struct fields it adds, against stand-ins, with the
host's C compiler.

Completion: applies the patch to the high-bandwidth u_audio.c it is made on
(the Pi's gadget-channels32/build/highband/u_audio.c, identical for
highband624), takes u_audio_iso_complete(), uac_pcm_trigger(), the two structs
and uac_ep_request_bytes() out of the patched and the unpatched file, compiles
each against the same stand-ins and drives both with the same completions.
Set IN_CLOSE_BASE to that file; these are skipped when it is not there.
"""
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PATCH = os.environ.get("IN_CLOSE_PATCH") or os.path.join(HERE, "uac2-in-close-6.18.34.patch")
BASE = os.environ.get("IN_CLOSE_BASE", "u_audio.c")
BASE_SHA256 = "7120b26eb31fabf6397513e9d11dc0a580a0813174471101ec13094c6624b0a6"
CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")

USB_SPEED_FULL, USB_SPEED_HIGH = 2, 3
# The tests were written for the 2 ms guard; every time in them is in units of MS,
# scaled so that the patch's own UAC_IN_CLOSE_NS stays two units (uac2-in-close20: MS = 10 ms).
_GUARD_MS = int(re.search(r"#define UAC_IN_CLOSE_NS \((\d+) \* 1000 \* 1000ULL\)", open(PATCH).read()).group(1))
MS = 1000000 * _GUARD_MS // 2  # ns, one half of the guard


def read(path):
    with open(path) as f:
        return f.read()


def added_lines(path):
    return [l[1:] for l in read(path).splitlines()
            if l.startswith("+") and not l.startswith("+++")]


def close_block():
    lines = added_lines(PATCH)
    b = next(i for i, l in enumerate(lines) if "BEGIN uac_in_close" in l)
    e = next(i for i, l in enumerate(lines) if "END uac_in_close" in l)
    return "\n".join(lines[b:e + 1])


def struct_fields():
    """The lines the patch's struct hunk adds to struct uac_rtd_params."""
    hunk = next(h for h in read(PATCH).split("\n@@ ") if "in_ok_ns" in h)
    return "\n".join(l[1:] for l in hunk.splitlines()[1:] if l.startswith("+"))


STANDINS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
/* Linux's numbers, not the host's */
#define EINVAL 22
#define ENODATA 61
#define ECONNRESET 104
#define ESHUTDOWN 108
typedef uint64_t u64;
typedef uint32_t u32;
typedef int16_t s16;
typedef int spinlock_t;
enum { USB_SPEED_FULL = 2, USB_SPEED_HIGH = 3 };
"""

DECISION = STANDINS + r"""
struct uac_rtd_params {
%(fields)s
};
%(block)s
/* stdin: "S speed interval" (endpoint start) or "C status t_ns"; prints 0/1 per C */
int main(void)
{
	struct uac_rtd_params prm;
	char k;
	memset(&prm, 0x5a, sizeof(prm)); /* start must not rely on zeroed memory */
	while (scanf(" %%c", &k) == 1) {
		if (k == 'S') {
			int speed; unsigned int interval;
			if (scanf("%%d %%u", &speed, &interval) != 2) return 2;
			uac_in_close_start(&prm, speed, interval);
		} else if (k == 'C') {
			int status; unsigned long long t;
			if (scanf("%%d %%llu", &status, &t) != 2) return 2;
			printf("%%d\n", uac_in_close_skip(&prm, status, t));
		} else
			return 2;
	}
	return 0;
}
"""

COMPLETION = STANDINS + r"""
#define unlikely(x) (x)
#define GFP_ATOMIC 0
#define pr_debug(...) ((void)0)
#define dev_err(...) ((void)0)
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define do_div(n, base) ({ u32 __b = (base); u32 __r = (u32)((n) %% __b); (n) /= __b; __r; })
enum { SNDRV_PCM_STREAM_PLAYBACK = 0, SNDRV_PCM_STREAM_CAPTURE = 1 };
enum { SNDRV_PCM_TRIGGER_STOP = 0, SNDRV_PCM_TRIGGER_START = 1,
       SNDRV_PCM_TRIGGER_SUSPEND = 5, SNDRV_PCM_TRIGGER_RESUME = 6 };
struct snd_ctl_elem_id { int numid; };
struct snd_card { void *dev; };
struct snd_pcm { int x; };
struct snd_pcm_runtime { unsigned char *dma_area; unsigned int dma_bytes; };
struct snd_uac_chip;
struct snd_pcm_substream {
	int stream;
	struct snd_pcm_runtime *runtime;
	struct snd_uac_chip *chip;
	int running;
};
struct usb_endpoint_descriptor { unsigned char bInterval; };
struct usb_ep {
	const struct usb_endpoint_descriptor *desc;
	unsigned maxpacket:16;
	unsigned mult:2;
};
struct usb_request {
	void *buf;
	unsigned length;
	unsigned actual;
	int status;
	void *context;
};
struct uac_params { int req_number; };
struct g_audio { struct uac_params params; };

static unsigned long long now_ns;
static int locked, queued, freed, periods;
static unsigned int period_bytes;
static u64 ktime_get_ns(void) { return now_ns; }
static void snd_pcm_stream_lock(struct snd_pcm_substream *s) { (void)s; locked++; }
static void snd_pcm_stream_unlock(struct snd_pcm_substream *s) { (void)s; locked--; }
static int snd_pcm_running(struct snd_pcm_substream *s) { return s->running; }
static unsigned int snd_pcm_lib_period_bytes(struct snd_pcm_substream *s) { (void)s; return period_bytes; }
static void snd_pcm_period_elapsed(struct snd_pcm_substream *s) { (void)s; periods++; }
static struct snd_uac_chip *snd_pcm_substream_chip(struct snd_pcm_substream *s) { return s->chip; }
static int usb_ep_queue(struct usb_ep *ep, struct usb_request *req, int gfp)
{ (void)ep; (void)req; (void)gfp; queued++; return 0; }
static void usb_ep_free_request(struct usb_ep *ep, struct usb_request *req)
{ (void)ep; (void)req; freed++; }

%(rtd)s
%(chip)s
%(reqbytes)s
%(block)s
%(complete)s
%(trigger)s

#define FRAME 96		/* 32 channels x 3 bytes */
#define PERIOD (FRAME * 48)
#define DMA (PERIOD * 4)
#define BUFSZ 1248		/* 2 x 624 */

/*
 * stdin, one command a line; every completion prints
 *   "hw_ptr periods queued freed length payload" (payload: Z all zero,
 *   P the PCM's 0x55 bytes, B the untouched 0xAA buffer, X mixed)
 *   R srate            fresh world (stream running, rate srate)
 *   S speed interval   IN endpoint start (patched: uac_in_close_start)
 *   T 1|0              uac_pcm_trigger() START / STOP on playback
 *   N 1|0              playback substream running or not
 *   E 1|0              playback endpoint enabled or not
 *   I status t_ns      IN completion
 *   O status t_ns      OUT completion
 */
int main(void)
{
	static struct snd_uac_chip uac;
	static struct g_audio audio;
	static struct snd_card card;
	static struct snd_pcm_runtime prt, crt;
	static struct snd_pcm_substream pss, css;
	static unsigned char pdma[DMA], cdma[DMA], rbuf[BUFSZ * 2], ibuf[BUFSZ], obuf[BUFSZ];
	static struct usb_endpoint_descriptor d = { 1 };
	static struct usb_ep ep = { &d, 624, 2 };
	struct usb_request ireq, oreq;
	char k;

	while (scanf(" %%c", &k) == 1) {
		int a; unsigned long long t;
		if (k == 'R') {
			if (scanf("%%d", &a) != 1) return 2;
			memset(&uac, 0, sizeof(uac));
			audio.params.req_number = 2;
			uac.audio_dev = &audio;
			uac.card = &card;
			uac.p_prm.uac = &uac; uac.c_prm.uac = &uac;
			uac.p_prm.ep_enabled = true; uac.c_prm.ep_enabled = true;
			uac.p_prm.srate = a; uac.p_prm.pitch = 1000000;
			uac.p_prm.rbuf = rbuf; uac.p_prm.max_psize = BUFSZ;
			uac.p_interval = 8000; uac.p_framesize = FRAME;
			memset(pdma, 0x55, sizeof(pdma)); memset(cdma, 0, sizeof(cdma));
			prt.dma_area = pdma; prt.dma_bytes = DMA;
			crt.dma_area = cdma; crt.dma_bytes = DMA;
			pss.stream = SNDRV_PCM_STREAM_PLAYBACK; pss.runtime = &prt; pss.chip = &uac; pss.running = 1;
			css.stream = SNDRV_PCM_STREAM_CAPTURE; css.runtime = &crt; css.chip = &uac; css.running = 1;
			uac.p_prm.ss = &pss; uac.c_prm.ss = &css;
			memset(ibuf, 0xAA, sizeof(ibuf)); memset(obuf, 0x33, sizeof(obuf));
			memset(&ireq, 0, sizeof(ireq)); memset(&oreq, 0, sizeof(oreq));
			ireq.buf = ibuf; ireq.context = &uac.p_prm; ireq.length = 576;
			oreq.buf = obuf; oreq.context = &uac.c_prm; oreq.length = BUFSZ;
			period_bytes = PERIOD;
			queued = freed = periods = locked = 0;
		} else if (k == 'S') {
			int speed; unsigned int interval;
			if (scanf("%%d %%u", &speed, &interval) != 2) return 2;
#ifdef PATCHED
			uac.p_interval = interval;
			uac_in_close_start(&uac.p_prm, speed, uac.p_interval);
#else
			(void)speed; uac.p_interval = interval;
#endif
		} else if (k == 'T') {
			if (scanf("%%d", &a) != 1) return 2;
			if (uac_pcm_trigger(&pss, a ? SNDRV_PCM_TRIGGER_START : SNDRV_PCM_TRIGGER_STOP))
				return 3;
		} else if (k == 'N') {
			if (scanf("%%d", &a) != 1) return 2;
			pss.running = a;
		} else if (k == 'E') {
			if (scanf("%%d", &a) != 1) return 2;
			uac.p_prm.ep_enabled = a;
		} else if (k == 'I' || k == 'O') {
			struct usb_request *req = k == 'I' ? &ireq : &oreq;
			struct uac_rtd_params *prm = k == 'I' ? &uac.p_prm : &uac.c_prm;
			unsigned int i, z = 0, p = 0, b = 0;
			if (scanf("%%d %%llu", &a, &t) != 2) return 2;
			now_ns = t;
			req->status = a;
			if (k == 'O') req->actual = 576;
			u_audio_iso_complete(&ep, req);
			if (locked) return 4;
			if (k == 'I') {
				for (i = 0; i < req->length; i++) {
					z += ibuf[i] == 0; p += ibuf[i] == 0x55; b += ibuf[i] == 0xAA;
				}
				printf("%%zd %%d %%d %%d %%u %%c\n", prm->hw_ptr, periods, queued, freed,
				       req->length, z == req->length ? 'Z' : p == req->length ? 'P'
				       : b == req->length ? 'B' : 'X');
				memset(ibuf, 0xAA, sizeof(ibuf));
			} else {
				printf("%%zd %%d %%d %%d %%u -\n", prm->hw_ptr, periods, queued, freed,
				       req->length);
			}
		} else
			return 2;
	}
	return 0;
}
"""


def compile_c(tmp, name, text, extra=()):
    src = os.path.join(tmp, name + ".c")
    with open(src, "w") as f:
        f.write(text)
    exe = os.path.join(tmp, name)
    r = subprocess.run([CC, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-Wno-unused-function",
                        *extra, "-o", exe, src], capture_output=True, text=True)
    if r.returncode:
        raise AssertionError(name + " did not compile:\n" + r.stderr)
    return exe


def run(exe, lines):
    r = subprocess.run([exe], input="\n".join(lines) + "\n",
                       capture_output=True, text=True)
    if r.returncode:
        raise AssertionError("%s exited %d" % (exe, r.returncode))
    return r.stdout.splitlines()


@unittest.skipUnless(CC, "no C compiler")
class Decision(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp()
        cls.exe = compile_c(cls.tmp, "d", DECISION % {"fields": struct_fields(),
                                                       "block": close_block()})

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def skips(self, cmds, speed=USB_SPEED_HIGH, interval=8000):
        return [int(x) for x in run(self.exe, ["S %d %d" % (speed, interval)] + cmds)]

    def test_startup_never_skips(self):
        self.assertEqual(self.skips(["C %d %d" % (-61, t * MS) for t in range(10)]), [0] * 10)

    def test_boundary(self):
        self.assertEqual(self.skips(["C 0 %d" % MS, "C -61 %d" % (3 * MS - 1),
                                     "C -61 %d" % (3 * MS), "C -61 %d" % (50 * MS)]),
                         [0, 0, 1, 1])

    def test_success_resumes(self):
        self.assertEqual(self.skips(["C 0 0", "C -61 %d" % (5 * MS), "C 0 %d" % (6 * MS),
                                     "C -61 %d" % (7 * MS), "C -61 %d" % (8 * MS)]),
                         [0, 1, 0, 0, 1])

    def test_restart_clears(self):
        out = run(self.exe, ["S 3 8000", "C 0 0", "C -61 %d" % (5 * MS),
                             "S 3 8000", "C -61 %d" % (9 * MS)])
        self.assertEqual([int(x) for x in out], [0, 1, 0])

    def test_only_enodata(self):
        for st in (-75, -71, -18, -104, -108, 1):  # EOVERFLOW EPROTO EXDEV ...
            with self.subTest(status=st):
                self.assertEqual(self.skips(["C 0 0", "C %d %d" % (st, 9 * MS)]), [0, 0])

    def test_armed_only_hs_8000(self):
        for speed, interval in ((USB_SPEED_FULL, 1000), (USB_SPEED_HIGH, 4000),
                                (USB_SPEED_HIGH, 1000), (USB_SPEED_FULL, 8000)):
            with self.subTest(speed=speed, interval=interval):
                self.assertEqual(self.skips(["C 0 0", "C -61 %d" % (9 * MS)], speed, interval),
                                 [0, 0])


def apply(dir_, patch):
    r = subprocess.run(["patch", "--batch", "-p5", "-d", dir_, "-i", patch],
                       capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def func(src, head):
    i = src.index(head)
    return src[i:src.index("\n}\n", i) + 3]


def struct(src, name):
    i = src.index("struct %s {" % name)
    return src[i:src.index("\n};\n", i) + 4]


def pieces(src, patched):
    return {
        "rtd": struct(src, "uac_rtd_params"),
        "chip": struct(src, "snd_uac_chip"),
        "reqbytes": func(src, "static unsigned int uac_ep_request_bytes("),
        "block": close_block() if patched else "",
        "complete": func(src, "static void u_audio_iso_complete("),
        "trigger": func(src, "static int uac_pcm_trigger("),
    }


ENODATA, ECONNRESET, ESHUTDOWN, EOVERFLOW = -61, -104, -108, -75


@unittest.skipUnless(CC and os.path.exists(BASE), "no C compiler or IN_CLOSE_BASE: " + BASE)
class Completion(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp()
        shutil.copy(BASE, os.path.join(cls.tmp, "u_audio.c"))
        cls.base_src = read(BASE)
        rc, out = apply(cls.tmp, PATCH)
        if rc or "fuzz" in out.lower() or "offset" in out.lower():
            raise AssertionError("patch does not apply cleanly:\n" + out)
        cls.src = read(os.path.join(cls.tmp, "u_audio.c"))
        cls.new = compile_c(cls.tmp, "new", COMPLETION % pieces(cls.src, True), ["-DPATCHED"])
        cls.old = compile_c(cls.tmp, "old", COMPLETION % pieces(cls.base_src, False))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def both(self, cmds, srate=48000, speed=USB_SPEED_HIGH, interval=8000):
        script = ["R %d" % srate, "S %d %d" % (speed, interval)] + cmds
        return ([l.split() for l in run(self.new, script)],
                [l.split() for l in run(self.old, script)])

    def test_base_is_highband(self):
        self.assertEqual(hashlib.sha256(self.base_src.encode()).hexdigest(), BASE_SHA256)

    def test_long_burst(self):
        last = -(-2 * MS // 125000) - 1                # the last packet accounted as before
        cmds = ["I 0 0"] + ["I %d %d" % (ENODATA, k * 125000) for k in range(1, last + 185)]
        new, old = self.both(cmds)
        hw0 = new[0][0]
        for k, (n, o) in enumerate(zip(new, old)):
            t = k * 125000
            self.assertEqual(n[4], o[4], k)            # length and cadence
            self.assertEqual(n[2], o[2], k)            # every request requeued
            if t < 2 * MS:
                self.assertEqual(n, o, k)              # accounted as before
            else:
                self.assertEqual(n[0], new[last][0], k)  # pointer frozen
                self.assertEqual(n[1], new[last][1], k)  # no period elapsed
                self.assertEqual(n[5], "Z", k)         # silence, no stale replay
        self.assertNotEqual(new[last][0], hw0)
        self.assertGreater(int(old[-1][1]), int(new[-1][1]))

    def test_cadence_kept_at_44k1(self):
        cmds = ["I 0 0"] + ["I %d %d" % (ENODATA, k * 125000) for k in range(1, 120)]
        new, old = self.both(cmds, srate=44100)
        self.assertEqual([n[4] for n in new], [o[4] for o in old])
        self.assertEqual({n[4] for n in new[20:]}, {"480", "576"})

    def test_boundary(self):
        new, old = self.both(["I 0 %d" % MS, "I %d %d" % (ENODATA, 3 * MS - 1),
                              "I %d %d" % (ENODATA, 3 * MS)])
        self.assertEqual(new[:2], old[:2])
        self.assertEqual(new[2][0], new[1][0])
        self.assertEqual(new[2][5], "Z")
        self.assertNotEqual(old[2][0], old[1][0])

    def test_resume(self):
        new, _ = self.both(["I 0 0", "I %d %d" % (ENODATA, 5 * MS),
                            "I 0 %d" % (6 * MS), "I %d %d" % (ENODATA, 7 * MS)])
        hw = [int(n[0]) for n in new]
        self.assertEqual(hw[1], hw[0])
        self.assertEqual(new[2][5], "P")
        self.assertGreater(hw[2], hw[1])
        self.assertGreater(hw[3], hw[2])               # within 2 ms: accounted
        self.assertEqual(new[3][5], "P")

    def test_normal_startup_and_restart(self):
        cmds = ["I %d %d" % (ENODATA, k * MS) for k in range(6)]
        new, old = self.both(cmds)
        self.assertEqual(new, old)
        new, old = self.both(["I 0 0", "S 3 8000"] + ["I %d %d" % (ENODATA, k * MS)
                                                       for k in range(3, 9)])
        self.assertEqual(new, old)

    def test_trigger_does_not_reset(self):
        new, _ = self.both(["I 0 0", "I %d %d" % (ENODATA, 3 * MS), "T 0", "T 1",
                            "I %d %d" % (ENODATA, 4 * MS)])
        self.assertEqual(new[2][0], "0")               # trigger reset hw_ptr only
        self.assertEqual(new[2][5], "Z")               # still suppressed

    def test_cancellation(self):
        new, old = self.both(["I 0 0", "I %d %d" % (ECONNRESET, 1000)])
        self.assertEqual(new[1][0], new[0][0])         # nothing consumed
        self.assertEqual(new[1][1], new[0][1])
        self.assertEqual(new[1][2:4], old[1][2:4])     # requeued, not freed: as before
        self.assertEqual(new[1][5], "B")               # buffer untouched
        self.assertNotEqual(old[1][0], old[0][0])
        # a reset is not a success
        new, _ = self.both(["I 0 0", "I %d %d" % (ECONNRESET, 2 * MS),
                            "I %d %d" % (ENODATA, 2 * MS + 1)])
        self.assertEqual(new[2][5], "Z")
        # nor needed before one
        new, old = self.both(["I %d 0" % ECONNRESET])
        self.assertEqual(new[0][0], "0")
        self.assertEqual(new[0][2:4], old[0][2:4])

    def test_unaffected(self):
        late = 9 * MS
        cases = {
            "out": ["O 0 0", "O %d %d" % (ENODATA, late), "O %d %d" % (ECONNRESET, late)],
            "shutdown": ["I 0 0", "I %d %d" % (ESHUTDOWN, late)],
            "disabled": ["I 0 0", "E 0", "I %d %d" % (ENODATA, late),
                         "I %d %d" % (ECONNRESET, late)],
            "not running": ["I 0 0", "N 0", "I %d %d" % (ENODATA, late)],
            "other error": ["I 0 0", "I %d %d" % (EOVERFLOW, late)],
        }
        for name, cmds in cases.items():
            with self.subTest(name):
                new, old = self.both(cmds)
                self.assertEqual(new, old)
        for speed, interval in ((USB_SPEED_FULL, 1000), (USB_SPEED_HIGH, 4000)):
            with self.subTest(speed=speed, interval=interval):
                new, old = self.both(["I 0 0", "I %d %d" % (ENODATA, late)],
                                     speed=speed, interval=interval)
                self.assertEqual(new, old)

    def test_shape(self):
        play = func(self.src, "int u_audio_start_playback(")
        self.assertEqual(play.count("uac_in_close_start(prm, gadget->speed, uac->p_interval);"), 1)
        self.assertLess(play.index("uac->p_interval = factor"), play.index("uac_in_close_start"))
        for name in ("int u_audio_start_capture(", "static int uac_pcm_trigger(",
                     "static inline void free_ep("):
            self.assertNotIn("in_close", func(self.src, name))
            self.assertNotIn("in_ok", func(self.src, name))
            self.assertEqual(func(self.src, name), func(self.base_src, name))
        comp = func(self.src, "static void u_audio_iso_complete(")
        self.assertLess(comp.index("-ESHUTDOWN"), comp.index("-ECONNRESET"))
        self.assertLess(comp.index("!prm->ep_enabled"), comp.index("-ECONNRESET"))
        self.assertEqual(comp.count("usb_ep_queue("), 1)
        self.assertEqual(comp.count("usb_ep_free_request("), 1)


if __name__ == "__main__":
    unittest.main()
