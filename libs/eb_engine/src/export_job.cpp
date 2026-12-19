#include "eb_engine/export_job.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "eb_engine/event_file.h"
#include "eb_engine/recordings.h"

namespace eb {

namespace fs = std::filesystem;
using Clock  = std::chrono::steady_clock;

namespace {

constexpr auto kMeasureEvery = std::chrono::milliseconds(200);
constexpr auto kKillAfter    = std::chrono::seconds(2); ///< SIGTERM, then SIGKILL
constexpr std::size_t kMaxText = 64 * 1024;             ///< tool output kept (its end)

/// ".raw", ".hdf5" or ".dat": the spelling the tools insist on.
std::string input_extension(const fs::path &input) {
    std::string e = input.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e == ".h5" ? ".hdf5" : e;
}

std::string output_extension(const ExportRequest &r) {
    switch (r.format) {
    case ExportFormat::Hdf5:
        return ".hdf5";
    case ExportFormat::Dat:
        return ".dat";
    case ExportFormat::Csv:
        return ".csv";
    case ExportFormat::Avi:
        return ".avi";
    case ExportFormat::Cut:
        break;
    }
    return input_extension(r.input);
}

/// µs -> seconds for metavision_file_cutter, which truncates seconds x 1e6: aim for the middle.
std::string cut_seconds(std::int64_t us) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%lld.%06lld5", static_cast<long long>(us / 1'000'000),
                  static_cast<long long>(us % 1'000'000));
    return buf;
}

bool present(const fs::path &p) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(p, ec));
}

/// Renames without ever replacing a file. Returns 0 or errno.
int move_no_replace(const fs::path &from, const fs::path &to) {
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) {
        return 0;
    }
    if (errno != EINVAL) {
        return errno;
    }
    // This file system (e.g. of a USB stick) can't check and rename in one step.
    if (present(to)) {
        return EEXIST;
    }
    return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

/// The last few non-empty lines. The tools animate progress with '\r', which also ends a line here.
std::string last_lines(const std::string &text, std::size_t count) {
    std::vector<std::string> lines;
    std::string line;
    for (const char c : text + "\n") {
        if (c != '\n' && c != '\r') {
            line += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
            continue;
        }
        line.erase(0, line.find_first_not_of(' '));
        line.erase(line.find_last_not_of(' ') + 1);
        if (line.find_first_not_of('-') != std::string::npos && (lines.empty() || lines.back() != line)) {
            lines.push_back(line);
        }
        line.clear();
    }
    std::string out;
    for (std::size_t i = lines.size() > count ? lines.size() - count : 0; i < lines.size(); ++i) {
        out += (out.empty() ? "" : "\n") + lines[i];
    }
    return out;
}

} // namespace

bool export_supported(const fs::path &input, ExportFormat format) {
    const std::string in = input_extension(input);
    if (format == ExportFormat::Cut) {
        return in == ".raw" || in == ".hdf5";
    }
    ExportRequest r;
    r.format = format;
    return is_recording_file(input) && in != output_extension(r); // DAT -> DAT makes no sense
}

fs::path export_output(const ExportRequest &r) {
    return r.out_dir / (r.name + output_extension(r));
}

std::string check_export(const ExportRequest &r) {
    std::error_code ec;
    if (!fs::is_regular_file(r.input, ec)) {
        return "Cannot find " + r.input.string();
    }
    if (!export_supported(r.input, r.format)) {
        return "OpenEB's tools can't do this with a " + r.input.extension().string() + " file";
    }
    if (const std::string bad = check_recording_name(r.name); !bad.empty()) {
        return bad;
    }
    if (present(export_output(r))) {
        return export_output(r).filename().string() + " already exists; choose another name";
    }
    if (r.format == ExportFormat::Avi && (r.accumulation_us < 1 || r.accumulation_us > 10'000'000)) {
        return "the accumulation time must be between 1 us and 10 s";
    }
    if (r.format == ExportFormat::Avi && !(r.slow_motion >= 0.01 && r.slow_motion <= 1000.0)) {
        return "the slow-motion factor must be between 0.01 and 1000";
    }
    if (r.format == ExportFormat::Cut && (r.cut_begin < 0 || r.cut_end <= r.cut_begin)) {
        return "the end of the range must be after its start";
    }
    return {};
}

std::string free_export_name(ExportRequest r, const std::string &base) {
    r.name = base;
    for (int i = 2; present(export_output(r)); ++i) {
        r.name = base + "_" + std::to_string(i);
    }
    return r.name;
}

std::vector<std::string> export_command(const ExportRequest &r) {
    const std::string in = "input" + input_extension(r.input), out = "output" + output_extension(r);
    switch (r.format) {
    case ExportFormat::Hdf5:
        return {"metavision_file_to_hdf5", "-i", in, "-o", out};
    case ExportFormat::Dat:
        return {"metavision_file_to_dat", "-i", in}; // writes input_cd.dat and input_trigger.dat
    case ExportFormat::Csv:
        return {"metavision_file_to_csv", "-i", in, "-o", out};
    case ExportFormat::Avi: {
        char slow[32];
        std::snprintf(slow, sizeof(slow), "%.6g", r.slow_motion);
        return {"metavision_file_to_video",        "-i", in,  "-o", out, "-a",
                std::to_string(r.accumulation_us), "-s", slow};
    }
    case ExportFormat::Cut:
        break;
    }
    return {"metavision_file_cutter", "-i", in, "-o", out, "-s", cut_seconds(r.cut_begin), "-e", cut_seconds(r.cut_end)};
}

