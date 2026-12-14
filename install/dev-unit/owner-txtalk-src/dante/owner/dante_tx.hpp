// Dante transmit channel map (Dante TX expansion): which Dante playback
// channel (0..31) each of the sixteen logical device outputs ("Dante outputs")
// is sent on, or `-` for unassigned/silence.
//
// The file root's applier writes (default /var/lib/usb16x16-apply/dante-tx):
//
//   DANTE_TX v=1
//   map 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15
//
// Sixteen entries, logical output 1 first: a 0-based Dante transmit channel
// (0..31), each used at most once, or `-` for silence. Blank lines and lines
// starting with `#` are ignored; anything else (including duplicate targets)
// makes the file invalid. A missing file is the identity (output n goes to
// Dante TX n), which is what the owner did before this existed. The file is
// untrusted input: an invalid one keeps the last good map, and an entry at or
// above the playback PCM's width is dropped (clamped) rather than written out
// of bounds.
//
// The control thread polls the file and publishes into a TxMap; the loop takes
// the newest map at the top of each wake (one acquire load when nothing
// changed). The status file (default /run/usb16x16-dante/dante-tx.status) says
// what is in force; its first line is kMark, which is also how the applier and
// the web service tell an owner that knows the Dante TX map from one that
// does not.
#pragma once

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "atomic_file.hpp"

namespace usb16x16::owner::dante_tx {

constexpr std::size_t kInputs = 16;
constexpr int kMaxTx = 32;
constexpr std::size_t kMaxFileBytes = 4096;
// The capability marker. It is the status file's first line, so it is in the binary.
inline constexpr char kMark[] = "usb16x16 dante-tx v1";

struct Map {
    // Per logical output: the Dante transmit channel (0-based) or -1 for silence.
    std::array<std::int8_t, kInputs> dest{};
    // Every entry n is n: the loop may pass a 16-wide playback through in place.
    bool identity{true};
};

inline Map identity_map() noexcept {
    Map m;
    for (std::size_t i = 0; i < kInputs; ++i) m.dest[i] = static_cast<std::int8_t>(i);
    m.identity = true;
    return m;
}

inline bool is_identity(const std::array<std::int8_t, kInputs>& dest) noexcept {
    for (std::size_t i = 0; i < kInputs; ++i) {
        if (dest[i] != static_cast<std::int8_t>(i)) return false;
    }
    return true;
}

struct Parsed {
    bool ok{false};
    std::array<std::int8_t, kInputs> dest{};
    std::string error;
};

// Parses the file's text. Indices are checked against kMaxTx and uniqueness;
// the playback PCM's width is applied by clamp().
inline Parsed parse(std::string_view text) {
    Parsed out;
    if (text.size() > kMaxFileBytes) { out.error = "file too large"; return out; }
    bool header = false, have_map = false;
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        if (line.empty() || line.front() == '#') {
            if (end == text.size()) break;
            continue;
        }
        if (!header) {
            if (line != "DANTE_TX v=1") { out.error = "first line is not DANTE_TX v=1"; return out; }
            header = true;
        } else if (line.substr(0, 4) == "map " || line.substr(0, 4) == "map\t") {
            if (have_map) { out.error = "more than one map line"; return out; }
            have_map = true;
            std::string_view rest = line.substr(4);
            std::size_t count = 0;
            std::array<bool, kMaxTx> seen{};
            while (!rest.empty()) {
                while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
                if (rest.empty()) break;
                std::size_t len = 0;
                while (len < rest.size() && rest[len] != ' ' && rest[len] != '\t') ++len;
                const std::string_view token = rest.substr(0, len);
                rest.remove_prefix(len);
                if (count >= kInputs) { out.error = "map has more than 16 entries"; return out; }
                if (token == "-") {
                    out.dest[count++] = -1;
                    continue;
                }
                if (token.size() > 2) { out.error = "map entry out of range"; return out; }
                int value = 0;
                for (const char c : token) {
                    if (c < '0' || c > '9') { out.error = "map entry is not a channel or -"; return out; }
                    value = value * 10 + (c - '0');
                }
                if (value >= kMaxTx) { out.error = "map entry out of range"; return out; }
                if (seen[static_cast<std::size_t>(value)]) { out.error = "duplicate map destination"; return out; }
                seen[static_cast<std::size_t>(value)] = true;
                out.dest[count++] = static_cast<std::int8_t>(value);
            }
            if (count != kInputs) { out.error = "map needs 16 entries"; return out; }
        } else {
            out.error = "unknown line";
            return out;
        }
        if (end == text.size()) break;
    }
    if (!header) { out.error = "empty file"; return out; }
    if (!have_map) { out.error = "no map line"; return out; }
    out.ok = true;
    return out;
}

