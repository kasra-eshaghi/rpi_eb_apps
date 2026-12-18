#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>
#include <metavision/sdk/base/utils/timestamp.h>

namespace eb {

/// What the header of a recording says.
struct FileInfo {
    std::filesystem::path path;
    std::string container;    ///< "RAW", "HDF5" or "DAT"
    std::string event_format; ///< RAW only, e.g. "EVT21"
    std::string sensor_name;  ///< e.g. "GenX320", empty if the file doesn't say
    std::string serial;
    std::string integrator;
    std::string plugin_name;
    std::string date;
    int width = 0, height = 0;
    std::uintmax_t size_bytes = 0;
};

/// True for the extensions EventFile can open (.raw, .hdf5, .h5, .dat; any case).
bool is_recording_file(const std::filesystem::path &path);

/// A recording opened for reading, on top of OpenEB's pull-based EventFileReader classes.
/// Use each object from one thread at a time.
class EventFile {
public:
    /// Throws std::runtime_error if the file can't be read or has no sensor size.
    /// `build_index` (RAW only): load the seek index (<file>.raw.tmp_index), or build it in the
    /// background if it is missing. Without it the file can only be read from start to end.
    explicit EventFile(const std::filesystem::path &path, bool build_index = true);
    ~EventFile();
    EventFile(const EventFile &)            = delete;
    EventFile &operator=(const EventFile &) = delete;

    const FileInfo &info() const;

    /// Reads the next piece of the file and appends its events (possibly none) to `out`.
    /// Returns false at the end of the file. Throws std::exception on a read error.
    bool read(std::vector<Metavision::EventCD> &out);

    enum class SeekState {
        Unsupported, ///< this format can't seek, or the index could not be built
        Building,    ///< the index is still being built
        Ready
    };
    SeekState seek_state() const;
    /// Seekable range, µs. Only valid when seek_state() is Ready.
    Metavision::timestamp seek_min() const;
    Metavision::timestamp seek_max() const;
    /// Jumps to `t` or a little before it: the next events read can be older than `t`, but no
    /// event at or after `t` is missed. Returns false if that isn't possible (index not ready,
    /// or `t` at or before seek_min(): open the file again to read from the start).
    bool seek(Metavision::timestamp t);

    /// Duration stored in the file, -1 if it isn't (RAW).
    Metavision::timestamp stored_duration() const;
    /// Bytes decoded so far (RAW only, 0 otherwise).
    std::uint64_t bytes_read() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eb
