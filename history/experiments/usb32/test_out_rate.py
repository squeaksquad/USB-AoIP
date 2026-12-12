#!/usr/bin/env python3
"""Tests for uac2-out-rate-6.18.34.patch: python3 test_out_rate.py (from this directory).

The arithmetic tests compile the patch's own added code (the block between
"BEGIN uac_out_rate" and "END uac_out_rate", the struct fields of its first
hunk, and uac_ep_request_bytes() from the high-bandwidth patch) against small
stand-ins for the kernel types, with the host's C compiler, and compare it with
an independent model of f_uac2's get_max_bw_for_bint().

The apply tests need the high-bandwidth u_audio.c the patch is made on (the
Pi's gadget-channels32/build/highband/u_audio.c, identical for highband624).
Set OUT_RATE_BASE to it; they are skipped when it is not there.
"""
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PATCH = os.path.join(HERE, "uac2-out-rate-6.18.34.patch")
TRACE = os.path.join(HERE, "uac2-out-trace-6.18.34.patch")
HB = os.path.join(HERE, "uac2-high-bandwidth-6.18.34.patch")
HB624 = os.path.join(HERE, "uac2-high-bandwidth-624-6.18.34.patch")
BASE = os.environ.get("OUT_RATE_BASE", "u_audio.c")
BASE_SHA256 = "7120b26eb31fabf6397513e9d11dc0a580a0813174471101ec13094c6624b0a6"
CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")

USB_SPEED_FULL, USB_SPEED_HIGH, USB_SPEED_SUPER = 2, 3, 5


def read(path):
    with open(path) as f:
        return f.read()


def added_lines(path):
    return [l[1:] for l in read(path).splitlines()
            if l.startswith("+") and not l.startswith("+++")]


def rate_block():
    lines = added_lines(PATCH)
    b = next(i for i, l in enumerate(lines) if "BEGIN uac_out_rate" in l)
    e = next(i for i, l in enumerate(lines) if "END uac_out_rate" in l)
    return "\n".join(lines[b:e + 1])


def struct_fields():
    """The lines the patch's first hunk adds to struct uac_rtd_params."""
    text = read(PATCH)
    hunk = text.split("\n@@ ")[1]
    return "\n".join(l[1:] for l in hunk.splitlines()[1:] if l.startswith("+"))


def request_bytes_fn(path=HB):
    text = "\n".join(added_lines(path))
    m = re.search(r"static unsigned int uac_ep_request_bytes\(.*?\n\}", text, re.S)
    return m.group(0)


HARNESS = r"""
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t u64;
typedef uint32_t u32;
enum { USB_SPEED_FULL = 2, USB_SPEED_HIGH = 3, USB_SPEED_SUPER = 5 };
#define unlikely(x) (x)
#define READ_ONCE(x) (x)
#define do_div(n, base) ({ u32 __b = (base); u32 __r = (u32)((n) %% __b); (n) /= __b; __r; })
#define DIV_ROUND_UP_ULL(ll, d) (((u64)(ll) + (d) - 1) / (d))
static unsigned long chan_calls;
static int num_channels(unsigned int chanmask)
{
	chan_calls++;
	return __builtin_popcount(chanmask);
}
/* the fields the code reads, with the kernel's widths where they matter */
struct usb_endpoint_descriptor { unsigned char bInterval; };
struct usb_ep {
	const struct usb_endpoint_descriptor *desc;
	unsigned maxpacket:16;
	unsigned mult:2;
};
struct usb_request { unsigned length; };
struct usb_gadget { int speed; };
struct uac_params { int c_chmask; int c_ssize; int fb_max; };
struct g_audio {
	struct usb_ep *in_ep_fback;
	struct usb_gadget *gadget;
	struct uac_params params;
};
struct uac_rtd_params {
	int srate;
%(fields)s
};
%(reqbytes)s
%(block)s

/*
 * stdin, one case a line:
 *   L speed mult maxp bint fback srate ssize chmask fb_max
 *      -> "full length"
 *   S speed mult maxp bint fback ssize chmask fb_max start_rate reused_len
 *     then rates...  (start, then one requeue per rate)
 *      -> "start_out_rate_len queued_len | len calls ..." per requeue
 */
int main(void)
{
	char kind;
	while (scanf(" %%c", &kind) == 1) {
		struct usb_endpoint_descriptor d = {0};
		struct usb_ep ep = {0}, fb = {0};
		struct usb_gadget g = {0};
		struct g_audio a = {0};
		int speed, mult, maxp, bint, fback, ssize, chmask, fbmax;
		if (scanf("%%d %%d %%d %%d %%d", &speed, &mult, &maxp, &bint, &fback) != 5)
			return 2;
		d.bInterval = bint; ep.desc = &d; ep.maxpacket = maxp; ep.mult = mult;
		g.speed = speed; a.gadget = &g; a.in_ep_fback = fback ? &fb : NULL;
		if (kind == 'L') {
			int srate;
			if (scanf("%%d %%d %%d %%d", &srate, &ssize, &chmask, &fbmax) != 4)
				return 2;
			a.params.c_ssize = ssize; a.params.c_chmask = chmask; a.params.fb_max = fbmax;
			printf("%%u %%u\n", uac_out_rate_length(&a, &ep, srate),
			       uac_ep_request_bytes(&ep));
		} else if (kind == 'S') {
			struct uac_rtd_params prm;
			struct usb_request req;
			int start, reused, n, r, i;
			memset(&prm, 0, sizeof(prm));
			if (scanf("%%d %%d %%d %%d %%d %%d", &ssize, &chmask, &fbmax, &start, &reused, &n) != 6)
				return 2;
			a.params.c_ssize = ssize; a.params.c_chmask = chmask; a.params.fb_max = fbmax;
			prm.srate = start;
			uac_out_rate_start(&prm, &a, &ep);
			/* u_audio_start_capture()'s loop line, as the patch writes it */
			req.length = reused;
			req.length = prm.out_rate_len ? prm.out_rate_len
						     : (unsigned int)uac_ep_request_bytes(&ep);
			printf("%%u %%u |", prm.out_rate_len, req.length);
			for (i = 0; i < n; i++) {
				if (scanf("%%d", &r) != 1)
					return 2;
				prm.srate = r;
				chan_calls = 0;
				uac_out_rate_requeue(&prm, &a, &ep, &req);
				printf(" %%u %%lu", req.length, chan_calls);
			}
			printf("\n");
		} else
			return 2;
	}
	return 0;
}
"""


