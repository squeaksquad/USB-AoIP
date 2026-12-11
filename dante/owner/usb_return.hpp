// The host's return channel selector (Milestone D2): which Dante receive
// channel each of the sixteen (or, with --usb-channels 32, thirty-two) USB
// capture channels ("To the computer") carries.
//
// The file root's applier writes (default /var/lib/usb16x16-apply/usb-return):
//
//   USB_RETURN v=1
//   map 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15
//
// Sixteen entries, USB channel 1 first: a 0-based Dante receive channel
// (0..31) or `-` for silence. Blank lines and lines starting with `#` are
// ignored; anything else makes the file invalid. A missing file is the
// identity (USB n carries Dante n), which is what the owner did before this
// existed. The file is untrusted input: an invalid one keeps the last good
// map, and an entry at or above the capture's width is played as silence
// (clamped) rather than read out of bounds.
//
// The control thread polls the file and publishes into a ReturnMap; the loop
// takes the newest map at the top of each wake (one acquire load when nothing
// changed). The status file (default /run/usb16x16-dante/usb-return.status)
// says what is in force; its first line is kMark, which is also how the
// applier and the web service tell an owner that knows the selector
// (USB_RETURN_LOADER_MARK) from one that does not.
//
// 32 USB channels (--usb-channels 32, a 32 x 32 gadget). The file may then be
//
//   USB_RETURN v=2
//   map 0 1 2 ... 31
//
// thirty-two entries, USB channel 1 first, the same rules. A v=1 file still
// reads as before and leaves USB 17-32 silent; a missing file is the identity
// over 32 (USB n carries Dante n, silence at or above the capture's width).
// Map::high holds USB 17-32. The status file keeps its six lines, `map` still
// USB 1-16, and adds two after them, so a reader that knows only 16 channels
// reads it as before:
//
//   usb 32
//   high <USB 17-32, sixteen entries>
//
// At --usb-channels 16 a v=2 file is read too, and its assigned entries for
// USB 17-32, which do not exist, are dropped and counted as clamped. At 16 the
// status file, the map and the loop are byte for byte what they were.
#pragma once

#include <sys/stat.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "atomic_file.hpp"

