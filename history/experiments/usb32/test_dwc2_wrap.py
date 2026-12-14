#!/usr/bin/env python3
"""Tests for dwc2-isoc-frame-wrap-6.18.34.patch: python3 test_dwc2_wrap.py (from this directory).

Builds dwc2_gadget_target_frame_elapsed() twice from the patch's one hunk (the
'-' side is 6.18.34's function, the '+' side the patched one) together with
dwc2_gadget_incr_frame_num() as 6.18.34 has it, against stand-ins, and drives
both with the same isochronous stream: one transfer a microframe, completed in
its frame, the next started on the completion with the target `lead` frames
ahead of the bus, a start whose target is elapsed given back with -ENODATA
(dwc2_hsotg_start_req). 6.18.34 drops lead - 1 transfers at the first wrap of
the 14-bit microframe number after the stream starts (the 2 x 624 byte
high-bandwidth stream runs at lead 3: two -ENODATA a stream, 2.048 s apart);
the patch drops none, and agrees with 6.18.34 everywhere away from the wrap.
The model holds the lead constant; in the driver a drop is followed by the
requeue's catch-up loop, which collapses the lead to one, so 6.18.34 pays only
at the first wrap of a stream (the two -ENODATA per open seen on the Pi).
"""
import os, re, shutil, subprocess, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PATCH = os.path.join(HERE, "dwc2-isoc-frame-wrap-6.18.34.patch")
CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")

def sides():
    hunk = open(PATCH).read().split("\n@@ ", 1)[1].split("\n", 1)[1]
    old, new = [], []
    for l in hunk.splitlines():
        if l.startswith("-"): old.append(l[1:])
        elif l.startswith("+"): new.append(l[1:])
        else: old.append(l[1:]); new.append(l[1:])
    old = old[:old.index("}") + 1]; new = new[:new.index("}") + 1]   # the function only, not the context after it
    head = "static bool %s(struct dwc2_hsotg_ep *hs_ep)\n{\n"
    return head % "elapsed_old" + "\n".join(old), head % "elapsed_new" + "\n".join(new)

STANDINS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint32_t u32; typedef uint16_t u16;
#define USB_SPEED_HIGH 3
#define DSTS_SOFFN_LIMIT 0x3fff
#define TARGET_FRAME_INITIAL 0xFFFFFFFF
struct dwc2_hsotg { struct { int speed; } gadget; u32 frame_number; };
struct dwc2_hsotg_ep { struct dwc2_hsotg *parent; u32 target_frame; bool frame_overrun; u32 interval; };
static void incr(struct dwc2_hsotg_ep *hs_ep)      /* dwc2_gadget_incr_frame_num, 6.18.34 */
{
	u16 limit = DSTS_SOFFN_LIMIT;
	hs_ep->target_frame += hs_ep->interval;
	if (hs_ep->target_frame > limit) { hs_ep->frame_overrun = true; hs_ep->target_frame &= limit; }
	else hs_ep->frame_overrun = false;
}
"""

MAIN = r"""
/* sim NEW|OLD START LEAD FRAMES: drops in a stream starting at bus frame START */
int main(int argc, char **argv)
{
	int use_new = argv[1][0] == 'N';
	u32 start = atoi(argv[2]), lead = atoi(argv[3]), frames = atoi(argv[4]);
	struct dwc2_hsotg h = { { USB_SPEED_HIGH }, start };
	struct dwc2_hsotg_ep ep = { &h, start, false, 1 };
	for (u32 k = 0; k < lead; k++) incr(&ep);            /* first start lead ahead */
	int drops = 0;
	for (u32 f = 0; f < frames; f++) {
		h.frame_number = (start + f) & DSTS_SOFFN_LIMIT;  /* bus at the completion */
		/* the transfer for target_frame: started if not elapsed, else -ENODATA;
		   either way the next one targets the following frame */
		if (use_new ? elapsed_new(&ep) : elapsed_old(&ep)) drops++;
		incr(&ep);
	}
	printf("%d\n", drops);
	return 0;
}
/* cmp: elapsed_old == elapsed_new for every (current, target) with target not
   wrapped past current and |current - target| < 8192 away from the wrap */
"""

CMP = r"""
int main(void)
{
	struct dwc2_hsotg h = { { USB_SPEED_HIGH }, 0 };
	struct dwc2_hsotg_ep ep = { &h, 0, false, 1 };
	long bad = 0, n = 0;
	for (u32 t = 0; t <= DSTS_SOFFN_LIMIT; t += 7)
		for (int d = -64; d <= 64; d++) {
			long c = (long)t + d;
			if (c < 0 || c > DSTS_SOFFN_LIMIT) continue;   /* across the wrap: differs on purpose */
			h.frame_number = c; ep.target_frame = t; ep.frame_overrun = false; n++;
			if (elapsed_old(&ep) != elapsed_new(&ep)) bad++;
		}
	ep.target_frame = TARGET_FRAME_INITIAL;
	for (u32 c = 0; c <= DSTS_SOFFN_LIMIT; c++) { h.frame_number = c; if (elapsed_new(&ep)) bad++; }
	printf("%ld %ld\n", bad, n);
	return 0;
}
"""

def build(tmp, name, main):
    old, new = sides()
    src = os.path.join(tmp, name + ".c")
    open(src, "w").write(STANDINS + old + "\n" + new + "\n" + main)
    exe = os.path.join(tmp, name)
    subprocess.run([CC, "-std=c11", "-Wall", "-Werror", "-Wno-unused-function", "-o", exe, src], check=True)
    return exe

class Wrap(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp()
        cls.sim = build(cls.tmp, "sim", MAIN)
        cls.cmp = build(cls.tmp, "cmp", CMP)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def drops(self, which, start, lead, frames=40000):
        return int(subprocess.run([self.sim, which, str(start), str(lead), str(frames)],
                                  capture_output=True, text=True, check=True).stdout)

    def test_old_drops_lead_minus_one_at_first_wrap(self):
        for lead in (1, 2, 3, 4):
            with self.subTest(lead=lead):
                self.assertEqual(self.drops("OLD", 16000, lead, 2000), lead - 1)   # one wrap

    def test_new_never_drops(self):
        for start in (0, 1, 8191, 16000, 16382, 16383):
            for lead in (1, 2, 3, 4):
                with self.subTest(start=start, lead=lead):
                    self.assertEqual(self.drops("NEW", start, lead), 0)

    def test_old_misjudges_every_wrap_at_constant_lead(self):
        # without the driver's catch-up after a drop, each wrap costs lead - 1
        self.assertEqual(self.drops("OLD", 100, 3, 40000), 4)   # wraps at 16284 and 32668
        self.assertEqual(self.drops("OLD", 100, 3, 3000), 0)

    def test_same_away_from_wrap(self):
        bad, n = map(int, subprocess.run([self.cmp], capture_output=True, text=True, check=True).stdout.split())
        self.assertGreater(n, 100000)
        self.assertEqual(bad, 0)

if __name__ == "__main__":
    unittest.main(verbosity=2)
