#include "usb16x16/bridge_core.hpp"

#include <sstream>

#include <cstring>
#include <type_traits>

namespace usb16x16 {

namespace {

// Load-time parsing only. Throws on anything it does not understand: a preset
// the bridge cannot read in full is a preset it must refuse, because half a
// pipeline is a routing error with the gain still applied.
class ArtifactReader {
public:
    explicit ArtifactReader(const std::string_view text) : stream_(std::string(text)) {}

    std::string word(const char* what) {
        std::string value;
        if (!(stream_ >> value)) {
            throw std::runtime_error(std::string("dsp artifact: expected ") + what);
        }
        return value;
    }

    void expect(const char* keyword) {
        const std::string value = word(keyword);
        if (value != keyword) {
            throw std::runtime_error(std::string("dsp artifact: expected '") + keyword +
                                     "', found '" + value + "'");
        }
    }

    std::string rest_of_line() {
        std::string line;
        std::getline(stream_, line);
        const auto first = line.find_first_not_of(" \t");
        return first == std::string::npos ? std::string{} : line.substr(first);
    }

    // The next line that is not blank, trimmed; false at the end of the text.
    // The monitor section is read line by line: its rows vary in length.
    bool line(std::string& text) {
        std::string raw;
        while (std::getline(stream_, raw)) {
            const auto first = raw.find_first_not_of(" \t\r");
            if (first == std::string::npos) continue;
            const auto last = raw.find_last_not_of(" \t\r");
            text = raw.substr(first, last - first + 1);
            return true;
        }
        return false;
    }

    std::size_t count(const char* what, const std::size_t limit) {
        const std::string value = word(what);
        try {
            const auto parsed = std::stoull(value);
            if (parsed > limit) {
                throw std::runtime_error(std::string("dsp artifact: ") + what + " " + value +
                                         " exceeds the limit " + std::to_string(limit));
            }
            return static_cast<std::size_t>(parsed);
        } catch (const std::invalid_argument&) {
            throw std::runtime_error(std::string("dsp artifact: ") + what +
                                     " is not a number: '" + value + "'");
        } catch (const std::out_of_range&) {
            throw std::runtime_error(std::string("dsp artifact: ") + what + " out of range");
        }
    }

