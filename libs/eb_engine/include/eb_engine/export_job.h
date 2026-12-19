#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <sys/types.h>

namespace eb {

enum class ExportFormat {
    Hdf5,
    Dat,
    Csv,
    Avi,
    Cut ///< a time range, in the same format as the input (RAW or HDF5)
};

struct ExportRequest {
    std::filesystem::path input;
    ExportFormat format = ExportFormat::Hdf5;
    std::filesystem::path out_dir;
    std::string name; ///< output file name without extension

    // Avi
    std::int64_t accumulation_us = 33'333; ///< events shown in each video frame
    double slow_motion           = 1.0;    ///< 2 = half speed. The video always has 30 frames/s.
    // Cut: the events in [cut_begin, cut_end), µs, in the time EventFile reports
    std::int64_t cut_begin = 0, cut_end = 0;
};

/// Frame rate of every exported video (fixed by metavision_file_to_video).
constexpr int kVideoFps = 30;

/// Whether the installed tools can do it, e.g. they can't cut a DAT file.
bool export_supported(const std::filesystem::path &input, ExportFormat format);
/// The file an export makes.
std::filesystem::path export_output(const ExportRequest &request);
/// Empty if the export can start, else what is wrong (bad name, file exists, ...).
std::string check_export(const ExportRequest &request);
/// `base`, or base_2, base_3, ... : the first one whose output file doesn't exist.
std::string free_export_name(ExportRequest request, const std::string &base);
/// Program and arguments, run inside the job's working folder (see ExportJob).
std::vector<std::string> export_command(const ExportRequest &request);

/// Runs one of OpenEB's metavision_file_* tools as a child process, without a shell.
///
/// The tool works in a hidden temporary folder inside out_dir, on a link to the input with a plain
/// name: metavision_file_to_hdf5 fails on paths with spaces, several tools silently overwrite, and
/// metavision_file_to_dat always writes next to its input. The result is moved to its final name
/// only once it is complete, so a failed or cancelled export leaves nothing behind.
///
/// For one thread (the UI). No method blocks, except the destructor, which kills a running tool.
class ExportJob {
public:
    struct Options {
        std::vector<std::string> command;             ///< instead of export_command() (tests)
        std::uintmax_t min_free_bytes = 500'000'000;  ///< stop before the disk is full
    };
    enum class State { Running, Done, Failed, Cancelled };

    /// Starts the tool. Throws std::runtime_error if check_export() fails or it can't be started.
    explicit ExportJob(const ExportRequest &request) : ExportJob(request, Options()) {}
    ExportJob(const ExportRequest &request, Options options);
    ~ExportJob();
    ExportJob(const ExportJob &)            = delete;
    ExportJob &operator=(const ExportJob &) = delete;

    /// Checks on the tool; call it regularly (e.g. every UI frame). Returns state().
    State poll();
    /// Asks the tool to stop; the state becomes Cancelled a moment later.
    void cancel();

    State state() const {
        return state_;
    }
    const ExportRequest &request() const {
        return request_;
    }
    /// 0..1: how much of the input the tool has read. -1 if unknown (always for HDF5 input).
    float progress() const {
        return progress_;
    }
    /// Size of the output so far.
    std::uintmax_t bytes() const {
        return bytes_;
    }
    double seconds() const;
    /// Done: the files made, the main one first.
    const std::vector<std::filesystem::path> &outputs() const {
        return outputs_;
    }
    /// Failed: why.
    const std::string &error() const {
        return error_;
    }

private:
    void start(const std::vector<std::string> &command);
    void read_output();
    void measure();
    void finish(int wait_status);
    void collect_outputs();
    void fail(std::string why);
    void clean_up();

    ExportRequest request_;
    Options options_;
    std::filesystem::path work_dir_;
    pid_t pid_  = -1;
    int output_ = -1; ///< read end of the tool's stdout and stderr
    std::string text_;
    State state_   = State::Running;
    bool stopping_ = false, cancelled_ = false;
    float progress_        = -1.0f;
    std::uintmax_t bytes_  = 0;
    std::string error_;
    std::vector<std::filesystem::path> outputs_;
    std::chrono::steady_clock::time_point started_, ended_, next_measure_, kill_at_;
};

} // namespace eb
