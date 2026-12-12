"""Model the high-speed, non-descriptor DMA feedback queue on audio-dev.

See Linux 6.18.34 drivers/usb/dwc2/gadget.c. Count iterations, not elapsed
time. Keep SOF fixed during a scan. No host or audio timing assumptions
other than one feedback token per millisecond, starting on an 8-tick boundary.
"""
import unittest

MASK = 0x3fff
INTERVAL = 8


def feedback_scans(requests, start):
    target = start
    overrun = False

    def advance():
        nonlocal target, overrun
        target += INTERVAL
        overrun = target > MASK
        target &= MASK

    def requeue(now):
        # dwc2_hsotg_ep_queue only scans when the queue was empty.
        steps = 0
        if requests == 1:
            while now >= target and (not overrun or now - target < MASK // 2):
                advance()
                steps += 1
                if steps > (MASK + 1) // INTERVAL:
                    raise AssertionError("unbounded scan")
        return steps

    # IN NAK handler gives back the expired head before advancing.
    requeue(start)
    advance()
    for elapsed in range(INTERVAL, 2 * (MASK + 1) + INTERVAL, INTERVAL):
        now = (start + elapsed) & MASK
        # Successful IN completion advances before giveback.
        advance()
        yield now, requeue(now)


class FeedbackPair(unittest.TestCase):
    def test_single_request_first_wrap(self):
        for start in (0, 3208, 6088, 15912):
            scans = [(frame, n) for frame, n in feedback_scans(1, start) if n]
            self.assertEqual(scans, [(16376, 2047)])

    def test_pair_never_reenters_scan(self):
        for start in (0, 3208, 6088, 15912, 16376):
            self.assertFalse(any(n for _, n in feedback_scans(2, start)))


if __name__ == "__main__":
    unittest.main()
