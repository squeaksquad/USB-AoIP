// Mac-side test of the monitor block's control (monitor_ctl.hpp): the three
// files' parsers and writer against docs/web/MONITOR-FILES.md itself (its
// examples are read from the repository, so the document and this code cannot
// drift), what plays, the ramps, the two-step set switch, the start rule.
//   c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I ../../dsp-core/include
//       -o /tmp/monitor_ctl_test monitor_ctl_test.cpp ../../dsp-core/src/bridge_core.cpp && /tmp/monitor_ctl_test [MONITOR-FILES.md]
// (one line; the contract is found from this file's path unless named)
#include "monitor_ctl.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <tuple>
#include <string>
#include <vector>

namespace m = usb16x16::owner::monitor;
using usb16x16::DspStage;
using usb16x16::MonitorGains;

namespace {

int failures = 0;

void check(bool condition, const std::string& message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message.c_str());
        ++failures;
    }
}

constexpr std::size_t kChannels = usb16x16::kChannels;
constexpr std::int64_t kMs = 1000000;

// ---- fixtures ------------------------------------------------------------------

std::string straight() {
    std::string text = "usb16x16-dsp 1\npreset monitor-test\nrate 48000\nchannels 16\ninternal 16\nmaxdelay 480\nexpand 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "branch 0\nassign 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "output 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " 0 1 0\n";
    return text + "end\n";
}

std::string replaced_fixture(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    if (at == std::string::npos) {
        std::printf("FIXTURE: '%s' not found\n", from.c_str());
        std::exit(2);
    }
    return text.replace(at, from.size(), to);
}

// mains (0, 1 and the sub 2, shared with nearfield), nearfield (3, 4), phones (14, 15); 5..13 in no set.
std::string monitored() {
    std::string text = straight();
    text.erase(text.size() - 4);
    text += "monitor 1\nsets 3\nset mains speakers\nset nearfield speakers\nset phones headphones\n"
            "outs 7\nout 0 speaker 0\nout 1 speaker 0\nout 2 sub 0 1\nout 3 speaker 1\nout 4 speaker 1\n"
            "out 14 speaker 2\nout 15 speaker 2\n"
            "label 0 L\nlabel 1 R\nlabel 2 Sub \"big\" \\ one\nlabel 3 NF L\nlabel 4 NF R\nlabel 14 Phones L\nlabel 15 Phones R\n"
            "expandsets 16\n0\n0\n-\n1\n1\n-\n-\n-\n-\n-\n-\n-\n-\n-\n2\n2\n"
            "folds 2\nfold 0 mono 2\n0 0 0.5\n0 1 0.5\nfold 1 stereo 1\n3 3 1\n";
    return text + "end\n";
}

// The same with the compiler's `off` fold on both speaker sets, last in each.
std::string monitored_off() {
    return replaced_fixture(monitored(), "folds 2\nfold 0 mono 2\n0 0 0.5\n0 1 0.5\nfold 1 stereo 1\n3 3 1\n",
                            "folds 4\nfold 0 mono 2\n0 0 0.5\n0 1 0.5\nfold 0 off 1\n0 0 0\nfold 1 stereo 1\n3 3 1\nfold 1 off 1\n0 0 0\n");
}

const std::string kZeros = "0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0";

std::string flags_with(std::initializer_list<std::size_t> on) {
    std::string text;
    for (std::size_t i = 0; i < kChannels; ++i) {
        bool set = false;
        for (const std::size_t n : on) set = set || n == i;
        text += std::string(i == 0 ? "" : ",") + (set ? "1" : "0");
    }
    return text;
}

struct SetLine {
    std::string id;
    std::string level{"-20.0"};
    std::string trim{"0.0"};
    int dim{0};
    int mute{0};
    std::string fold{"full"};
};

std::string state_text(std::uint64_t seq, const std::string& active, const std::vector<SetLine>& sets,
                       const std::string& solo = kZeros, const std::string& mute = kZeros, const std::string& dim_db = "-20.0",
                       const std::string& subs = "on") {
    std::string text = "MONITOR-STATE v=1 seq=" + std::to_string(seq) + "\nactive=" + active + "\ndim_db=" + dim_db + "\nsubs=" + subs + "\n";
    for (const SetLine& s : sets) {
        text += "set id=" + s.id + " level_db=" + s.level + " trim_db=" + s.trim + " dim=" + std::to_string(s.dim) +
                " mute=" + std::to_string(s.mute) + " fold=" + s.fold + "\n";
    }
    return text + "solo=" + solo + "\nmute=" + mute + "\nend\n";
}

std::string limits_text(const std::string& max_db = "0.0", const std::string& start = "last",
                        const std::string& start_db = "-30.0", const std::string& refs = "") {
    return "MONITOR-LIMITS v=1\nmax_db=" + max_db + "\nstart=" + start + "\nstart_db=" + start_db + "\nlock=0\n" + refs + "end\n";
}

void put(const std::string& path, const std::string& text) {
    // By rename, as the web service does, so the inode changes every time.
    const std::string temporary = path + ".new";
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
    std::rename(temporary.c_str(), path.c_str());
}

std::string slurp(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    if (at == std::string::npos) {
        std::printf("FIXTURE: '%s' not found\n", from.c_str());
        std::exit(2);
    }
    return text.replace(at, from.size(), to);
}

double db_gain(double db) { return std::pow(10.0, db / 20.0); }
bool near(double a, double b) { return std::abs(a - b) < 1e-12; }

struct Rig {
    std::string directory;
    DspStage stage;
    std::unique_ptr<MonitorGains> gains = std::make_unique<MonitorGains>();
    std::unique_ptr<m::MonitorControl> control;
    m::MonitorControl::Paths paths;

    explicit Rig(const std::string& root, const std::string& name, const std::string& artifact = monitored()) {
        directory = root + "/" + name;
        ::mkdir(directory.c_str(), 0755);
        stage = DspStage::load(artifact);
        paths = {directory + "/state", directory + "/saved", directory + "/limits", directory + "/monitor.status"};
        control = std::make_unique<m::MonitorControl>(stage, *gains, paths, 48000);
    }
    void take() { gains->process(nullptr, 0); }
    m::Status status() {
        std::string reason;
        const auto parsed = m::parse_status(slurp(paths.status), reason);
        check(parsed.has_value(), "the status file parses: " + reason);
        return parsed.value_or(m::Status{});
    }
};

// ---- the contract's examples ----------------------------------------------------

std::vector<std::string> contract_examples(const std::string& path) {
    const std::string text = slurp(path);
    std::vector<std::string> blocks;
    const std::string open = "### Example\n\n```\n";
    std::size_t at = 0;
    while ((at = text.find(open, at)) != std::string::npos) {
        at += open.size();
        const std::size_t end = text.find("```", at);
        blocks.push_back(text.substr(at, end - at));
        at = end;
    }
    return blocks;
}

void test_contract_examples(const std::vector<std::string>& examples) {
    check(examples.size() == 3, "MONITOR-FILES.md has its three examples");
    if (examples.size() != 3) return;
    std::string reason;
    const auto state = m::parse_state(examples[0], reason);
    check(state.has_value(), "the contract's state example parses: " + reason);
    if (state) {
        check(state->seq == 42 && state->active == "mains" && state->dim_db == -200 && state->subs && state->sets.size() == 3,
              "the state example's header lines");
        check(state->sets[0].level == -185 && state->sets[1].trim == -15 && state->sets[1].fold == "stereo",
              "the state example's set lines");
        check(state->out_mute[14] && state->out_mute[15] && !state->out_mute[13] && !state->solo[0], "the state example's arrays");
        check(m::render_state(*state) == examples[0], "the state example renders back byte for byte");
    }
    const auto limits = m::parse_limits(examples[1], reason);
    check(limits.has_value(), "the contract's limits example parses: " + reason);
    if (limits) {
        check(limits->max_db == -60 && limits->start == m::StartRule::reference && limits->start_db == -300 && limits->lock,
              "the limits example's fields");
        check(limits->refs.size() == 2 && limits->refs[0].note == "79 dB SPL C at the desk" && limits->refs[1].level == -200,
              "the limits example's refs");
        check(limits->reference("mains") == -180 && limits->reference("phones") == -100, "a reference, or -10.0 for a set with none");
        check(m::render_limits(*limits) == examples[1], "the limits example renders back byte for byte");
    }
    const auto clamped = m::parse_limits(replaced(examples[1], "start_db=-30.0", "start_db=-1.0"), reason);
    check(clamped && clamped->start_db == -60, "a reader clamps start_db to max_db");
    const auto status = m::parse_status(examples[2], reason);
    check(status.has_value(), "the contract's status example parses: " + reason);
    if (status) {
        check(status->gen == 17 && status->seq == 42u && status->mode == m::Mode::applied && status->t_us == 81234567890ULL,
              "the status example's header");
        check(status->sets.size() == 3 && status->sets[1].gain == -255 && status->sets[2].headphones &&
                  status->sets[0].folds.size() == 3,
              "the status example's sets");
        check(status->outs.size() == 9 && status->outs[6].n == 3 && status->outs[6].set == "nearfield" && status->outs[6].sub,
              "the status example's outputs, a shared sub on one line per set");
        check(m::render_status(*status) == examples[2], "the status example renders back byte for byte");
    }
}

// ---- refusals -------------------------------------------------------------------

void expect_state(const std::string& text, bool valid, const std::string& what) {
    std::string reason;
    const bool parsed = m::parse_state(text, reason).has_value();
    check(parsed == valid, std::string(valid ? "accepted: " : "refused: ") + what + (parsed ? "" : " (" + reason + ")"));
}

void test_state_refusals(const std::string& good) {
    expect_state(good, true, "the example");
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"\n", "\r\n"},
        {"subs=on", "subs=on\t"},
        {"mains", "m\xC3\xA4ins"},
        {"level_db=-18.5", "level_db=-18.5 "},
        {"level_db=-18.5", " level_db=-18.5"},
        {"set id=mains", "set  id=mains"},
        {"set id=mains", " set id=mains"},
        {"dim_db=-20.0\nsubs=on", "subs=on\ndim_db=-20.0"},
        {"subs=on\n", "subs=on\nsubs=on\n"},
        {"subs=on\n", "subs=on\nextra=1\n"},
        {"seq=42", "seq=+42"},
        {"seq=42", "seq="},
        {"seq=42", "seq=1234567890123456789"},
        {"v=1", "v=2"},
        {"dim_db=-20.0", "dim_db=+20.0"},
        {"dim_db=-20.0", "dim_db=-2e1"},
        {"dim_db=-20.0", "dim_db=nan"},
        {"dim_db=-20.0", "dim_db=-inf"},
        {"dim_db=-20.0", "dim_db=-20"},
        {"dim_db=-20.0", "dim_db=-20.00"},
        {"dim_db=-20.0", "dim_db=-40.1"},
        {"dim_db=-20.0", "dim_db=0.1"},
        {"dim_db=-20.0", "dim_db=-.5"},
        {"level_db=-18.5", "level_db=-96.1"},
        {"level_db=-18.5", "level_db=0.1"},
        {"level_db=-18.5", "level_db=-1000.0"},
        {"trim_db=0.0 dim=0 mute=0 fold=full\nset id=nearfield", "trim_db=12.1 dim=0 mute=0 fold=full\nset id=nearfield"},
        {"dim=0 mute=0 fold=full\nset id=nearfield", "dim=2 mute=0 fold=full\nset id=nearfield"},
        {"active=mains", "active=studio"},
        {"active=mains", "active=Mains"},
        {"set id=phones", "set id=Phones"},
        {"set id=phones", "set id=1phones"},
        {"set id=phones", "set id=" + std::string(33, 'p')},
        {"set id=phones", "set id=mains"},
        {"fold=stereo", "fold=Stereo"},
        {"fold=stereo", "fold=" + std::string(17, 's')},
        {"fold=stereo", "fold="},
        {"solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0", "solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
        {"solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0", "solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
        {"solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0", "solo=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2"},
        {"mute=0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1\n", ""},
        {"end\n", "end"},
        {"end\n", "end\n\n"},
        {"end\n", "end\nend\n"},
        {"end\n", "END\n"},
    };
    for (const auto& [from, to] : bad) expect_state(replaced(good, from, to), false, "'" + from + "' -> '" + to + "'");
    expect_state("", false, "an empty file");
    expect_state("end\n", false, "only an end line");
    expect_state(replaced(good, "trim_db=0.0 dim=0 mute=0 fold=full\nset id=nearfield",
                          "trim_db=-0.0 dim=0 mute=0 fold=full\nset id=nearfield"),
                 true, "-0.0 is a number");
    expect_state(replaced(good, "level_db=-18.5", "level_db=-060.0"), true, "three digits with a leading zero");
    expect_state(state_text(1, "all", {}), true, "no sets, active all");
    std::vector<SetLine> sixteen;
    for (int i = 0; i < 16; ++i) sixteen.push_back({"s" + std::to_string(i)});
    expect_state(state_text(1, "s15", sixteen), true, "sixteen sets");
    sixteen.push_back({"s16"});
    expect_state(state_text(1, "all", sixteen), false, "seventeen sets");
}