namespace usb16x16::owner::usb_return {

constexpr std::size_t kOutputs = 16;
constexpr std::size_t kMaxOutputs = 32;   // --usb-channels 32
constexpr int kMaxRx = 32;
constexpr std::size_t kMaxFileBytes = 4096;
// The capability marker. It is the status file's first line, so it is in the binary.
inline constexpr char kMark[] = "usb16x16 usb-return v1";
// The file's two headers. The second is how the applier can tell an owner that
// reads 32-entry files (it is in the binary) from one that does not.
inline constexpr char kHeaderV1[] = "USB_RETURN v=1";
inline constexpr char kHeaderV2[] = "USB_RETURN v=2";

inline std::array<std::int8_t, kOutputs> silent_high() noexcept {
    std::array<std::int8_t, kOutputs> high{};
    high.fill(-1);
    return high;
}

struct Map {
    // Per USB channel: the Dante receive channel (0-based) or -1 for silence.
    std::array<std::int8_t, kOutputs> source{};
    // USB channels 17-32, the same way; all -1 unless --usb-channels 32.
    std::array<std::int8_t, kOutputs> high = silent_high();
    // Every USB channel n carries receive channel n: the loop may pass a capture
    // as wide as the gadget through in place.
    bool identity{true};
};

// USB n carries receive channel n, over `outputs` (16 or 32) USB channels.
inline Map identity_map(std::size_t outputs = kOutputs) noexcept {
    Map m;
    for (std::size_t i = 0; i < kOutputs; ++i) m.source[i] = static_cast<std::int8_t>(i);
    if (outputs == kMaxOutputs) {
        for (std::size_t i = 0; i < kOutputs; ++i) m.high[i] = static_cast<std::int8_t>(kOutputs + i);
    }
    m.identity = true;
    return m;
}

inline bool is_identity(const std::array<std::int8_t, kOutputs>& source) noexcept {
    for (std::size_t i = 0; i < kOutputs; ++i) {
        if (source[i] != static_cast<std::int8_t>(i)) return false;
    }
    return true;
}

// Over `outputs` USB channels: at 16 the high half is not looked at.
inline bool is_identity(const std::array<std::int8_t, kOutputs>& source, const std::array<std::int8_t, kOutputs>& high,
                        std::size_t outputs) noexcept {
    if (!is_identity(source)) return false;
    if (outputs != kMaxOutputs) return true;
    for (std::size_t i = 0; i < kOutputs; ++i) {
        if (high[i] != static_cast<std::int8_t>(kOutputs + i)) return false;
    }
    return true;
}

struct Parsed {
    bool ok{false};
    std::array<std::int8_t, kOutputs> source{};
    // USB 17-32 from a v=2 file; all -1 from a v=1 file.
    std::array<std::int8_t, kOutputs> high = silent_high();
    // 16 (v=1) or 32 (v=2).
    std::size_t entries{0};
    std::string error;
};

// Parses the file's text. Indices are checked against kMaxRx only; the
// capture's width is applied by clamp().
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
            if (line == kHeaderV1) {
                out.entries = kOutputs;
            } else if (line == kHeaderV2) {
                out.entries = kMaxOutputs;
            } else {
                out.error = "first line is not USB_RETURN v=1";
                return out;
            }
            header = true;
        } else if (line.substr(0, 4) == "map " || line.substr(0, 4) == "map\t") {
            if (have_map) { out.error = "more than one map line"; return out; }
            have_map = true;
            std::string_view rest = line.substr(4);
            std::size_t count = 0;
            while (!rest.empty()) {
                while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
                if (rest.empty()) break;
                std::size_t len = 0;
                while (len < rest.size() && rest[len] != ' ' && rest[len] != '\t') ++len;
                const std::string_view token = rest.substr(0, len);
                rest.remove_prefix(len);
                if (count >= out.entries) {
                    out.error = out.entries == kOutputs ? "map has more than 16 entries" : "map has more than 32 entries";
                    return out;
                }
                std::int8_t& entry = count < kOutputs ? out.source[count] : out.high[count - kOutputs];
                if (token == "-") {
                    entry = -1;
                    ++count;
                    continue;
                }
                if (token.size() > 2) { out.error = "map entry out of range"; return out; }
                int value = 0;
                for (const char c : token) {
                    if (c < '0' || c > '9') { out.error = "map entry is not a channel or -"; return out; }
                    value = value * 10 + (c - '0');
                }
                if (value >= kMaxRx) { out.error = "map entry out of range"; return out; }
                entry = static_cast<std::int8_t>(value);
                ++count;
            }
            if (count != out.entries) {
                out.error = out.entries == kOutputs ? "map needs 16 entries" : "map needs 32 entries";
                return out;
            }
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

// Entries at or above `channels` become silence. Returns how many changed.
inline std::size_t clamp(std::array<std::int8_t, kOutputs>& source, std::size_t channels) noexcept {
    std::size_t changed = 0;
    for (auto& entry : source) {
        if (entry >= 0 && static_cast<std::size_t>(entry) >= channels) {
            entry = -1;
            ++changed;
        }
    }
    return changed;
}

inline std::string map_text(const std::array<std::int8_t, kOutputs>& source) {
    std::string text;
    for (std::size_t i = 0; i < kOutputs; ++i) {
        if (i != 0) text += ' ';
        text += source[i] < 0 ? std::string("-") : std::to_string(source[i]);
    }
    return text;
}

// One writer (the control thread), one reader (the loop). Two slots and a
// generation: the writer fills the slot the reader is not using and
// publishes it with a release store of the generation; it refills a slot only
// after the reader has said, with a release store of seen_, that it took the
// generation before, so a slot is never written while it is being copied.
class ReturnMap {
public:
    ReturnMap() noexcept { slots_[0] = slots_[1] = identity_map(); }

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
    std::string file{"/var/lib/usb16x16-apply/usb-return"};
    std::string status{"/run/usb16x16-dante/usb-return.status"};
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

class UsbReturnControl {
public:
    // `outputs`: the gadget's width, 16 or 32 (--usb-channels).
    UsbReturnControl(ReturnMap& out, Paths paths, std::size_t capture_channels, std::size_t outputs = kOutputs)
        : out_(out), paths_(std::move(paths)), channels_(capture_channels),
          outputs_(outputs == kMaxOutputs ? kMaxOutputs : kOutputs) {
        // The 16-wide identity, which is what ReturnMap starts with: at 32 the first poll publishes the change.
        current_ = identity_map();
        good_ = current_.source;
        good_high_ = current_.high;
    }

    // Reads the file, publishes a changed map, rewrites the status on any change.
    void poll() {
        std::string text;
        const int read = read_file(text);
        State state = State::none;
        std::string reason;
        std::array<std::int8_t, kOutputs> wanted = good_;
        std::array<std::int8_t, kOutputs> wanted_high = good_high_;
        std::size_t clamped = 0;
        if (read == ENOENT) {
            wanted = identity_map(outputs_).source;
            wanted_high = identity_map(outputs_).high;
            good_ = wanted;
            good_high_ = wanted_high;
            state = State::def;
        } else if (read != 0) {
            state = State::invalid;
            reason = "unreadable";
        } else if (have_text_ && text == last_text_ && last_state_ != State::invalid) {
            state = last_state_;
            wanted = current_.source;
            wanted_high = current_.high;
            clamped = last_clamped_;
            reason = last_reason_;
        } else {
            const Parsed parsed = parse(text);
            if (!parsed.ok) {
                state = State::invalid;
                reason = parsed.error;
            } else {
                good_ = parsed.source;
                good_high_ = parsed.high;
                wanted = parsed.source;
                wanted_high = parsed.high;
                clamped = clamp(wanted, channels_) + clamp_high(wanted_high);
                state = clamped ? State::clamped : State::applied;
            }
        }
        if (read == 0) { last_text_ = text; have_text_ = true; } else { have_text_ = false; }
        if (state == State::invalid) {
            // The last good map stays; clamp it again for what plays.
            wanted = current_.source;
            wanted_high = current_.high;
        }
        // At 32 the flag depends on the width as well as the entries (the constructor's map is 16-wide).
        const bool identity = is_identity(wanted, wanted_high, outputs_);
        if (wanted != current_.source || wanted_high != current_.high || identity != current_.identity || pending_) {
            Map next;
            next.source = wanted;
            next.high = wanted_high;
            next.identity = identity;
            current_ = next;
            pending_ = !out_.publish(current_);
            if (!pending_) ++published_;
        }
        if (state != last_state_ || reason != last_reason_ || clamped != last_clamped_ || current_.source != status_source_ ||
            current_.high != status_high_) {
            last_state_ = state;
            last_reason_ = reason;
            last_clamped_ = clamped;
            status_source_ = current_.source;
            status_high_ = current_.high;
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
    std::size_t outputs() const noexcept { return outputs_; }

    std::string status_text() const {
        std::string text = kMark;
        text += "\nstate ";
        text += state_name(last_state_);
        text += "\nmap ";
        text += map_text(current_.source);
        text += "\ncapture " + std::to_string(channels_);
        text += "\nclamped " + std::to_string(last_clamped_);
        text += "\nreason ";
        text += last_reason_.empty() ? std::string("-") : last_reason_;
        text += '\n';
        if (outputs_ == kMaxOutputs) {
            // After the six lines a 16-channel reader knows, which it skips.
            text += "usb 32\nhigh ";
            text += map_text(current_.high);
            text += '\n';
        }
        return text;
    }

private:
    // USB 17-32: entries at or above the capture's width become silence; at 16
    // USB channels every assigned entry is dropped (those channels do not exist).
    std::size_t clamp_high(std::array<std::int8_t, kOutputs>& high) const noexcept {
        if (outputs_ == kMaxOutputs) return clamp(high, channels_);
        std::size_t changed = 0;
        for (auto& entry : high) {
            if (entry >= 0) { entry = -1; ++changed; }
        }
        return changed;
    }

    // 0 on success, ENOENT for no file, another errno otherwise.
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

    ReturnMap& out_;
    Paths paths_;
    std::size_t channels_;
    std::size_t outputs_;
    Map current_;
    std::array<std::int8_t, kOutputs> good_{};
    std::array<std::int8_t, kOutputs> good_high_ = silent_high();
    std::array<std::int8_t, kOutputs> status_source_{};
    std::array<std::int8_t, kOutputs> status_high_ = silent_high();
    std::string last_text_;
    bool have_text_{false};
    State last_state_{State::none};
    std::string last_reason_;
    std::size_t last_clamped_{0};
    bool pending_{false};
    std::uint64_t published_{0};
    std::uint64_t status_writes_{0};
};

// The loop's gather: one row of 16 per frame from a capture `width` wide.
// `in` and `out` must not overlap.
inline void gather(const std::int32_t* in, std::size_t width, std::size_t frames, const Map& map,
                   std::int32_t* out) noexcept {
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::int32_t* row = in + frame * width;
        std::int32_t* dst = out + frame * kOutputs;
        for (std::size_t i = 0; i < kOutputs; ++i) {
            const int src = map.source[i];
            dst[i] = (src < 0 || static_cast<std::size_t>(src) >= width) ? 0 : row[src];
        }
    }
}

// The same for `outputs` (16 or 32) USB channels a row: 17-32 from Map::high.
inline void gather(const std::int32_t* in, std::size_t width, std::size_t frames, const Map& map, std::size_t outputs,
                   std::int32_t* out) noexcept {
    if (outputs != kMaxOutputs) {
        gather(in, width, frames, map, out);
        return;
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::int32_t* row = in + frame * width;
        std::int32_t* dst = out + frame * kMaxOutputs;
        for (std::size_t i = 0; i < kMaxOutputs; ++i) {
            const int src = i < kOutputs ? map.source[i] : map.high[i - kOutputs];
            dst[i] = (src < 0 || static_cast<std::size_t>(src) >= width) ? 0 : row[src];
        }
    }
}

}  // namespace usb16x16::owner::usb_return
