#include "eb_engine/recordings.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "eb_engine/event_file.h"

namespace eb {

namespace fs = std::filesystem;

RecordingPaths RecordingPaths::from_raw(const fs::path &raw) {
    RecordingPaths p;
    p.raw = p.bias = p.state = raw;
    p.bias.replace_extension(".bias");
    p.state.replace_extension(".json");
    return p;
}

fs::path RecordingPaths::existing() const {
    for (const auto &p : {raw, bias, state}) {
        std::error_code ec;
        if (fs::exists(fs::symlink_status(p, ec))) {
            return p;
        }
    }
    return {};
}

fs::path default_recordings_dir() {
    const char *home = std::getenv("HOME");
    return fs::path(home && *home ? home : ".") / "recordings";
}

std::string recording_name(std::time_t when) {
    std::tm tm{};
    localtime_r(&when, &tm);
    char buf[64];
    std::strftime(buf, sizeof(buf), "recording_%Y-%m-%d_%H-%M-%S", &tm);
    return buf;
}

std::string check_recording_name(const std::string &name) {
    if (name.empty()) {
        return "give the recording a name";
    }
    if (name.find('/') != std::string::npos) {
        return "the name can't contain '/'";
    }
    if (name.front() == '.') {
        return "the name can't start with '.'";
    }
    return {};
}

std::vector<RecordingEntry> list_recordings(const fs::path &dir, std::string &error) {
    error.clear();
    std::vector<std::pair<fs::file_time_type, RecordingEntry>> found;
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code entry_ec; // a file that vanishes meanwhile is just left out
        RecordingEntry e;
        e.path = it->path();
        e.name = e.path.filename().string();
        if (e.name.empty() || e.name.front() == '.') {
            continue;
        }
        e.is_dir = it->is_directory(entry_ec);
        if (!e.is_dir && (!it->is_regular_file(entry_ec) || !is_recording_file(e.path))) {
            continue;
        }
        if (!e.is_dir) {
            e.bytes = it->file_size(entry_ec);
        }
        const auto time = it->last_write_time(entry_ec);
        if (!entry_ec) {
            found.emplace_back(time, std::move(e));
        }
    }
    if (ec) {
        error = "Cannot read " + dir.string() + ": " + ec.message();
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
        if (a.second.is_dir != b.second.is_dir) {
            return a.second.is_dir;
        }
        if (!a.second.is_dir && a.first != b.first) {
            return a.first > b.first;
        }
        return a.second.name < b.second.name;
    });
    std::vector<RecordingEntry> out;
    for (auto &f : found) {
        out.push_back(std::move(f.second));
    }
    return out;
}

std::uintmax_t free_space(const fs::path &dir) {
    std::error_code ec;
    fs::path p = fs::absolute(dir, ec);
    while (!p.empty() && !fs::exists(p, ec) && p != p.parent_path()) {
        p = p.parent_path();
    }
    const auto space = fs::space(p, ec);
    return ec ? 0 : space.available;
}

} // namespace eb