void test_limits_refusals(const std::string& good) {
    std::string reason;
    const auto ok = [&](const std::string& text) { return m::parse_limits(text, reason).has_value(); };
    check(ok(good), "the limits example parses");
    check(ok(replaced(good, "start_db=-30.0", "start_db=-96.0")), "minimum start level");
    check(ok(replaced(good, "level_db=-20.0", "level_db=-96.0")), "minimum reference level");
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"max_db=-6.0", "max_db=-30.1"},  {"max_db=-6.0", "max_db=0.1"},     {"max_db=-6.0", "max_db=-6"},
        {"start=reference", "start=ref"}, {"start=reference", "start=last "}, {"start_db=-30.0", "start_db=-96.1"},
        {"lock=1", "lock=yes"},           {"lock=1\n", ""},                  {"note=\"\"", "note=\"a\"b\""},
        {"note=\"\"", "note=\"a\\b\""},   {"note=\"\"", "note="},            {"ref id=nearfield", "ref id=mains"},
        {"ref id=nearfield", "ref  id=nearfield"}, {"MONITOR-LIMITS v=1", "MONITOR-LIMITS v=2"},
        {"level_db=-20.0", "level_db=-96.1"}, {"end\n", "end\nref id=x level_db=0.0 note=\"\"\n"},
    };
    for (const auto& [from, to] : bad) check(!ok(replaced(good, from, to)), "limits refused: '" + from + "' -> '" + to + "'");
    check(ok(replaced(good, "note=\"\"", "note=\"" + std::string(64, 'n') + "\"")), "a 64-character note is accepted");
    check(!ok(replaced(good, "note=\"\"", "note=\"" + std::string(65, 'n') + "\"")), "a 65-character note is refused");
    std::string refs;
    for (int i = 0; i < 16; ++i) refs += "ref id=r" + std::to_string(i) + " level_db=-10.0 note=\"\"\n";
    check(ok(limits_text("0.0", "last", "-30.0", refs)), "sixteen refs");
    check(!ok(limits_text("0.0", "last", "-30.0", refs + "ref id=r16 level_db=-10.0 note=\"\"\n")), "seventeen refs");
    const auto clamped = m::parse_limits(limits_text("-12.0", "fixed", "-3.0", "ref id=a level_db=-1.0 note=\"\"\n"), reason);
    check(clamped && clamped->start_db == -120 && clamped->refs[0].level == -120 && clamped->reference("b") == -120,
          "start_db, refs and the default reference are clamped to max_db");
}

void test_status_refusals(const std::string& good) {
    std::string reason;
    const auto ok = [&](const std::string& text) { return m::parse_status(text, reason).has_value(); };
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"active=mains", "active=studio"},
        {"out n=5 set=nearfield", "out n=5 set=studio"},
        {"out n=5 set=nearfield", "out n=4 set=nearfield"},
        {"out n=15 set=phones", "out n=16 set=phones"},
        {"folds=full,mono gain_db=-30.0", "folds=mono gain_db=-30.0"},
        {"fold=stereo folds=full,stereo,mono", "fold=stereo folds=full,mono"},
        {"folds=full,mono gain_db=-30.0", "folds=full,mono,mono gain_db=-30.0"},
        {"folds=full,mono gain_db=-30.0", "folds=full,mono gain_db=inf"},
        {"seq=42", "seq=nonexistent"},
        {"state=applied", "state=running"},
        {"reason=\"\"", "reason=\"" + std::string(129, 'r') + "\""},
        {"label=\"L\"", "label=\"L\"\""},
        {"set id=phones", "set id=mains"},
    };
    for (const auto& [from, to] : bad) check(!ok(replaced(good, from, to)), "status refused: '" + from + "' -> '" + to + "'");
    check(ok(replaced(good, "seq=42", "seq=none")), "seq=none is a status");
    check(ok(replaced(good, "gain_db=-30.0", "gain_db=-inf")), "gain_db=-inf is a status");
    std::string many = good;
    std::string outs;
    for (int i = 0; i < 16; ++i) {
        for (const char* set : {"mains", "nearfield", "phones", "x"}) {
            if (std::string(set) == "x") continue;
            outs += "out n=" + std::to_string(i) + " set=" + set + " role=speaker label=\"\"\n";
        }
    }
    const std::size_t first = many.find("out n=");
    const std::size_t last = many.find("solo=");
    many.replace(first, last - first, outs);
    check(ok(many), "48 out lines");
    std::string extra = outs;
    for (int i = 0; i < 16; ++i) extra += "out n=" + std::to_string(i) + " set=mains2 role=sub label=\"\"\n";
    std::string over = replaced(good, "set id=phones", "set id=mains2 kind=speakers level_db=-1.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full gain_db=-1.0\nset id=x2 kind=speakers level_db=-1.0 trim_db=0.0 dim=0 mute=0 fold=full folds=full gain_db=-1.0\nset id=phones");
    const std::size_t a = over.find("out n=");
    over.replace(a, over.find("solo=") - a, extra);
    check(ok(over), "64 out lines");
    over = replaced(over, "solo=", "out n=0 set=x2 role=speaker label=\"\"\nsolo=");
    check(!ok(over), "65 out lines are refused");
}

void test_hostile_files(const std::string& root, const std::string& good) {
    const std::string dir = root + "/hostile";
    ::mkdir(dir.c_str(), 0755);
    std::string text;
    std::string reason;
    check(m::read_file(dir + "/nothing", m::kLimitsCap, text, reason) == m::Read::absent, "a missing file is absent");
    put(dir + "/good", good);
    check(m::read_file(dir + "/good", m::kLimitsCap, text, reason) == m::Read::ok && text == good, "a regular file is read whole");
    check(::symlink((dir + "/good").c_str(), (dir + "/link").c_str()) == 0, "the link is made");
    check(m::read_file(dir + "/link", m::kLimitsCap, text, reason) == m::Read::invalid, "a symbolic link is invalid (" + reason + ")");
    ::mkfifo((dir + "/fifo").c_str(), 0644);
    check(m::read_file(dir + "/fifo", m::kLimitsCap, text, reason) == m::Read::invalid, "a FIFO is invalid, and never blocks");
    ::mkdir((dir + "/directory").c_str(), 0755);
    check(m::read_file(dir + "/directory", m::kLimitsCap, text, reason) == m::Read::invalid, "a directory is invalid");
    put(dir + "/big", std::string(8193, 'x'));
    check(m::read_file(dir + "/big", m::kLimitsCap, text, reason) == m::Read::invalid, "8193 bytes is over the cap");
    put(dir + "/cap", std::string(8192, 'x'));
    check(m::read_file(dir + "/cap", m::kLimitsCap, text, reason) == m::Read::ok && text.size() == 8192, "8192 bytes is read");
    check(m::read_file(dir + "/cap", m::kStateCap, text, reason) == m::Read::ok, "a state reader takes 8192 bytes");
    put(dir + "/big2", std::string(32769, 'x'));
    check(m::read_file(dir + "/big2", m::kStateCap, text, reason) == m::Read::invalid, "32769 bytes is over the state cap");
    put(dir + "/cap2", std::string(32768, 'x'));
    check(m::read_file(dir + "/cap2", m::kStateCap, text, reason) == m::Read::ok && text.size() == 32768,
          "32768 bytes is the state and status cap");
    check(m::kStatusCap == 32768 && m::kLimitsCap == 8192, "the caps of MONITOR-FILES.md");
    check(m::write_file(dir + "/written", "hello\n") && slurp(dir + "/written") == "hello\n", "the writer writes");
    struct stat info {};
    ::stat((dir + "/written").c_str(), &info);
    check((info.st_mode & 0777) == 0644, "the writer's file is 0644 whatever the umask");
    check(!m::write_file(dir + "/no/such/dir/file", "x"), "the writer reports a failure");
    // Nothing left behind: only the files made here.
    std::FILE* list = ::popen(("ls -A '" + dir + "' | grep -c '^\\.' || true").c_str(), "r");
    char count[16]{};
    if (list != nullptr) {
        if (std::fgets(count, sizeof count, list) == nullptr) count[0] = '\0';
        ::pclose(list);
    }
    check(std::string(count) == "0\n", "the writer leaves no temporary file");
}

// ---- resolve --------------------------------------------------------------------

m::State state_of(const std::string& text) {
    std::string reason;
    auto state = m::parse_state(text, reason);
    if (!state) {
        std::printf("FIXTURE: state refused: %s\n", reason.c_str());
        std::exit(2);
    }
    return *state;
}

m::Limits limits_of(const std::string& text) {
    std::string reason;
    auto limits = m::parse_limits(text, reason);
    if (!limits) {
        std::printf("FIXTURE: limits refused: %s\n", reason.c_str());
        std::exit(2);
    }
    return *limits;
}

