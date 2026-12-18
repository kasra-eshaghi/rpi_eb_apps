#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace eb {

/// The files that belong to one recording: X.raw, plus the camera settings at the time it was
/// started: X.bias and X.json (camera state).
struct RecordingPaths {
    std::filesystem::path raw, bias, state;
    static RecordingPaths from_raw(const std::filesystem::path &raw);
    /// The first of the three that exists already, or an empty path.
    std::filesystem::path existing() const;
};

/// ~/recordings
std::filesystem::path default_recordings_dir();

/// "recording_2026-12-18_14-03-59" (local time).
std::string recording_name(std::time_t when);

/// Empty if `name` can be used as a file name inside the recordings folder, else what is wrong.
std::string check_recording_name(const std::string &name);

/// One line of the file browser.
struct RecordingEntry {
    std::filesystem::path path;
    std::string name;
    bool is_dir          = false;
    std::uintmax_t bytes = 0;
};
/// Subfolders (first, by name) and recordings (newest first) in `dir`; hidden ones are left out.
/// `error` is set if the folder can't be read.
std::vector<RecordingEntry> list_recordings(const std::filesystem::path &dir, std::string &error);

/// Free space for the folder (or its nearest existing parent), bytes; 0 if unknown.
std::uintmax_t free_space(const std::filesystem::path &dir);

} // namespace eb