    double real(const char* what) {
        const std::string value = word(what);
        try {
            const double parsed = std::stod(value);
            if (!std::isfinite(parsed)) {
                throw std::runtime_error(std::string("dsp artifact: ") + what +
                                         " is not finite: '" + value + "'");
            }
            return parsed;
        } catch (const std::invalid_argument&) {
            throw std::runtime_error(std::string("dsp artifact: ") + what +
                                     " is not a number: '" + value + "'");
        } catch (const std::out_of_range&) {
            throw std::runtime_error(std::string("dsp artifact: ") + what + " out of range");
        }
    }

private:
    std::istringstream stream_;
};

std::vector<std::string> split_words(const std::string& text) {
    std::istringstream stream(text);
    std::vector<std::string> words;
    for (std::string word; stream >> word;) words.push_back(word);
    return words;
}

std::string join_words(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& word : words) {
        if (!out.empty()) out += ' ';
        out += word;
    }
    return out;
}

// A whole decimal number no larger than `limit`, or false.
bool whole(const std::string& text, const std::size_t limit, std::size_t& value) {
    if (text.empty() || text.size() > 9 || text.find_first_not_of("0123456789") != std::string::npos) return false;
    const std::size_t parsed = static_cast<std::size_t>(std::stoul(text));
    if (parsed > limit) return false;
    value = parsed;
    return true;
}

bool set_id_ok(const std::string& id) {
    if (id.empty() || id.size() > 32 || id[0] < 'a' || id[0] > 'z') return false;
    return std::all_of(id.begin(), id.end(), [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}

bool fold_name_ok(const std::string& name) {
    if (name.empty() || name.size() > 16 || name == "full") return false;
    return std::all_of(name.begin(), name.end(), [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.';
    });
}

// The monitor section as read, before it is moved into the stage.
struct MonitorSection {
    MonitorTopology topology;
    std::vector<std::string> shape;
    std::vector<std::uint8_t> expand_view;
    struct Fold {
        std::size_t set{};
        std::vector<std::uint16_t> dest;
        std::vector<std::uint16_t> source;
        std::vector<double> gain;
    };
    std::vector<Fold> folds;
};

// Reads from just after the word `monitor` through the section's `end`.
// Strict, as the rest of the loader: every count, index and name is checked,
// and the error names the offending line.
struct StripsSection {
    std::vector<StripSpec> specs;
    std::vector<StripParams> params;
    std::vector<std::string> shape;
    std::size_t ext_total{0};
};

StripsSection read_strips_section(ArtifactReader& reader) {
    StripsSection out;
    std::string text;
    std::vector<std::string> words;
    // Literal prefix "dsp artifact: strips: " is also the binary capability
    // marker checked by usb16x16-web and usb16x16-apply (control.strips).
    const auto refuse = [&text](const std::string& why) -> std::runtime_error {
        return std::runtime_error("dsp artifact: strips: " + why + " in '" + text + "'");
    };
    const auto next = [&](const char* what) {
        if (!reader.line(text)) {
            throw std::runtime_error(std::string("dsp artifact: strips: unexpected end, expected ") + what);
        }
        words = split_words(text);
    };
    const auto shape = [&]() {
        std::string canonical;
        for (std::size_t i = 0; i < words.size(); ++i) {
            if (i != 0) canonical.push_back(' ');
            canonical += words[i];
        }
        out.shape.push_back(std::move(canonical));
    };
    const auto number = [&](const std::size_t at, const std::size_t limit, const char* what) {
        std::size_t value = 0;
        if (at >= words.size() || !whole(words[at], limit, value)) {
            throw refuse(std::string(what) + " must be a whole number no larger than " + std::to_string(limit));
        }
        return value;
    };
    const auto flag = [&](const std::size_t at, const char* what) {
        if (at >= words.size() || (words[at] != "0" && words[at] != "1")) {
            throw refuse(std::string(what) + " must be 0 or 1");
        }
        return words[at] == "1";
    };
    const auto real_val = [&](const std::size_t at, const char* what) {
        if (at >= words.size()) throw refuse(std::string("missing ") + what);
        double value = 0.0;
        std::size_t used = 0;
        if (words[at].find_first_not_of("+-0123456789.eE") == std::string::npos) {
            try {
                value = std::stod(words[at], &used);
            } catch (const std::exception&) {
                used = 0;
            }
        }
        if (used != words[at].size() || !std::isfinite(value)) {
            throw refuse(std::string(what) + " must be a finite number");
        }
        return value;
    };

    text = "strips " + reader.rest_of_line();
    words = split_words(text);
    if (words.size() != 2 || words[1] != "1") throw refuse("unsupported strips version");
    shape();

    next("count");
    if (words.size() != 2 || words[0] != "count") throw refuse("expected 'count N'");
    const std::size_t count = number(1, kMaxStrips, "strips count");
    if (count == 0) throw refuse("strips section must have at least one strip");
    shape();

    std::array<bool, kMaxDanteRx> printed_ch{};
    std::size_t ext_cursor = 0;

    for (std::size_t i = 0; i < count; ++i) {
        next("strip");
        if (words.size() != 4 || words[0] != "strip") throw refuse("expected 'strip SOURCE TAP WIDTH'");
        StripSpec sp;
        sp.source_id = words[1];
        if (!set_id_ok(sp.source_id)) throw refuse("strip source ID must match [a-z][a-z0-9-]{0,31}");
        if (std::any_of(out.specs.begin(), out.specs.end(),
                        [&](const StripSpec& prev) { return prev.source_id == sp.source_id; })) {
            throw refuse("duplicate strip source ID");
        }
        if (words[2] == "monitor") sp.tap = StripTap::monitor;
        else if (words[2] == "print") sp.tap = StripTap::print;
        else throw refuse("strip tap must be monitor or print");
        sp.width = number(3, kMaxStripChannels, "strip width");
        if (sp.width == 0) throw refuse("strip width must be at least 1");
        shape();

        next("ch");
        if (words.size() != sp.width + 1 || words[0] != "ch") {
            throw refuse("expected 'ch' followed by " + std::to_string(sp.width) + " channel indices");
        }
        const std::size_t max_ch = (sp.tap == StripTap::print) ? (kMaxDanteRx - 1) : (kUsbChannels + kMaxDanteRx - 1);
        std::array<bool, kUsbChannels + kMaxDanteRx> ch_seen{};
        for (std::size_t c = 0; c < sp.width; ++c) {
            const std::size_t ch = number(c + 1, max_ch, "strip channel");
            if (ch_seen[ch]) throw refuse("duplicate channel in strip");
            ch_seen[ch] = true;
            if (sp.tap == StripTap::print) {
                if (printed_ch[ch]) throw refuse("Dante channel printed by more than one strip");
                printed_ch[ch] = true;
            }
            sp.channels[c] = ch;
            if (sp.tap == StripTap::monitor) {
                sp.ext_out[c] = ext_cursor + c;
            }
        }
        if (sp.tap == StripTap::monitor) ext_cursor += sp.width;
        shape();

        StripParams pm;
        next("bypass");
        if (words.size() != 2 || words[0] != "bypass") throw refuse("expected 'bypass 0|1'");
        pm.bypass = flag(1, "bypass");

        next("gate");
        if (words.size() != 10 || words[0] != "gate") {
            throw refuse("expected 'gate EN MODE DET THR RATIO RNG ATK HLD REL'");
        }
        pm.gate.enabled = flag(1, "gate enabled");
        if (words[2] == "gate") pm.gate.mode = GateMode::gate;
        else if (words[2] == "expander") pm.gate.mode = GateMode::expander;
        else throw refuse("gate mode must be gate or expander");
        if (words[3] == "peak") pm.gate.detector = DetectorKind::peak;
        else if (words[3] == "rms") pm.gate.detector = DetectorKind::rms;
        else throw refuse("gate detector must be peak or rms");
        pm.gate.threshold_db = real_val(4, "gate threshold");
        pm.gate.ratio = real_val(5, "gate ratio");
        pm.gate.range_db = real_val(6, "gate range");
        pm.gate.attack_ms = real_val(7, "gate attack");
        pm.gate.hold_ms = real_val(8, "gate hold");
        pm.gate.release_ms = real_val(9, "gate release");

        next("eq");
        if (words.size() != 2 || words[0] != "eq") throw refuse("expected 'eq 0|1'");
        pm.eq.enabled = flag(1, "eq enabled");
        for (std::size_t b = 0; b < kStripEqBands; ++b) {
            next("an eq biquad row");
            if (words.size() != 5) throw refuse("expected 'B0 B1 B2 A1 A2'");
            pm.eq.bands[b] = {real_val(0, "b0"), real_val(1, "b1"), real_val(2, "b2"),
                              real_val(3, "a1"), real_val(4, "a2")};
        }

        next("comp");
        if (words.size() != 9 || words[0] != "comp") {
            throw refuse("expected 'comp EN DET THR RATIO KNEE ATK REL MKUP'");
        }
        pm.comp.enabled = flag(1, "comp enabled");
        if (words[2] == "peak") pm.comp.detector = DetectorKind::peak;
        else if (words[2] == "rms") pm.comp.detector = DetectorKind::rms;
        else throw refuse("comp detector must be peak or rms");
        pm.comp.threshold_db = real_val(3, "comp threshold");
        pm.comp.ratio = real_val(4, "comp ratio");
        pm.comp.knee_db = real_val(5, "comp knee");
        pm.comp.attack_ms = real_val(6, "comp attack");
        pm.comp.release_ms = real_val(7, "comp release");
        pm.comp.makeup_db = real_val(8, "comp makeup");

        try {
            StripBank::validate_params(pm, sp.source_id);
        } catch (const std::runtime_error& e) {
            throw std::runtime_error(std::string("dsp artifact: strips: ") + e.what());
        }

        out.specs.push_back(std::move(sp));
        out.params.push_back(pm);
    }

    out.ext_total = ext_cursor;
    return out;
}

MonitorSection read_monitor_section(ArtifactReader& reader, const std::size_t expand_rows,
                                    const StripsSection* const strips_sec = nullptr) {
    MonitorSection section;
    MonitorTopology& topology = section.topology;
    std::string text;
    std::vector<std::string> words;
    const auto refuse = [&text](const std::string& why) -> std::runtime_error {
        return std::runtime_error("dsp artifact: monitor: " + why + " in '" + text + "'");
    };
    const auto next = [&](const char* what) {
        if (!reader.line(text)) {
            throw std::runtime_error(std::string("dsp artifact: monitor: unexpected end, expected ") + what);
        }
        words = split_words(text);
    };
    const auto shape = [&]() { section.shape.push_back(join_words(words)); };
    const auto number = [&](const std::size_t at, const std::size_t limit, const char* what) {
        std::size_t value = 0;
        if (at >= words.size() || !whole(words[at], limit, value)) {
            throw refuse(std::string(what) + " must be a whole number no larger than " + std::to_string(limit));
        }
        return value;
    };
    const auto header = [&](const char* keyword, const std::size_t limit) {
        next(keyword);
        if (words.size() != 2 || words[0] != keyword) throw refuse(std::string("expected '") + keyword + " N'");
        const std::size_t value = number(1, limit, keyword);
        shape();
        return value;
    };

    text = "monitor " + reader.rest_of_line();
    words = split_words(text);
    if (words.size() != 2 || (words[1] != "1" && words[1] != "2")) throw refuse("unsupported monitor version");
    const bool v2 = words[1] == "2";
    topology.version = v2 ? 2U : 1U;
    shape();
    if (v2) {
        next("inputs");
        if (words.size() != 7 || words[0] != "inputs" || words[1] != "usb" || words[3] != "net" || words[5] != "ext") {
            throw refuse("expected 'inputs usb U net R ext E'");
        }
        topology.inputs_usb = number(2, kUsbChannels, "usb inputs");
        if (topology.inputs_usb != kUsbChannels) {
            throw refuse("the usb side has " + std::to_string(kUsbChannels) + " inputs");
        }
        topology.inputs_net = number(4, kMaxDanteRx, "net inputs");
        const std::size_t expected_ext = strips_sec != nullptr ? strips_sec->ext_total : 0;
        topology.inputs_ext = number(6, kMaxExtInputs, "ext inputs");
        if (topology.inputs_ext != expected_ext) {
            throw refuse("inputs ext " + std::to_string(topology.inputs_ext) +
                         " does not match monitor strips total " + std::to_string(expected_ext));
        }
        shape();
    }

    const std::size_t sets = header("sets", MonitorTopology::kMaxSets);
    if (sets == 0) throw refuse("a monitor section needs at least one set");
    for (std::size_t index = 0; index < sets; ++index) {
        next("set");
        if (words.size() != 3 || words[0] != "set") throw refuse("expected 'set ID KIND'");
        if (!set_id_ok(words[1])) throw refuse("set ID must match [a-z][a-z0-9-]{0,31}");
        if (topology.set_index(words[1]) != MonitorTopology::npos) throw refuse("duplicate set ID");
        MonitorTopology::Set set;
        set.id = words[1];
        if (words[2] == "speakers") set.kind = MonitorTopology::Kind::speakers;
        else if (words[2] == "headphones") set.kind = MonitorTopology::Kind::headphones;
        else throw refuse("set kind must be speakers or headphones");
        set.folds.emplace_back("full");
        topology.sets.push_back(std::move(set));
        shape();
    }
    const auto is_speakers = [&](const std::size_t set) {
        return topology.sets[set].kind == MonitorTopology::Kind::speakers;
    };

    const std::size_t outs = header("outs", kChannels);
    for (std::size_t row = 0; row < outs; ++row) {
        next("out");
        if (words.size() < 4 || words[0] != "out") throw refuse("expected 'out INDEX ROLE SET...'");
        MonitorTopology::Out out;
        out.index = number(1, kChannels - 1, "output index");
        if (!topology.outs.empty() && out.index <= topology.outs.back().index) {
            throw refuse("output indices must ascend");
        }
        if (words[2] == "speaker") out.role = MonitorTopology::Role::speaker;
        else if (words[2] == "sub") out.role = MonitorTopology::Role::sub;
        else throw refuse("output role must be speaker or sub");
        for (std::size_t at = 3; at < words.size(); ++at) {
            const std::size_t set = number(at, sets - 1, "set index");
            if (!out.sets.empty() && set <= out.sets.back()) throw refuse("an output's sets must ascend");
            out.sets.push_back(set);
        }
        if (out.role == MonitorTopology::Role::sub &&
            !std::all_of(out.sets.begin(), out.sets.end(), is_speakers)) {
            throw refuse("a sub belongs to speaker sets only");
        }
        if (out.sets.size() > 1 && out.role != MonitorTopology::Role::sub) {
            throw refuse("only a sub may belong to more than one set");
        }
        topology.outs.push_back(std::move(out));
        shape();
    }

    // Labels: zero or more, then expandsets (version 2: sources). Not shape.
    const char* const after_labels = v2 ? "label or sources" : "label or expandsets";
    next(after_labels);
    std::size_t last_label = 0;
    bool any_label = false;
    while (!words.empty() && words[0] == "label") {
        if (words.size() < 3) throw refuse("expected 'label INDEX TEXT'");
        const std::size_t index = number(1, kChannels - 1, "label index");
        if (any_label && index <= last_label) throw refuse("label indices must ascend");
        if (std::none_of(topology.outs.begin(), topology.outs.end(),
                         [index](const MonitorTopology::Out& out) { return out.index == index; })) {
            throw refuse("a label for an output in no set");
        }
        // The text is the rest of the line after the index, as written.
        std::size_t at = text.find_first_not_of(" \t", 5);
        at = text.find_first_of(" \t", at);
        at = text.find_first_not_of(" \t", at);
        const std::string label = text.substr(at);
        if (label.empty() || label.size() > MonitorTopology::kMaxLabel ||
            !std::all_of(label.begin(), label.end(), [](const char c) { return c >= ' ' && c <= '~'; })) {
            throw refuse("a label is 1 to 32 printable ASCII characters");
        }
        topology.labels[index] = label;
        last_label = index;
        any_label = true;
        next(after_labels);
    }

    if (v2) {
        // The sources, their labels and offers. Error text "dsp artifact:
        // sources: ..." (also what the web service looks for in a binary to
        // know its engine loads them).
        const auto refuse_source = [&text](const std::string& why) -> std::runtime_error {
            return std::runtime_error("dsp artifact: sources: " + why + " in '" + text + "'");
        };
        const auto source_number = [&](const std::size_t at, const std::size_t limit, const char* what) {
            std::size_t value = 0;
            if (at >= words.size() || !whole(words[at], limit, value)) {
                throw refuse_source(std::string(what) + " must be a whole number no larger than " + std::to_string(limit));
            }
            return value;
        };
        if (words.size() != 2 || words[0] != "sources") throw refuse_source("expected 'sources N'");
        const std::size_t count = source_number(1, kMaxSources, "sources");
        if (count == 0) throw refuse_source("a monitor section needs at least one source");
        shape();
        const std::size_t usb = topology.inputs_usb;
        const std::size_t net = topology.inputs_net;
        const std::size_t ext = topology.inputs_ext;
        const std::size_t ext_start = usb + net;
        const std::size_t total_in = ext_start + ext;
        for (std::size_t index = 0; index < count; ++index) {
            next("source");
            if (words.size() != 5 || words[0] != "source") throw refuse_source("expected 'source ID DOMAIN WIDTH ROWS'");
            if (!set_id_ok(words[1])) throw refuse_source("source ID must match [a-z][a-z0-9-]{0,31}");
            if (topology.source_index(words[1]) != MonitorTopology::npos) throw refuse_source("duplicate source ID");
            MonitorTopology::Source source;
            source.id = words[1];
            std::size_t low = 0;
            std::size_t size = 0;
            if (words[2] == "usb") {
                source.domain = MonitorTopology::Domain::usb;
                size = usb;
            } else if (words[2] == "net") {
                source.domain = MonitorTopology::Domain::net;
                low = usb;
                size = net;
            } else {
                throw refuse_source("source domain must be usb or net");
            }
            if (size == 0) throw refuse_source("a source on a side with no inputs");
            source.width = source_number(3, size, "source width");
            if (source.width == 0) throw refuse_source("a source has at least one channel");
            const std::size_t rows = source_number(4, kMaxSourceRows, "source rows");
            shape();
            const std::string domain = words[2];
            std::size_t allow_ext_lo = total_in;
            std::size_t allow_ext_hi = total_in;
            if (strips_sec != nullptr) {
                for (const auto& sp : strips_sec->specs) {
                    if (sp.source_id == source.id && sp.tap == StripTap::monitor) {
                        allow_ext_lo = ext_start + sp.ext_out[0];
                        allow_ext_hi = allow_ext_lo + sp.width;
                        break;
                    }
                }
            }
            std::vector<bool> seen(kProgrammeChannels * total_in, false);
            for (std::size_t row = 0; row < rows; ++row) {
                next("a source row");
                if (words.size() != 3) throw refuse_source("expected 'DEST IN GAIN'");
                MonitorTopology::SourceRow entry;
                entry.dest = source_number(0, kProgrammeChannels - 1, "source destination");
                entry.in = source_number(1, total_in - 1, "source input");
                const bool in_domain = entry.in >= low && entry.in < low + size;
                const bool in_ext = ext > 0 && entry.in >= allow_ext_lo && entry.in < allow_ext_hi;
                if (!in_domain && !in_ext) {
                    throw refuse_source("a " + domain + " source reads inputs " + std::to_string(low) + " to " +
                                        std::to_string(low + size - 1));
                }
                const std::size_t pair = entry.dest * total_in + entry.in;
                if (seen[pair]) throw refuse_source("a (DEST, IN) pair twice in one source");
                seen[pair] = true;
                double gain = 0.0;
                std::size_t used = 0;
                if (words[2].find_first_not_of("+-0123456789.eE") == std::string::npos) {
                    try {
                        gain = std::stod(words[2], &used);
                    } catch (const std::exception&) {
                        used = 0;
                    }
                }
                if (used != words[2].size() || !std::isfinite(gain)) throw refuse_source("source gain must be a finite number");
                entry.gain = gain;
                source.rows.push_back(entry);
                // The gain is a number, not shape: a source's level is a live edit.
                section.shape.push_back(words[0] + " " + words[1]);
            }
            topology.sources.push_back(std::move(source));
        }
        if (strips_sec != nullptr) {
            for (const auto& sp : strips_sec->specs) {
                const std::size_t sidx = topology.source_index(sp.source_id);
                if (sidx == MonitorTopology::npos) {
                    throw std::runtime_error("dsp artifact: strips: strip references unknown source '" + sp.source_id + "'");
                }
                const auto& src = topology.sources[sidx];
                if (src.width != sp.width) {
                    throw std::runtime_error("dsp artifact: strips: strip '" + sp.source_id + "' width mismatch");
                }
                if (sp.tap == StripTap::print) {
                    if (src.domain != MonitorTopology::Domain::net) {
                        throw std::runtime_error("dsp artifact: strips: print strip '" + sp.source_id + "' must target a net source");
                    }
                    for (std::size_t c = 0; c < sp.width; ++c) {
                        if (sp.channels[c] >= net) {
                            throw std::runtime_error("dsp artifact: strips: print strip '" + sp.source_id + "' channel beyond net");
                        }
                    }
                } else {
                    const std::size_t lo = (src.domain == MonitorTopology::Domain::usb) ? 0 : usb;
                    const std::size_t hi = (src.domain == MonitorTopology::Domain::usb) ? usb : (usb + net);
                    for (std::size_t c = 0; c < sp.width; ++c) {
                        if (sp.channels[c] < lo || sp.channels[c] >= hi) {
                            throw std::runtime_error("dsp artifact: strips: monitor strip '" + sp.source_id + "' channel outside source domain");
                        }
                    }
                }
            }
        }
        // Source labels: zero or more, in source order. Not shape.
        next("srclabel or offers");
        bool any_source_label = false;
        std::size_t last_source = 0;
        while (!words.empty() && words[0] == "srclabel") {
            if (words.size() < 3) throw refuse_source("expected 'srclabel ID TEXT'");
            const std::size_t index = topology.source_index(words[1]);
            if (index == MonitorTopology::npos) throw refuse_source("a srclabel for no source");
            if (any_source_label && index <= last_source) throw refuse_source("srclabel lines must follow source order");
            std::size_t at = text.find_first_not_of(" \t", 8);
            at = text.find_first_of(" \t", at);
            at = text.find_first_not_of(" \t", at);
            const std::string label = at == std::string::npos ? std::string{} : text.substr(at);
            if (label.empty() || label.size() > MonitorTopology::kMaxLabel ||
                !std::all_of(label.begin(), label.end(), [](const char c) { return c >= ' ' && c <= '~'; })) {
                throw refuse_source("a source label is 1 to 32 printable ASCII characters");
            }
            topology.sources[index].label = label;
            last_source = index;
            any_source_label = true;
            next("srclabel or offers");
        }
        if (words.size() != 2 || words[0] != "offers") throw refuse_source("expected 'offers N'");
        const std::size_t offers = source_number(1, sets * count, "offers");
        shape();
        for (std::size_t row = 0; row < offers; ++row) {
            next("an offers row");
            if (words.size() != 2) throw refuse_source("expected 'SET SOURCE'");
            MonitorTopology::Offer offer;
            offer.set_idx = source_number(0, sets - 1, "set index");
            offer.src_idx = source_number(1, count - 1, "source index");
            if (!topology.offers.empty()) {
                const MonitorTopology::Offer& last = topology.offers.back();
                if (offer.set_idx < last.set_idx || (offer.set_idx == last.set_idx && offer.src_idx <= last.src_idx)) {
                    throw refuse_source("offers must ascend");
                }
            }
            topology.offers.push_back(offer);
            shape();
        }
        next("expandsets");
    }

    if (words.size() != 2 || words[0] != "expandsets") throw refuse("expected 'expandsets N'");
    const std::size_t tagged = number(1, kChannels * DspStage::kMaxInternalChannels + 1, "expandsets");
    if (tagged != expand_rows) {
        throw refuse("expandsets must give one set per expand row (" + std::to_string(expand_rows) + ")");
    }
    shape();
    section.expand_view.reserve(tagged);
    for (std::size_t row = 0; row < tagged; ++row) {
        next("an expandsets row");
        if (words.size() != 1) throw refuse(v2 ? "expected a set index" : "expected a set index or '-'");
        // Version 2: every row names a set, headphones their own (whose view
        // is the inputs while it sits on full, which a headphones set always
        // does): no '-'.
        section.expand_view.push_back(
            words[0] == "-" && !v2 ? std::uint8_t{0} : static_cast<std::uint8_t>(number(0, sets - 1, "set index") + 1));
        shape();
    }

    const std::size_t folds = header("folds", MonitorTopology::kMaxFoldsPerSet * sets);
    for (std::size_t index = 0; index < folds; ++index) {
        next("fold");
        if (words.size() != 4 || words[0] != "fold") throw refuse("expected 'fold SET NAME ROWS'");
        MonitorSection::Fold fold;
        fold.set = number(1, sets - 1, "set index");
        if (!is_speakers(fold.set)) throw refuse("only a speakers set has fold-downs");
        if (!fold_name_ok(words[2])) throw refuse("fold name must match [a-z0-9.]{1,16} and not be 'full'");
        MonitorTopology::Set& set = topology.sets[fold.set];
        if (std::find(set.folds.begin(), set.folds.end(), words[2]) != set.folds.end()) {
            throw refuse("duplicate fold name in a set");
        }
        if (set.folds.size() > MonitorTopology::kMaxFoldsPerSet) throw refuse("more than 4 fold-downs in one set");
        set.folds.push_back(words[2]);
        const std::size_t rows = number(3, MonitorTopology::kMaxFoldRows, "fold rows");
        if (rows == 0) throw refuse("a fold-down has at least one row");
        shape();
        std::array<std::array<bool, kChannels>, kChannels> seen{};
        for (std::size_t row = 0; row < rows; ++row) {
            next("a fold row");
            if (words.size() != 3) throw refuse("expected 'DEST SRC GAIN'");
            const std::size_t dest = number(0, kChannels - 1, "fold destination");
            const std::size_t source = number(1, kChannels - 1, "fold source");
            if (seen[dest][source]) throw refuse("a (DEST, SRC) pair twice in one fold");
            seen[dest][source] = true;
            // Decimal only (no hex, inf or nan), as the JS reader takes it.
            double gain = 0.0;
            std::size_t used = 0;
            if (words[2].find_first_not_of("+-0123456789.eE") == std::string::npos) {
                try {
                    gain = std::stod(words[2], &used);
                } catch (const std::exception&) {
                    used = 0;
                }
            }
            if (used != words[2].size() || !std::isfinite(gain)) throw refuse("fold gain must be a finite number");
            fold.dest.push_back(static_cast<std::uint16_t>(dest));
            fold.source.push_back(static_cast<std::uint16_t>(source));
            fold.gain.push_back(gain);
            shape();
        }
        section.folds.push_back(std::move(fold));
    }
    next("end");
    if (words.size() != 1 || words[0] != "end") throw refuse("expected 'end'");
    // Nothing after it: the section is new, so this costs no old artifact.
    if (reader.line(text)) throw refuse("content after 'end'");
    return section;
}

}  // namespace

std::size_t MonitorTopology::set_index(const std::string_view id) const noexcept {
    for (std::size_t index = 0; index < sets.size(); ++index) {
        if (sets[index].id == id) return index;
    }
    return npos;
}

std::size_t MonitorTopology::fold_index(const std::size_t set, const std::string_view name) const noexcept {
    if (set >= sets.size()) return npos;
    const auto& folds = sets[set].folds;
    for (std::size_t index = 0; index < folds.size(); ++index) {
        if (folds[index] == name) return index;
    }
    return npos;
}

std::size_t MonitorTopology::source_index(const std::string_view id) const noexcept {
    for (std::size_t index = 0; index < sources.size(); ++index) {
        if (sources[index].id == id) return index;
    }
    return npos;
}

bool MonitorTopology::offered(const std::size_t set, const std::size_t source) const noexcept {
    return std::any_of(offers.begin(), offers.end(), [set, source](const Offer& offer) {
        return offer.set_idx == set && offer.src_idx == source;
    });
}

bool DspStage::has_net_sources() const noexcept {
    return std::any_of(monitor_.sources.begin(), monitor_.sources.end(), [](const MonitorTopology::Source& source) {
        return source.domain == MonitorTopology::Domain::net;
    });
}

DspStage::DspStage(DspStage&& other) noexcept
    : preset_(std::move(other.preset_)),
      shape_(std::move(other.shape_)),
      in_channels_(other.in_channels_),
      out_channels_(other.out_channels_),
      internal_channels_(other.internal_channels_),
      delay_samples_(other.delay_samples_),
      rate_(other.rate_),
      max_delay_(other.max_delay_),
      expand_(std::move(other.expand_)),
      assign_(std::move(other.assign_)),
      branches_(std::move(other.branches_)),
      states_(std::move(other.states_)),
      inputs_(std::move(other.inputs_)),
      outputs_(other.outputs_),
      sets_(std::move(other.sets_)),
      active_(other.active_.load(std::memory_order_relaxed)),
      published_(other.published_.load(std::memory_order_relaxed)),
      seen_(other.seen_.load(std::memory_order_relaxed)),
      taken_(other.taken_),
      last_seen_(other.last_seen_),
      delay_lines_(std::move(other.delay_lines_)),
      delay_write_(other.delay_write_),
      has_monitor_(other.has_monitor_),
      monitor_(std::move(other.monitor_)),
      monitor_shape_(std::move(other.monitor_shape_)),
      expand_view_(std::move(other.expand_view_)),
      fold_rows_(std::move(other.fold_rows_)),
      folds_(std::move(other.folds_)),
      fold_first_(other.fold_first_),
      fold_count_(other.fold_count_),
      monitor_sets_(other.monitor_sets_),
      fold_ramp_(other.fold_ramp_),
      fold_step_(other.fold_step_),
      fold_state_(other.fold_state_),
      views_(std::move(other.views_)),
      tile_(std::move(other.tile_)),
      source_count_(other.source_count_),
      source_rows_(std::move(other.source_rows_)),
      source_spans_(other.source_spans_),
      source_domain_(other.source_domain_),
      strip_specs_(std::move(other.strip_specs_)),
      strip_params_(std::move(other.strip_params_)),
      strips_shape_(std::move(other.strips_shape_)),
      monitor_strips_(std::move(other.monitor_strips_)),
      monitor_strip_gr_(other.monitor_strip_gr_),
      source_state_(other.source_state_),
      source_sets_(other.source_sets_),
      source_back_(other.source_back_),
      source_front_(other.source_front_),
      source_middle_(other.source_middle_.load(std::memory_order_relaxed)) {
    for (std::size_t set = 0; set < fold_request_.size(); ++set) {
        fold_request_[set].store(other.fold_request_[set].load(std::memory_order_relaxed), std::memory_order_relaxed);
    }
    other.internal_channels_ = 0;
    other.has_monitor_ = false;
    other.monitor_sets_ = 0;
    other.source_count_ = 0;
}

DspStage& DspStage::operator=(DspStage&& other) noexcept {
    if (this != &other) {
        preset_ = std::move(other.preset_);
        shape_ = std::move(other.shape_);
        in_channels_ = other.in_channels_;
        out_channels_ = other.out_channels_;
        internal_channels_ = other.internal_channels_;
        delay_samples_ = other.delay_samples_;
        rate_ = other.rate_;
        max_delay_ = other.max_delay_;
        expand_ = std::move(other.expand_);
        assign_ = std::move(other.assign_);
        branches_ = std::move(other.branches_);
        states_ = std::move(other.states_);
        inputs_ = std::move(other.inputs_);
        outputs_ = other.outputs_;
        sets_ = std::move(other.sets_);
        active_.store(other.active_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        published_.store(other.published_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        seen_.store(other.seen_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        taken_ = other.taken_;
        last_seen_ = other.last_seen_;
        delay_lines_ = std::move(other.delay_lines_);
        delay_write_ = other.delay_write_;
        has_monitor_ = other.has_monitor_;
        monitor_ = std::move(other.monitor_);
        monitor_shape_ = std::move(other.monitor_shape_);
        expand_view_ = std::move(other.expand_view_);
        fold_rows_ = std::move(other.fold_rows_);
        folds_ = std::move(other.folds_);
        fold_first_ = other.fold_first_;
        fold_count_ = other.fold_count_;
        monitor_sets_ = other.monitor_sets_;
        fold_ramp_ = other.fold_ramp_;
        fold_step_ = other.fold_step_;
        fold_state_ = other.fold_state_;
        views_ = std::move(other.views_);
        tile_ = std::move(other.tile_);
        source_count_ = other.source_count_;
        source_rows_ = std::move(other.source_rows_);
        source_spans_ = other.source_spans_;
        source_domain_ = other.source_domain_;
        strip_specs_ = std::move(other.strip_specs_);
        strip_params_ = std::move(other.strip_params_);
        strips_shape_ = std::move(other.strips_shape_);
        monitor_strips_ = std::move(other.monitor_strips_);
        monitor_strip_gr_ = other.monitor_strip_gr_;
        source_state_ = other.source_state_;
        source_sets_ = other.source_sets_;
        source_back_ = other.source_back_;
        source_front_ = other.source_front_;
        source_middle_.store(other.source_middle_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        for (std::size_t set = 0; set < fold_request_.size(); ++set) {
            fold_request_[set].store(other.fold_request_[set].load(std::memory_order_relaxed),
                                     std::memory_order_relaxed);
        }
        other.internal_channels_ = 0;
        other.has_monitor_ = false;
        other.monitor_sets_ = 0;
        other.source_count_ = 0;
    }
    return *this;
}

DspStage DspStage::load(const std::string_view text, const unsigned running_rate) {
    ArtifactReader reader(text);
    reader.expect("usb16x16-dsp");
    const std::size_t version = reader.count("version", 1);
    if (version != 1) {
        throw std::runtime_error("dsp artifact: unsupported version " + std::to_string(version));
    }
    DspStage stage;
    Coefficients& numbers = stage.sets_[0];
    reader.expect("preset");
    stage.preset_ = reader.rest_of_line();
    reader.expect("rate");
    const std::size_t rate = reader.count("rate", 768000);
    if (rate != running_rate) {
        throw std::runtime_error("dsp artifact: compiled for rate " + std::to_string(rate) +
                                 ", running at " + std::to_string(running_rate));
    }
    if (rate % 100 != 0 || rate == 0) {
        throw std::runtime_error("dsp artifact: rate " + std::to_string(rate) + " is not a whole number of hundreds");
    }
    stage.rate_ = static_cast<unsigned>(rate);
    stage.max_delay_ = max_delay_samples(stage.rate_);
    reader.expect("channels");
    const std::size_t channels = reader.count("channels", kChannels);
    if (channels != kChannels) {
        throw std::runtime_error("dsp artifact: " + std::to_string(channels) +
                                 " channels, the bridge carries " + std::to_string(kChannels));
    }
    reader.expect("internal");
    stage.internal_channels_ = reader.count("internal", kMaxInternalChannels);
    if (stage.internal_channels_ == 0) {
        throw std::runtime_error("dsp artifact: a pipeline with no internal channels routes nothing");
    }
    reader.expect("maxdelay");
    const std::size_t declared_delay = reader.count("maxdelay", stage.max_delay_);

    const auto read_mix = [&reader](std::vector<MixEntry>& into, std::vector<double>& gains,
                                    const char* what, const std::size_t destinations,
                                    const std::size_t sources) {
        reader.expect(what);
        const std::size_t rows = reader.count(what, destinations * sources + 1);
        into.reserve(rows);
        gains.reserve(rows);
        for (std::size_t row = 0; row < rows; ++row) {
            const std::size_t dest = reader.count("mix destination", destinations - 1);
            const std::size_t source = reader.count("mix source", sources - 1);
            const double gain = reader.real("mix gain");
            into.push_back({static_cast<std::uint16_t>(dest), static_cast<std::uint16_t>(source)});
            gains.push_back(gain);
        }
    };

    const auto read_sections = [&reader](std::vector<Section>& into, const std::size_t count) {
        for (std::size_t index = 0; index < count; ++index) {
            Section section;
            section.b0 = reader.real("b0");
            section.b1 = reader.real("b1");
            section.b2 = reader.real("b2");
            section.a1 = reader.real("a1");
            section.a2 = reader.real("a2");
            into.push_back(section);
        }
    };

    read_mix(stage.expand_, numbers.expand_gain, "expand", stage.internal_channels_, kChannels);

    reader.expect("branch");
    const std::size_t branch_rows = reader.count("branch", kMaxInternalChannels);
    stage.branches_.reserve(branch_rows);
    for (std::size_t row = 0; row < branch_rows; ++row) {
        const std::size_t channel = reader.count("branch channel", stage.internal_channels_ - 1);
        const std::size_t count = reader.count("branch sections", 64);
        Chain chain{static_cast<std::uint16_t>(channel),
                    static_cast<std::uint32_t>(numbers.sections.size()),
                    static_cast<std::uint32_t>(count)};
        read_sections(numbers.sections, count);
        stage.branches_.push_back(chain);
    }

    read_mix(stage.assign_, numbers.assign_gain, "assign", kChannels, stage.internal_channels_);

    numbers.output_gain.fill(1.0);
    numbers.output_delay.fill(0);
    reader.expect("output");
    const std::size_t output_rows = reader.count("output", kChannels);
    for (std::size_t row = 0; row < output_rows; ++row) {
        const std::size_t output = reader.count("output index", kChannels - 1);
        const std::size_t delay = reader.count("output delay", declared_delay);
        const double gain = reader.real("output gain");
        const std::size_t count = reader.count("output sections", 64);
        OutputSpec spec;
        spec.first = static_cast<std::uint32_t>(numbers.sections.size());
        spec.count = static_cast<std::uint32_t>(count);
        read_sections(numbers.sections, count);
        stage.outputs_[output] = spec;
        numbers.output_delay[output] = static_cast<std::uint32_t>(delay);
        numbers.output_gain[output] = gain;
        stage.delay_samples_ = std::max(stage.delay_samples_, delay);
    }
    std::string closing = reader.word("'end'");
    StripsSection strips_sec;
    bool have_strips = false;
    if (closing == "strips") {
        strips_sec = read_strips_section(reader);
        have_strips = true;
        closing = reader.word("'monitor'");
    }
    if (closing == "monitor") {
        MonitorSection section = read_monitor_section(reader, stage.expand_.size(), have_strips ? &strips_sec : nullptr);
        if (have_strips && section.topology.version != 2U) {
            throw std::runtime_error("dsp artifact: strips: strips section requires monitor 2");
        }
        stage.has_monitor_ = true;
        stage.monitor_ = std::move(section.topology);
        stage.monitor_shape_ = std::move(section.shape);
        stage.expand_view_ = std::move(section.expand_view);
        if (have_strips) {
            stage.strip_specs_ = std::move(strips_sec.specs);
            stage.strip_params_ = std::move(strips_sec.params);
            stage.strips_shape_ = std::move(strips_sec.shape);
            std::vector<StripSpec> mon_specs;
            std::vector<StripParams> mon_params;
            for (std::size_t i = 0; i < stage.strip_specs_.size(); ++i) {
                if (stage.strip_specs_[i].tap == StripTap::monitor) {
                    mon_specs.push_back(stage.strip_specs_[i]);
                    mon_params.push_back(stage.strip_params_[i]);
                }
            }
            if (!mon_specs.empty()) {
                stage.monitor_strips_.configure(std::move(mon_specs), mon_params, stage.rate_);
            }
        }
        stage.monitor_sets_ = stage.monitor_.sets.size();
        for (std::size_t set = 0; set < stage.monitor_sets_; ++set) {
            stage.fold_first_[set] = static_cast<std::uint32_t>(stage.folds_.size());
            for (const MonitorSection::Fold& fold : section.folds) {
                if (fold.set != set) continue;
                FoldSpan span{static_cast<std::uint32_t>(stage.fold_rows_.size()),
                              static_cast<std::uint32_t>(fold.dest.size())};
                for (std::size_t row = 0; row < fold.dest.size(); ++row) {
                    stage.fold_rows_.push_back({fold.dest[row], fold.source[row], fold.gain[row]});
                }
                stage.folds_.push_back(span);
            }
            stage.fold_count_[set] = static_cast<std::uint32_t>(stage.folds_.size()) - stage.fold_first_[set] + 1;
        }
        stage.fold_ramp_ = std::max<std::uint32_t>(monitor_ramp_frames_fast(stage.rate_), 1);
        stage.fold_step_ = 1.0 / static_cast<double>(stage.fold_ramp_);
        stage.views_.assign(stage.monitor_sets_ * kChannels, 0.0);
        if (stage.monitor_.version == 2) {
            stage.in_channels_ = stage.monitor_.inputs_usb + stage.monitor_.inputs_net + stage.monitor_.inputs_ext;
            stage.source_count_ = stage.monitor_.sources.size();
            for (std::size_t index = 0; index < stage.source_count_; ++index) {
                const MonitorTopology::Source& source = stage.monitor_.sources[index];
                stage.source_spans_[index] = {static_cast<std::uint32_t>(stage.source_rows_.size()),
                                              static_cast<std::uint32_t>(source.rows.size())};
                stage.source_domain_[index] = source.domain == MonitorTopology::Domain::net ? 1 : 0;
                for (const MonitorTopology::SourceRow& row : source.rows) {
                    stage.source_rows_.push_back({static_cast<std::uint16_t>(row.dest), static_cast<std::uint16_t>(row.in)});
                    numbers.source_gain.push_back(row.gain);
                }
            }
            const SourceGains initial = stage.default_source_gains();
            for (std::size_t set = 0; set < stage.monitor_sets_; ++set) {
                for (std::size_t source = 0; source < stage.source_count_; ++source) {
                    Ramp& pair = stage.source_state_.pair[set][source];
                    pair.gain = initial.gain[set][source];
                    pair.target = pair.gain;
                }
            }
        }
    } else if (have_strips) {
        throw std::runtime_error("dsp artifact: strips: strips section requires monitor 2");
    } else if (closing != "end") {
        throw std::runtime_error("dsp artifact: expected 'end', found '" + closing + "'");
    }

    stage.index_sections(numbers);
    stage.index_sources(numbers);
    // The second set is sized now, so a publish never allocates.
    stage.sets_[1] = numbers;
    stage.states_.assign(numbers.sections.size(), State{});
    stage.inputs_.assign(stage.branches_.size() + kChannels, State{});
    stage.delay_lines_.assign(kChannels * stage.max_delay_, 0.0);
    stage.delay_write_.fill(0);
    // Two rows more with sources: each side's fade over a tile.
    stage.tile_.assign((stage.in_channels_ + stage.internal_channels_ + kChannels + stage.monitor_sets_ * kChannels +
                        (stage.source_count_ > 0 ? 2 : 0)) * kTile,
                       0.0);
    stage.shape_ = shape_text(stage);
    return stage;
}

// The canonical shape: the artifact with every gain, delay and coefficient
// blanked. Must match `artifactShape` in bridge-artifact.mjs line for line.
std::string DspStage::shape_text(const DspStage& stage) {
    std::string out;
    out += "usb16x16-dsp-shape 1\n";
    out += "rate " + std::to_string(stage.rate_) + "\n";
    out += "channels " + std::to_string(kChannels) + "\n";
    out += "internal " + std::to_string(stage.internal_channels_) + "\n";
    out += "maxdelay " + std::to_string(stage.max_delay_) + "\n";
    out += "expand " + std::to_string(stage.expand_.size()) + "\n";
    for (const MixEntry& entry : stage.expand_) {
        out += std::to_string(entry.dest) + " " + std::to_string(entry.source) + "\n";
    }
    out += "branch " + std::to_string(stage.branches_.size()) + "\n";
    for (const Chain& chain : stage.branches_) {
        out += std::to_string(chain.channel) + " " + std::to_string(chain.count) + "\n";
    }
    out += "assign " + std::to_string(stage.assign_.size()) + "\n";
    for (const MixEntry& entry : stage.assign_) {
        out += std::to_string(entry.dest) + " " + std::to_string(entry.source) + "\n";
    }
    // The artifact lists outputs in its own order and may omit some; the
    // loader keeps only the per-output spec, so the shape lists all 16 in
    // index order. The emitter writes all 16 in index order too
    // (bridge-artifact.mjs), so the two agree on every artifact it writes.
    out += "output " + std::to_string(kChannels) + "\n";
    for (std::size_t output = 0; output < kChannels; ++output) {
        out += std::to_string(output) + " " + std::to_string(stage.outputs_[output].count) + "\n";
    }
    for (const std::string& line : stage.strips_shape_) {
        out += line + "\n";
    }
    // The monitor section, all of it but the labels, as the artifact wrote it
    // (fold gains included: they are shape). Absent, nothing: the shape of an
    // artifact without the section is what it always was.
    for (const std::string& line : stage.monitor_shape_) {
        out += line + "\n";
    }
    out += "end\n";
    return out;
}

std::string DspStage::shape_key() const {
    return sha256_hex(shape_);
}

bool DspStage::publish(const DspStage& other, std::string& reason) noexcept {
    if (!loaded()) {
        reason = "stage not loaded";
        return false;
    }
    if (!other.loaded()) {
        reason = "update not loaded";
        return false;
    }
    if (other.shape_ != shape_) {
        reason = "shape differs";
        return false;
    }
    const std::uint64_t published = published_.load(std::memory_order_relaxed);
    if (seen_.load(std::memory_order_acquire) != published) {
        reason = "previous update not yet taken";
        return false;
    }
    if (!monitor_strips_.empty()) {
        std::string strip_reason;
        if (!monitor_strips_.publish(other.monitor_strips_, strip_reason)) {
            reason = (strip_reason == "previous strip publish not yet taken")
                ? "previous update not yet taken"
                : strip_reason;
            return false;
        }
    }
    const unsigned active = active_.load(std::memory_order_relaxed);
    Coefficients& inactive = sets_[1 - active];
    const Coefficients& from = other.sets_[other.active_.load(std::memory_order_acquire)];
    // Same shape means same sizes: element copies into storage sized at load.
    std::copy(from.sections.begin(), from.sections.end(), inactive.sections.begin());
    std::copy(from.unity.begin(), from.unity.end(), inactive.unity.begin());
    std::copy(from.running.begin(), from.running.end(), inactive.running.begin());
    std::copy(from.run_first.begin(), from.run_first.end(), inactive.run_first.begin());
    std::copy(from.run_count.begin(), from.run_count.end(), inactive.run_count.begin());
    std::copy(from.expand_gain.begin(), from.expand_gain.end(), inactive.expand_gain.begin());
    std::copy(from.assign_gain.begin(), from.assign_gain.end(), inactive.assign_gain.begin());
    std::copy(from.source_gain.begin(), from.source_gain.end(), inactive.source_gain.begin());
    std::copy(from.source_unit.begin(), from.source_unit.end(), inactive.source_unit.begin());
    inactive.output_gain = from.output_gain;
    inactive.output_delay = from.output_delay;
    delay_samples_ = static_cast<std::size_t>(
        *std::max_element(from.output_delay.begin(), from.output_delay.end()));
    active_.store(1 - active, std::memory_order_release);
    published_.store(published + 1, std::memory_order_release);
    reason.clear();
    return true;
}

void DspStage::index_sections(Coefficients& c) const {
    c.unity.assign(c.sections.size(), 0);
    for (std::size_t index = 0; index < c.sections.size(); ++index) {
        const Section& s = c.sections[index];
        c.unity[index] = s.b0 == 1.0 && s.b1 == 0.0 && s.b2 == 0.0 && s.a1 == 0.0 && s.a2 == 0.0;
    }
    const std::size_t chains = branches_.size() + kChannels;
    c.running.assign(c.sections.size(), 0);
    c.run_first.assign(chains, 0);
    c.run_count.assign(chains, 0);
    std::uint32_t used = 0;
    const auto chain = [&](const std::size_t index, const std::uint32_t first, const std::uint32_t count) {
        c.run_first[index] = used;
        for (std::uint32_t section = first; section < first + count; ++section) {
            if (!c.unity[section]) c.running[used++] = section;
        }
        c.run_count[index] = used - c.run_first[index];
    };
    for (std::size_t row = 0; row < branches_.size(); ++row) chain(row, branches_[row].first, branches_[row].count);
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        chain(branches_.size() + channel, outputs_[channel].first, outputs_[channel].count);
    }
}

void DspStage::index_sources(Coefficients& c) const {
    c.source_unit.assign(source_count_, 0);
    for (std::size_t source = 0; source < source_count_; ++source) {
        const FoldSpan& span = source_spans_[source];
        // No (DEST, IN) pair comes twice in a source, so 16 rows with
        // dest == in are the 16 USB inputs, each once.
        bool unit = span.count == kChannels;
        for (std::uint32_t row = span.first; unit && row < span.first + span.count; ++row) {
            unit = source_rows_[row].dest == source_rows_[row].in && c.source_gain[row] == 1.0;
        }
        c.source_unit[source] = unit ? 1 : 0;
    }
}

void DspStage::adopt(const Coefficients& before, const Coefficients& now) noexcept {
    const auto chain = [&](const std::uint32_t first, const std::uint32_t count, const std::size_t input) {
        // The newest section `before` ran; null means the chain's input.
        const State* upstream = nullptr;
        for (std::uint32_t index = first; index < first + count; ++index) {
            if (before.unity[index] && !now.unity[index]) {
                // Under `before` this section's input was upstream's output (or the
                // chain's input), and as y = x its output was the same signal.
                const double h1 = upstream != nullptr ? upstream->y1 : inputs_[input].x1;
                const double h2 = upstream != nullptr ? upstream->y2 : inputs_[input].x2;
                states_[index] = State{h1, h2, h1, h2};
            }
            if (!before.unity[index]) upstream = &states_[index];
        }
    };
    for (std::size_t row = 0; row < branches_.size(); ++row) {
        chain(branches_[row].first, branches_[row].count, row);
    }
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        chain(outputs_[channel].first, outputs_[channel].count, branches_.size() + channel);
    }
}

void DspStage::reset() noexcept {
    for (auto& state : states_) {
        state = State{};
    }
    for (auto& history : inputs_) {
        history = State{};
    }
    std::fill(delay_lines_.begin(), delay_lines_.end(), 0.0);
    delay_write_.fill(0);
    if (!monitor_strips_.empty()) {
        monitor_strips_.reset();
    }
    monitor_strip_gr_.fill(StripGr{});
}

namespace {

// One Direct Form I section over `frames` samples in place, the form the
// emitted coefficients are written for. Coefficients and history live in
// locals for the whole run; the expression per sample is the frame-by-frame
// form's, term for term, so the result is the same to the bit.
inline void run_section(const DspStage::Section& section, double& sx1, double& sx2, double& sy1,
                        double& sy2, double* const samples, const std::size_t frames) noexcept {
    const double b0 = section.b0;
    const double b1 = section.b1;
    const double b2 = section.b2;
    const double a1 = section.a1;
    const double a2 = section.a2;
    double x1 = sx1;
    double x2 = sx2;
    double y1 = sy1;
    double y2 = sy2;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const double input = samples[frame];
        const double output = b0 * input + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = input;
        y2 = y1;
        y1 = output;
        samples[frame] = output;
    }
    sx1 = x1;
    sx2 = x2;
    sy1 = y1;
    sy2 = y2;
}

}  // namespace

void DspStage::run_chain(const Coefficients& c, const std::uint32_t first, const std::uint32_t count,
                         const std::size_t chain, double* const samples, const std::size_t frames) noexcept {
    // The chain's last two inputs, as they stand after the tile.
    State& history = inputs_[chain];
    if (frames >= 2) {
        history.x2 = samples[frames - 2];
        history.x1 = samples[frames - 1];
    } else {
        history.x2 = history.x1;
        history.x1 = samples[0];
    }
    const std::uint32_t running = c.run_count[chain];
    if (running == 0) return;
    // Section-major over the tile: section k's output at each frame is section
    // k + 1's input at that frame, exactly as when every section ran per frame.
    const auto step = [&](const std::uint32_t index) {
        State& state = states_[index];
        run_section(c.sections[index], state.x1, state.x2, state.y1, state.y2, samples, frames);
    };
    if (running == count) {
        for (std::uint32_t index = first; index < first + count; ++index) step(index);
        return;
    }
    // Unity sections are left out: y = x, and their history is upstream's (adopt).
    const std::uint32_t* const list = c.running.data() + c.run_first[chain];
    for (std::uint32_t index = 0; index < running; ++index) step(list[index]);
}

void DspStage::flush_denormals() noexcept {
    // Once per block, not per sample. A decaying IIR in double precision takes
    // a very long time to reach the denormal range, but a silent input holds it
    // there once it arrives, and on hardware that traps denormals the cost is
    // paid on every sample from then on. Cheap insurance at this rate.
    constexpr double floor = 1e-100;
    for (auto& state : states_) {
        if (std::abs(state.x1) < floor) state.x1 = 0.0;
        if (std::abs(state.x2) < floor) state.x2 = 0.0;
        if (std::abs(state.y1) < floor) state.y1 = 0.0;
        if (std::abs(state.y2) < floor) state.y2 = 0.0;
    }
}

bool DspStage::set_fold(const std::size_t set, const std::size_t fold) noexcept {
    if (!has_monitor_ || set >= monitor_sets_ || fold >= fold_count_[set]) return false;
    fold_request_[set].store(static_cast<std::uint32_t>(fold), std::memory_order_relaxed);
    return true;
}

std::size_t DspStage::fold(const std::size_t set) const noexcept {
    return set < monitor_sets_ ? fold_state_[set].current : 0;
}

bool DspStage::fold_crossfading(const std::size_t set) const noexcept {
    return set < monitor_sets_ && fold_state_[set].remaining > 0;
}

void DspStage::snap_folds() noexcept {
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        FoldState& state = fold_state_[set];
        const std::uint32_t wanted = fold_request_[set].load(std::memory_order_relaxed);
        state.current = wanted;
        state.to = wanted;
        state.remaining = 0;
        state.a = 0.0;
    }
}

void DspStage::apply_fold(const std::size_t set, const std::uint32_t fold, const double* const in,
                          double* const into) const noexcept {
    if (fold == 0) {
        std::copy(in, in + kChannels, into);
        return;
    }
    std::fill(into, into + kChannels, 0.0);
    const FoldSpan& span = folds_[fold_first_[set] + fold - 1];
    for (std::uint32_t row = span.first; row < span.first + span.count; ++row) {
        const FoldRow& r = fold_rows_[row];
        into[r.dest] += r.gain * in[r.source];
    }
}

const double* DspStage::fold_view(const std::size_t set, const double* const in) noexcept {
    FoldState& state = fold_state_[set];
    double* const view = views_.data() + set * kChannels;
    if (state.remaining == 0) {
        if (state.current == 0) return in;
        apply_fold(set, state.current, in, view);
        return view;
    }
    std::array<double, kChannels> from{};
    std::array<double, kChannels> to{};
    apply_fold(set, state.current, in, from.data());
    apply_fold(set, state.to, in, to.data());
    state.a += fold_step_;
    if (--state.remaining == 0) {
        state.a = 1.0;
        state.current = state.to;
    }
    const double a = state.a;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        view[channel] = (1.0 - a) * from[channel] + a * to[channel];
    }
    return view;
}

const double* DspStage::fold_tile(const std::size_t set, const double* const programme, double* const own,
                                  const std::size_t frames) noexcept {
    FoldState& state = fold_state_[set];
    if (state.remaining == 0 && state.current == 0) return programme;
    if (programme == nullptr) {
        // Silence folds to silence; a crossfade still runs its course.
        for (std::size_t frame = 0; frame < frames && state.remaining > 0; ++frame) {
            state.a += fold_step_;
            if (--state.remaining == 0) {
                state.a = 1.0;
                state.current = state.to;
            }
        }
        return nullptr;
    }
    // The views advance a crossfade sample by sample, so this stays frame by
    // frame. `own` may be `programme`: each frame is read whole before it is
    // written.
    std::array<double, kChannels> frame_in{};
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            frame_in[channel] = programme[channel * kTile + frame];
        }
        const double* const view = fold_view(set, frame_in.data());
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            own[channel * kTile + frame] = view[channel];
        }
    }
    return own;
}