void test_resolve() {
    const DspStage stage = DspStage::load(monitored());
    const usb16x16::MonitorTopology& topology = stage.monitor();
    const m::Limits open = limits_of(limits_text());
    const std::vector<SetLine> three = {{"mains", "-18.5"}, {"nearfield", "-24.0", "-1.5"}, {"phones", "-30.0"}};

    const auto floor = m::resolve(topology, state_of(state_text(1, "mains", {{"mains", "-96.0"}})), open);
    check(floor.gain[0] > 0 && near(floor.gain[0], db_gain(-96.0)), "minimum level is attenuation, not mute");
    check(near(floor.gain[2], db_gain(-96.0)), "sub tracks the -96 dB floor");

    // active=mains: mains and phones play, nearfield is silent, the shared sub follows mains.
    auto r = m::resolve(topology, state_of(state_text(1, "mains", three)), open);
    check(near(r.gain[0], db_gain(-18.5)) && near(r.gain[1], db_gain(-18.5)), "a set plays at its level");
    check(near(r.gain[2], db_gain(-18.5)), "a shared sub follows the active set");
    check(r.gain[3] == 0.0 && r.gain[4] == 0.0, "a speakers set that is not active is silent");
    check(near(r.gain[14], db_gain(-30.0)), "headphones ignore active");
    for (std::size_t n = 5; n < 14; ++n) check(r.gain[n] == 1.0, "an output in no set is untouched (" + std::to_string(n) + ")");
    check(r.sets[1].total == -255 && !r.sets[1].playing, "level plus trim, and not playing when not active");

    r = m::resolve(topology, state_of(state_text(1, "nearfield", three)), open);
    check(near(r.gain[2], db_gain(-25.5)) && r.gain[0] == 0.0 && near(r.gain[3], db_gain(-25.5)),
          "active nearfield: the shared sub follows nearfield");
    r = m::resolve(topology, state_of(state_text(1, "all", three)), open);
    check(near(r.gain[2], db_gain(-18.5)) && near(r.gain[0], db_gain(-18.5)) && near(r.gain[3], db_gain(-25.5)),
          "active all: every set plays, the sub follows the loudest of its sets (mains)");
    check(r.scope[2] == 0, "under all the sub's solo scope is the set whose gain it took");
    // A muted mains under all: the sub plays at nearfield's gain, in nearfield's scope.
    r = m::resolve(topology,
                   state_of(state_text(1, "all", {{"mains", "-18.5", "0.0", 0, 1}, {"nearfield", "-24.0", "-1.5"}, {"phones", "-30.0"}})),
                   open);
    check(r.gain[0] == 0.0 && near(r.gain[2], db_gain(-25.5)) && near(r.gain[3], db_gain(-25.5)) && r.scope[2] == 1,
          "under all a muted set does not silence a sub another playing set shares");
    // Nearfield louder than mains: the sub takes nearfield's gain.
    r = m::resolve(topology, state_of(state_text(1, "all", {{"mains", "-30.0"}, {"nearfield", "-12.0"}, {"phones", "-30.0"}})), open);
    check(near(r.gain[2], db_gain(-12.0)) && near(r.gain[0], db_gain(-30.0)) && r.scope[2] == 1,
          "under all the sub takes the largest gain among its sets");
    // A tie goes to the first of its sets.
    r = m::resolve(topology, state_of(state_text(1, "all", {{"mains", "-20.0"}, {"nearfield", "-20.0"}, {"phones", "-30.0"}})), open);
    check(near(r.gain[2], db_gain(-20.0)) && r.scope[2] == 0, "a tie under all: the first of its sets");
    // Both muted: silent, scope the first.
    r = m::resolve(topology,
                   state_of(state_text(1, "all", {{"mains", "-20.0", "0.0", 0, 1}, {"nearfield", "-20.0", "0.0", 0, 1}, {"phones", "-30.0"}})),
                   open);
    check(r.gain[2] == 0.0 && r.scope[2] == 0, "every set of the sub muted: the sub is silent");
    // The solo scope follows: with mains muted a nearfield solo silences the
    // sub (it is nearfield's now); with mains louder it does not.
    r = m::resolve(topology,
                   state_of(state_text(1, "all", {{"mains", "-18.5", "0.0", 0, 1}, {"nearfield", "-24.0", "-1.5"}, {"phones", "-30.0"}},
                                       flags_with({3}))),
                   open);
    check(r.gain[2] == 0.0 && near(r.gain[3], db_gain(-25.5)) && r.gain[4] == 0.0,
          "under all the sub is in the solo scope of the set it follows");
    r = m::resolve(topology, state_of(state_text(1, "all", three, flags_with({3}))), open);
    check(near(r.gain[2], db_gain(-18.5)) && near(r.gain[3], db_gain(-25.5)) && r.gain[4] == 0.0,
          "a nearfield solo under all leaves the sub that follows mains alone");
    // A single active set keeps the rule: that set's gain, or 0.
    r = m::resolve(topology,
                   state_of(state_text(1, "mains", {{"mains", "-18.5", "0.0", 0, 1}, {"nearfield", "-24.0", "-1.5"}, {"phones", "-30.0"}})),
                   open);
    check(r.gain[2] == 0.0 && r.scope[2] == 0, "a muted active set still silences its sub");
    r = m::resolve(topology, state_of(state_text(1, "phones", three)), open);
    check(r.active == 0 && near(r.gain[0], db_gain(-18.5)) && r.gain[3] == 0.0,
          "a headphones set named active is taken as the first speakers set");
    auto with_studio = three;
    with_studio.push_back({"studio", "0.0"});
    r = m::resolve(topology, state_of(state_text(1, "studio", with_studio)), open);
    check(r.active == 0 && r.gain[3] == 0.0 && near(r.gain[0], db_gain(-18.5)),
          "an active set the preset lacks is the first speakers set; its line is ignored");

    // Clamps: level to max_db, level + trim to max_db, never above 0 dB.
    const m::Limits capped = limits_of(limits_text("-6.0"));
    r = m::resolve(topology, state_of(state_text(1, "all", {{"mains", "-3.0"}, {"nearfield", "-10.0", "12.0"}, {"phones", "-20.0", "3.0"}})),
                   capped);
    check(r.sets[0].level == -60 && r.sets[0].total == -60 && near(r.gain[0], db_gain(-6.0)), "a level is clamped to max_db");
    check(r.sets[1].total == -60 && near(r.gain[3], db_gain(-6.0)), "level plus trim is clamped to max_db");
    check(r.sets[2].total == -170, "a trim within max_db applies");
    r = m::resolve(topology, state_of(state_text(1, "all", {{"mains", "0.0", "12.0"}})), open);
    check(r.sets[0].total == 0 && r.gain[0] == 1.0, "never above 0 dB, whatever the trim");
    for (const double g : r.gain) check(g >= 0.0 && g <= 1.0, "every gain in [0, 1]");

    // Dim, mute, a missing set at its reference, folds.
    r = m::resolve(topology,
                   state_of(state_text(1, "all", {{"mains", "-18.5", "0.0", 1, 0, "mono"}, {"phones", "-30.0", "0.0", 0, 1, "mono"}},
                                       kZeros, kZeros, "-20.0")),
                   limits_of(limits_text("-6.0", "last", "-30.0", "ref id=nearfield level_db=-24.0 note=\"\"\n")));
    check(r.sets[0].total == -385 && near(r.gain[0], db_gain(-38.5)), "dim adds dim_db to the total");
    check(r.sets[2].mute && r.gain[14] == 0.0 && r.gain[15] == 0.0 && !r.sets[2].playing, "a muted set is silent");
    check(r.sets[1].level == -240 && r.sets[1].trim == 0 && near(r.gain[3], db_gain(-24.0)),
          "a set with no state line plays at its reference");
    check(r.sets[0].fold == 1 && r.sets[2].fold == 0 && r.sets[1].fold == 0, "a fold the set offers, else full");
    r = m::resolve(topology, state_of(state_text(1, "all", {{"mains", "-18.5", "0.0", 0, 0, "stereo"}})), capped);
    check(r.sets[0].fold == 0 && r.sets[1].level == -100 && r.sets[1].total == -100,
          "an unknown fold is full; a set with no ref plays at -10.0");

    // Subs, output mute, solo scoped to one set.
    r = m::resolve(topology, state_of(state_text(1, "all", three, kZeros, kZeros, "-20.0", "off")), open);
    check(r.gain[2] == 0.0 && near(r.gain[0], db_gain(-18.5)), "subs off silences the subs only");
    r = m::resolve(topology, state_of(state_text(1, "all", three, kZeros, flags_with({1, 6, 14}))), open);
    check(r.gain[1] == 0.0 && r.gain[14] == 0.0 && near(r.gain[0], db_gain(-18.5)) && r.gain[6] == 1.0,
          "an output mute silences its output; one in no set is untouched");
    r = m::resolve(topology, state_of(state_text(1, "all", three, flags_with({0, 7}))), open);
    check(near(r.gain[0], db_gain(-18.5)) && r.gain[1] == 0.0 && r.gain[2] == 0.0,
          "a solo silences the rest of its set, its sub too");
    check(near(r.gain[3], db_gain(-25.5)) && near(r.gain[14], db_gain(-30.0)) && r.gain[7] == 1.0,
          "a solo is scoped to its set: other sets play, an output in no set is untouched");
    r = m::resolve(topology, state_of(state_text(1, "nearfield", three, flags_with({3}))), open);
    check(near(r.gain[3], db_gain(-25.5)) && r.gain[4] == 0.0 && r.gain[2] == 0.0 && near(r.gain[14], db_gain(-30.0)),
          "a nearfield solo silences nearfield and the sub it shares, not the headphones");
    r = m::resolve(topology, state_of(state_text(1, "nearfield", three, flags_with({2}))), open);
    check(near(r.gain[2], db_gain(-25.5)) && r.gain[3] == 0.0 && r.gain[4] == 0.0, "a soloed shared sub plays alone in the active set");
    r = m::resolve(topology, state_of(state_text(1, "mains", three, flags_with({3}))), open);
    check(near(r.gain[0], db_gain(-18.5)) && near(r.gain[2], db_gain(-18.5)), "a solo in an inactive set does not touch the active one");
}

void test_ramp_choice() {
    const DspStage stage = DspStage::load(monitored());
    const auto& topology = stage.monitor();
    const m::Limits open = limits_of(limits_text());
    const std::vector<SetLine> three = {{"mains", "-18.5"}, {"nearfield", "-24.0"}, {"phones", "-30.0"}};
    const auto base = m::resolve(topology, state_of(state_text(1, "all", three)), open);
    const auto all_are = [](const std::array<std::uint32_t, kChannels>& ramps, std::uint32_t value) {
        for (const auto r : ramps) {
            if (r != value) return false;
        }
        return true;
    };
    auto levels = three;
    levels[0].level = "-12.0";
    levels[2].trim = "3.0";
    auto ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", levels)), open), false, 48000);
    check(all_are(ramps, 1920), "levels and trims only: 40 ms");
    auto muted = three;
    muted[1].mute = 1;
    ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", muted)), open), false, 48000);
    check(ramps[3] == 480 && ramps[4] == 480 && ramps[0] == 1920 && ramps[14] == 1920, "a set mute: 10 ms on that set");
    auto mixed = muted;
    mixed[0].level = "-12.0";
    ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", mixed)), open), false, 48000);
    check(ramps[3] == 480 && ramps[0] == 1920, "a mute here and a level there: each output its own ramp");
    auto folded = three;
    folded[0].fold = "mono";
    ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", folded)), open), false, 48000);
    check(ramps[0] == 480 && ramps[3] == 1920, "a fold: 10 ms on that set");
    ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", three, flags_with({0}))), open), false, 48000);
    check(ramps[0] == 480 && ramps[1] == 480 && ramps[2] == 480 && ramps[3] == 1920, "a solo: 10 ms on its set");
    ramps = m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", three, kZeros, flags_with({14}))), open), false, 48000);
    check(ramps[14] == 480 && ramps[15] == 1920, "an output mute: 10 ms on that output");
    for (const auto& changed : {state_text(2, "mains", three), state_text(2, "all", three, kZeros, kZeros, "-10.0"),
                                state_text(2, "all", three, kZeros, kZeros, "-20.0", "off")}) {
        ramps = m::ramp_frames(base, m::resolve(topology, state_of(changed), open), false, 48000);
        check(all_are(ramps, 480), "active, dim_db or subs: 10 ms everywhere");
    }
    check(all_are(m::ramp_frames(base, base, true, 48000), 480), "a limits change: 10 ms everywhere");
    check(all_are(m::ramp_frames(base, m::resolve(topology, state_of(state_text(2, "all", levels)), open), false, 96000), 3840),
          "the ramps follow the rate");
}

// ---- the control ----------------------------------------------------------------

void test_applied_status_and_retry(const std::string& root, const std::vector<std::string>& examples) {
    Rig rig(root, "applied");
    put(rig.paths.limits, limits_text());
    put(rig.paths.state, state_text(5, "mains", {{"mains", "-18.5"}, {"nearfield", "-24.0", "-1.5", 0, 0, "stereo"}, {"phones", "-30.0"}}));
    rig.control->poll(100 * kMs);
    check(rig.control->mode() == m::Mode::applied && rig.control->seq() == 5u && rig.control->applied() == 1,
          "a valid state file is applied at the first poll");
    check(rig.control->publishes() == 1 && near(rig.control->published().gain[0], db_gain(-18.5)) &&
              rig.control->published().gain[3] == 0.0 && rig.control->published().gain[7] == 1.0,
          "and published at once");
    const m::Status status = rig.status();
    check(status.gen == 1 && status.seq == 5u && status.mode == m::Mode::applied && status.active == "mains" && status.t_us == 100000,
          "the status header");
    check(status.sets.size() == 3 && status.sets[0].gain == -185 && !status.sets[1].gain && status.sets[1].fold == "stereo" &&
              status.sets[1].folds == std::vector<std::string>{"full", "stereo"} && status.sets[2].headphones &&
              status.sets[2].folds == std::vector<std::string>{"full"},
          "the status sets: gains, -inf for a set not playing, the folds offered");
    check(status.outs.size() == 8 && status.outs[2].n == 2 && status.outs[2].sub && status.outs[2].set == "mains" &&
              status.outs[3].n == 2 && status.outs[3].set == "nearfield" && status.outs[0].label == "L",
          "the status outputs: the shared sub once per set");
    check(status.outs[2].label == "Sub 'big' / one", "a label's quote and backslash are replaced");
    // The same line kinds, in the same order, as the contract's example.
    const auto kinds = [](const std::string& text) {
        std::string out;
        std::size_t at = 0;
        while (at < text.size()) {
            const std::size_t end = text.find('\n', at);
            const std::string line = text.substr(at, end - at);
            const std::string head = line.substr(0, line.find_first_of(" ="));
            if (out.empty() || out.substr(out.rfind(',') + 1) != head) out += "," + head;
            at = end + 1;
        }
        return out;
    };
    if (examples.size() == 3) check(kinds(slurp(rig.paths.status)) == kinds(examples[2]), "the status has the example's shape");
    check(m::render_status(status) == slurp(rig.paths.status), "the status round-trips through its own parser");

    // Unchanged: no rewrite.
    rig.control->poll(110 * kMs);
    rig.control->poll(120 * kMs);
    check(rig.control->status_gen() == 1, "no change, no rewrite");
    // The same state with a new seq: the status changes (seq), the gains do not.
    put(rig.paths.state, state_text(6, "mains", {{"mains", "-18.5"}, {"nearfield", "-24.0", "-1.5", 0, 0, "stereo"}, {"phones", "-30.0"}}));
    rig.control->poll(130 * kMs);
    check(rig.control->status_gen() == 2 && rig.status().seq == 6u && rig.control->publishes() == 1,
          "a new seq rewrites the status and publishes nothing");

    // Invalid: refused, the state in force stays.
    put(rig.paths.state, "MONITOR-STATE v=1 seq=7\nactive=mains\nend\n");
    rig.control->poll(140 * kMs);
    check(rig.control->mode() == m::Mode::refused && !rig.control->reason().empty() && rig.control->refused() == 1,
          "an invalid state file is refused");
    check(rig.control->publishes() == 1 && rig.control->state().seq == 6, "the previous state stays in force");
    const m::Status refused = rig.status();
    check(refused.mode == m::Mode::refused && refused.seq == 6u && !refused.reason.empty() && refused.sets[0].gain == -185,
          "the status says refused, with the last valid seq and its levels");

    // Previous update not yet taken: retried, always with the newest state.
    rig.take();
    put(rig.paths.state, state_text(8, "mains", {{"mains", "-10.0"}, {"phones", "-30.0"}}));
    rig.control->poll(150 * kMs);
    check(rig.control->publishes() == 2 && rig.control->mode() == m::Mode::applied, "a valid file after a refusal is applied");
    put(rig.paths.state, state_text(9, "mains", {{"mains", "-12.0"}, {"phones", "-30.0"}}));
    rig.control->poll(160 * kMs);
    check(rig.control->publishes() == 2, "a publish waits while the previous one is not taken");
    put(rig.paths.state, state_text(10, "mains", {{"mains", "-14.0"}, {"phones", "-30.0"}}));
    rig.control->poll(170 * kMs);
    check(rig.control->publishes() == 2, "still waiting");
    rig.take();
    rig.control->poll(180 * kMs);
    check(rig.control->publishes() == 3 && near(rig.control->published().gain[0], db_gain(-14.0)),
          "once taken, the newest state is published, not the one that waited");
    check(rig.control->published().ramp_frames[0] == 1920, "a level change ramps over 40 ms");
    rig.take();
    // A level then a mute before either is taken: the mute's 10 ms is kept for the muted set.
    put(rig.paths.state, state_text(11, "mains", {{"mains", "-14.0"}, {"phones", "-30.0", "0.0", 0, 1}}));
    rig.control->poll(190 * kMs);
    put(rig.paths.state, state_text(12, "mains", {{"mains", "-16.0"}, {"phones", "-30.0", "0.0", 0, 1}}));
    rig.control->poll(200 * kMs);   // the mute published at 190; this one waits
    rig.take();
    rig.control->poll(210 * kMs);
    check(rig.control->published().gain[14] == 0.0 && rig.control->published().ramp_frames[0] == 1920,
          "after a published mute, a level change is a level ramp");
}

