// Mac-side test of usb_return.hpp: the file's parser refuses what is not the
// format, the control clamps entries beyond the capture, keeps the last good
// map on an invalid file, goes back to the identity when the file goes, and
// writes a status that says so; the two-slot map never hands the reader a
// slot being written; the gather picks the channels it names.
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/usb_return_test usb_return_test.cpp && /tmp/usb_return_test
#include "usb_return.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using namespace usb16x16::owner::usb_return;

namespace {

int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}

std::string slurp(const std::string& path) {
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void spit(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::trunc);
    f << text;
}

const char* kIdentity = "USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n";

void test_parse() {
    Parsed p = parse(kIdentity);
    expect(p.ok && is_identity(p.source), "identity parses");
    p = parse("# comment\n\nUSB_RETURN v=1\r\nmap 16 17 - 3 4 5 6 7 8 9 10 11 12 13 31 0\n");
    expect(p.ok && p.source[0] == 16 && p.source[2] == -1 && p.source[14] == 31, "comments, CRLF, dashes, high channels");
    expect(!is_identity(p.source), "not identity");
    p = parse("USB_RETURN v=1\nmap 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0");
    expect(p.ok, "duplicates allowed, no final newline");
    expect(!parse("").ok, "empty refused");
    expect(!parse("USB_RETURN v=2\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n").ok, "wrong version refused");
    expect(!parse("USB_RETURN v=1\n").ok, "no map refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2\n").ok, "short map refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n").ok, "long map refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 32\n").ok, "32 refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 -1\n").ok, "-1 refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 x\n").ok, "letters refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 100\n").ok, "three digits refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n").ok, "two maps refused");
    expect(!parse("USB_RETURN v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\nother 1\n").ok, "unknown line refused");
    expect(!parse(std::string(kMaxFileBytes + 1, '#')).ok, "too large refused");
}

void test_clamp() {
    std::array<std::int8_t, kOutputs> s = identity_map().source;
    s[0] = 20; s[1] = 31; s[2] = 15;
    expect(clamp(s, 16) == 2 && s[0] == -1 && s[1] == -1 && s[2] == 15, "clamp to 16");
    s = identity_map().source;
    s[0] = 20;
    expect(clamp(s, 32) == 0 && s[0] == 20, "nothing clamped at 32");
}

void test_ring() {
    ReturnMap ring;
    Map got = identity_map();
    expect(!ring.take(got), "nothing to take at first");
    Map a = identity_map();
    a.source[0] = 5; a.identity = false;
    expect(ring.publish(a), "first publish");
    Map b = a;
    b.source[0] = 6;
    expect(!ring.publish(b), "second publish waits for the reader");
    expect(ring.take(got) && got.source[0] == 5 && !got.identity, "reader takes the first");
    expect(!ring.take(got), "nothing new");
    expect(ring.publish(b), "publish after take");
    expect(ring.take(got) && got.source[0] == 6, "reader takes the second");

    // Two threads: the reader never sees a torn map (every entry of a map is the same value).
    ReturnMap shared;
    std::atomic<bool> done{false};
    std::atomic<int> torn{0};
    std::thread reader([&] {
        Map m = identity_map();
        while (!done.load(std::memory_order_acquire)) {
            if (shared.take(m)) {
                for (std::size_t i = 1; i < kOutputs; ++i) if (m.source[i] != m.source[0]) torn.fetch_add(1);
            }
        }
    });
    int published = 0;
    for (int n = 0; published < 20000 && n < 50000000; ++n) {
        Map m;
        m.source.fill(static_cast<std::int8_t>(published % 32));
        m.identity = false;
        if (shared.publish(m)) ++published;
    }
    done.store(true, std::memory_order_release);
    reader.join();
    expect(torn.load() == 0, "no torn map across threads");
    expect(published == 20000, "the writer made progress");
}

