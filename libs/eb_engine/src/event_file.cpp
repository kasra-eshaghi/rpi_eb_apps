#include "eb_engine/event_file.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

#include <metavision/hal/device/device.h>
#include <metavision/hal/device/device_discovery.h>
#include <metavision/hal/facilities/i_events_stream.h>
#include <metavision/hal/facilities/i_geometry.h>
#include <metavision/hal/facilities/i_hw_identification.h>
#include <metavision/hal/utils/hal_exception.h>
#include <metavision/hal/utils/raw_file_config.h>
#include <metavision/sdk/stream/dat_event_file_reader.h>
#include <metavision/sdk/stream/hdf5_event_file_reader.h>
#include <metavision/sdk/stream/raw_event_file_reader.h>

namespace eb {
namespace {

using Metavision::EventCD;
using Metavision::timestamp;

std::string lower_extension(const std::filesystem::path &path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext;
}

/// The HDF5 library may be built without thread safety, and the player and the file scan read the
/// same file from two threads. Every use of an HDF5 reader goes through this lock.
std::mutex &hdf5_mutex() {
    static std::mutex m;
    return m;
}

std::string field(const std::unordered_map<std::string, std::string> &m, const std::string &key) {
    const auto it = m.find(key);
    return it == m.end() ? std::string() : it->second;
}

} // namespace

bool is_recording_file(const std::filesystem::path &path) {
    const std::string ext = lower_extension(path);
    return ext == ".raw" || ext == ".hdf5" || ext == ".h5" || ext == ".dat";
}

struct EventFile::Impl {
    FileInfo info;
    bool hdf5 = false;
    std::unique_ptr<Metavision::Device> device; ///< RAW only; must outlive the reader
    Metavision::I_EventsStream *stream = nullptr;
    std::unique_ptr<Metavision::EventFileReader> reader;
    std::vector<EventCD> *sink = nullptr; ///< where read() collects the events
    std::uint64_t bytes        = 0;

    std::unique_lock<std::mutex> lock() const {
        return hdf5 ? std::unique_lock<std::mutex>(hdf5_mutex()) : std::unique_lock<std::mutex>();
    }

    void open_raw(const std::filesystem::path &path, bool build_index) {
        Metavision::RawFileConfig cfg;
        cfg.n_events_to_read_ = 131'072; // small buffers: a seek throws away what was read ahead
        cfg.n_read_buffers_   = 4;
        cfg.do_time_shifting_ = true;
        cfg.build_index_      = build_index;
        device                = Metavision::DeviceDiscovery::open_raw_file(path, cfg);
        if (!device) {
            throw std::runtime_error("no OpenEB plugin can read it");
        }
        stream       = device->get_facility<Metavision::I_EventsStream>();
        auto raw     = std::make_unique<Metavision::RAWEventFileReader>(*device, path);
        auto *reader_ptr = raw.get();
        raw->add_raw_read_callback([this](const std::uint8_t *b, const std::uint8_t *e) { bytes += e - b; });
        reader = std::move(raw);

        info.container = "RAW";
        if (auto *geom = device->get_facility<Metavision::I_Geometry>()) {
            info.width  = geom->get_width();
            info.height = geom->get_height();
        }
        if (auto *id = device->get_facility<Metavision::I_HW_Identification>()) {
            const std::string fmt = id->get_current_data_encoding_format(); // "EVT21;height=320;width=320"
            info.event_format     = fmt.substr(0, fmt.find(';'));
            info.sensor_name      = id->get_sensor_info().name_;
            info.serial           = id->get_serial();
            info.integrator       = id->get_integrator();
        }
        const auto meta  = reader->get_metadata_map();
        info.plugin_name = field(meta, "plugin_name");
        info.date        = field(meta, "date");
        reader_ptr->start();
    }