void test_unpublished_mute_keeps_fast_ramp(const std::string& root) {
    Rig rig(root, "fastkeep");
    put(rig.paths.state, state_text(1, "mains", {{"mains", "-14.0"}, {"phones", "-30.0"}}));
    rig.control->poll(10 * kMs);   // published, not taken
    put(rig.paths.state, state_text(2, "mains", {{"mains", "-14.0"}, {"phones", "-30.0", "0.0", 0, 1}}));
    rig.control->poll(20 * kMs);   // the mute waits
    put(rig.paths.state, state_text(3, "mains", {{"mains", "-16.0"}, {"phones", "-30.0", "0.0", 0, 1}}));
    rig.control->poll(30 * kMs);   // a level change on top
    rig.take();
    rig.control->poll(40 * kMs);
    check(rig.control->published().gain[14] == 0.0 && rig.control->published().ramp_frames[14] == 480 &&
              rig.control->published().ramp_frames[0] == 1920,
          "a mute not yet published keeps its 10 ms when a level change lands on top of it");
}

void test_set_switch(const std::string& root) {
    Rig rig(root, "switch");
    const std::vector<SetLine> three = {{"mains", "-18.5"}, {"nearfield", "-24.0"}, {"phones", "-30.0"}};
    put(rig.paths.state, state_text(1, "mains", three));
    rig.control->poll(0);
    rig.take();
    const auto before = rig.control->published();
    put(rig.paths.state, state_text(2, "nearfield", three));
    rig.control->poll(10 * kMs);
    const auto first = rig.control->published();
    check(rig.control->publishes() == 2 && rig.control->switching(), "a switch publishes its first step");
    check(first.gain[0] == 0.0 && first.gain[1] == 0.0 && first.gain[3] == 0.0 && first.gain[4] == 0.0,
          "first step: the old set goes down and the new one has not come up");
    check(near(first.gain[2], std::min(before.gain[2], db_gain(-24.0))) && near(first.gain[14], db_gain(-30.0)),
          "first step: each output at min(old, new); the headphones untouched");
    for (const auto r : first.ramp_frames) check(r == 480, "the first step is a 10 ms ramp");
    rig.control->poll(30 * kMs);
    check(rig.control->publishes() == 2, "the second step waits for the first to be taken");
    rig.take();
    rig.control->poll(40 * kMs);   // seen taken here
    rig.control->poll(45 * kMs);
    check(rig.control->publishes() == 2, "and then for 10 ms after it was seen taken");
    rig.control->poll(50 * kMs);
    const auto second = rig.control->published();
    check(rig.control->publishes() == 3 && !rig.control->switching(), "the second step at 10 ms");
    check(near(second.gain[3], db_gain(-24.0)) && near(second.gain[2], db_gain(-24.0)) && second.gain[0] == 0.0,
          "second step: the new set at its level");
    for (const auto r : second.ramp_frames) check(r == 480, "the second step is a 10 ms ramp");
    check(rig.status().active == "nearfield" && rig.status().sets[1].gain == -240, "the status says nearfield");

    // A change during the wait replaces the final target.
    rig.take();
    put(rig.paths.state, state_text(3, "mains", three));
    rig.control->poll(60 * kMs);
    check(rig.control->publishes() == 4 && rig.control->switching(), "back to mains: first step");
    rig.take();
    rig.control->poll(65 * kMs);
    auto louder = three;
    louder[0].level = "-12.0";
    put(rig.paths.state, state_text(4, "mains", louder));
    rig.control->poll(70 * kMs);
    check(rig.control->publishes() == 4, "a level change during the wait publishes nothing that goes up");
    rig.control->poll(75 * kMs);
    check(rig.control->publishes() == 5 && near(rig.control->published().gain[0], db_gain(-12.0)),
          "the final step carries the newest level, on the first step's schedule");
    // A change during the wait that lowers something: a new first step, and the wait starts again.
    rig.take();
    put(rig.paths.state, state_text(5, "nearfield", louder));
    rig.control->poll(80 * kMs);
    rig.take();
    rig.control->poll(85 * kMs);
    auto quieter = louder;
    quieter[2].level = "-40.0";
    put(rig.paths.state, state_text(6, "nearfield", quieter));
    rig.control->poll(90 * kMs);
    check(rig.control->publishes() == 7 && near(rig.control->published().gain[14], db_gain(-40.0)) &&
              rig.control->published().gain[3] == 0.0,
          "a lower level during the wait goes down at once, the new set still down");
    rig.take();
    rig.control->poll(95 * kMs);
    check(rig.control->publishes() == 7, "the wait restarts from that step's take");
    rig.control->poll(105 * kMs);
    check(rig.control->publishes() == 8 && near(rig.control->published().gain[3], db_gain(-24.0)), "then the final step");
    // all -> one set: the others go down first, the one that stays is not dipped.
    rig.take();
    put(rig.paths.state, state_text(7, "all", quieter));
    rig.control->poll(110 * kMs);
    check(rig.control->publishes() == 9 && !rig.control->switching() && near(rig.control->published().gain[3], db_gain(-24.0)) &&
              near(rig.control->published().gain[0], db_gain(-12.0)),
          "to all: nothing goes down, so the new gains go out at once and the staying set is not dipped");
}

void test_start_rules(const std::string& root) {
    const std::vector<SetLine> remembered = {{"mains", "-18.0", "1.0", 1, 0, "mono"}, {"nearfield", "-22.0", "0.0", 0, 1}};
    const std::string saved = state_text(30, "nearfield", remembered, flags_with({0}), flags_with({15}), "-15.0", "off");
    {
        Rig rig(root, "start-defaults");
        rig.control->poll(1 * kMs);
        const m::Status status = rig.status();
        check(rig.control->mode() == m::Mode::start && status.mode == m::Mode::start && !status.seq,
              "no state file and no copy: state=start, seq=none");
        check(status.active == "mains" && status.dim_db == -200 && status.subs, "the defaults: the first speakers set active");
        check(status.sets[0].level == -300 && status.sets[1].level == -300 && status.sets[2].level == -300,
              "every set at start_db (defaults: start=last, -30.0)");
        check(rig.control->publishes() == 1 && near(rig.control->published().gain[0], db_gain(-30.0)), "and published");
    }
    {
        Rig rig(root, "start-last");
        put(rig.paths.limits, limits_text("-10.0", "last", "-40.0"));
        put(rig.paths.saved, saved);
        rig.control->poll(1 * kMs);
        const m::Status status = rig.status();
        check(status.mode == m::Mode::start && status.active == "nearfield" && status.dim_db == -150 && !status.subs,
              "start=last: the remembered copy");
        check(status.sets[0].level == -180 && status.sets[0].trim == 10 && status.sets[0].dim && status.sets[0].fold == "mono" &&
                  status.sets[1].mute && status.sets[2].level == -400,
              "start=last: the copy's sets; a set it lacks at start_db");
        check(!status.solo[0] && status.out_mute[15], "start=last: the copy's solo is ignored, its mutes kept");
    }
    {
        Rig rig(root, "start-last-none");
        put(rig.paths.limits, limits_text("-20.0", "last", "-10.0"));
        rig.control->poll(1 * kMs);
        check(rig.status().sets[0].level == -200, "start=last with no copy: start_db clamped to max_db");
    }
    {
        Rig rig(root, "start-reference");
        put(rig.paths.limits, limits_text("-20.0", "reference", "-40.0", "ref id=mains level_db=-25.0 note=\"\"\nref id=nearfield level_db=-10.0 note=\"\"\n"));
        put(rig.paths.saved, saved);
        rig.control->poll(1 * kMs);
        const m::Status status = rig.status();
        check(status.sets[0].level == -250 && status.sets[1].level == -200 && status.sets[2].level == -200,
              "start=reference: each set's reference, clamped (phones: -10.0 clamped to -20.0)");
        check(status.sets[0].dim && status.sets[1].mute && status.active == "nearfield" && !status.solo[0],
              "start=reference: the copy for everything but levels");
    }
    {
        Rig rig(root, "start-fixed");
        put(rig.paths.limits, limits_text("-12.0", "fixed", "-6.0"));
        put(rig.paths.saved, saved);
        rig.control->poll(1 * kMs);
        const m::Status status = rig.status();
        check(status.sets[0].level == -120 && status.sets[1].level == -120 && status.sets[0].dim,
              "start=fixed: start_db clamped, the copy for the rest");
    }
    {
        Rig rig(root, "start-fixed-none");
        put(rig.paths.limits, limits_text("0.0", "fixed", "-45.0"));
        rig.control->poll(1 * kMs);
        check(rig.status().sets[1].level == -450 && rig.status().active == "mains", "start=fixed with no copy");
    }
    {
        Rig rig(root, "start-invalid");
        put(rig.paths.saved, saved);
        put(rig.paths.state, "garbage\n");
        rig.control->poll(1 * kMs);
        const m::Status status = rig.status();
        check(status.mode == m::Mode::start && status.reason.find("state file refused") == 0 && status.active == "nearfield",
              "an invalid state file at the first poll: the start rule, with the reason");
        put(rig.paths.state, "MONITOR-STATE v=1 seq=x\n");
        rig.control->poll(2 * kMs);
        check(rig.status().mode == m::Mode::start && rig.control->refused() == 2, "it stays start through another invalid file");
        put(rig.paths.state, state_text(31, "mains", {{"mains", "-9.0"}}));
        rig.control->poll(3 * kMs);
        check(rig.status().mode == m::Mode::applied && rig.status().seq == 31u && rig.status().reason.empty(),
              "and becomes applied at the first valid one");
    }
    {
        Rig rig(root, "start-badcopy");
        put(rig.paths.saved, replaced(saved, "end\n", "end\nmore\n"));
        rig.control->poll(1 * kMs);
        check(rig.status().active == "mains" && rig.status().sets[0].level == -300, "an invalid copy is no copy");
    }
    {
        Rig rig(root, "start-linkcopy");
        put(rig.directory + "/real", saved);
        check(::symlink((rig.directory + "/real").c_str(), rig.paths.saved.c_str()) == 0, "the link is made");
        rig.control->poll(1 * kMs);
        check(rig.status().active == "mains", "a copy that is a link is no copy");
    }
    {
        Rig rig(root, "start-later");
        put(rig.paths.saved, saved);
        put(rig.paths.state, state_text(40, "mains", {{"mains", "-9.0"}}));
        rig.control->poll(1 * kMs);
        check(rig.status().mode == m::Mode::applied && rig.status().active == "mains",
              "with a valid state file the copy is not read");
    }
}