ExportJob::ExportJob(const ExportRequest &request, Options options) :
    request_(request), options_(std::move(options)), started_(Clock::now()) {
    if (const std::string why = check_export(request_); !why.empty()) {
        throw std::runtime_error(why);
    }
    if (free_space(request_.out_dir) < options_.min_free_bytes) {
        throw std::runtime_error("Not enough free space in " + request_.out_dir.string());
    }
    std::string tmpl = (fs::absolute(request_.out_dir) / ".eb_export_XXXXXX").string();
    if (!::mkdtemp(tmpl.data())) {
        throw std::runtime_error("Cannot write in " + request_.out_dir.string() + ": " + std::strerror(errno));
    }
    work_dir_ = tmpl;
    try {
        fs::create_symlink(fs::canonical(request_.input), work_dir_ / ("input" + input_extension(request_.input)));
        start(options_.command.empty() ? export_command(request_) : options_.command);
    } catch (...) {
        clean_up();
        throw;
    }
}

ExportJob::~ExportJob() {
    if (pid_ > 0) {
        ::kill(-pid_, SIGKILL);
        while (::waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
        pid_ = -1;
    }
    clean_up();
}

void ExportJob::start(const std::vector<std::string> &command) {
    // Everything the child needs is prepared before fork(): the app has other threads, so only
    // async-signal-safe calls are allowed between fork() and exec().
    std::vector<char *> argv;
    for (const auto &a : command) {
        argv.push_back(const_cast<char *>(a.c_str()));
    }
    argv.push_back(nullptr);
    const std::string dir = work_dir_.string();
    const pid_t parent    = ::getpid();

    int fds[2];
    if (::pipe2(fds, O_CLOEXEC) != 0) {
        throw std::runtime_error(std::string("Cannot start the export: ") + std::strerror(errno));
    }
    pid_ = ::fork();
    if (pid_ < 0) {
        const int e = errno;
        ::close(fds[0]);
        ::close(fds[1]);
        throw std::runtime_error(std::string("Cannot start the export: ") + std::strerror(e));
    }
    if (pid_ == 0) {
        ::setpgid(0, 0);                    // cancel() signals the whole group; Ctrl+C only reaches the app
        ::prctl(PR_SET_PDEATHSIG, SIGKILL); // don't outlive the app if it crashes
        if (::getppid() != parent) {
            ::_exit(1);
        }
        ::setpriority(PRIO_PROCESS, 0, 10); // the UI comes first
        sigset_t none;
        sigemptyset(&none);
        ::sigprocmask(SIG_SETMASK, &none, nullptr);
        const int null = ::open("/dev/null", O_RDONLY);
        ::dup2(null, 0);
        ::dup2(fds[1], 1);
        ::dup2(fds[1], 2);
        ::syscall(SYS_close_range, 3U, ~0U, 0U); // e.g. the camera, which OpenEB opens without O_CLOEXEC
        if (::chdir(dir.c_str()) == 0) {
            ::execvp(argv[0], argv.data());
        }
        constexpr char msg[] = "cannot run the tool (is OpenEB installed and on the PATH?)\n";
        [[maybe_unused]] const auto n = ::write(2, msg, sizeof(msg) - 1);
        ::_exit(127);
    }
    ::setpgid(pid_, pid_); // also here, so that cancel() works right away
    ::close(fds[1]);
    output_ = fds[0];
    ::fcntl(output_, F_SETFL, O_NONBLOCK);
}

double ExportJob::seconds() const {
    return std::chrono::duration<double>((state_ == State::Running ? Clock::now() : ended_) - started_).count();
}

void ExportJob::read_output() {
    char buf[4096];
    ssize_t n;
    // Bounded, so that a tool printing without end can't hold up the UI.
    for (int i = 0; i < 64 && output_ >= 0 && (n = ::read(output_, buf, sizeof(buf))) > 0; ++i) {
        text_.append(buf, static_cast<std::size_t>(n));
    }
    if (text_.size() > kMaxText) {
        text_.erase(0, text_.size() - kMaxText / 2);
    }
}

void ExportJob::measure() {
    std::error_code ec;
    std::uintmax_t bytes = 0;
    for (fs::directory_iterator it(work_dir_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_symlink(file_ec) && it->path().extension() != ".tmp_index") {
            const auto size = it->file_size(file_ec);
            bytes += file_ec ? 0 : size;
        }
    }
    bytes_ = bytes;

    // How far the tool has read its input. Not for HDF5, whose library doesn't move the position.
    if (input_extension(request_.input) != ".hdf5") {
        const auto total = fs::file_size(request_.input, ec);
        const fs::path input = ec ? fs::path() : fs::canonical(request_.input, ec);
        const fs::path proc  = "/proc/" + std::to_string(pid_);
        double position      = -1.0;
        for (fs::directory_iterator it(proc / "fd", ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fd_ec;
            if (fs::read_symlink(it->path(), fd_ec) != input || fd_ec) {
                continue;
            }
            std::ifstream info(proc / "fdinfo" / it->path().filename());
            std::string key;
            double pos = 0.0;
            if (info >> key >> pos && key == "pos:") {
                // Building the seek index reads the file too, and runs ahead: take the slower one.
                position = position < 0.0 ? pos : std::min(position, pos);
            }
        }
        if (position >= 0.0 && total > 0) {
            // Never 100% before the end: the tool still has to write what it has read.
            progress_ = std::max(progress_, std::min(0.99f, static_cast<float>(position / static_cast<double>(total))));
        }
    }

    if (!stopping_ && free_space(work_dir_) < options_.min_free_bytes) {
        error_ = "the disk is almost full";
        cancel();
        cancelled_ = false; // a failure, not the user's choice
    }
}

void ExportJob::cancel() {
    if (state_ != State::Running || stopping_) {
        return;
    }
    stopping_ = cancelled_ = true;
    kill_at_               = Clock::now() + kKillAfter;
    ::kill(-pid_, SIGTERM);
}

ExportJob::State ExportJob::poll() {
    if (state_ != State::Running) {
        return state_;
    }
    read_output();
    const auto now = Clock::now();
    int status     = 0;
    const pid_t r  = ::waitpid(pid_, &status, WNOHANG);
    if (r == pid_) {
        ::kill(-pid_, SIGKILL); // anything the tool left running
        pid_ = -1;
        read_output();
        finish(status);
    } else if (r < 0 && errno != EINTR) {
        pid_ = -1;
        fail(std::string("lost track of the tool: ") + std::strerror(errno));
    } else if (stopping_ && now >= kill_at_) {
        ::kill(-pid_, SIGKILL);
    } else if (now >= next_measure_) {
        next_measure_ = now + kMeasureEvery;
        measure();
    }
    return state_;
}

void ExportJob::finish(int status) {
    const std::string said = last_lines(text_, 3);
    if (cancelled_) {
        ended_ = Clock::now();
        state_ = State::Cancelled;
        clean_up();
    } else if (!error_.empty()) { // stopped by measure()
        fail(error_);
    } else if (WIFSIGNALED(status)) {
        fail("the tool crashed (" + std::string(::strsignal(WTERMSIG(status))) + ")" + (said.empty() ? "" : "\n" + said));
    } else if (WEXITSTATUS(status) != 0) {
        fail(said.empty() ? "the tool failed (exit code " + std::to_string(WEXITSTATUS(status)) + ")" : said);
    } else if (text_.find("Unable to write") != std::string::npos) { // metavision_file_to_csv still exits with 0
        fail(said);
    } else {
        collect_outputs();
    }
}

void ExportJob::collect_outputs() {
    const fs::path main = export_output(request_);
    const bool dat      = request_.format == ExportFormat::Dat;
    std::error_code ec;
    const fs::path made = work_dir_ / (dat ? "input_cd.dat" : "output" + main.extension().string());
    if (fs::file_size(made, ec) == 0 || ec) {
        fail("the tool made no output" + (text_.empty() ? "" : "\n" + last_lines(text_, 3)));
        return;
    }
    std::vector<std::pair<fs::path, fs::path>> moves{{made, main}};
    // Events of the sensor's trigger input, if the recording has any.
    const fs::path triggers = work_dir_ / (dat ? "input_trigger.dat" : "output_triggers.csv");
    if (const auto size = fs::file_size(triggers, ec); !ec && size > 0) {
        fs::path target = main;
        target.replace_filename(request_.name + "_triggers" + main.extension().string());
        moves.emplace_back(triggers, target);
    }
    bytes_ = 0;
    for (const auto &[from, to] : moves) {
        std::error_code size_ec;
        const auto size = fs::file_size(from, size_ec);
        if (const int e = move_no_replace(from, to); e != 0) {
            for (const auto &done : outputs_) { // all or nothing
                fs::remove(done, ec);
            }
            outputs_.clear();
            fail("cannot save " + to.string() + ": " + std::strerror(e));
            return;
        }
        outputs_.push_back(to);
        bytes_ += size_ec ? 0 : size;
    }
    progress_ = 1.0f;
    ended_    = Clock::now();
    state_    = State::Done;
    clean_up();
}

void ExportJob::fail(std::string why) {
    error_ = std::move(why);
    ended_ = Clock::now();
    state_ = State::Failed;
    clean_up();
}

void ExportJob::clean_up() {
    if (output_ >= 0) {
        ::close(output_);
        output_ = -1;
    }
    if (!work_dir_.empty()) {
        std::error_code ec;
        fs::remove_all(work_dir_, ec); // our own mkdtemp folder; the input in it is only a link
        work_dir_.clear();
    }
}

} // namespace eb