    void open_other(const std::filesystem::path &path) {
        if (hdf5) {
            reader         = std::make_unique<Metavision::HDF5EventFileReader>(path, true);
            info.container = "HDF5";
        } else {
            reader         = std::make_unique<Metavision::DATEventFileReader>(path);
            info.container = "DAT";
        }
        const auto meta = reader->get_metadata_map();
        if (std::sscanf(field(meta, "geometry").c_str(), "%dx%d", &info.width, &info.height) != 2) {
            info.width = info.height = 0;
        }
        info.sensor_name = field(meta, "sensor_name");
        info.serial      = field(meta, "serial_number");
        info.integrator  = field(meta, "integrator_name");
        info.plugin_name = field(meta, "plugin_name");
        info.date        = field(meta, "date");
    }
};

EventFile::EventFile(const std::filesystem::path &path, bool build_index) : impl_(std::make_unique<Impl>()) {
    const std::string name = path.filename().string();
    if (!is_recording_file(path)) {
        throw std::runtime_error("Cannot open " + name + ": not a RAW, HDF5 or DAT file");
    }
    std::error_code ec;
    impl_->info.path       = path;
    impl_->info.size_bytes = std::filesystem::file_size(path, ec);
    if (ec) {
        throw std::runtime_error("Cannot open " + name + ": " + ec.message());
    }
    const std::string ext = lower_extension(path);
    impl_->hdf5           = ext == ".hdf5" || ext == ".h5";
    const auto guard      = impl_->lock();
    std::string error;
    try {
        if (ext == ".raw") {
            impl_->open_raw(path, build_index);
        } else {
            impl_->open_other(path);
        }
        impl_->reader->add_read_callback([impl = impl_.get()](const EventCD *begin, const EventCD *end) {
            if (impl->sink) {
                impl->sink->insert(impl->sink->end(), begin, end);
            }
        });
        if (impl_->info.width <= 0 || impl_->info.height <= 0) {
            error = "the file doesn't give the sensor size";
        }
    } catch (const Metavision::HalException &) { // its text is a multi-line report; OpenEB logs it
        error = "OpenEB doesn't recognise it as an event recording";
    } catch (const std::exception &e) {
        error = e.what();
    } catch (...) { // H5::Exception is not a std::exception
        error = "the file is damaged or not in the expected format";
    }
    if (!error.empty()) {
        impl_->reader.reset(); // while the HDF5 lock is held
        throw std::runtime_error("Cannot open " + name + ": " + error);
    }
}

EventFile::~EventFile() {
    const auto guard = impl_->lock();
    if (auto *raw = dynamic_cast<Metavision::RAWEventFileReader *>(impl_->reader.get())) {
        try {
            raw->stop();
        } catch (const std::exception &) {
        }
    }
    impl_->reader.reset();
}

const FileInfo &EventFile::info() const {
    return impl_->info;
}

bool EventFile::read(std::vector<EventCD> &out) {
    const auto guard = impl_->lock();
    impl_->sink      = &out;
    bool more        = false;
    try {
        more = impl_->reader->read();
    } catch (const std::exception &) {
        impl_->sink = nullptr;
        throw;
    } catch (...) {
        impl_->sink = nullptr;
        throw std::runtime_error("the file could not be read (damaged?)");
    }
    impl_->sink = nullptr;
    return more;
}

EventFile::SeekState EventFile::seek_state() const {
    if (impl_->hdf5) {
        return SeekState::Ready;
    }
    if (!impl_->stream) {
        return SeekState::Unsupported;
    }
    timestamp lo = -1, hi = -1;
    switch (impl_->stream->get_seek_range(lo, hi)) {
    case Metavision::I_EventsStream::IndexStatus::Good:
        return lo >= 0 ? SeekState::Ready : SeekState::Unsupported; // no valid time: no events
    case Metavision::I_EventsStream::IndexStatus::Building:
        return SeekState::Building;
    default:
        return SeekState::Unsupported;
    }
}

timestamp EventFile::seek_min() const {
    const auto guard = impl_->lock();
    timestamp lo = -1, hi = -1;
    impl_->reader->get_seek_range(lo, hi);
    return lo;
}

timestamp EventFile::seek_max() const {
    const auto guard = impl_->lock();
    timestamp lo = -1, hi = -1;
    impl_->reader->get_seek_range(lo, hi);
    return hi;
}

bool EventFile::seek(timestamp t) {
    if (seek_state() != SeekState::Ready) {
        return false;
    }
    const timestamp lo = seek_min(), hi = seek_max();
    // The RAW index starts at its first valid bookmark, after the first few events.
    if (t <= lo) {
        return false;
    }
    const auto guard = impl_->lock();
    try {
        return impl_->reader->seek(std::min(t, hi));
    } catch (...) {
        return false;
    }
}

timestamp EventFile::stored_duration() const {
    if (impl_->stream) {
        return -1; // RAWEventFileReader::get_duration() would read the whole file
    }
    const auto guard = impl_->lock();
    try {
        return impl_->reader->get_duration();
    } catch (...) {
        return -1;
    }
}

std::uint64_t EventFile::bytes_read() const {
    return impl_->bytes;
}

} // namespace eb