void test_limits_follow(const std::string& root) {
    Rig rig(root, "limits");
    put(rig.paths.state, state_text(1, "mains", {{"mains", "-3.0"}, {"phones", "-2.0"}}));
    rig.control->poll(1 * kMs);
    check(near(rig.control->published().gain[0], db_gain(-3.0)), "no limits file: max_db 0.0");
    rig.take();
    put(rig.paths.limits, limits_text("-10.0"));
    rig.control->poll(2 * kMs);
    check(near(rig.control->published().gain[0], db_gain(-10.0)) && rig.control->published().ramp_frames[0] == 480 &&
              rig.status().sets[0].level == -100,
          "a lower max_db lowers a set at once, 10 ms");
    rig.take();
    put(rig.paths.limits, "MONITOR-LIMITS v=1\nmax_db=-99.0\n");
    rig.control->poll(3 * kMs);
    check(!rig.control->limits_valid() && near(rig.control->published().gain[0], db_gain(-3.0)), "an invalid limits file is the defaults");
    rig.take();
    put(rig.paths.limits, limits_text("-10.0"));
    rig.control->poll(4 * kMs);
    rig.take();
    ::unlink(rig.paths.limits.c_str());
    rig.control->poll(5 * kMs);
    check(near(rig.control->published().gain[0], db_gain(-3.0)), "a limits file removed is the defaults");
}

void test_folds_reach_the_stage(const std::string& root) {
    Rig rig(root, "folds");
    put(rig.paths.state, state_text(1, "all", {{"mains", "-6.0", "0.0", 0, 0, "mono"}, {"nearfield", "-6.0", "0.0", 0, 0, "stereo"}}));
    rig.control->poll(1 * kMs);
    std::vector<float> block(kChannels, 0.0F);
    rig.stage.process(block.data(), 1);
    check(rig.stage.fold_crossfading(0) && rig.stage.fold_crossfading(1) && !rig.stage.fold_crossfading(2),
          "the folds asked for are requested of the stage");
    put(rig.paths.state, state_text(2, "all", {{"mains", "-6.0", "0.0", 0, 0, "5.1"}, {"nearfield", "-6.0"}}));
    rig.control->poll(2 * kMs);
    std::vector<float> long_block(kChannels * 1000, 0.0F);
    rig.stage.process(long_block.data(), 1000);
    rig.stage.process(long_block.data(), 1000);
    check(rig.stage.fold(0) == 0 && rig.stage.fold(1) == 0, "a fold the set lacks is full");
}

// The reserved fold `off` (phase 3, step 6): engaged on a speakers set that is
// not selected, never listed, never taken from the state file.
void test_off_fold(const std::string& root) {
    DspStage stage = DspStage::load(monitored_off());
    const usb16x16::MonitorTopology& topology = stage.monitor();
    const std::size_t mains_off = topology.fold_index(0, "off"), near_off = topology.fold_index(1, "off");
    check(mains_off == 2 && near_off == 2, "the fixture's off folds load, last in each set");
    std::string reason;
    const auto limits = m::parse_limits(limits_text(), reason);
    const std::vector<SetLine> three = {{"mains", "-18.0", "0.0", 0, 0, "mono"}, {"nearfield", "-18.0"}, {"phones", "-30.0"}};
    auto r = m::resolve(topology, *m::parse_state(state_text(1, "mains", three), reason), *limits);
    check(r.sets[0].fold == 1 && r.sets[0].engaged == 1 && r.sets[1].fold == 0 && r.sets[1].engaged == near_off &&
              r.sets[2].engaged == 0,
          "mains active: mains plays its fold, nearfield has off engaged, the headphones untouched");
    r = m::resolve(topology, *m::parse_state(state_text(1, "all", three), reason), *limits);
    check(r.sets[0].engaged == 1 && r.sets[1].engaged == 0, "all sets: nothing is off");
    auto muted = three;
    muted[0].mute = 1;
    r = m::resolve(topology, *m::parse_state(state_text(1, "mains", muted), reason), *limits);
    check(r.sets[0].engaged == 1 && r.sets[0].gain == 0.0 && r.sets[1].engaged == near_off,
          "a muted set keeps its fold: the gains mute it");
    auto asked = three;
    asked[1].fold = "off";
    r = m::resolve(topology, *m::parse_state(state_text(1, "nearfield", asked), reason), *limits);
    check(r.sets[1].fold == 0 && r.sets[1].engaged == 0 && r.sets[0].engaged == mains_off,
          "a state asking for off plays full; the set not playing has off");
    // A preset without `off` (one speakers set, or an older compiler): nothing to engage.
    DspStage plain = DspStage::load(monitored());
    r = m::resolve(plain.monitor(), *m::parse_state(state_text(1, "mains", three), reason), *limits);
    check(r.sets[1].engaged == 0, "without an off fold a set not playing keeps its fold");

    Rig rig(root, "off", monitored_off());
    put(rig.paths.state, state_text(1, "mains", three));
    rig.control->poll(0);
    rig.take();
    std::vector<float> block(kChannels * 1000, 0.0F);
    rig.stage.process(block.data(), 1000);
    check(rig.stage.fold(0) == 1 && rig.stage.fold(1) == near_off, "the stage plays mains' fold and nearfield's off");
    const m::Status status = rig.status();
    check(status.sets[0].folds == std::vector<std::string>{"full", "mono"} &&
              status.sets[1].folds == std::vector<std::string>{"full", "stereo"} && status.sets[1].fold == "full",
          "the status never lists off, and says the fold a set would play");
    const auto before = rig.control->published();
    put(rig.paths.state, state_text(2, "nearfield", three));
    rig.control->poll(10 * kMs);
    const auto first = rig.control->published();
    check(rig.control->switching() && rig.stage.fold_crossfading(0) == false, "the switch's first step is out");
    rig.stage.process(block.data(), 1);
    check(rig.stage.fold_crossfading(0) && rig.stage.fold_crossfading(1), "both folds move with the first step");
    rig.stage.process(block.data(), 1000);
    check(rig.stage.fold(0) == mains_off && rig.stage.fold(1) == 0, "mains to off, nearfield to its fold, within the first step");
    check(near(before.gain[2], db_gain(-18.0)) && near(first.gain[2], db_gain(-18.0)),
          "the shared sub holds its gain through the first step when both sets are at the same level");
    rig.take();
    rig.control->poll(20 * kMs);
    rig.control->poll(31 * kMs);
    check(!rig.control->switching() && near(rig.control->published().gain[2], db_gain(-18.0)) &&
              near(rig.control->published().gain[3], db_gain(-18.0)) && rig.control->published().gain[0] == 0.0,
          "the second step: nearfield up, mains down, the sub unchanged");
    put(rig.paths.state, state_text(3, "all", three));
    rig.control->poll(40 * kMs);
    rig.stage.process(block.data(), 1000);
    check(rig.stage.fold(0) == 1 && rig.stage.fold(1) == 0, "all sets: off released on both");
}

void test_idle(const std::string& root) {
    Rig rig(root, "idle", straight());
    put(rig.paths.state, state_text(1, "mains", {{"mains", "-6.0"}}));
    for (int i = 0; i < 5; ++i) rig.control->poll(i * kMs);
    const m::Status status = rig.status();
    check(rig.control->idle() && status.mode == m::Mode::idle && status.sets.empty() && status.outs.empty() && status.gen == 1,
          "a preset with no monitor section: one idle status, no set or out lines");
    check(status.reason == "the running preset has no monitor section" && status.active == "all", "the idle status says why");
    check(rig.control->publishes() == 0 && rig.gains->generation() == 0 && rig.control->applied() == 0,
          "and nothing is read or published");
    DspStage none;
    MonitorGains gains;
    m::MonitorControl unloaded(none, gains, {rig.directory + "/s", rig.directory + "/c", rig.directory + "/l",
                                             rig.directory + "/unloaded.status"},
                               48000);
    unloaded.poll(1);
    std::string reason;
    const auto parsed = m::parse_status(slurp(rig.directory + "/unloaded.status"), reason);
    check(parsed && parsed->mode == m::Mode::idle && parsed->reason == "no DSP preset", "no preset at all: idle too");
    // An idle status that could not be written is tried again.
    m::MonitorControl unwritable(none, gains, {"", "", "", rig.directory + "/missing/dir/status"}, 48000);
    unwritable.poll(1);
    unwritable.poll(2);
    check(unwritable.status_failures() == 2 && unwritable.status_gen() == 0, "an unwritable status is retried, gen unmoved");
}

}  // namespace

// ---- version 2: sources ------------------------------------------------------------

// The shape of MONITOR-FILES.md's version 2 examples: mains (0, 1, the sub 2
// shared with nearfield), nearfield (4, 5), phones (14, 15); the sources usb
// (the computer, 16 wide), stage (Dante 0..5) and talkback (Dante 14).
std::string sourced() {
    std::string text = straight();
    text.erase(text.size() - 4);
    text += "monitor 2\ninputs usb 16 net 16 ext 0\nsets 3\nset mains speakers\nset nearfield speakers\nset phones headphones\n"
            "outs 7\nout 0 speaker 0\nout 1 speaker 0\nout 2 sub 0 1\nout 4 speaker 1\nout 5 speaker 1\n"
            "out 14 speaker 2\nout 15 speaker 2\n"
            "label 0 L\nlabel 1 R\nlabel 2 Sub\nlabel 4 NF L\nlabel 5 NF R\nlabel 14 Phones L\nlabel 15 Phones R\n"
            "sources 3\nsource usb usb 16 16\n";
    for (std::size_t c = 0; c < kChannels; ++c) text += std::to_string(c) + " " + std::to_string(c) + " 1\n";
    text += "source stage net 6 6\n";
    for (std::size_t c = 0; c < 6; ++c) text += std::to_string(c) + " " + std::to_string(16 + c) + " 1\n";
    text += "source talkback net 1 2\n0 30 0.7071067811865476\n1 30 0.7071067811865476\n"
            "srclabel usb Computer\nsrclabel stage Stage 5.1\nsrclabel talkback Talkback\n"
            "offers 6\n0 0\n0 1\n1 0\n1 1\n2 0\n2 2\n"
            "expandsets 16\n0\n0\n0\n0\n1\n1\n0\n0\n0\n0\n0\n0\n0\n0\n2\n2\n"
            "folds 4\nfold 0 mono 2\n0 0 0.5\n0 1 0.5\nfold 0 off 1\n0 0 0\nfold 1 stereo 1\n3 3 1\nfold 1 off 1\n0 0 0\n";
    return text + "end\n";
}

std::vector<std::string> v2_examples(const std::string& path) {
    const std::string text = slurp(path);
    std::vector<std::string> blocks;
    const std::string open = "#### A version 2 file\n\n```\n";
    std::size_t at = 0;
    while ((at = text.find(open, at)) != std::string::npos) {
        at += open.size();
        const std::size_t end = text.find("```", at);
        blocks.push_back(text.substr(at, end - at));
        at = end;
    }
    return blocks;
}

struct V2Set {
    std::string id;
    std::string level{"-20.0"};
    int sum{0};
    int follow{0};
    int mute{0};
};

std::string state2_text(std::uint64_t seq, const std::string& active, const std::vector<V2Set>& sets,
                        const std::vector<std::pair<std::string, std::string>>& srcs,
                        const std::vector<std::tuple<std::string, std::string, std::string>>& sels) {
    std::string text = "MONITOR-STATE v=2 seq=" + std::to_string(seq) + "\nactive=" + active + "\ndim_db=-20.0\nsubs=on\n";
    for (const V2Set& s : sets) {
        text += "set id=" + s.id + " level_db=" + s.level + " trim_db=0.0 dim=0 mute=" + std::to_string(s.mute) +
                " fold=full sum=" + std::to_string(s.sum) + " follow=" + std::to_string(s.follow) + "\n";
    }
    for (const auto& [id, trim] : srcs) text += "src id=" + id + " trim_db=" + trim + "\n";
    for (const auto& [set, src, cue] : sels) text += "sel set=" + set + " src=" + src + " cue_db=" + cue + "\n";
    return text + "solo=" + kZeros + "\nmute=" + kZeros + "\nend\n";
}