// Entries at or above `channels` become unassigned (-1). Returns how many changed.
inline std::size_t clamp(std::array<std::int8_t, kInputs>& dest, std::size_t channels) noexcept {
    std::size_t changed = 0;
    for (auto& entry : dest) {
        if (entry >= 0 && static_cast<std::size_t>(entry) >= channels) {
            entry = -1;
            ++changed;
        }
    }
    return changed;
}

inline std::string map_text(const std::array<std::int8_t, kInputs>& dest) {
    std::string text;
    for (std::size_t i = 0; i < kInputs; ++i) {
        if (i != 0) text += ' ';
        text += dest[i] < 0 ? std::string("-") : std::to_string(dest[i]);
    }
    return text;
}

// One writer (the control thread), one reader (the loop). Two slots and a
// generation: identical lock-free exchange protocol as usb_return::ReturnMap.
class TxMap {
public:
    TxMap() noexcept { slots_[0] = slots_[1] = identity_map(); }

    // Writer. False when the reader has not taken the last map yet; try again later.
    bool publish(const Map& map) noexcept {
        const std::uint32_t generation = generation_.load(std::memory_order_relaxed);
        if (seen_.load(std::memory_order_acquire) != generation) return false;
        slots_[(generation + 1) & 1u] = map;
        generation_.store(generation + 1, std::memory_order_release);
        return true;
    }

    // Reader (the loop). Copies the newest map into `into` when there is one;
    // returns whether it did.
    bool take(Map& into) noexcept {
        const std::uint32_t generation = generation_.load(std::memory_order_acquire);
        if (generation == taken_) return false;
        into = slots_[generation & 1u];
        taken_ = generation;
        seen_.store(generation, std::memory_order_release);
        return true;
    }

    std::uint32_t generation() const noexcept { return generation_.load(std::memory_order_acquire); }

private:
    Map slots_[2];
    std::atomic<std::uint32_t> generation_{0};
    std::atomic<std::uint32_t> seen_{0};
    std::uint32_t taken_{0};   // reader only
};

struct Paths {
    std::string file{"/var/lib/usb16x16-apply/dante-tx"};
    std::string status{"/run/usb16x16-dante/dante-tx.status"};
};

// What is in force, as the status file says it.
enum class State { none, def, applied, clamped, invalid };

inline const char* state_name(State s) noexcept {
    switch (s) {
        case State::def: return "default";
        case State::applied: return "applied";
        case State::clamped: return "clamped";
        case State::invalid: return "invalid";
        default: return "none";
    }
}

class DanteTxControl {
public:
    DanteTxControl(TxMap& out, Paths paths, std::size_t playback_channels)
        : out_(out), paths_(std::move(paths)), channels_(playback_channels) {
        current_ = identity_map();
        good_ = current_.dest;
    }

    // Reads the file, publishes a changed map, rewrites the status on any change.
    void poll() {
        std::string text;
        const int read = read_file(text);
        State state = State::none;
        std::string reason;
        std::array<std::int8_t, kInputs> wanted = good_;
        std::size_t clamped = 0;
        if (read == ENOENT) {
            wanted = identity_map().dest;
            clamped = clamp(wanted, channels_);
            good_ = wanted;
            state = State::def;
        } else if (read != 0) {
            state = State::invalid;
            reason = "unreadable";
        } else if (have_text_ && text == last_text_ && last_state_ != State::invalid) {
            state = last_state_;
            wanted = current_.dest;
            clamped = last_clamped_;
            reason = last_reason_;
        } else {
            const Parsed parsed = parse(text);
            if (!parsed.ok) {
                state = State::invalid;
                reason = parsed.error;
            } else {
                good_ = parsed.dest;
                wanted = parsed.dest;
                clamped = clamp(wanted, channels_);
                state = clamped ? State::clamped : State::applied;
            }
        }
        if (read == 0) { last_text_ = text; have_text_ = true; } else { have_text_ = false; }
        if (state == State::invalid) {
            wanted = current_.dest;
        }
        if (wanted != current_.dest || pending_) {
            Map next;
            next.dest = wanted;
            next.identity = is_identity(wanted);
            current_ = next;
            pending_ = !out_.publish(current_);
            if (!pending_) ++published_;
        }
        if (state != last_state_ || reason != last_reason_ || clamped != last_clamped_ || current_.dest != status_dest_) {
            last_state_ = state;
            last_reason_ = reason;
            last_clamped_ = clamped;
            status_dest_ = current_.dest;
            write_status();
        }
    }