// ------------------------------------------------------------- source mix

SourceGains DspStage::default_source_gains() const noexcept {
    SourceGains gains;
    gains.ramp_frames = 1;
    if (source_count_ == 0 || source_domain_[0] != 0) return gains;
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        if (monitor_.offered(set, 0)) gains.gain[set][0] = 1.0;
    }
    return gains;
}

bool DspStage::source_gains_ok(const SourceGains& targets) const noexcept {
    if (source_count_ == 0) return false;
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        for (std::size_t source = 0; source < source_count_; ++source) {
            const double g = targets.gain[set][source];
            // Written so that NaN fails too: every comparison with it is false.
            if (!(g >= 0.0 && g <= kMaxSourceGain)) return false;
        }
    }
    return true;
}

bool DspStage::set_source_gains(const SourceGains& targets) noexcept {
    if (!source_gains_ok(targets)) return false;
    source_sets_[source_back_] = targets;
    // The filled set becomes the middle one, marked; what was there (taken
    // already, or an older request never taken) is the control thread's now.
    source_back_ = source_middle_.exchange(source_back_ | kSourceDirty, std::memory_order_acq_rel) & 3U;
    return true;
}

void DspStage::take_source_gains() noexcept {
    if ((source_middle_.load(std::memory_order_relaxed) & kSourceDirty) == 0) return;
    source_front_ = source_middle_.exchange(source_front_, std::memory_order_acq_rel) & 3U;
    const SourceGains& targets = source_sets_[source_front_];
    const std::uint32_t frames = static_cast<std::uint32_t>(
        std::clamp<std::size_t>(targets.ramp_frames, 1, std::numeric_limits<std::uint32_t>::max()));
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        for (std::size_t source = 0; source < source_count_; ++source) {
            Ramp& pair = source_state_.pair[set][source];
            const double t = targets.gain[set][source];
            if (t == pair.target) continue;
            pair.target = t;
            if (pair.gain == t) {
                pair.remaining = 0;
                continue;
            }
            pair.step = (t - pair.gain) / static_cast<double>(frames);
            pair.remaining = frames;
        }
    }
}