std::string limits2_text(const std::string& max_db = "0.0", const std::string& src_max_db = "12.0") {
    return "MONITOR-LIMITS v=2\nmax_db=" + max_db + "\nsrc_max_db=" + src_max_db + "\nstart=last\nstart_db=-30.0\nlock=0\nend\n";
}

const std::vector<std::pair<std::string, std::string>> kSrcs = {{"usb", "0.0"}, {"stage", "-3.0"}, {"talkback", "0.0"}};

void test_v2_contract_examples(const std::vector<std::string>& examples) {
    check(examples.size() == 2, "MONITOR-FILES.md has its two version 2 examples");
    if (examples.size() != 2) return;
    std::string reason;
    const auto state = m::parse_state(examples[0], reason);
    check(state.has_value(), "the contract's version 2 state parses: " + reason);
    if (state) {
        check(state->version == 2 && state->seq == 43 && state->sets.size() == 3 && state->srcs.size() == 3 && state->sels.size() == 5,
              "the version 2 state's lines");
        check(!state->sets[0].sum && state->sets[1].sum && state->sets[2].sum && !state->sets[2].follow, "sum and follow");
        check(state->srcs[1].id == "stage" && state->srcs[1].trim == -30 && state->sels[3].cue == -60 && state->sels[4].cue == 30,
              "the trims and cues");
        check(m::render_state(*state) == examples[0], "the version 2 state renders back byte for byte");
    }
    const auto status = m::parse_status(examples[1], reason);
    check(status.has_value(), "the contract's version 2 status parses: " + reason);
    if (status) {
        check(status->version == 2 && status->net && status->sets.size() == 3 && status->srcs.size() == 3 && status->sels.size() == 5,
              "the version 2 status's lines");
        check(status->sets[1].sum && status->sets[1].sum_db == 46 && status->sets[2].sum_db == 56 && status->sets[0].sum_db == 0,
              "sum_db as the example's arithmetic says");
        check(status->srcs[1].dante && status->srcs[1].first == 0 && status->srcs[1].width == 6 &&
                  status->srcs[1].offer == std::vector<std::string>{"mains", "nearfield"} && status->srcs[0].offer.empty() &&
                  status->srcs[2].first == 14 && status->srcs[1].label == "Stage 5.1",
              "the status's src lines");
        check(m::render_status(*status) == examples[1], "the version 2 status renders back byte for byte");
    }
}

void test_v2_refusals(const std::vector<std::string>& examples, const std::vector<std::string>& v1_examples) {
    if (examples.size() != 2 || v1_examples.size() != 3) return;
    const std::string good = examples[0];
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"MONITOR-STATE v=2", "MONITOR-STATE v=3"},
        {" sum=0 follow=0\nset id=nearfield", " sum=0\nset id=nearfield"},
        {" sum=0 follow=0\nset id=nearfield", " follow=0 sum=0\nset id=nearfield"},
        {"sum=1 follow=0\nset id=phones", "sum=2 follow=0\nset id=phones"},
        {"src id=stage trim_db=-3.0", "src id=stage trim_db=-24.1"},
        {"src id=stage trim_db=-3.0", "src id=stage trim_db=12.1"},
        {"src id=stage trim_db=-3.0", "src id=usb trim_db=-3.0"},
        {"src id=stage trim_db=-3.0", "src id=Stage trim_db=-3.0"},
        {"sel set=phones src=talkback cue_db=3.0", "sel set=phones src=talkback cue_db=12.1"},
        {"sel set=phones src=talkback cue_db=3.0", "sel set=phones src=talkback cue_db=-60.1"},
        {"sel set=phones src=talkback cue_db=3.0", "sel set=phones src=other cue_db=3.0"},
        {"sel set=phones src=talkback cue_db=3.0", "sel set=other src=talkback cue_db=3.0"},
        {"sel set=phones src=talkback cue_db=3.0", "sel set=phones src=usb cue_db=3.0"},
        {"sel set=mains src=usb cue_db=0.0\nsel set=nearfield src=usb", "sel set=nearfield src=usb cue_db=0.0\nsel set=mains src=usb"},
        {"sel set=nearfield src=usb cue_db=0.0\nsel set=nearfield src=stage", "sel set=nearfield src=stage cue_db=0.0\nsel set=nearfield src=usb"},
        {"src id=usb trim_db=0.0\n", ""},
        {"sel set=mains src=usb cue_db=0.0\n", "sel set=mains src=usb cue_db=0.0\nsrc id=late trim_db=0.0\n"},
        {"src id=usb trim_db=0.0\n", "src id=usb trim_db=0.0\nset id=late level_db=-1.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0\n"},
    };
    for (const auto& [from, to] : bad) expect_state(replaced(good, from, to), false, "v2 '" + from + "' -> '" + to + "'");
    expect_state(replaced(good, "src id=stage trim_db=-3.0", "src id=stage trim_db=-24.0"), true, "a trim of -24.0");
    expect_state(replaced(good, "cue_db=3.0", "cue_db=-60.0"), true, "a cue of -60.0");
    // A version 1 file with a src line, and a version 1 set line with v2 fields, are invalid.
    expect_state(replaced(v1_examples[0], "solo=", "src id=usb trim_db=0.0\nsolo="), false, "a version 1 file with a src line");
    expect_state(replaced(v1_examples[0], "fold=full\nset id=nearfield", "fold=full sum=0 follow=0\nset id=nearfield"), false,
                 "a version 1 set line with sum and follow");
    // Twelve src lines, not thirteen; a selection of every pair is fine.
    std::vector<std::pair<std::string, std::string>> many;
    for (int i = 0; i < 12; ++i) many.emplace_back("s" + std::to_string(i), "0.0");
    expect_state(state2_text(1, "all", {{"a"}}, many, {}), true, "twelve sources");
    many.emplace_back("s12", "0.0");
    expect_state(state2_text(1, "all", {{"a"}}, many, {}), false, "thirteen sources");

    // Limits: v2 parses with src_max_db; v1 reads as 12.0; range 0.0..12.0.
    std::string reason;
    const auto v1 = m::parse_limits(v1_examples[1], reason);
    check(v1 && v1->version == 1 && v1->src_max_db == 120, "a version 1 limits file has src_max_db 12.0");
    const auto v2 = m::parse_limits(limits2_text("-6.0", "3.0"), reason);
    check(v2 && v2->version == 2 && v2->src_max_db == 30 && v2->max_db == -60, "a version 2 limits file: " + reason);
    if (v2) check(m::render_limits(*v2) == limits2_text("-6.0", "3.0"), "version 2 limits render back byte for byte");
    check(!m::parse_limits(limits2_text("0.0", "12.1"), reason), "src_max_db 12.1 is refused");
    check(!m::parse_limits(limits2_text("0.0", "-0.1"), reason), "src_max_db -0.1 is refused");
    check(!m::parse_limits(replaced(limits2_text(), "\nsrc_max_db=12.0", ""), reason), "a version 2 file without src_max_db");
    check(!m::parse_limits(replaced(v1_examples[1], "max_db=-6.0\n", "max_db=-6.0\nsrc_max_db=12.0\n"), reason),
          "a version 1 file with src_max_db");

    // Status: v2 lines in a v1 file and v1 set lines in a v2 file are refused.
    const auto status_ok = [](const std::string& text) {
        std::string why;
        return m::parse_status(text, why).has_value();
    };
    const std::string st = examples[1];
    const std::vector<std::pair<std::string, std::string>> bad_status = {
        {"MONITOR v=2", "MONITOR v=1"},
        {" net=active", ""},
        {" net=active", " net=busy"},
        {" sum_db=0.0", ""},
        {"kind=speakers level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full folds=full,stereo,mono gain_db=-18.5 sum=0 follow=0",
         "kind=speakers level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full folds=full,stereo,mono gain_db=-18.5 sum=0 follow=1"},
        {"offer=mains,nearfield", "offer=mains,other"},
        {"offer=mains,nearfield", "offer=mains,mains"},
        {"offer=mains,nearfield", "offer="},
        {"first=14 width=1", "first=14 width=19"},
        {"first=14 width=1", "first=32 width=1"},
        {"from=dante first=0", "from=net first=0"},
        {"sel set=phones src=talkback", "sel set=mains src=talkback"},
        {"sel set=mains src=usb cue_db=0.0\n", "sel set=mains src=usb cue_db=0.0\nsel set=mains src=usb cue_db=0.0\n"},
        {"src id=usb from=usb", "src id=stage from=usb"},
    };
    check(status_ok(st), "the version 2 status example parses");
    for (const auto& [from, to] : bad_status) check(!status_ok(replaced(st, from, to)), "status v2 refused: '" + from + "' -> '" + to + "'");
    check(status_ok(replaced(st, "sum_db=5.6", "sum_db=-inf")), "sum_db=-inf is a status");
    check(!status_ok(replaced(v1_examples[2], "solo=", "src id=usb from=usb first=0 width=16 label=\"\" trim_db=0.0 offer=all\nsolo=")),
          "a version 1 status with a src line is refused");
}

m::Resolved resolve2(const DspStage& stage, const std::string& state, const std::string& limits = limits2_text()) {
    return m::resolve(stage.monitor(), state_of(state), limits_of(limits));
}

