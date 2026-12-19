// Unit tests for ExportJob, with the installed metavision_file_* tools and with stand-ins for tools
// that hang, crash or fail. Needs no camera and no display.
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <metavision/sdk/stream/raw_evt2_event_file_writer.h>

#include "eb_engine/event_file.h"
#include "eb_engine/export_job.h"
#include "test_check.h"

namespace fs = std::filesystem;
using eb::ExportFormat;
using eb::ExportJob;
using eb::ExportRequest;
using Metavision::EventCD;
using State  = ExportJob::State;
using Events = std::vector<EventCD>;

namespace {

Events make_events() { // 2 s, one event every 10 us
    Events ev;
    for (int i = 0; i < 200'000; ++i) {
        ev.emplace_back(static_cast<unsigned short>(i % 320), static_cast<unsigned short>((i / 320) % 320),
                        static_cast<short>(i % 2), i * 10);
    }
    return ev;
}

Events read_all(const fs::path &path) {
    eb::EventFile f(path, false);
    Events out;
    while (f.read(out)) {}
    return out;
}

/// The same events, `shift` µs later in `b`.
bool equal(const Events &a, const Events &b, long long shift = 0) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](const EventCD &x, const EventCD &y) {
               return x.x == y.x && x.y == y.y && x.p == y.p && x.t + shift == y.t;
           });
}

State wait(ExportJob &job, double seconds = 15.0) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (job.poll() == State::Running && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return job.state();
}

bool leftovers(const fs::path &dir) {
    for (const auto &e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().rfind(".eb_export_", 0) == 0) {
            return true;
        }
    }
    return false;
}

ExportRequest request(const fs::path &input, ExportFormat format, const std::string &name) {
    ExportRequest r;
    r.input   = input;
    r.format  = format;
    r.out_dir = input.parent_path();
    r.name    = name;
    return r;
}

/// Runs an export that must work; returns the main file.
fs::path run(const ExportRequest &r) {
    ExportJob job(r);
    const State s = wait(job);
    CHECK(s == State::Done);
    if (s != State::Done) {
        std::cerr << "  " << eb::export_output(r) << ": " << job.error() << '\n';
        return {};
    }
    CHECK(job.outputs().size() == 1 && job.outputs()[0] == eb::export_output(r));
    CHECK(job.bytes() == fs::file_size(job.outputs()[0]));
    CHECK(!leftovers(r.out_dir));
    return job.outputs()[0];
}