bool DspStage::snap_source_gains(const SourceGains& targets) noexcept {
    if (!source_gains_ok(targets)) return false;
    // A request not yet taken is older than this one: drop it.
    if ((source_middle_.load(std::memory_order_relaxed) & kSourceDirty) != 0) {
        source_front_ = source_middle_.exchange(source_front_, std::memory_order_acq_rel) & 3U;
    }
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        for (std::size_t source = 0; source < source_count_; ++source) {
            Ramp& pair = source_state_.pair[set][source];
            pair.gain = targets.gain[set][source];
            pair.target = pair.gain;
            pair.remaining = 0;
        }
    }
    return true;
}

void DspStage::fade_in_domain(const SourceDomain domain, const std::size_t ramp_frames) noexcept {
    Ramp& fade = source_state_.fade[domain == SourceDomain::net ? 1 : 0];
    const std::uint32_t frames = static_cast<std::uint32_t>(
        std::clamp<std::size_t>(ramp_frames, 1, std::numeric_limits<std::uint32_t>::max()));
    fade.gain = 0.0;
    fade.target = 1.0;
    fade.step = 1.0 / static_cast<double>(frames);
    fade.remaining = frames;
}

double DspStage::source_gain(const std::size_t set, const std::size_t source) const noexcept {
    return set < monitor_sets_ && source < source_count_ ? source_state_.pair[set][source].gain : 0.0;
}