void test_v2_resolve() {
    const DspStage stage = DspStage::load(sourced());
    check(stage.has_sources() && stage.monitor().sources.size() == 3, "the version 2 fixture loads with three sources");
    const double stage_g = db_gain(-3.0);
    // The doc's example: mains exclusive on usb, nearfield usb+stage summed, phones usb at -6 cue and talkback at +3.
    const std::vector<std::tuple<std::string, std::string, std::string>> doc_sels = {
        {"mains", "usb", "0.0"}, {"nearfield", "usb", "0.0"}, {"nearfield", "stage", "0.0"},
        {"phones", "usb", "-6.0"}, {"phones", "talkback", "3.0"}};
    const std::vector<V2Set> doc_sets = {{"mains", "-18.5", 0, 0}, {"nearfield", "-24.0", 1, 0}, {"phones", "-30.0", 1, 0}};
    m::Resolved r = resolve2(stage, state2_text(1, "mains", doc_sets, kSrcs, doc_sels));
    check(near(r.src_gain[0][0], 1.0) && r.src_gain[0][1] == 0.0, "mains plays usb");
    check(r.src_gain[1][0] == 0.0 && r.src_gain[1][1] == 0.0, "nearfield, not selected, mixes nothing");
    check(r.sets[1].sum_db == 46, "but reports the bound of what it would play (1 + 10^(-3/20): 4.6)");
    check(near(r.src_gain[2][0], db_gain(-6.0)) && near(r.src_gain[2][2], db_gain(3.0)), "phones: Sum with each cue");
    check(r.sets[2].sum_db == 56 && r.sets[0].sum_db == 0, "phones 5.6, mains 0.0");
    check(r.net, "talkback on phones: a Dante source plays");
    check(r.src_trim == std::vector<m::Tenths>{0, -30, 0}, "the trims in force");

    // nearfield active: exclusive (sum=0) plays the first selected in source order.
    std::vector<V2Set> sets = doc_sets;
    sets[1].sum = 0;
    r = resolve2(stage, state2_text(1, "nearfield", sets, kSrcs, doc_sels));
    check(near(r.src_gain[1][0], 1.0) && r.src_gain[1][1] == 0.0 && r.sets[1].sum_db == 0, "exclusive: the first selected only");
    check(r.src_gain[0][0] == 0.0, "mains, not selected, mixes nothing");
    sets[1].sum = 1;
    r = resolve2(stage, state2_text(1, "nearfield", sets, kSrcs, doc_sels));
    check(near(r.src_gain[1][0], 1.0) && near(r.src_gain[1][1], stage_g), "Sum: every selected, each at its trim");
    // Exclusive with stage only.
    sets[1].sum = 0;
    r = resolve2(stage, state2_text(1, "nearfield", sets, kSrcs,
                                    {{"mains", "usb", "0.0"}, {"nearfield", "stage", "0.0"}, {"phones", "usb", "0.0"}}));
    check(r.src_gain[1][0] == 0.0 && near(r.src_gain[1][1], stage_g) && r.net, "exclusive on a Dante source");
    // Nothing selected: silence, -inf.
    r = resolve2(stage, state2_text(1, "nearfield", sets, kSrcs, {{"mains", "usb", "0.0"}}));
    check(r.src_gain[1][0] == 0.0 && r.src_gain[1][1] == 0.0 && !r.sets[1].sum_db && r.sets[2].sels.empty() && !r.net,
          "a set with nothing selected is silent, its sum_db -inf");
    // A selection the set is not offered is ignored (mains and talkback).
    r = resolve2(stage, state2_text(1, "mains", doc_sets, kSrcs, {{"mains", "talkback", "0.0"}, {"phones", "usb", "0.0"}}));
    check(r.src_gain[0][2] == 0.0 && !r.sets[0].sum_db && r.sets[0].sels.empty(), "an unoffered selection is ignored");
    // A selection of a source the preset does not have is ignored; the file stays valid.
    r = resolve2(stage, state2_text(1, "mains", doc_sets, {{"gone", "0.0"}, {"usb", "0.0"}},
                                    {{"mains", "gone", "0.0"}, {"mains", "usb", "0.0"}}));
    check(near(r.src_gain[0][0], 1.0), "exclusive skips a source the preset does not have");

    // Follow: phones play what the active speakers set plays, intersected with what phones are offered.
    sets = doc_sets;
    sets[2].follow = 1;
    r = resolve2(stage, state2_text(1, "nearfield", sets, kSrcs, doc_sels));
    check(r.sets[2].follow && near(r.src_gain[2][0], 1.0) && r.src_gain[2][2] == 0.0 && r.src_gain[2][1] == 0.0,
          "follow: nearfield's usb (stage not offered to phones), not its own talkback, no cue");
    check(r.sets[2].sels.size() == 2 && r.sets[2].sum_db == 0, "its own selections are kept; sum_db is what it plays");
    r = resolve2(stage, state2_text(1, "all", sets, kSrcs, doc_sels));
    check(near(r.src_gain[2][0], 1.0) && r.src_gain[2][2] == 0.0, "follow under all: the first speakers set (mains)");
    // Follow is ignored on a speakers set.
    sets = doc_sets;
    sets[0].follow = 1;
    r = resolve2(stage, state2_text(1, "mains", sets, kSrcs, doc_sels));
    check(!r.sets[0].follow && near(r.src_gain[0][0], 1.0), "follow on a speakers set is ignored");

    // Cue: only on headphones with follow=0 and sum=1.
    sets = doc_sets;
    sets[2].sum = 0;
    r = resolve2(stage, state2_text(1, "mains", sets, kSrcs, doc_sels));
    check(near(r.src_gain[2][0], 1.0) && r.src_gain[2][2] == 0.0 && r.sets[2].sels[0].second == 0,
          "phones exclusive: the cue does not apply, and reads 0.0");
    r = resolve2(stage, state2_text(1, "nearfield", doc_sets, kSrcs,
                                    {{"nearfield", "usb", "-6.0"}, {"nearfield", "stage", "6.0"}}));
    check(near(r.src_gain[1][0], 1.0) && near(r.src_gain[1][1], stage_g), "a cue on a speakers set is ignored");

    // src_max_db clamps a trim and a cue each by itself.
    r = resolve2(stage, state2_text(1, "mains", doc_sets, {{"usb", "12.0"}, {"stage", "0.0"}, {"talkback", "12.0"}},
                                    {{"mains", "usb", "0.0"}, {"phones", "talkback", "12.0"}}),
                 limits2_text("0.0", "3.0"));
    check(near(r.src_gain[0][0], db_gain(3.0)) && r.src_trim[0] == 30, "a trim clamped to src_max_db");
    check(near(r.src_gain[2][2], db_gain(6.0)) && r.sets[2].sels[0].second == 30, "a trim and a cue each clamped: 3 + 3");
    r = resolve2(stage, state2_text(1, "mains", doc_sets, {{"usb", "12.0"}, {"stage", "0.0"}, {"talkback", "12.0"}},
                                    {{"mains", "usb", "0.0"}, {"phones", "talkback", "12.0"}}));
    check(near(r.src_gain[2][2], db_gain(24.0)) && r.src_gain[2][2] <= usb16x16::kMaxSourceGain,
          "at the ceilings, 24 dB, within the stage's limit");
    r = resolve2(stage, state2_text(1, "mains", doc_sets, {{"usb", "12.0"}}, {{"mains", "usb", "0.0"}}),
                 "MONITOR-LIMITS v=1\nmax_db=0.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n");
    check(near(r.src_gain[0][0], db_gain(12.0)), "version 1 limits: src_max_db 12.0");

    // A set of the preset with no set line: its first offered source, sum 0, follow on headphones.
    r = resolve2(stage, state2_text(1, "mains", {{"mains"}}, kSrcs, {{"mains", "stage", "0.0"}}));
    check(near(r.src_gain[0][1], stage_g) && r.src_gain[0][0] == 0.0, "mains on stage");
    check(r.sets[2].follow && r.src_gain[2][0] == 0.0 && r.src_gain[2][1] == 0.0 && !r.sets[2].sum_db,
          "phones with no line follow mains; mains' stage is not offered to phones, so phones are silent");
    check(r.sets[2].sels.size() == 1 && r.sets[2].sels[0].first == 0, "while phones' own selection is its first offered (usb)");
    check(r.sets[1].sels.size() == 1 && r.sets[1].sels[0].first == 0, "nearfield with no line: its first offered source");

    // A version 1 state on a version 2 preset: usb everywhere, phones follow.
    r = m::resolve(stage.monitor(), state_of(state_text(1, "mains", {{"mains", "-18.5"}, {"nearfield"}, {"phones"}})),
                   limits_of(limits_text()));
    check(near(r.src_gain[0][0], 1.0) && near(r.src_gain[2][0], 1.0) && r.src_gain[2][2] == 0.0 && r.sets[2].follow && !r.net,
          "a version 1 state plays the computer everywhere, phones following");
    check(r.sets[1].sels.size() == 1 && r.sets[1].sels[0].first == 0 && r.src_trim == std::vector<m::Tenths>{0, 0, 0},
          "with usb selected on every set and every trim 0.0");
    const m::State up = m::as_v2(stage.monitor(), state_of(state_text(1, "mains", {{"mains"}, {"phones"}})));
    check(up.version == 2 && up.srcs.size() == 3 && up.sels.size() == 2 && up.sels[1].set == "phones" && up.sets[1].follow &&
              !up.sets[0].follow,
          "as_v2: src lines, usb selected, follow on headphones");
    std::string reason;
    check(m::parse_state(m::render_state(up), reason).has_value(), "as_v2 renders a valid version 2 file: " + reason);

    // A version 1 preset ignores everything version 2 adds.
    const DspStage v1 = DspStage::load(monitored());
    r = m::resolve(v1.monitor(), state_of(state2_text(1, "mains", doc_sets, kSrcs, doc_sels)), limits_of(limits2_text()));
    check(r.src_trim.empty() && !r.net && r.src_gain[0][0] == 0.0 && near(r.gain[0], db_gain(-18.5)),
          "a monitor 1 preset plays a version 2 state's version 1 fields");
}

void test_v2_control(const std::string& root, const std::vector<std::string>& examples) {
    Rig rig(root, "sources", sourced());
    put(rig.paths.limits, limits2_text());
    const std::vector<V2Set> doc_sets = {{"mains", "-18.5", 0, 0}, {"nearfield", "-24.0", 1, 0}, {"phones", "-30.0", 1, 0}};
    put(rig.paths.state, state2_text(5, "mains", doc_sets, kSrcs, {{"mains", "usb", "0.0"}, {"phones", "usb", "-6.0"}}));
    rig.control->poll(100 * kMs);
    check(rig.control->mode() == m::Mode::applied && rig.control->source_publishes() == 1, "the first poll publishes the sources");
    check(near(rig.stage.source_gain(0, 0), 1.0) && near(rig.stage.source_gain(2, 0), db_gain(-6.0)) &&
              rig.stage.source_gain(1, 0) == 0.0 && !rig.stage.source_gains_ramping(2),
          "snapped at the first poll, before the loop");
    check(!rig.control->net_sources_active(), "no Dante source: net idle");
    m::Status status = rig.status();
    check(status.version == 2 && !status.net && status.srcs.size() == 3 && status.sels.size() == 2, "a version 2 status");
    check(status.srcs[0].offer.empty() && status.srcs[1].offer == std::vector<std::string>{"mains", "nearfield"} &&
              status.srcs[2].offer == std::vector<std::string>{"phones"} && status.srcs[2].dante && status.srcs[2].first == 14 &&
              status.srcs[2].width == 1 && status.srcs[1].label == "Stage 5.1" && status.srcs[1].trim == -30,
          "the status's sources: offers, sides, channels, labels, trims");
    check(status.sets[2].sum && !status.sets[2].follow && status.sets[2].sum_db == -60 && status.sels[1].cue == -60,
          "the status's sets and selections");
    if (examples.size() == 2) {
        const auto kinds = [](const std::string& text) {
            std::string out;
            std::size_t at = 0;
            while (at < text.size()) {
                const std::size_t end = text.find('\n', at);
                const std::string line = text.substr(at, end - at);
                const std::string head = line.substr(0, line.find_first_of(" ="));
                if (out.empty() || out.substr(out.rfind(',') + 1) != head) out += "," + head;
                at = end + 1;
            }
            return out;
        };
        check(kinds(slurp(rig.paths.status)) == kinds(examples[1]), "the status has the version 2 example's shape");
    }
    check(m::render_status(status) == slurp(rig.paths.status), "the version 2 status round-trips");

    // Talkback on phones: a Dante source plays; the stage ramps over 10 ms.
    put(rig.paths.state, state2_text(6, "mains", doc_sets, kSrcs,
                                     {{"mains", "usb", "0.0"}, {"phones", "usb", "-6.0"}, {"phones", "talkback", "3.0"}}));
    rig.control->poll(110 * kMs);
    check(rig.control->source_publishes() == 2 && rig.control->net_sources_active(), "net active at once");
    std::vector<float> in(32 * 64, 0.0F), out(16 * 64, 0.0F);
    rig.stage.process(in.data(), 32, out.data(), 64);
    check(near(rig.stage.source_gain_target(2, 2), db_gain(3.0)) && rig.stage.source_gains_ramping(2), "the stage ramps to it");
    for (int i = 0; i < 10; ++i) rig.stage.process(in.data(), 32, out.data(), 64);
    check(near(rig.stage.source_gain(2, 2), db_gain(3.0)) && !rig.stage.source_gains_ramping(2), "in 480 frames");
    status = rig.status();
    check(status.net && status.sets[2].sum_db == 56, "the status says net=active, sum_db 5.6");
    // The same gains, a new seq: no source publish.
    put(rig.paths.state, state2_text(7, "mains", doc_sets, kSrcs,
                                     {{"mains", "usb", "0.0"}, {"phones", "usb", "-6.0"}, {"phones", "talkback", "3.0"}}));
    rig.control->poll(120 * kMs);
    check(rig.control->source_publishes() == 2, "unchanged gains are not published again");
    // Talkback off: still active while it ramps down, idle after the hold.
    put(rig.paths.state, state2_text(8, "mains", doc_sets, kSrcs, {{"mains", "usb", "0.0"}, {"phones", "usb", "-6.0"}}));
    rig.control->poll(130 * kMs);
    check(rig.control->source_publishes() == 3 && rig.control->net_sources_active() && rig.status().net,
          "a Dante source going down keeps net active");
    rig.control->poll(170 * kMs);
    check(rig.control->net_sources_active(), "still within the hold");
    const std::uint64_t gen = rig.control->status_gen();
    rig.control->poll(181 * kMs);
    check(!rig.control->net_sources_active() && !rig.status().net && rig.control->status_gen() == gen + 1,
          "50 ms after: net idle, and the status says so");
    // A Dante source on a set that is not selected does not make net active.
    put(rig.paths.state, state2_text(9, "mains", doc_sets, kSrcs, {{"mains", "usb", "0.0"}, {"nearfield", "stage", "0.0"}}));
    rig.control->poll(190 * kMs);
    check(!rig.control->net_sources_active(), "stage on nearfield while mains is active: net idle");
    // A set switch to nearfield brings stage in.
    put(rig.paths.state, state2_text(10, "nearfield", doc_sets, kSrcs, {{"mains", "usb", "0.0"}, {"nearfield", "stage", "0.0"}}));
    rig.control->poll(200 * kMs);
    check(rig.control->net_sources_active() && rig.control->source_gains().gain[1][1] > 0.0 &&
              rig.control->source_gains().gain[0][0] == 0.0 && rig.control->source_gains().ramp_frames == 480,
          "a set switch: the new set's sources in, the old one's out, over 10 ms");

    // A version 1 state on this owner: version 2 status, usb everywhere.
    put(rig.paths.state, state_text(11, "mains", {{"mains", "-18.5"}, {"nearfield"}, {"phones"}}));
    rig.control->poll(210 * kMs);
    status = rig.status();
    check(rig.control->mode() == m::Mode::applied && status.version == 2 && status.seq == 11u && status.sels.size() == 3 &&
              status.sets[2].follow && near(rig.control->source_gains().gain[2][0], 1.0),
          "a version 1 state is upgraded: usb everywhere, phones following");
    // An invalid version 2 file is refused like any other.
    put(rig.paths.state, replaced(state2_text(12, "mains", doc_sets, kSrcs, {}), " follow=0\nset id=nearfield", "\nset id=nearfield"));
    rig.control->poll(220 * kMs);
    check(rig.control->mode() == m::Mode::refused && rig.status().seq == 11u, "an invalid version 2 file is refused");

    // The start rule on a sources preset: every set on its first offered source.
    Rig fresh(root, "sources-start", sourced());
    fresh.control->poll(1 * kMs);
    status = fresh.status();
    check(fresh.control->mode() == m::Mode::start && status.version == 2 && status.sels.size() == 3 &&
              status.sels[0].src == "usb" && status.sets[2].follow && !status.sets[0].follow,
          "start: each set on its first offered source, phones following");
    // A remembered version 1 copy is upgraded.
    Rig remembered(root, "sources-saved", sourced());
    put(remembered.paths.saved, state_text(4, "nearfield", {{"nearfield", "-12.0"}, {"phones", "-25.0"}}));
    remembered.control->poll(1 * kMs);
    status = remembered.status();
    check(status.active == "nearfield" && status.sels.size() == 3 && status.sets[0].level == -300 &&
              remembered.control->state().version == 2,
          "start=last from a version 1 copy: upgraded, the set it lacks added on its first offered source");

    // A monitor 1 preset on this owner still writes version 1, byte for byte as before.
    Rig legacy(root, "legacy-v2-state", monitored());
    put(legacy.paths.state, state2_text(3, "mains", doc_sets, kSrcs, {{"mains", "usb", "0.0"}}));
    legacy.control->poll(1 * kMs);
    check(legacy.control->mode() == m::Mode::applied && legacy.status().version == 1 &&
              slurp(legacy.paths.status).rfind("MONITOR v=1 ", 0) == 0 && !legacy.control->net_sources_active() &&
              legacy.control->source_publishes() == 0,
          "a monitor 1 preset: a version 2 state applies, the status stays version 1");
}