void test_control() {
    char dir_template[] = "/tmp/usb_return_testXXXXXX";
    const char* dir = mkdtemp(dir_template);
    expect(dir != nullptr, "temp dir");
    if (dir == nullptr) return;
    const std::string file = std::string(dir) + "/usb-return", status = std::string(dir) + "/usb-return.status";
    ReturnMap ring;
    Map seen = identity_map();
    UsbReturnControl control(ring, {file, status}, 16);

    control.poll();
    expect(control.state() == State::def && control.current().identity, "no file: default identity");
    std::string text = slurp(status);
    expect(text.rfind(kMark, 0) == 0, "status starts with the mark");
    expect(text.find("state default\n") != std::string::npos, "status says default");
    const std::uint64_t writes = control.status_writes();
    control.poll();
    expect(control.status_writes() == writes, "unchanged: status not rewritten");

    spit(file, "USB_RETURN v=1\nmap 1 0 - 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    control.poll();
    expect(control.state() == State::applied, "applied");
    expect(ring.take(seen) && seen.source[0] == 1 && seen.source[1] == 0 && seen.source[2] == -1 && !seen.identity, "map published");
    expect(slurp(status).find("map 1 0 - 3 4") != std::string::npos, "status names the map");

    spit(file, "USB_RETURN v=1\nmap 20 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    control.poll();
    expect(control.state() == State::clamped && control.clamped() == 1, "beyond the capture: clamped");
    expect(ring.take(seen) && seen.source[0] == -1, "clamped entry plays silence");
    expect(slurp(status).find("state clamped\n") != std::string::npos, "status says clamped");

    spit(file, "garbage\n");
    control.poll();
    expect(control.state() == State::invalid, "invalid");
    expect(!ring.take(seen) && seen.source[0] == -1, "invalid keeps the last good map");
    text = slurp(status);
    expect(text.find("state invalid\n") != std::string::npos && text.find("reason first line") != std::string::npos, "status says why");

    spit(file, "USB_RETURN v=1\nmap 15 14 13 12 11 10 9 8 7 6 5 4 3 2 1 0\n");
    control.poll();
    expect(control.state() == State::applied && ring.take(seen) && seen.source[0] == 15, "valid again");

    // The reader has not taken this one when the next arrives: published on a later poll.
    spit(file, kIdentity);
    control.poll();
    spit(file, "USB_RETURN v=1\nmap 3 3 3 3 3 3 3 3 3 3 3 3 3 3 3 3\n");
    control.poll();
    expect(control.pending(), "pending while the reader is behind");
    expect(ring.take(seen) && seen.identity, "reader takes the identity");
    control.poll();
    expect(!control.pending() && ring.take(seen) && seen.source[0] == 3, "then the pending map");

    std::remove(file.c_str());
    control.poll();
    expect(control.state() == State::def && ring.take(seen) && seen.identity, "file removed: identity again");

    // A 32-wide capture: nothing above 16 is clamped.
    ReturnMap ring32;
    UsbReturnControl wide(ring32, {file, ""}, 32);
    spit(file, "USB_RETURN v=1\nmap 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31\n");
    wide.poll();
    expect(wide.state() == State::applied && ring32.take(seen) && seen.source[15] == 31, "32 wide applied");

    std::remove(file.c_str());
    std::remove(status.c_str());
    rmdir(dir);
}

void test_gather() {
    constexpr std::size_t width = 32, frames = 3;
    std::vector<std::int32_t> in(width * frames), out(kOutputs * frames, 99);
    for (std::size_t f = 0; f < frames; ++f)
        for (std::size_t c = 0; c < width; ++c) in[f * width + c] = static_cast<std::int32_t>(f * 1000 + c);
    Map m = identity_map();
    m.source[0] = 31; m.source[1] = -1; m.source[2] = 16; m.identity = false;
    gather(in.data(), width, frames, m, out.data());
    expect(out[0] == 31 && out[1] == 0 && out[2] == 16 && out[3] == 3, "frame 0 gathered");
    expect(out[kOutputs * 2] == 2031 && out[kOutputs * 2 + 2] == 2016, "frame 2 gathered");
    // A map naming a channel beyond a 16-wide capture reads silence, never past the row.
    std::vector<std::int32_t> narrow(16 * frames, 7), out16(kOutputs * frames, 99);
    m.source[0] = 20;
    gather(narrow.data(), 16, frames, m, out16.data());
    expect(out16[0] == 0 && out16[3] == 7, "beyond the width is silence");
}

// --usb-channels 32: v=2 files, the missing-file identity over 32, v=1 at 32, the status's two
// added lines, and v=2 at 16 (USB 17-32 do not exist: dropped and counted).
std::string seq32(int first, int count) {
    std::string text;
    for (int i = 0; i < count; ++i) text += (i ? " " : "") + std::to_string(first + i);
    return text;
}

void test_v2_parse() {
    Parsed p = parse("USB_RETURN v=2\nmap " + seq32(0, 32) + "\n");
    expect(p.ok && p.entries == 32 && is_identity(p.source) && p.high[0] == 16 && p.high[15] == 31, "v2 identity parses");
    p = parse(kIdentity);
    expect(p.ok && p.entries == 16 && p.high == silent_high(), "v1 leaves USB 17-32 silent");
    p = parse("USB_RETURN v=2\nmap " + seq32(0, 16) + " - 5 5 5 5 5 5 5 5 5 5 5 5 5 5 31\n");
    expect(p.ok && p.high[0] == -1 && p.high[1] == 5 && p.high[15] == 31, "v2 dashes and duplicates");
    p = parse("USB_RETURN v=2\nmap " + seq32(0, 31) + "\n");
    expect(!p.ok && p.error == "map needs 32 entries", "v2 short refused");
    p = parse("USB_RETURN v=2\nmap " + seq32(0, 32) + " 0\n");
    expect(!p.ok && p.error == "map has more than 32 entries", "v2 long refused");
    expect(!parse("USB_RETURN v=2\nmap " + seq32(0, 31) + " 32\n").ok, "v2 32 refused");
    expect(!parse("USB_RETURN v=3\nmap " + seq32(0, 32) + "\n").ok, "v3 refused");
    expect(!parse("USB_RETURN v=1\nmap " + seq32(0, 32) + "\n").ok, "v1 with 32 entries refused");
}

void test_v2_control() {
    char dir_template[] = "/tmp/usb_return_test32XXXXXX";
    const char* dir = mkdtemp(dir_template);
    expect(dir != nullptr, "temp dir 32");
    if (dir == nullptr) return;
    const std::string file = std::string(dir) + "/usb-return", status = std::string(dir) + "/usb-return.status";
    Map seen = identity_map();

    // 32 USB channels, 32-wide capture, no file: identity over 32, passable in place.
    ReturnMap ring;
    UsbReturnControl control(ring, {file, status}, 32, 32);
    control.poll();
    expect(control.state() == State::def && control.clamped() == 0, "32: no file is default");
    expect(ring.take(seen) && seen.identity && seen.source[0] == 0 && seen.high[0] == 16 && seen.high[15] == 31,
           "32: identity over 32");
    std::string text = slurp(status);
    expect(text == std::string(kMark) + "\nstate default\nmap " + seq32(0, 16) +
                       "\ncapture 32\nclamped 0\nreason -\nusb 32\nhigh " + seq32(16, 16) + "\n",
           "32: status is the six lines, then usb and high");

    // A v1 file at 32: USB 17-32 silent, so not passable in place.
    spit(file, kIdentity);
    control.poll();
    expect(control.state() == State::applied && ring.take(seen) && !seen.identity && seen.high == silent_high(),
           "32: v1 file leaves USB 17-32 silent");
    expect(slurp(status).find("high - - - -") != std::string::npos, "32: status says so");

    // A v2 file at 32.
    spit(file, "USB_RETURN v=2\nmap " + seq32(16, 16) + " " + seq32(0, 16) + "\n");
    control.poll();
    expect(control.state() == State::applied && ring.take(seen) && seen.source[0] == 16 && seen.high[0] == 0 && !seen.identity,
           "32: v2 swapped halves");

    // A 16-wide capture under 32 USB channels: the high half's entries at or above 16 are clamped.
    ReturnMap ring_narrow;
    UsbReturnControl narrow(ring_narrow, {file, ""}, 16, 32);
    spit(file, "USB_RETURN v=2\nmap " + seq32(0, 32) + "\n");
    narrow.poll();
    expect(narrow.state() == State::clamped && narrow.clamped() == 16 && ring_narrow.take(seen) &&
               seen.high == silent_high() && seen.source[15] == 15,
           "32 over a 16-wide capture: high clamped");

    // 16 USB channels and a v2 file: USB 17-32 do not exist, dropped and counted; the status is the six lines.
    ReturnMap ring16;
    UsbReturnControl sixteen(ring16, {file, status}, 32);
    spit(file, "USB_RETURN v=2\nmap " + seq32(0, 16) + " 0 - - - - - - - - - - - - - - 3\n");
    sixteen.poll();
    expect(sixteen.state() == State::clamped && sixteen.clamped() == 2 && sixteen.current().identity &&
               sixteen.current().high == silent_high(),
           "16: v2 entries above 16 dropped");
    text = slurp(status);
    expect(text.find("usb 32") == std::string::npos && text.find("high") == std::string::npos, "16: no added lines");

    std::remove(file.c_str());
    std::remove(status.c_str());
    rmdir(dir);
}

void test_v2_gather() {
    constexpr std::size_t width = 32, frames = 2;
    std::vector<std::int32_t> in(width * frames), out(kMaxOutputs * frames, 99);
    for (std::size_t f = 0; f < frames; ++f)
        for (std::size_t c = 0; c < width; ++c) in[f * width + c] = static_cast<std::int32_t>(f * 1000 + c + 1);
    Map m = identity_map(32);
    m.source[0] = 31; m.high[0] = 0; m.high[1] = -1; m.identity = false;
    gather(in.data(), width, frames, m, 32, out.data());
    expect(out[0] == 32 && out[1] == 2 && out[16] == 1 && out[17] == 0 && out[31] == 32, "32-wide frame 0");
    expect(out[kMaxOutputs + 16] == 1001 && out[kMaxOutputs + 18] == 1019, "32-wide frame 1");
    // From a 16-wide capture, USB 17-32 naming receive 16+ read silence.
    std::vector<std::int32_t> narrow(16 * frames, 7), out32(kMaxOutputs * frames, 99);
    gather(narrow.data(), 16, frames, identity_map(32), 32, out32.data());
    expect(out32[15] == 7 && out32[16] == 0 && out32[31] == 0, "beyond a 16-wide capture is silence");
    // outputs 16 is the 16-wide gather.
    std::vector<std::int32_t> out16(kOutputs * frames, 99);
    gather(in.data(), width, frames, m, 16, out16.data());
    expect(out16[0] == 32 && out16[kOutputs] == 1032, "outputs 16 is the old gather");
}

}  // namespace

int main() {
    test_parse();
    test_clamp();
    test_ring();
    test_control();
    test_gather();
    test_v2_parse();
    test_v2_control();
    test_v2_gather();
    if (failures == 0) std::printf("usb_return_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