bool throws(const ExportRequest &r, ExportJob::Options o = {}) {
    try {
        ExportJob job(r, std::move(o));
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

void test_conversions(const fs::path &raw, const Events &ev) {
    const fs::path hdf5 = run(request(raw, ExportFormat::Hdf5, "to hdf5 100%"));
    const fs::path dat  = run(request(raw, ExportFormat::Dat, "-to dat"));
    if (hdf5.empty() || dat.empty()) {
        return;
    }
    CHECK(equal(ev, read_all(hdf5)));
    CHECK(equal(ev, read_all(dat)));
    CHECK(equal(ev, read_all(run(request(dat, ExportFormat::Hdf5, "dat to hdf5")))));
    CHECK(equal(ev, read_all(run(request(hdf5, ExportFormat::Dat, "hdf5 to dat")))));

    std::ifstream csv(run(request(raw, ExportFormat::Csv, "to csv")));
    std::string line;
    std::size_t lines = 0;
    while (std::getline(csv, line)) {
        CHECK(lines != 1 || line == "1,0,1,10");
        ++lines;
    }
    CHECK(lines == ev.size());

    ExportRequest video = request(raw, ExportFormat::Avi, "video 50%");
    video.slow_motion   = 2.0;
    video.accumulation_us = 16'667;
    std::ifstream avi(run(video), std::ios::binary);
    char riff[12] = {};
    avi.read(riff, sizeof(riff));
    CHECK(std::string(riff, 4) == "RIFF" && std::string(riff + 8, 3) == "AVI");
    // 2 s at half speed = 4 s = 120 frames (dwTotalFrames in the main header).
    std::uint32_t frames = 0;
    avi.seekg(48);
    avi.read(reinterpret_cast<char *>(&frames), sizeof(frames));
    CHECK(frames >= 119 && frames <= 121);

    // Cutting. HDF5 is exact; RAW is cut between buffers, so its ends are approximate.
    ExportRequest cut = request(hdf5, ExportFormat::Cut, "cut");
    cut.cut_begin     = 500'010;
    cut.cut_end       = 1'200'010;
    const Events part(ev.begin() + 50'001, ev.begin() + 120'001);
    const Events got = read_all(run(cut));
    CHECK(!got.empty() && equal(got, part, part.front().t - got.front().t));
    cut.input         = raw;
    const Events rough = read_all(run(cut));
    CHECK(!rough.empty());
    if (!rough.empty()) {
        const double length = static_cast<double>(rough.back().t - rough.front().t) / 1e6;
        CHECK(length > 0.6 && length < 0.8);
    }
}

void test_refusals(const fs::path &raw) {
    const auto size = fs::file_size(raw);
    ExportRequest r = request(raw, ExportFormat::Cut, raw.stem().string()); // would replace its input
    r.cut_end       = 1000;
    CHECK(throws(r));
    CHECK(fs::file_size(raw) == size);
    CHECK(eb::free_export_name(r, raw.stem().string()) == raw.stem().string() + "_2");
    r.name    = "x";
    r.cut_end = 0;
    CHECK(throws(r));
    CHECK(throws(request(raw, ExportFormat::Csv, "a/b")));
    CHECK(throws(request(raw, ExportFormat::Csv, "")));
    CHECK(throws(request(raw.parent_path() / "missing.raw", ExportFormat::Csv, "x")));
    ExportRequest video = request(raw, ExportFormat::Avi, "x");
    video.slow_motion   = 0.0;
    CHECK(throws(video));
    CHECK(!eb::export_supported("a.dat", ExportFormat::Cut) && !eb::export_supported("a.dat", ExportFormat::Dat));
    CHECK(!eb::export_supported("a.h5", ExportFormat::Hdf5) && eb::export_supported("a.H5", ExportFormat::Cut));
    ExportJob::Options full;
    full.min_free_bytes = ~std::uintmax_t{0};
    CHECK(throws(request(raw, ExportFormat::Csv, "x"), full));
    CHECK(!leftovers(raw.parent_path()));
}

void test_bad_tools(const fs::path &raw) {
    auto job_of = [&](const std::string &script) {
        ExportJob::Options o;
        o.command = {"sh", "-c", script};
        return std::make_unique<ExportJob>(request(raw, ExportFormat::Csv, "bad"), o);
    };
    const fs::path out = eb::export_output(request(raw, ExportFormat::Csv, "bad"));

    auto job = job_of("echo part > output.csv; echo 'no good' >&2; exit 3");
    CHECK(wait(*job) == State::Failed && job->error() == "no good");
    job = job_of("echo part > output.csv; kill -SEGV $$");
    CHECK(wait(*job) == State::Failed && job->error().find("crashed") != std::string::npos);
    job = job_of("true");
    CHECK(wait(*job) == State::Failed);
    job = job_of("echo part > output.csv; echo 'Unable to write in output.csv'"); // like file_to_csv
    CHECK(wait(*job) == State::Failed);
    CHECK(!fs::exists(out) && !leftovers(raw.parent_path()));

    ExportJob::Options none;
    none.command = {"eb_no_such_tool"};
    ExportJob missing(request(raw, ExportFormat::Csv, "bad"), none);
    CHECK(wait(missing) == State::Failed && missing.error().find("PATH") != std::string::npos);

    // Someone else makes the file meanwhile: it must survive.
    job = job_of("sleep 0.2; echo mine > output.csv");
    std::ofstream(out) << "theirs\n";
    CHECK(wait(*job) == State::Failed);
    std::string text;
    std::ifstream(out) >> text;
    CHECK(text == "theirs");
    fs::remove(out);

    // Cancel, also when the tool ignores SIGTERM and has a child of its own.
    job = job_of("trap '' TERM; echo part > output.csv; sleep 60 & echo $! > ../child.txt; sleep 60");
    const fs::path child_file = raw.parent_path() / "child.txt";
    for (int i = 0; i < 400 && (!fs::exists(child_file) || fs::file_size(child_file) == 0); ++i) {
        job->poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto t0 = std::chrono::steady_clock::now();
    job->cancel();
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(50));
    CHECK(wait(*job, 5.0) == State::Cancelled);
    std::string child;
    std::ifstream(child_file) >> child;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::string stat, state;
    std::ifstream("/proc/" + child + "/stat") >> stat >> stat >> state;
    CHECK(!child.empty() && (state.empty() || state == "Z"));
    CHECK(!fs::exists(out) && !leftovers(raw.parent_path()));
    fs::remove(child_file);

    { auto running = job_of("sleep 60"); } // destroyed while running
    CHECK(!leftovers(raw.parent_path()));

    // The tool must not inherit our files: it would keep the camera open.
    const int fd = ::open("/dev/zero", O_RDONLY); // no O_CLOEXEC, as in OpenEB
    job          = job_of("ls -l /proc/self/fd > output.csv");
    CHECK(wait(*job) == State::Done);
    ::close(fd);
    std::stringstream fds;
    fds << std::ifstream(out).rdbuf();
    CHECK(fds.str().find("/proc") != std::string::npos && fds.str().find("/dev/zero") == std::string::npos);
    fs::remove(out);
}

} // namespace

int main() {
    // A space in the path: metavision_file_to_hdf5 can't open such files by itself.
    const fs::path dir = fs::temp_directory_path() / ("eb export test " + std::to_string(::getpid()));
    fs::create_directories(dir);
    const fs::path raw = dir / "a b .raw";
    const Events ev    = make_events();
    {
        Metavision::RAWEvt2EventFileWriter w(320, 320, raw);
        w.add_events(ev.data(), ev.data() + ev.size());
        w.close();
    }
    test_conversions(raw, ev);
    test_refusals(raw);
    test_bad_tools(raw);
    fs::remove_all(dir);
    return test_result();
}