double DspStage::source_gain_target(const std::size_t set, const std::size_t source) const noexcept {
    return set < monitor_sets_ && source < source_count_ ? source_state_.pair[set][source].target : 0.0;
}

bool DspStage::source_gains_ramping(const std::size_t set) const noexcept {
    if (set >= monitor_sets_) return false;
    for (std::size_t source = 0; source < source_count_; ++source) {
        if (source_state_.pair[set][source].remaining > 0) return true;
    }
    return false;
}

double DspStage::domain_fade(const SourceDomain domain) const noexcept {
    return source_state_.fade[domain == SourceDomain::net ? 1 : 0].gain;
}

const double* DspStage::mix_sources(const Coefficients& c, const std::size_t set, const double* const in,
                                    double* const own, const std::size_t frames,
                                    const double* const* const fades) noexcept {
    Ramp* const pairs = source_state_.pair[set];
    bool ramping = false;
    std::size_t playing = 0;
    std::size_t only = 0;
    for (std::size_t source = 0; source < source_count_; ++source) {
        if (pairs[source].remaining > 0) {
            ramping = true;
        } else if (pairs[source].gain != 0.0) {
            ++playing;
            only = source;
        }
    }
    if (!ramping) {
        if (playing == 0) return nullptr;
        if (playing == 1 && pairs[only].gain == 1.0 && c.source_unit[only] != 0 && fades[0] == nullptr &&
            source_state_.fade[0].gain == 1.0) {
            return in;
        }
    }
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        std::fill(own + channel * kTile, own + channel * kTile + frames, 0.0);
    }
    for (std::size_t source = 0; source < source_count_; ++source) {
        Ramp& pair = pairs[source];
        const std::size_t domain = source_domain_[source];
        const double* const fade = fades[domain];
        const FoldSpan& span = source_spans_[source];
        if (pair.remaining == 0 && fade == nullptr) {
            // At rest: one factor for the tile.
            const double factor = pair.gain * source_state_.fade[domain].gain;
            if (pair.gain == 0.0) continue;
            for (std::uint32_t row = span.first; row < span.first + span.count; ++row) {
                const double weight = factor * c.source_gain[row];
                const double* const from = in + source_rows_[row].in * kTile;
                double* const into = own + source_rows_[row].dest * kTile;
                for (std::size_t frame = 0; frame < frames; ++frame) into[frame] += weight * from[frame];
            }
            continue;
        }
        // Moving: the pair's gain times its side's fade, sample by sample. A
        // local, so the compiler knows the rows below do not write it.
        std::array<double, kTile> scale{};
        const double rest = source_state_.fade[domain].gain;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            if (pair.remaining > 0) {
                pair.gain += pair.step;
                if (--pair.remaining == 0) pair.gain = pair.target;
            }
            scale[frame] = pair.gain * (fade != nullptr ? fade[frame] : rest);
        }
        for (std::uint32_t row = span.first; row < span.first + span.count; ++row) {
            const double gain = c.source_gain[row];
            const double* const from = in + source_rows_[row].in * kTile;
            double* const into = own + source_rows_[row].dest * kTile;
            for (std::size_t frame = 0; frame < frames; ++frame) into[frame] += (scale[frame] * gain) * from[frame];
        }
    }
    return own;
}

