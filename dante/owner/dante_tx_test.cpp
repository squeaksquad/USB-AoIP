// Mac-side test of dante_tx.hpp: parser validation (including duplicate target
// refusal), clamping to playback width, control file lifecycle & status,
// two-slot lock-free TxMap, and S32/float scatter.
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -o /tmp/dante_tx_test dante_tx_test.cpp && /tmp/dante_tx_test
#include "dante_tx.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using namespace usb16x16::owner::dante_tx;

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

const char* kIdentity = "DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n";

void test_parse() {
    Parsed p = parse(kIdentity);
    expect(p.ok && is_identity(p.dest), "identity parses");
    p = parse("# comment\n\nDANTE_TX v=1\r\nmap 16 17 - 3 4 5 6 7 8 9 10 11 12 13 31 0\n");
    expect(p.ok && p.dest[0] == 16 && p.dest[2] == -1 && p.dest[14] == 31 && p.dest[15] == 0,
           "comments, CRLF, dashes, high channels");
    expect(!is_identity(p.dest), "not identity");
    p = parse("DANTE_TX v=1\nmap - - - - - - - - - - - - - - - -");
    expect(p.ok, "multiple dashes allowed, no final newline");
    expect(!parse("").ok, "empty refused");
    expect(!parse("DANTE_TX v=2\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n").ok, "wrong version refused");
    expect(!parse("DANTE_TX v=1\n").ok, "no map refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2\n").ok, "short map refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n").ok, "long map refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 32\n").ok, "32 refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 -1\n").ok, "-1 refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 x\n").ok, "letters refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 100\n").ok, "three digits refused");
    p = parse("DANTE_TX v=1\nmap 0 0 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    expect(!p.ok && p.error == "duplicate map destination", "duplicate targets refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n").ok,
           "two maps refused");
    expect(!parse("DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\nother 1\n").ok, "unknown line refused");
    expect(!parse(std::string(kMaxFileBytes + 1, '#')).ok, "too large refused");
}

void test_clamp() {
    std::array<std::int8_t, kInputs> d = identity_map().dest;
    d[0] = 20; d[1] = 31; d[2] = 15;
    expect(clamp(d, 16) == 2 && d[0] == -1 && d[1] == -1 && d[2] == 15, "clamp to 16");
    d = identity_map().dest;
    d[0] = 20;
    expect(clamp(d, 32) == 0 && d[0] == 20, "nothing clamped at 32");
}

void test_ring() {
    TxMap ring;
    Map got = identity_map();
    expect(!ring.take(got), "nothing to take at first");
    Map a = identity_map();
    a.dest[0] = 5; a.dest[5] = 0; a.identity = false;
    expect(ring.publish(a), "first publish");
    Map b = a;
    b.dest[0] = 6; b.dest[6] = 0;
    expect(!ring.publish(b), "second publish waits for the reader");
    expect(ring.take(got) && got.dest[0] == 5 && !got.identity, "reader takes the first");
    expect(!ring.take(got), "nothing new");
    expect(ring.publish(b), "publish after take");
    expect(ring.take(got) && got.dest[0] == 6, "reader takes the second");

    TxMap shared;
    std::atomic<bool> done{false};
    std::atomic<int> torn{0};
    std::thread reader([&] {
        Map m = identity_map();
        while (!done.load(std::memory_order_acquire)) {
            if (shared.take(m)) {
                for (std::size_t i = 1; i < kInputs; ++i) if (m.dest[i] != m.dest[0]) torn.fetch_add(1);
            }
        }
    });
    int published = 0;
    for (int n = 0; published < 20000 && n < 50000000; ++n) {
        Map m;
        m.dest.fill(static_cast<std::int8_t>(published % 32));
        m.identity = false;
        if (shared.publish(m)) ++published;
    }
    done.store(true, std::memory_order_release);
    reader.join();
    expect(torn.load() == 0, "no torn map across threads");
    expect(published == 20000, "the writer made progress");
}