    State state() const noexcept { return last_state_; }
    const std::string& reason() const noexcept { return last_reason_; }
    const Map& current() const noexcept { return current_; }
    std::size_t clamped() const noexcept { return last_clamped_; }
    bool pending() const noexcept { return pending_; }
    std::uint64_t published() const noexcept { return published_; }
    std::uint64_t status_writes() const noexcept { return status_writes_; }
    const Paths& paths() const noexcept { return paths_; }

    std::string status_text() const {
        std::string text = kMark;
        text += "\nstate ";
        text += state_name(last_state_);
        text += "\nmap ";
        text += map_text(current_.dest);
        text += "\nplayback " + std::to_string(channels_);
        text += "\nclamped " + std::to_string(last_clamped_);
        text += "\nreason ";
        text += last_reason_.empty() ? std::string("-") : last_reason_;
        text += '\n';
        return text;
    }

private:
    int read_file(std::string& text) const {
        FILE* f = std::fopen(paths_.file.c_str(), "rb");
        if (f == nullptr) return errno == ENOENT ? ENOENT : (errno ? errno : EIO);
        char buffer[kMaxFileBytes + 1];
        const std::size_t n = std::fread(buffer, 1, sizeof buffer, f);
        const bool error = std::ferror(f) != 0;
        std::fclose(f);
        if (error) return EIO;
        if (n > kMaxFileBytes) return EFBIG;
        text.assign(buffer, n);
        return 0;
    }

    void write_status() {
        if (paths_.status.empty()) return;
        if (write_file_atomically(paths_.status, status_text())) ++status_writes_;
    }

    TxMap& out_;
    Paths paths_;
    std::size_t channels_;
    Map current_;
    std::array<std::int8_t, kInputs> good_{};
    std::array<std::int8_t, kInputs> status_dest_{};
    std::string last_text_;
    bool have_text_{false};
    State last_state_{State::none};
    std::string last_reason_;
    std::size_t last_clamped_{0};
    bool pending_{false};
    std::uint64_t published_{0};
    std::uint64_t status_writes_{0};
};

// The loop's scatter: one row of `width` (1..32) per frame from the 16
// logical device outputs. Unmapped destination slots are zeroed.
// `in` and `out` must not overlap.
inline void scatter(const std::int32_t* in, std::size_t frames, std::size_t width, const Map& map,
                    std::int32_t* out) noexcept {
    if (frames == 0 || width == 0) return;
    std::fill(out, out + frames * width, std::int32_t{0});
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::int32_t* row = in + frame * kInputs;
        std::int32_t* dst = out + frame * width;
        for (std::size_t i = 0; i < kInputs; ++i) {
            const int ch = map.dest[i];
            if (ch >= 0 && static_cast<std::size_t>(ch) < width) dst[ch] = row[i];
        }
    }
}

// Same scatter in float for pre-saturation `dante-playback` metering.
// `in` and `out` must not overlap.
inline void scatter_float(const float* in, std::size_t frames, std::size_t width, const Map& map,
                          float* out) noexcept {
    if (frames == 0 || width == 0) return;
    std::fill(out, out + frames * width, 0.0F);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const float* row = in + frame * kInputs;
        float* dst = out + frame * width;
        for (std::size_t i = 0; i < kInputs; ++i) {
            const int ch = map.dest[i];
            if (ch >= 0 && static_cast<std::size_t>(ch) < width) dst[ch] = row[i];
        }
    }
}

}  // namespace usb16x16::owner::dante_tx