std::vector<std::string> v3_examples(const std::string& path) {
    const std::string text = slurp(path);
    std::vector<std::string> blocks;
    const std::string open = "#### A version 3 file\n\n```\n";
    std::size_t at = 0;
    while ((at = text.find(open, at)) != std::string::npos) {
        at += open.size();
        const std::size_t end = text.find("```", at);
        blocks.push_back(text.substr(at, end - at));
        at = end;
    }
    return blocks;
}

void test_v3_talkback(const std::string& root, const std::string& contract) {
    const auto ex = v3_examples(contract);
    check(ex.size() == 2, "MONITOR-FILES.md has two version 3 examples");
    if (ex.size() != 2) return;
    std::string reason;
    const auto st_parsed = m::parse_state(ex[0], reason);
    check(st_parsed && st_parsed->version == 3 && st_parsed->talk_on && st_parsed->talk_in == 31 && st_parsed->talk_db == 0,
          "v3 state example parses: " + reason);
    if (st_parsed) check(m::render_state(*st_parsed) == ex[0], "v3 state round-trips byte for byte");
    const auto su_parsed = m::parse_status(ex[1], reason);
    check(su_parsed && su_parsed->version == 3 && su_parsed->talk_on && su_parsed->talk_in == 31 && su_parsed->talk_db == 0,
          "v3 status example parses: " + reason);
    if (su_parsed) check(m::render_status(*su_parsed) == ex[1], "v3 status round-trips byte for byte");

    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"MONITOR-STATE v=3", "MONITOR-STATE v=4"},
             {"talk on=1 in=31 db=0.0\n", ""},
             {"talk on=1 in=31 db=0.0", "talk on=2 in=31 db=0.0"},
             {"talk on=1 in=31 db=0.0", "talk on=1 in=32 db=0.0"},
             {"talk on=1 in=31 db=0.0", "talk on=1 in=31 db=-24.1"},
             {"talk on=1 in=31 db=0.0", "talk on=1 in=31 db=12.1"},
         }) {
        check(!m::parse_state(replaced(ex[0], from, to), reason).has_value(), "refused malformed v3 state: " + to);
    }

    // resolve(): speaker dim (-20 dB) does not stack on manual Dim; headphones stay undimmed.
    const auto topo = usb16x16::DspStage::load(sourced()).monitor();
    m::Limits lim;
    m::State s = *st_parsed;
    s.sets[0].dim = false;   // mains
    s.sets[2].dim = false;   // phones
    const m::Resolved r_talk = m::resolve(topo, s, lim, 32);
    check(r_talk.talk_on && r_talk.sets[0].total == -380 && !r_talk.sets[0].dim && r_talk.sets[2].total == -200,
          "talkback dims speakers without setting manual dim flag and leaves headphones undimmed");
    s.sets[0].dim = true;
    const m::Resolved r_both = m::resolve(topo, s, lim, 32);
    check(r_both.sets[0].total == -380 && r_both.sets[0].dim, "manual dim + talkback never double-dim to -40 dB");
    check(m::ramp_frames(r_talk, m::resolve(topo, [&] { auto off = s; off.talk_on = false; return off; }(), lim, 32), false, 48000)[0] == 480,
          "toggling talkback uses fast 10 ms ramp on speaker outputs");

    // MonitorControl + TalkbackMix end-to-end (process_started stale file guard, net_sources_active vs status.net).
    const std::string dir = root + "/talkback";
    ::mkdir(dir.c_str(), 0755);
    const m::MonitorControl::Paths paths{dir + "/state", dir + "/saved", dir + "/limits", dir + "/status"};
    // Saved copy with talk on=1 must start off (hot-mic safety) while preserving in/db.
    put(paths.saved, replaced(ex[0], "talk on=1 in=31 db=0.0", "talk on=1 in=19 db=3.0"));
    auto stage = usb16x16::DspStage::load(sourced());
    usb16x16::MonitorGains gains;
    usb16x16::TalkbackMix talkmix;
    const timespec now_ts{2000000000LL, 0};
    m::MonitorControl ctl(stage, gains, paths, 48000, &talkmix, 32, now_ts);
    ctl.poll(1);
    const auto st0 = m::parse_status(slurp(paths.status), reason);
    check(st0 && st0->version == 3 && !st0->talk_on && st0->talk_in == 19 && st0->talk_db == 30,
          "start with saved talk=1 forces talk off while preserving saved mic and trim");
    check(!ctl.net_sources_active() && !st0->net, "idle talkback keeps net inactive");

    // Apply talk on=1 with recent mtime (> process_started? well subsequent poll picks up modified state).
    const std::string live_state =
        "MONITOR-STATE v=3 seq=20\nactive=mains\ndim_db=-20.0\nsubs=on\n"
        "set id=mains level_db=-10.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0\n"
        "set id=nearfield level_db=-10.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0\n"
        "set id=phones level_db=-20.0 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=1\n"
        "src id=usb trim_db=0.0\nsel set=mains src=usb cue_db=0.0\n"
        "solo=" + kZeros + "\nmute=" + kZeros + "\ntalk on=1 in=19 db=3.0\nend\n";
    put(paths.state, live_state);
    constexpr std::int64_t kMs = 1000000;
    ctl.poll(10 * kMs);
    talkmix.process(nullptr, nullptr, 0, 0);
    const auto st1 = m::parse_status(slurp(paths.status), reason);
    check(st1 && st1->version == 3 && st1->talk_on && st1->talk_in == 19 && st1->talk_db == 30 && !st1->net,
          "active talkback updates status v3 without lighting status.net");
    check(ctl.net_sources_active() && talkmix.mic_channel() == 19 && ctl.talk_publishes() >= 1,
          "active talkback sets net_sources_active() and publishes mic channel to TalkbackMix");
    // Turn talk off and verify 50 ms hold keeps net_sources_active() during ramp-down, then clears.
    put(paths.state, replaced(live_state, "seq=20", "seq=21").replace(replaced(live_state, "seq=20", "seq=21").find("talk on=1"), 9, "talk on=0"));
    ctl.poll(20 * kMs);
    check(ctl.net_sources_active(), "talk off holds net active during 10 ms fade-out");
    ctl.poll(71 * kMs);
    check(!ctl.net_sources_active(), "50 ms after talk off: net goes idle");

    // Stale run file (mtime < process_started) on first poll forces talk_on=false.
    const std::string dir2 = root + "/talkback_stale";
    ::mkdir(dir2.c_str(), 0755);
    const m::MonitorControl::Paths p2{dir2 + "/state", dir2 + "/saved", dir2 + "/limits", dir2 + "/status"};
    put(p2.state, live_state);
    auto stage2 = usb16x16::DspStage::load(sourced());
    usb16x16::MonitorGains gains2;
    usb16x16::TalkbackMix talk2;
    const timespec future_start{4000000000LL, 0};   // strictly newer than file just created on host
    m::MonitorControl stale_ctl(stage2, gains2, p2, 48000, &talk2, 32, future_start);
    stale_ctl.poll(1);
    const auto st2 = m::parse_status(slurp(p2.status), reason);
    check(st2 && !st2->talk_on && st2->talk_in == 19, "stale run file mtime < process_started forces talk off");

    // Legacy monitor 1 preset with headphones stays version 1 even when TalkbackMix is attached.
    const std::string dir3 = root + "/talkback_mon1";
    ::mkdir(dir3.c_str(), 0755);
    const m::MonitorControl::Paths p3{dir3 + "/state", dir3 + "/saved", dir3 + "/limits", dir3 + "/status"};
    auto stage3 = usb16x16::DspStage::load(monitored());
    usb16x16::MonitorGains gains3;
    usb16x16::TalkbackMix talk3;
    m::MonitorControl mon1_ctl(stage3, gains3, p3, 48000, &talk3, 32, now_ts);
    mon1_ctl.poll(1);
    const auto st3 = m::parse_status(slurp(p3.status), reason);
    check(st3 && st3->version == 1 && slurp(p3.status).rfind("MONITOR v=1 ", 0) == 0 && mon1_ctl.talk_publishes() == 0,
          "monitor 1 preset with headphones stays version 1");
}

int main(int argc, char** argv) {
    std::string contract;
    if (argc > 1) {
        contract = argv[1];
    } else {
        std::string here = __FILE__;
        const std::size_t slash = here.rfind('/');
        here = slash == std::string::npos ? "." : here.substr(0, slash);
        contract = here + "/../../docs/web/MONITOR-FILES.md";
    }
    const std::vector<std::string> examples = contract_examples(contract);
    char root_template[] = "/tmp/monitor_ctl_test.XXXXXX";
    const char* tmp = std::getenv("TMPDIR");
    std::string pattern = std::string(tmp != nullptr ? tmp : "/tmp") + "/monitor_ctl_test.XXXXXX";
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    const char* root = ::mkdtemp(buffer.data());
    if (root == nullptr) root = ::mkdtemp(root_template);
    if (root == nullptr) {
        std::printf("FAIL: no temporary directory\n");
        return 1;
    }
    test_contract_examples(examples);
    if (examples.size() == 3) {
        test_state_refusals(examples[0]);
        test_limits_refusals(examples[1]);
        test_status_refusals(examples[2]);
        test_hostile_files(root, examples[0]);
    }
    test_resolve();
    test_ramp_choice();
    test_applied_status_and_retry(root, examples);
    test_unpublished_mute_keeps_fast_ramp(root);
    test_set_switch(root);
    test_start_rules(root);
    test_limits_follow(root);
    test_folds_reach_the_stage(root);
    test_off_fold(root);
    test_idle(root);
    const std::vector<std::string> v2 = v2_examples(contract);
    test_v2_contract_examples(v2);
    test_v2_refusals(v2, examples);
    test_v2_resolve();
    test_v2_control(root, v2);
    test_v3_talkback(root, contract);
    check(std::system(("rm -rf '" + std::string(root) + "'").c_str()) == 0, "the scratch directory is removed");
    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("monitor_ctl_test: all checks passed\n");
    return 0;
}