void test_control() {
    char dir_template[] = "/tmp/dante_tx_testXXXXXX";
    const char* dir = mkdtemp(dir_template);
    expect(dir != nullptr, "temp dir");
    if (dir == nullptr) return;
    const std::string file = std::string(dir) + "/dante-tx", status = std::string(dir) + "/dante-tx.status";
    TxMap ring;
    Map seen = identity_map();
    DanteTxControl control(ring, {file, status}, 16);

    control.poll();
    expect(control.state() == State::def && control.current().identity, "no file: default identity");
    std::string text = slurp(status);
    expect(text.rfind(kMark, 0) == 0, "status starts with the mark");
    expect(text.find("state default\n") != std::string::npos, "status says default");
    expect(text.find("playback 16\n") != std::string::npos, "status names playback width");
    const std::uint64_t writes = control.status_writes();
    control.poll();
    expect(control.status_writes() == writes, "unchanged: status not rewritten");

    spit(file, "DANTE_TX v=1\nmap 1 0 - 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    control.poll();
    expect(control.state() == State::applied, "applied");
    expect(ring.take(seen) && seen.dest[0] == 1 && seen.dest[1] == 0 && seen.dest[2] == -1 && !seen.identity, "map published");
    expect(slurp(status).find("map 1 0 - 3 4") != std::string::npos, "status names the map");

    spit(file, "DANTE_TX v=1\nmap 20 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    control.poll();
    expect(control.state() == State::clamped && control.clamped() == 1, "beyond playback: clamped");
    expect(ring.take(seen) && seen.dest[0] == -1, "clamped entry unassigned");
    expect(slurp(status).find("state clamped\n") != std::string::npos, "status says clamped");

    spit(file, "DANTE_TX v=1\nmap 0 0 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n");
    control.poll();
    expect(control.state() == State::invalid, "duplicate rejected");
    expect(!ring.take(seen) && seen.dest[0] == -1, "invalid keeps the last good map");
    text = slurp(status);
    expect(text.find("state invalid\n") != std::string::npos && text.find("reason duplicate") != std::string::npos,
           "status says why");

    spit(file, "DANTE_TX v=1\nmap 15 14 13 12 11 10 9 8 7 6 5 4 3 2 1 0\n");
    control.poll();
    expect(control.state() == State::applied && ring.take(seen) && seen.dest[0] == 15, "valid again");

    spit(file, kIdentity);
    control.poll();
    spit(file, "DANTE_TX v=1\nmap 15 1 2 3 4 5 6 7 8 9 10 11 12 13 14 0\n");
    control.poll();
    expect(control.pending(), "pending while the reader is behind");
    expect(ring.take(seen) && seen.identity, "reader takes the identity");
    control.poll();
    expect(!control.pending() && ring.take(seen) && seen.dest[0] == 15 && seen.dest[15] == 0, "then the pending map");

    std::remove(file.c_str());
    control.poll();
    expect(control.state() == State::def && ring.take(seen) && seen.identity, "file removed: identity again");

    TxMap ring32;
    DanteTxControl wide(ring32, {file, ""}, 32);
    spit(file, "DANTE_TX v=1\nmap 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31\n");
    wide.poll();
    expect(wide.state() == State::applied && ring32.take(seen) && seen.dest[0] == 16 && seen.dest[15] == 31,
           "32 wide applied");

    std::remove(file.c_str());
    std::remove(status.c_str());
    rmdir(dir);
}

void test_scatter() {
    constexpr std::size_t width = 32, frames = 3;
    std::vector<std::int32_t> in(kInputs * frames);
    std::vector<std::int32_t> out(width * frames, 99);
    std::vector<float> fin(kInputs * frames), fout(width * frames, 99.0F);
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::size_t c = 0; c < kInputs; ++c) {
            in[f * kInputs + c] = static_cast<std::int32_t>(f * 1000 + c + 1);
            fin[f * kInputs + c] = static_cast<float>(f * 1000 + c + 1);
        }
    }
    Map m = identity_map();
    m.dest[0] = 31; m.dest[1] = -1; m.dest[2] = 16; m.identity = false;
    scatter(in.data(), frames, width, m, out.data());
    expect(out[0] == 0 && out[1] == 0 && out[16] == 3 && out[31] == 1 && out[3] == 4, "frame 0 scattered");
    expect(out[width * 2 + 31] == 2001 && out[width * 2 + 16] == 2003 && out[width * 2] == 0, "frame 2 scattered");

    scatter_float(fin.data(), frames, width, m, fout.data());
    expect(fout[0] == 0.0F && fout[16] == 3.0F && fout[31] == 1.0F && fout[width * 2 + 31] == 2001.0F,
           "float scatter matches");

    // A destination beyond a 16-wide playback is skipped safely and remaining unmapped channels are zeroed.
    std::vector<std::int32_t> out16(16 * frames, 77);
    m.dest[0] = 20;
    scatter(in.data(), frames, 16, m, out16.data());
    expect(out16[0] == 0 && out16[1] == 0 && out16[3] == 4, "beyond playback width is zeroed");
}

}  // namespace

int main() {
    test_parse();
    test_clamp();
    test_ring();
    test_control();
    test_scatter();
    if (failures == 0) std::printf("dante_tx_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