void DspStage::process(float* const interleaved, const std::size_t frames) noexcept {
    if (internal_channels_ == 0) {
        return;
    }
    run(interleaved, kChannels, interleaved, frames);
}

void DspStage::process(const float* const in, const std::size_t in_channels, float* const out,
                       const std::size_t frames) noexcept {
    if (internal_channels_ == 0) {
        // Direct mode is the absence of the stage: the first 16 channels, as they are.
        if (in_channels == kChannels && in == out) return;
        const std::size_t given = std::min(in_channels, kChannels);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                out[frame * kChannels + channel] = channel < given ? in[frame * in_channels + channel] : 0.0F;
            }
        }
        return;
    }
    run(in, in_channels, out, frames);
}

void DspStage::run(const float* const input, const std::size_t in_channels, float* const output,
                   const std::size_t frames) noexcept {
    // Fold requests, once per block: a set that is not crossfading and is
    // asked for another fold starts one here.
    for (std::size_t set = 0; set < monitor_sets_; ++set) {
        FoldState& state = fold_state_[set];
        if (state.remaining == 0) {
            const std::uint32_t wanted = fold_request_[set].load(std::memory_order_relaxed);
            if (wanted != state.current) {
                state.to = wanted;
                state.remaining = fold_ramp_;
                state.a = 0.0;
            }
        }
    }
    // The source gains the control thread asked for, the same way.
    if (source_count_ > 0) take_source_gains();
    // Bank A monitor-tap strips take any newly published live strip parameters
    // before the frames == 0 short-circuit so idle takes still advance generation.
    if (!monitor_strips_.empty()) monitor_strips_.take_params();
    // Read `published_` (acquire) before `active_` (acquire) matching the
    // publisher's `active_` then `published_` release order, so observing a
    // new generation guarantees `active_` and `sets_[active]` are visible, and
    // `seen_` is never advanced ahead of `active_`.
    const std::uint64_t published = published_.load(std::memory_order_acquire);
    const unsigned active = active_.load(std::memory_order_acquire);
    const Coefficients& c = sets_[active];
    // A new set: give its newly running sections their history, from the old
    // set's flags. Before `seen_` is stored, so the control thread cannot yet be
    // writing into the old set.
    if (active != taken_) {
        adopt(sets_[taken_], c);
        taken_ = active;
        // A delay that shrank under a live update: keep the write index inside
        // the new length. Up to `delay` stale samples come out of the line once.
        // Delays change only with the set, so this is the only place to check.
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const std::uint32_t delay = c.output_delay[channel];
            if (delay > 0 && delay_write_[channel] >= delay) {
                delay_write_[channel] %= delay;
            }
        }
    }
    // Stored only when it changes: an unchanged count needs no release, and an
    // idle store would still take the line from the control thread.
    if (published != last_seen_) {
        last_seen_ = published;
        seen_.store(published, std::memory_order_release);
    }
    if (frames == 0) {
        flush_denormals();
        return;
    }

    // Planar scratch, kTile frames per row.
    const std::size_t width = in_channels_;
    const std::size_t phys_width = physical_in_channels();
    const std::size_t given = std::min(in_channels, phys_width);
    const std::size_t internal_channels = internal_channels_;
    const std::size_t branch_count = branches_.size();
    double* const in = tile_.data();
    double* const internal = in + width * kTile;
    double* const out = internal + internal_channels * kTile;
    double* const programmes = out + kChannels * kTile;
    const bool tagged = !expand_view_.empty();
    const bool mixing = source_count_ > 0;
    const bool has_mon_strips = !monitor_strips_.empty();
    // Physical inputs the caller does not carry are silence; ext rows are
    // filled by Bank A monitor strips below.
    if (given < phys_width) std::fill(in + given * kTile, in + phys_width * kTile, 0.0);
    if (has_mon_strips) {
        for (std::size_t i = 0; i < monitor_strips_.count(); ++i) {
            monitor_strip_gr_[i] = StripGr{0.0, 0.0};
        }
    }

    for (std::size_t start = 0; start < frames; start += kTile) {
        const std::size_t n = std::min(kTile, frames - start);
        const float* const block_in = input + start * in_channels;
        float* const block = output + start * kChannels;
        for (std::size_t frame = 0; frame < n; ++frame) {
            const float* const source = block_in + frame * in_channels;
            for (std::size_t channel = 0; channel < given; ++channel) {
                in[channel * kTile + frame] = static_cast<double>(source[channel]);
            }
        }
        // Bank A: monitor-tap input strips process physical inputs into `ext`
        // slots ahead of SourceMix so overlapping unstriped sources stay dry.
        if (has_mon_strips) {
            const std::size_t ext_start = monitor_.inputs_usb + monitor_.inputs_net;
            const double* in_ptrs[kMaxStripChannels];
            double* out_ptrs[kMaxStripChannels];
            for (std::size_t i = 0; i < monitor_strips_.count(); ++i) {
                const StripSpec& sp = monitor_strips_.spec(i);
                for (std::size_t c = 0; c < sp.width; ++c) {
                    in_ptrs[c] = in + sp.channels[c] * kTile;
                    out_ptrs[c] = in + (ext_start + sp.ext_out[c]) * kTile;
                }
                monitor_strips_.process_planar(i, in_ptrs, out_ptrs, n);
                const StripGr gr = monitor_strips_.block_gr(i);
                if (gr.gate_db < monitor_strip_gr_[i].gate_db) monitor_strip_gr_[i].gate_db = gr.gate_db;
                if (gr.comp_db < monitor_strip_gr_[i].comp_db) monitor_strip_gr_[i].comp_db = gr.comp_db;
            }
        }
        // Each set's view of this tile: its programme (the inputs, without
        // sources) through its fold. Index 0 is the inputs, for an untagged row.
        std::array<const double*, MonitorTopology::kMaxSets + 1> views{};
        views[0] = in;
        if (monitor_sets_ > 0) {
            // With sources: each side's fade over this tile, where it is moving.
            double* const ramps = programmes + monitor_sets_ * kChannels * kTile;
            const double* fades[2] = {nullptr, nullptr};
            if (mixing) {
                for (std::size_t domain = 0; domain < 2; ++domain) {
                    Ramp& fade = source_state_.fade[domain];
                    if (fade.remaining == 0) continue;
                    double* const tile = ramps + domain * kTile;
                    for (std::size_t frame = 0; frame < n; ++frame) {
                        if (fade.remaining > 0) {
                            fade.gain += fade.step;
                            if (--fade.remaining == 0) fade.gain = fade.target;
                        }
                        tile[frame] = fade.gain;
                    }
                    fades[domain] = tile;
                }
            }
            for (std::size_t set = 0; set < monitor_sets_; ++set) {
                double* const own = programmes + set * kChannels * kTile;
                const double* const programme = mixing ? mix_sources(c, set, in, own, n, fades) : in;
                views[set + 1] = fold_tile(set, programme, own, n);
            }
        }
        std::fill(internal, internal + internal_channels * kTile, 0.0);
        for (std::size_t row = 0; row < expand_.size(); ++row) {
            const MixEntry& entry = expand_[row];
            const double* const view = tagged ? views[expand_view_[row]] : in;
            // A silent programme adds nothing.
            if (view == nullptr) continue;
            const double gain = c.expand_gain[row];
            const double* const source = view + entry.source * kTile;
            double* const dest = internal + entry.dest * kTile;
            for (std::size_t frame = 0; frame < n; ++frame) dest[frame] += gain * source[frame];
        }
        // Branches in row order: two on one internal channel run one after the
        // other on it, as they did per frame.
        for (std::size_t row = 0; row < branch_count; ++row) {
            const Chain& chain = branches_[row];
            run_chain(c, chain.first, chain.count, row, internal + chain.channel * kTile, n);
        }
        std::fill(out, out + kChannels * kTile, 0.0);
        for (std::size_t row = 0; row < assign_.size(); ++row) {
            const MixEntry& entry = assign_[row];
            const double gain = c.assign_gain[row];
            const double* const source = internal + entry.source * kTile;
            double* const dest = out + entry.dest * kTile;
            for (std::size_t frame = 0; frame < n; ++frame) dest[frame] += gain * source[frame];
        }
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const OutputSpec& spec = outputs_[channel];
            double* const samples = out + channel * kTile;
            run_chain(c, spec.first, spec.count, branch_count + channel, samples, n);
            const std::uint32_t delay = c.output_delay[channel];
            if (delay > 0) {
                // The line swapped with the tile in at most two contiguous runs:
                // each sample out is the one written `delay` samples before.
                double* const line = delay_lines_.data() + channel * max_delay_;
                std::uint32_t write = delay_write_[channel];
                std::size_t frame = 0;
                while (frame < n) {
                    const std::size_t run = std::min<std::size_t>(n - frame, delay - write);
                    double* const cell = line + write;
                    double* const sample = samples + frame;
                    for (std::size_t i = 0; i < run; ++i) {
                        const double delayed = cell[i];
                        cell[i] = sample[i];
                        sample[i] = delayed;
                    }
                    frame += run;
                    write += static_cast<std::uint32_t>(run);
                    if (write == delay) write = 0;
                }
                delay_write_[channel] = write;
            }
            const double gain = c.output_gain[channel];
            for (std::size_t frame = 0; frame < n; ++frame) {
                block[frame * kChannels + channel] = static_cast<float>(samples[frame] * gain);
            }
        }
    }
    flush_denormals();
}

// ----------------------------------------------------------- monitor block

MonitorGains::MonitorGains() noexcept {
    for (Targets& set : sets_) {
        set.gain.fill(1.0);
        set.ramp_frames.fill(1);
    }
    gain_.fill(1.0);
    target_.fill(1.0);
}

bool MonitorGains::publish(const Targets& targets, std::string& reason) noexcept {
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const double g = targets.gain[channel];
        // Written so that NaN fails too: every comparison with it is false.
        if (!(std::isfinite(g) && g >= 0.0 && g <= 1.0)) {
            reason = "gain on output " + std::to_string(channel + 1) + " is not a finite value in [0, 1]";
            return false;
        }
    }
    const std::uint64_t published = published_.load(std::memory_order_relaxed);
    if (seen_.load(std::memory_order_acquire) != published) {
        reason = "previous update not yet taken";
        return false;
    }
    const unsigned active = active_.load(std::memory_order_relaxed);
    sets_[1 - active] = targets;
    // Index first, count second: an audio thread that sees the new count has
    // also seen the new index, so it can never record as seen a publish whose
    // set it has not yet switched to (which would let the next publish write
    // into the set it is still reading).
    active_.store(1 - active, std::memory_order_release);
    published_.store(published + 1, std::memory_order_release);
    reason.clear();
    return true;
}

void MonitorGains::take() noexcept {
    const std::uint64_t published = published_.load(std::memory_order_acquire);
    const unsigned active = active_.load(std::memory_order_acquire);
    if (active != taken_) {
        const Targets& set = sets_[active];
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const double t = set.gain[channel];
            if (t == target_[channel]) continue;
            target_[channel] = t;
            if (gain_[channel] == t) {
                remaining_[channel] = 0;
                continue;
            }
            const std::uint32_t frames = std::max<std::uint32_t>(set.ramp_frames[channel], 1);
            step_[channel] = (t - gain_[channel]) / static_cast<double>(frames);
            remaining_[channel] = frames;
        }
        taken_ = active;
        update_rest();
    }
    // Releases the other set back to the control thread. Stored only when it
    // changes: an idle store would still take the line from the control thread.
    if (published != last_seen_) {
        last_seen_ = published;
        seen_.store(published, std::memory_order_release);
    }
}