def model(speed, mult, maxp, bint, fback, srate, ssize, chmask, fb_max):
    """Independent model: f_uac2 get_max_bw_for_bint() (async), whole transactions, capped."""
    full = maxp * (mult or 1)
    chans = bin(chmask & 0xFFFFFFFF).count("1")
    if (not fback or mult <= 1 or speed != USB_SPEED_HIGH or not maxp
            or not 1 <= bint <= 4 or srate <= 0 or fb_max < 0 or ssize <= 0 or chans == 0):
        return full
    rate = srate * (1000 + fb_max) // 1000
    frames = -(-rate // (8000 // (1 << (bint - 1))))
    need = frames * ssize * chans
    return min(full, -(-need // maxp) * maxp)


CH32 = 0xFFFFFFFF
CH16 = 0xFFFF


@unittest.skipUnless(CC, "no C compiler")
class Arithmetic(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp()
        src = os.path.join(cls.tmp, "h.c")
        with open(src, "w") as f:
            f.write(HARNESS % {"fields": struct_fields(), "reqbytes": request_bytes_fn(),
                               "block": rate_block()})
        cls.exe = os.path.join(cls.tmp, "h")
        r = subprocess.run([CC, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                            "-Wno-unused-parameter", "-o", cls.exe, src],
                           capture_output=True, text=True)
        if r.returncode:
            raise AssertionError("harness did not compile:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_cases(self, lines):
        r = subprocess.run([self.exe], input="\n".join(lines) + "\n",
                           capture_output=True, text=True, check=True)
        return r.stdout.splitlines()

    def length(self, speed=USB_SPEED_HIGH, mult=2, maxp=672, bint=1, fback=1,
               srate=48000, ssize=3, chmask=CH32, fb_max=5):
        out = self.run_cases(["L %d %d %d %d %d %d %d %d %d" % (
            speed, mult, maxp, bint, fback, srate, ssize, chmask, fb_max)])
        return tuple(int(x) for x in out[0].split())

    # The figures of the brief.
    def test_48k_672_arms_one_transaction(self):
        self.assertEqual(self.length(maxp=672, srate=48000), (672, 1344))

    def test_48k_624_still_two(self):
        self.assertEqual(self.length(maxp=624, srate=48000), (1248, 1248))

    def test_96k_full_on_both(self):
        self.assertEqual(self.length(maxp=672, srate=96000), (1344, 1344))
        self.assertEqual(self.length(maxp=624, srate=96000), (1248, 1248))

    def test_44k1_and_88k2(self):
        # 44100 * 1.005 = 44320 -> 6 frames -> 576: one transaction on either
        self.assertEqual(self.length(maxp=672, srate=44100), (672, 1344))
        self.assertEqual(self.length(maxp=624, srate=44100), (624, 1248))
        # 88200 -> 12 frames -> 1152: two on either
        self.assertEqual(self.length(maxp=672, srate=88200), (1344, 1344))
        self.assertEqual(self.length(maxp=624, srate=88200), (1248, 1248))

    def test_three_transactions(self):
        # 3 x 512 at 96 kHz / 32 ch needs 1248 -> 3 x 512 = 1536 (full)
        self.assertEqual(self.length(mult=3, maxp=512, srate=96000), (1536, 1536))
        # at 48 kHz 672 -> 2 x 512 = 1024 of 1536
        self.assertEqual(self.length(mult=3, maxp=512, srate=48000), (1024, 1536))

    # Never outside its case: full length, which is what the request had before.
    def test_not_applicable_gives_full(self):
        self.assertEqual(self.length(mult=1, maxp=1024, srate=48000), (1024, 1024))
        self.assertEqual(self.length(mult=0, maxp=1024, srate=48000), (1024, 1024))
        self.assertEqual(self.length(fback=0), (1344, 1344))
        self.assertEqual(self.length(speed=USB_SPEED_FULL), (1344, 1344))
        self.assertEqual(self.length(speed=USB_SPEED_SUPER), (1344, 1344))

    def test_invalid_gives_full(self):
        for kw in ({"bint": 0}, {"bint": 5}, {"bint": 16}, {"srate": 0}, {"srate": -48000},
                   {"ssize": 0}, {"ssize": -3}, {"chmask": 0}, {"fb_max": -1}, {"maxp": 0}):
            with self.subTest(**kw):
                full = 2 * kw.get("maxp", 672)
                self.assertEqual(self.length(**kw), (full, full))

    def test_overflow_safe(self):
        big = 2 ** 31 - 1
        self.assertEqual(self.length(srate=big), (1344, 1344))
        self.assertEqual(self.length(fb_max=big), (1344, 1344))
        self.assertEqual(self.length(srate=big, fb_max=big, ssize=big), (1344, 1344))

    def test_bint_and_fb_max(self):
        # bInterval 2: two microframes a request at 48 kHz = 13 frames -> 1248 -> 1344
        self.assertEqual(self.length(bint=2), (1344, 1344))
        # 16 channels at 48 kHz: 7 x 3 x 16 = 336 -> one of 672
        self.assertEqual(self.length(chmask=CH16), (672, 1344))
        # fb_max 0 at 48000: 6 frames exactly -> 576 -> one
        self.assertEqual(self.length(fb_max=0), (672, 1344))

    def test_against_model(self):
        cases = []
        for speed in (USB_SPEED_FULL, USB_SPEED_HIGH):
            for mult, maxp in ((1, 1024), (2, 672), (2, 624), (2, 512), (3, 512), (3, 400)):
                for bint in (0, 1, 2, 3, 4, 5):
                    for srate in (0, 8000, 32000, 44100, 48000, 88200, 96000, 176400, 192000):
                        for ssize, chmask in ((2, 0x3), (3, CH16), (3, CH32), (4, CH32), (3, 0)):
                            for fb_max in (0, 5, 50):
                                cases.append((speed, mult, maxp, bint, 1, srate, ssize, chmask, fb_max))
        out = self.run_cases(["L %d %d %d %d %d %d %d %d %d" % c for c in cases])
        self.assertEqual(len(out), len(cases))
        for c, line in zip(cases, out):
            got, full = (int(x) for x in line.split())
            self.assertEqual(got, model(*c), c)
            self.assertLessEqual(got, full, c)
            self.assertEqual(got % c[2] if c[2] else 0, 0, c)

    def test_never_below_what_the_descriptor_allows_per_rate(self):
        # get_max_bw_for_bint() at the active rate fits in what is armed
        for maxp in (672, 624):
            for srate in (44100, 48000, 88200, 96000):
                got, _ = self.length(maxp=maxp, srate=srate)
                rate = srate * 1005 // 1000
                self.assertGreaterEqual(got, -(-rate // 8000) * 96)

    # Start and requeue: the cache.
    def seq(self, start, rates, maxp=672, mult=2, fback=1, reused=1344):
        out = self.run_cases(["S %d %d %d 1 %d 3 %d 5 %d %d %d %s" % (
            USB_SPEED_HIGH, mult, maxp, fback, CH32, start, reused, len(rates),
            " ".join(str(r) for r in rates))])
        head, tail = out[0].split("|")
        t = [int(x) for x in tail.split()]
        return [int(x) for x in head.split()], list(zip(t[0::2], t[1::2]))

    def test_start_arms_reused_requests(self):
        # a request left at 672 by a 48 kHz start is armed full at a 96 kHz start
        self.assertEqual(self.seq(96000, [], reused=672)[0], [1344, 1344])
        self.assertEqual(self.seq(48000, [], reused=1344)[0], [672, 672])

    def test_requeue_uses_cache_and_follows_rate(self):
        head, reqs = self.seq(48000, [48000, 48000, 96000, 96000, 48000, 44100])
        self.assertEqual(head, [672, 672])
        # (length, num_channels calls): math only on a change of rate
        self.assertEqual(reqs, [(672, 0), (672, 0), (1344, 1), (1344, 0), (672, 1), (672, 1)])

    def test_requeue_invalid_rate_goes_full_and_back(self):
        head, reqs = self.seq(48000, [0, 0, 48000])
        self.assertEqual(reqs, [(1344, 1), (1344, 0), (672, 1)])

    def test_start_invalid_rate_still_follows(self):
        head, reqs = self.seq(0, [48000])
        self.assertEqual(head, [1344, 1344])
        self.assertEqual(reqs, [(672, 1)])

    def test_not_applicable_never_touches_requeue(self):
        # mult 1 / no feedback: out_rate_len 0, requeue leaves the length alone
        head, reqs = self.seq(48000, [48000, 96000], maxp=1024, mult=1, reused=1024)
        self.assertEqual(head, [0, 1024])
        self.assertEqual(reqs, [(1024, 0), (1024, 0)])
        head, reqs = self.seq(48000, [96000], fback=0)
        self.assertEqual(head, [0, 1344])
        self.assertEqual(reqs, [(1344, 0)])


class PatchShape(unittest.TestCase):
    def test_header_strips_with_p5(self):
        lines = read(PATCH).splitlines()
        self.assertEqual(lines[0], "--- a/drivers/usb/gadget/function/u_audio.c")
        self.assertEqual(lines[1], "+++ b/drivers/usb/gadget/function/u_audio.c")
        self.assertNotIn("f_uac2.c", read(PATCH))

    def test_highband_u_audio_halves_identical(self):
        def u_audio(p):
            t = read(p)
            return t[t.index("--- a/drivers/usb/gadget/function/u_audio.c"):]
        self.assertEqual(u_audio(HB), u_audio(HB624))

    def test_no_in_or_descriptor_change(self):
        added = "\n".join(added_lines(PATCH))
        for word in ("p_prm", "in_ep_maxpsize", "out_ep_maxpsize", "wMaxPacketSize",
                     "max_psize", "rbuf", "kcalloc"):
            self.assertNotIn(word, added)


def apply(dir_, patch):
    r = subprocess.run(["patch", "--batch", "-p5", "-d", dir_, "-i", patch],
                       capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def body(src, name):
    i = src.index("\nint %s(" % name)
    return src[i:src.index("\n}\n", i)]


@unittest.skipUnless(os.path.exists(BASE), "OUT_RATE_BASE not found: " + BASE)
class Applies(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        shutil.copy(BASE, os.path.join(self.tmp, "u_audio.c"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def check(self, out):
        self.assertNotIn("fuzz", out.lower())
        self.assertNotIn("rej", out.lower())
        src = read(os.path.join(self.tmp, "u_audio.c"))
        cap, play = body(src, "u_audio_start_capture"), body(src, "u_audio_start_playback")
        self.assertIn("uac_out_rate_start(prm, audio_dev, ep);", cap)
        self.assertIn("prm->reqs[i]->length = prm->out_rate_len ?", cap)
        self.assertNotIn("out_rate", play)
        i = src.index("static void u_audio_iso_complete(")
        comp = src[i:src.index("\n}\n", i)]
        self.assertEqual(comp.count("uac_out_rate_requeue(prm, uac->audio_dev, ep, req);"), 1)
        # before the first goto exit, so every requeue is armed
        self.assertLess(comp.index("uac_out_rate_requeue"), comp.index("goto exit"))
        return src

    def test_base_is_highband(self):
        self.assertEqual(hashlib.sha256(read(BASE).encode()).hexdigest(), BASE_SHA256)

    def test_standalone(self):
        rc, out = apply(self.tmp, PATCH)
        self.assertEqual(rc, 0, out)
        self.check(out)

    def test_after_trace(self):
        rc, out = apply(self.tmp, TRACE)
        self.assertEqual(rc, 0, out)
        rc, out = apply(self.tmp, PATCH)
        self.assertEqual(rc, 0, out)
        src = self.check(out)
        i = src.index("static void u_audio_iso_complete(")
        comp = src[i:src.index("\n}\n", i)]
        # the trace records the completed length before the rearm
        self.assertLess(comp.index("ot.length = req->length;"), comp.index("uac_out_rate_requeue"))
        self.assertIn("out_trace_start(audio_dev, ep, prm->srate);", body(src, "u_audio_start_capture"))

    def test_reverses(self):
        rc, out = apply(self.tmp, PATCH)
        self.assertEqual(rc, 0, out)
        r = subprocess.run(["patch", "--batch", "-R", "-p5", "-d", self.tmp, "-i", PATCH],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(read(os.path.join(self.tmp, "u_audio.c")), read(BASE))


if __name__ == "__main__":
    unittest.main()
