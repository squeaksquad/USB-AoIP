"""Emit a standalone rustc --test fixture from the patched Inferno TX loop.

Run from the checkout: python3 history/experiments/usb32/test_tx_order.py > tx.rs
Then rustc --edition=2021 --test tx.rs && ./tx, and repeat with
INFERNO_ORDERED_TX=1 set at compile time. No packets leave the process.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path("dante")
source = Path("inferno_aoip/src/device_server/flows_tx.rs")
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / source
    path.parent.mkdir(parents=True)
    path.write_bytes((root / "upstream/inferno" / source).read_bytes())
    for number in ("0003", "0006"):
        patch = next((root / "patches").glob(number + "-*.patch"))
        subprocess.run(["patch", "-s", "-d", tmp, "-p1"], input=patch.read_bytes(), check=True)
    code = path.read_text()

# Retain scheduling, bootstrap, watchdog, send result and keepalive control flow.
# Replace sample packing and socket I/O with a recorder.
print("""
#![allow(dead_code, unused_variables, unused_mut)]
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;
type Clock = usize;
type ClockDiff = isize;
type LongClock = u64;
const DISCONTINUITY_THRESHOLD_SAMPLES: isize = 10000;
const MTU: usize = 1500;
macro_rules! warn { ($($arg:tt)*) => {} }
macro_rules! info { ($($arg:tt)*) => {} }
macro_rules! error { ($($arg:tt)*) => {} }
fn wrapped_diff(a: Clock, b: Clock) -> ClockDiff { a.wrapping_sub(b) as isize }
struct Flow {
  next_ts: u64, fpp: usize, expired: AtomicBool, expires: Option<usize>,
  confirm_neighbour: bool, socket: Socket, id: usize,
}
struct Socket(std::cell::Cell<usize>);
impl Socket {
  fn recv(&self, _: &mut [u8]) -> Result<usize, ()> {
    self.0.set(self.0.get()+1); Ok(1)
  }
}
impl Flow {
  fn keep_alive(&mut self, _: usize, _: u32) {}
""")
print(code[code.index("  fn bootstrap_next_ts"):code.index("  fn keep_alive")], "}")
print(code[code.index("const ORDERED_TX"):code.index("struct FlowsTransmitterInternal")])
print("""
struct Test {
  timing: TxTiming, flows: Vec<Option<Flow>>, sample_rate: u32, max_lag_samples: usize,
  packets: Vec<(usize,u64)>,
}
impl Test {
  fn transmit(&mut self, now: u64) {
    let process_events = true;
""")
body = code[code.index("    let mut pbuff"):code.index("  async fn run(&mut self")]
def replace(start, end, replacement):
    global body
    a = body.index(start)
    body = body[:a] + replacement + body[body.index(end, a):]

replace("let dither_16", "// Keep one", "")
replace("let channels_in_flow", "let lag =", "let stride = 1;")
replace("pbuff[0] =", "if let Ok(written)", """
  self.packets.push((flow.id, flow.next_ts));
  let to_send = 1;
  let sent: Result<usize, ()> = Ok(to_send);
""")
body = body.replace("self.clock.wrapping_now_in_timebase(self.sample_rate as u64)", "Some(now)")
print(body, "}")
print("""
fn run(now: u64, starts: &[(u64,usize)]) -> Test {
  let mut t = Test { timing: TxTiming::default(), sample_rate: 88200, max_lag_samples: 88,
    packets: vec![], flows: starts.iter().enumerate().map(|(id,&(next_ts,fpp))| Some(Flow {
      next_ts, fpp, expired: AtomicBool::new(false), expires: Some(0),
      confirm_neighbour: false, socket: Socket(0.into()), id,
    })).collect() };
  t.transmit(now);
  for f in t.flows.iter().flatten() { assert_eq!(f.socket.0.get(), 1); }
  t
}
#[test] fn observed_backlog() {
  let t = run(3124, &[(3092,32);4]);
  let mut expected = vec![];
  for i in 0..4 { expected.extend([(i,3092),(i,3124)]); }
  if ORDERED_TX {
    expected.sort_by_key(|p| p.1);
    assert_eq!(t.timing.catchup_wakes, 1);
    assert_eq!(t.timing.peak_lag_samples, 32);
  }
  assert_eq!(t.packets, expected);
}
#[test] fn mixed_sizes() {
  let t = run(64, &[(32,32),(16,16),(80,16)]);
  if ORDERED_TX { assert_eq!(t.packets, [(1,16),(0,32),(1,32),(1,48),(0,64),(1,64)]); }
  assert_eq!(t.packets.len(),6);
}
#[test] fn wrap() {
  let t = run(0, &[(0,32),(u64::MAX-15,16)]);
  if ORDERED_TX { assert_eq!(t.packets, [(1,u64::MAX-15),(0,0),(1,0)]); }
  assert_eq!(t.packets.len(),3);
}
#[test] fn nominal() { assert_eq!(run(32,&[(32,32),(32,32)]).packets, [(0,32),(1,32)]); }
#[test] fn idle() { assert!(run(0,&[(32,32)]).packets.is_empty()); }
#[test] fn resync() { assert_eq!(run(100,&[(0,32),(96,32)]).packets, [(1,96)]); }
""")