void MonitorGains::update_rest() noexcept {
    bool rest = true;
    bool ramping = false;
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        rest = rest && remaining_[channel] == 0 && gain_[channel] == 1.0;
        ramping = ramping || remaining_[channel] > 0;
    }
    rest_unity_ = rest;
    ramping_ = ramping;
}

void MonitorGains::start_from_silence(const std::uint32_t frames) noexcept {
    const std::uint32_t length = std::max<std::uint32_t>(frames, 1);
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        gain_[channel] = 0.0;
        if (target_[channel] == 0.0) {
            remaining_[channel] = 0;
            continue;
        }
        step_[channel] = target_[channel] / static_cast<double>(length);
        remaining_[channel] = length;
    }
    update_rest();
}

void MonitorGains::process(float* const interleaved, const std::size_t frames) noexcept {
    take();
    if (rest_unity_ || frames == 0) return;
    if (!ramping_) {
        // Every channel at rest, some off unity: nothing in the state changes,
        // so no update_rest(). Frame-outer and channel-inner over contiguous
        // samples (vectorizable). A channel at exactly 1.0 is left as it is,
        // as the ramping path leaves it: selected, not multiplied.
        std::array<double, kChannels> gain{};
        std::array<std::uint8_t, kChannels> unity{};
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            gain[channel] = gain_[channel];
            unity[channel] = gain_[channel] == 1.0 ? 1 : 0;
        }
        for (std::size_t frame = 0; frame < frames; ++frame) {
            float* const sample = interleaved + frame * kChannels;
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const float x = sample[channel];
                const float y = static_cast<float>(static_cast<double>(x) * gain[channel]);
                sample[channel] = unity[channel] != 0 ? x : y;
            }
        }
        return;
    }
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        double g = gain_[channel];
        std::uint32_t remaining = remaining_[channel];
        if (remaining == 0 && g == 1.0) continue;
        float* sample = interleaved + channel;
        std::size_t frame = 0;
        if (remaining > 0) {
            const double step = step_[channel];
            const double target = target_[channel];
            for (; frame < frames && remaining > 0; ++frame, sample += kChannels) {
                g += step;
                if (--remaining == 0) g = target;
                *sample = static_cast<float>(static_cast<double>(*sample) * g);
            }
            gain_[channel] = g;
            remaining_[channel] = remaining;
        }
        // At rest on a gain other than unity (a ramp that just ended on 1.0
        // leaves the rest of the block alone, as unity always does).
        if (g != 1.0) {
            for (; frame < frames; ++frame, sample += kChannels) {
                *sample = static_cast<float>(static_cast<double>(*sample) * g);
            }
        }
    }
    update_rest();
}

bool TalkbackMix::publish(const Targets& targets, std::string& reason) noexcept {
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        const double g = targets.gain[channel];
        if (!std::isfinite(g) || g < 0.0 || g > kMaxGain) {
            reason = "invalid talkback gain on channel " + std::to_string(channel);
            return false;
        }
    }
    const std::uint64_t published = published_.load(std::memory_order_relaxed);
    if (seen_.load(std::memory_order_acquire) != published) {
        reason = "previous update not yet taken";
        return false;
    }
    const unsigned active = active_.load(std::memory_order_relaxed);
    sets_[1 - active] = targets;
    active_.store(1 - active, std::memory_order_release);
    published_.store(published + 1, std::memory_order_release);
    reason.clear();
    return true;
}

void TalkbackMix::start_mic_ramp(const std::array<double, kChannels>& dest, std::uint32_t frames) noexcept {
    const std::uint32_t length = std::max<std::uint32_t>(frames, 1);
    for (std::size_t ch = 0; ch < kChannels; ++ch) {
        target_[ch] = dest[ch];
        if (gain_[ch] == dest[ch]) {
            remaining_[ch] = 0;
            step_[ch] = 0.0;
        } else {
            step_[ch] = (dest[ch] - gain_[ch]) / static_cast<double>(length);
            remaining_[ch] = length;
        }
    }
    update_rest();
}

void TalkbackMix::take() noexcept {
    const std::uint64_t published = published_.load(std::memory_order_acquire);
    const unsigned active = active_.load(std::memory_order_acquire);
    if (active != taken_) {
        const Targets& set = sets_[active];
        const std::uint32_t frames = std::max<std::uint32_t>(set.ramp_frames, 1);
        wanted_mic_ = set.mic_channel;
        wanted_gain_ = set.gain;
        switch_ramp_ = frames;
        bool any_audible = false;
        bool any_wanted = false;
        for (std::size_t ch = 0; ch < kChannels; ++ch) {
            if (gain_[ch] > 0.0) any_audible = true;
            if (set.gain[ch] > 0.0) any_wanted = true;
        }
        if (wanted_mic_ != active_mic_ && any_audible && any_wanted) {
            // Fade current mic out cleanly before swapping to the new mic channel.
            pending_mic_switch_ = true;
            std::array<double, kChannels> zero{};
            start_mic_ramp(zero, frames);
        } else {
            pending_mic_switch_ = false;
            if (!any_audible) active_mic_ = wanted_mic_;
            start_mic_ramp(set.gain, frames);
        }
        taken_ = active;
    }
    if (published != last_seen_) {
        last_seen_ = published;
        seen_.store(published, std::memory_order_release);
    }
}

void TalkbackMix::update_rest() noexcept {
    bool rest = !pending_mic_switch_;
    bool ramping = false;
    for (std::size_t ch = 0; ch < kChannels; ++ch) {
        rest = rest && remaining_[ch] == 0 && gain_[ch] == 0.0;
        ramping = ramping || remaining_[ch] > 0;
    }
    rest_silent_ = rest;
    ramping_ = ramping;
    if (rest && active_mic_ != wanted_mic_) active_mic_ = wanted_mic_;
}

void TalkbackMix::reset() noexcept {
    pending_mic_switch_ = false;
    active_mic_ = wanted_mic_;
    gain_.fill(0.0);
    target_.fill(0.0);
    wanted_gain_.fill(0.0);
    step_.fill(0.0);
    remaining_.fill(0);
    rest_silent_ = true;
    ramping_ = false;
}

void TalkbackMix::process(float* const out, const std::int32_t* const net_ring, const std::size_t net_channels,
                          const std::size_t frames) noexcept {
    take();
    if (rest_silent_ || frames == 0 || out == nullptr) return;
    if (!ramping_ && !pending_mic_switch_) {
        std::array<double, kChannels> gain{};
        std::array<std::uint8_t, kChannels> active_ch{};
        for (std::size_t ch = 0; ch < kChannels; ++ch) {
            gain[ch] = gain_[ch];
            active_ch[ch] = gain[ch] != 0.0 ? 1 : 0;
        }
        if (net_ring == nullptr || active_mic_ >= net_channels) return;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const float mic = s32_to_float(net_ring[frame * net_channels + active_mic_]);
            if (mic == 0.0F) continue;
            float* const row = out + frame * kChannels;
            const double md = static_cast<double>(mic);
            for (std::size_t ch = 0; ch < kChannels; ++ch) {
                if (active_ch[ch] != 0) row[ch] = static_cast<float>(static_cast<double>(row[ch]) + md * gain[ch]);
            }
        }
        return;
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const float mic = (net_ring != nullptr && active_mic_ < net_channels)
                              ? s32_to_float(net_ring[frame * net_channels + active_mic_])
                              : 0.0F;
        const double md = static_cast<double>(mic);
        float* const row = out + frame * kChannels;
        bool still_ramping = false;
        for (std::size_t ch = 0; ch < kChannels; ++ch) {
            if (remaining_[ch] > 0) {
                gain_[ch] += step_[ch];
                if (--remaining_[ch] == 0) gain_[ch] = target_[ch];
            }
            still_ramping = still_ramping || remaining_[ch] > 0;
            if (gain_[ch] != 0.0 && mic != 0.0F) {
                row[ch] = static_cast<float>(static_cast<double>(row[ch]) + md * gain_[ch]);
            }
        }
        if (!still_ramping && pending_mic_switch_) {
            pending_mic_switch_ = false;
            active_mic_ = wanted_mic_;
            start_mic_ramp(wanted_gain_, switch_ramp_);
        }
    }
    update_rest();
}

// ---------------------------------------------------------------- SHA-256
//
// FIPS 180-4, straight from the standard. Used only for the DSP shape key and
// only off the audio path; a few hundred bytes hashed once per publish.
std::string sha256_hex(const std::string_view text) {
    static constexpr std::array<std::uint32_t, 64> k{
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::array<std::uint32_t, 8> h{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const auto rotr = [](const std::uint32_t x, const unsigned n) {
        return (x >> n) | (x << (32 - n));
    };
    std::vector<unsigned char> message(text.begin(), text.end());
    const std::uint64_t bit_length = static_cast<std::uint64_t>(message.size()) * 8;
    message.push_back(0x80);
    while (message.size() % 64 != 56) message.push_back(0);
    for (int shift = 56; shift >= 0; shift -= 8) {
        message.push_back(static_cast<unsigned char>(bit_length >> shift));
    }
    for (std::size_t offset = 0; offset < message.size(); offset += 64) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(message[offset + i * 4]) << 24) |
                   (static_cast<std::uint32_t>(message[offset + i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(message[offset + i * 4 + 2]) << 8) |
                   static_cast<std::uint32_t>(message[offset + i * 4 + 3]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = hh + s1 + ch + k[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
            const std::uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (const std::uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            hex.push_back(digits[(word >> shift) & 0xF]);
        }
    }
    return hex;
}

AudioRing::AudioRing(const std::size_t capacity_frames)
    : samples_(capacity_frames * kChannels, 0.0F), capacity_frames_(capacity_frames) {
    if (capacity_frames < 8) {
        throw std::invalid_argument("audio ring capacity must be at least 8 frames");
    }
}

void AudioRing::clear() noexcept {
    read_frame_ = 0;
    size_frames_ = 0;
}

bool AudioRing::push(const float* interleaved, const std::size_t frames) noexcept {
    if (frames > free()) {
        return false;
    }
    if (frames > 0) {
        // At most two contiguous copies: up to the end of the storage, then
        // the rest from its start.
        const std::size_t write_frame = (read_frame_ + size_frames_) % capacity_frames_;
        const std::size_t first = std::min(frames, capacity_frames_ - write_frame);
        std::memcpy(samples_.data() + write_frame * kChannels, interleaved, first * kChannels * sizeof(float));
        if (first < frames) {
            std::memcpy(samples_.data(), interleaved + first * kChannels,
                        (frames - first) * kChannels * sizeof(float));
        }
    }
    size_frames_ += frames;
    return true;
}

void AudioRing::pop(const std::size_t frames) noexcept {
    const std::size_t actual = std::min(frames, size_frames_);
    read_frame_ = (read_frame_ + actual) % capacity_frames_;
    size_frames_ -= actual;
}

float AudioRing::sample(const std::size_t frame, const std::size_t channel) const noexcept {
    if (frame >= size_frames_ || channel >= kChannels) {
        return 0.0F;
    }
    const std::size_t physical_frame = (read_frame_ + frame) % capacity_frames_;
    return samples_[physical_frame * kChannels + channel];
}

std::size_t FarrowResampler::render(AudioRing& source,
                                    float* output,
                                    const std::size_t output_capacity_frames,
                                    const double source_step) noexcept {
    if (!(source_step >= 0.999 && source_step <= 1.001)) {
        return 0;
    }

    std::size_t produced = 0;
    while (produced < output_capacity_frames) {
        const auto center = static_cast<std::size_t>(position_);
        if (center < 1 || center + 2 >= source.size()) {
            break;
        }
        const float fraction = static_cast<float>(position_ - static_cast<double>(center));
        // In range by the check above (1 <= center, center + 2 < size()).
        const float* const row0 = source.frame_data(center - 1);
        const float* const row1 = source.frame_data(center);
        const float* const row2 = source.frame_data(center + 1);
        const float* const row3 = source.frame_data(center + 2);
        float* const into = output + produced * kChannels;
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float y0 = row0[channel];
            const float y1 = row1[channel];
            const float y2 = row2[channel];
            const float y3 = row3[channel];

            // Cubic Farrow form (Catmull-Rom). It has two frames of lookahead
            // and no coefficient-table lookup on the real-time path.
            const float a0 = -0.5F * y0 + 1.5F * y1 - 1.5F * y2 + 0.5F * y3;
            const float a1 = y0 - 2.5F * y1 + 2.0F * y2 - 0.5F * y3;
            const float a2 = -0.5F * y0 + 0.5F * y2;
            into[channel] = ((a0 * fraction + a1) * fraction + a2) * fraction + y1;
        }
        ++produced;
        position_ += source_step;
    }

    if (position_ >= 2.0) {
        const std::size_t consumed = static_cast<std::size_t>(position_) - 1;
        source.pop(consumed);
        position_ -= static_cast<double>(consumed);
        consumed_frames_ += consumed;
    }
    return produced;
}

void LevelServo::set_setpoint(const double frames) noexcept {
    setpoint_ = frames;
    have_setpoint_ = true;
    bias_ = 0.0;
}

double LevelServo::update(const double depth_frames) noexcept {
    if (!have_setpoint_ || !std::isfinite(depth_frames)) {
        bias_ = 0.0;
        return bias_;
    }
    const double error = depth_frames - setpoint_;
    const double clamp = std::abs(error) > config_.wide_error_frames
        ? config_.wide_clamp_ppm
        : config_.clamp_ppm;
    bias_ = std::clamp(config_.gain_ppm_per_frame * error, -clamp, clamp);
    return bias_;
}

std::int64_t median_wake_interval(const std::vector<std::int64_t>& wake_times) noexcept {
    if (wake_times.size() < 2) {
        return 0;
    }
    std::vector<std::int64_t> intervals;
    intervals.reserve(wake_times.size() - 1);
    for (std::size_t index = 1; index < wake_times.size(); ++index) {
        intervals.push_back(wake_times[index] - wake_times[index - 1]);
    }
    std::sort(intervals.begin(), intervals.end());
    const std::size_t middle = intervals.size() / 2;
    if (intervals.size() % 2 == 1) {
        return intervals[middle];
    }
    return (intervals[middle - 1] + intervals[middle]) / 2;
}

std::int64_t next_aligned_time(const std::int64_t reference,
                               const std::int64_t period,
                               const std::int64_t not_before) noexcept {
    if (period <= 0 || not_before <= reference) {
        return reference;
    }
    const std::int64_t elapsed = not_before - reference;
    const std::int64_t periods = (elapsed + period - 1) / period;
    return reference + periods * period;
}

SharedDriftEstimator::SharedDriftEstimator() : SharedDriftEstimator(Config{}) {}

SharedDriftEstimator::SharedDriftEstimator(const Config config) : config_(config) {}

void SharedDriftEstimator::reset(const double initial_ppm) noexcept {
    ppm_ = std::clamp(initial_ppm, -config_.maximum_ppm, config_.maximum_ppm);
    integral_ppm_ = ppm_;
    phase_error_ = 0.0;
    have_error_ = false;
    observed_ppm_ = ppm_;
    have_rate_observation_ = false;
}

void SharedDriftEstimator::update_rate_observation(const double observed_ppm) noexcept {
    if (!std::isfinite(observed_ppm)) {
        return;
    }
    const double bounded_observation =
        std::clamp(observed_ppm, -config_.maximum_ppm, config_.maximum_ppm);
    if (!have_rate_observation_) {
        observed_ppm_ = bounded_observation;
        have_rate_observation_ = true;
    } else {
        const double retain = std::clamp(config_.rate_smoothing, 0.0, 0.999999);
        observed_ppm_ = retain * observed_ppm_ + (1.0 - retain) * bounded_observation;
    }
    ppm_ += std::clamp(observed_ppm_ - ppm_,
                       -config_.maximum_slew_ppm,
                       config_.maximum_slew_ppm);
    ppm_ = std::clamp(ppm_, -config_.maximum_ppm, config_.maximum_ppm);
    integral_ppm_ = ppm_;
    phase_error_ = 0.0;
    have_error_ = false;
}

void SharedDriftEstimator::update_phase_error(const double differential_phase_error_frames) noexcept {
    if (!std::isfinite(differential_phase_error_frames)) {
        return;
    }
    if (!have_error_) {
        phase_error_ = differential_phase_error_frames;
        have_error_ = true;
    } else {
        const double retain = std::clamp(config_.smoothing, 0.0, 0.999999);
        phase_error_ = retain * phase_error_ +
                       (1.0 - retain) * differential_phase_error_frames;
    }

    integral_ppm_ += config_.integral_ppm_per_frame_update * phase_error_;
    integral_ppm_ = std::clamp(integral_ppm_, -config_.maximum_ppm, config_.maximum_ppm);
    const double requested = std::clamp(
        integral_ppm_ + config_.proportional_ppm_per_frame * phase_error_,
        -config_.maximum_ppm,
        config_.maximum_ppm);
    ppm_ += std::clamp(requested - ppm_, -config_.maximum_slew_ppm, config_.maximum_slew_ppm);
    ppm_ = std::clamp(ppm_, -config_.maximum_ppm, config_.maximum_ppm);
}

void WindowedLinearRegression::clear() noexcept {
    count_ = 0;
    next_ = 0;
}

void WindowedLinearRegression::add(const double independent, const double dependent) noexcept {
    if (!std::isfinite(independent) || !std::isfinite(dependent)) {
        return;
    }
    samples_[next_] = {independent, dependent};
    next_ = (next_ + 1) % samples_.size();
    count_ = std::min(count_ + 1, samples_.size());
}

bool WindowedLinearRegression::slope(double& result) const noexcept {
    if (count_ < 2) {
        return false;
    }
    double independent_mean = 0.0;
    double dependent_mean = 0.0;
    for (std::size_t index = 0; index < count_; ++index) {
        independent_mean += samples_[index].independent;
        dependent_mean += samples_[index].dependent;
    }
    independent_mean /= static_cast<double>(count_);
    dependent_mean /= static_cast<double>(count_);

    double numerator = 0.0;
    double denominator = 0.0;
    for (std::size_t index = 0; index < count_; ++index) {
        const double centered = samples_[index].independent - independent_mean;
        numerator += centered * (samples_[index].dependent - dependent_mean);
        denominator += centered * centered;
    }
    if (denominator <= std::numeric_limits<double>::epsilon()) {
        return false;
    }
    result = numerator / denominator;
    return std::isfinite(result);
}

void ZeroRunDetector::reset() noexcept {
    run_length_.fill(0);
    run_start_.fill(0);
    pending_count_ = 0;
}

void ZeroRunDetector::end_run(const std::size_t channel) noexcept {
    const std::size_t length = run_length_[channel];
    if (length > config_.maximum_frames) {
        ++long_runs_;
        return;
    }
    if (length < config_.minimum_frames) {
        return;
    }
    const auto bit = static_cast<std::uint32_t>(1U << channel);
    for (std::size_t index = 0; index < pending_count_; ++index) {
        Event& pending = pending_[index];
        if (pending.start_frame == run_start_[channel] && pending.length == length) {
            pending.channel_mask |= bit;
            return;
        }
    }
    // pending_ has one slot per channel, so this never overflows.
    pending_[pending_count_++] = Event{run_start_[channel], length, bit};
}

void ZeroRunDetector::enqueue(const Event& event) noexcept {
    ++events_;
    zero_frames_ += event.length;
    longest_ = std::max(longest_, event.length);
    if (queue_count_ == kEventCapacity) {
        ++dropped_events_;
        return;
    }
    events_queue_[(queue_head_ + queue_count_) % kEventCapacity] = event;
    ++queue_count_;
}

void ZeroRunDetector::observe(const float* interleaved,
                              const std::size_t frames,
                              const std::uint64_t first_frame_position) noexcept {
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::uint64_t position = first_frame_position + frame;
        const float* samples = interleaved + frame * kChannels;
        pending_count_ = 0;
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            if (samples[channel] == 0.0F) {
                if (run_length_[channel] == 0) {
                    run_start_[channel] = position;
                }
                ++run_length_[channel];
            } else if (run_length_[channel] != 0) {
                end_run(channel);
                run_length_[channel] = 0;
            }
        }
        // Runs that ended on this frame with the same start and length are
        // one event; different lengths are separate events.
        for (std::size_t index = 0; index < pending_count_; ++index) {
            enqueue(pending_[index]);
        }
        pending_count_ = 0;
    }
}

bool ZeroRunDetector::pop_event(Event& event) noexcept {
    if (queue_count_ == 0) {
        return false;
    }
    event = events_queue_[queue_head_];
    queue_head_ = (queue_head_ + 1) % kEventCapacity;
    --queue_count_;
    return true;
}

void ImpulseTraceDetector::reset() noexcept {
    armed_at_ = 0;
}

void ImpulseTraceDetector::observe(const float* interleaved,
                                   const std::size_t frames,
                                   const std::uint64_t first_frame_position) noexcept {
    if (config_.channel >= kChannels) {
        return;
    }
    const float* sample = interleaved + config_.channel;
    for (std::size_t frame = 0; frame < frames; ++frame, sample += kChannels) {
        const std::uint64_t position = first_frame_position + frame;
        if (position < armed_at_) {
            continue;
        }
        const float value = *sample;
        if (value > config_.threshold || value < -config_.threshold) {
            armed_at_ = position + config_.holdoff_frames;
            ++events_;
            if (queue_count_ == kEventCapacity) {
                ++dropped_events_;
                continue;
            }
            events_queue_[(queue_head_ + queue_count_) % kEventCapacity] = Event{position, value};
            ++queue_count_;
        }
    }
}

bool ImpulseTraceDetector::pop_event(Event& event) noexcept {
    if (queue_count_ == 0) {
        return false;
    }
    event = events_queue_[queue_head_];
    queue_head_ = (queue_head_ + 1) % kEventCapacity;
    --queue_count_;
    return true;
}

static_assert(std::is_trivially_copyable_v<LevelMeter::Snapshot>,
              "the seqlock copies the snapshot with memcpy");

LevelMeter::LevelMeter(const std::size_t window_frames) noexcept
    : window_frames_(window_frames == 0 ? kDefaultWindowFrames : window_frames) {}

void LevelMeter::observe(const float* interleaved, const std::size_t frames) noexcept {
    // Sixteen lanes of locals so the block pass vectorises: peak, the square
    // sum in float over this block only (at most 512 frames, well inside
    // float's precision), and the full-scale count.
    std::array<float, kChannels> peak{};
    std::array<float, kChannels> squares{};
    std::array<std::uint32_t, kChannels> clipped{};
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const float* row = interleaved + frame * kChannels;
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const float sample = row[channel];
            const float magnitude = std::fabs(sample);
            peak[channel] = std::max(peak[channel], magnitude);
            squares[channel] += sample * sample;
            // The same test exceeds_full_scale() makes, inlined: at or above
            // +1.0 (not representable in either integer format) or below -1.0.
            clipped[channel] += (!(sample < 1.0F) || sample < -1.0F) ? 1U : 0U;
        }
    }
    for (std::size_t channel = 0; channel < kChannels; ++channel) {
        open_.peak[channel] = std::max(open_.peak[channel], peak[channel]);
        open_.sum_squares[channel] += static_cast<double>(squares[channel]);
        open_.clipped[channel] += clipped[channel];
    }
    open_.frames += static_cast<std::uint32_t>(frames);
    open_.position += frames;
    if (open_.frames >= window_frames_) {
        publish();
    }
}

void LevelMeter::publish() noexcept {
    ++open_.sequence;
    const std::uint64_t sequence = published_sequence_.load(std::memory_order_relaxed);
    published_sequence_.store(sequence + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    published_ = open_;
    std::atomic_thread_fence(std::memory_order_release);
    published_sequence_.store(sequence + 2, std::memory_order_release);
    // The clip counts carry on; everything else starts the next window empty.
    open_.peak.fill(0.0F);
    open_.sum_squares.fill(0.0);
    open_.frames = 0;
}

bool LevelMeter::read(Snapshot& out) const noexcept {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint64_t before = published_sequence_.load(std::memory_order_acquire);
        if (before == 0) {
            return false;
        }
        if ((before & 1U) != 0U) {
            continue;
        }
        Snapshot copy;
        std::memcpy(&copy, &published_, sizeof copy);
        std::atomic_thread_fence(std::memory_order_acquire);
        const std::uint64_t after = published_sequence_.load(std::memory_order_relaxed);
        if (before == after) {
            out = copy;
            return true;
        }
    }
    return false;
}

// unpack_s24le, pack_s24le, s24_to_float, float_to_s24 and s32_to_float are
// inline in bridge_core.hpp.

std::int32_t float_to_s32(const float sample) noexcept {
    const double scaled = std::clamp(static_cast<double>(sample), -2.0, 2.0) * 2147483648.0;
    const auto rounded = std::llround(scaled);
    return static_cast<std::int32_t>(std::clamp<long long>(rounded, -2147483648LL, 2147483647LL));
}

bool exceeds_full_scale(const float sample) noexcept {
    // True when the integer converters will have to clamp: anything at or
    // above +1.0, or below -1.0. +1.0 itself is not representable in either
    // integer format, so it counts.
    return !(sample < 1.0F) || sample < -1.0F;
}

} // namespace usb16x16
