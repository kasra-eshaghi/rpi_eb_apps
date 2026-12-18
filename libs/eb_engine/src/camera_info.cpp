#include "eb_engine/camera_info.h"

#include <exception>

#include <metavision/hal/device/device.h>
#include <metavision/hal/facilities/i_antiflicker_module.h>
#include <metavision/hal/facilities/i_camera_synchronization.h>
#include <metavision/hal/facilities/i_digital_crop.h>
#include <metavision/hal/facilities/i_digital_event_mask.h>
#include <metavision/hal/facilities/i_erc_module.h>
#include <metavision/hal/facilities/i_event_decoder.h>
#include <metavision/hal/facilities/i_event_rate_activity_filter_module.h>
#include <metavision/hal/facilities/i_event_trail_filter_module.h>
#include <metavision/hal/facilities/i_events_stream.h>
#include <metavision/hal/facilities/i_events_stream_decoder.h>
#include <metavision/hal/facilities/i_geometry.h>
#include <metavision/hal/facilities/i_hw_identification.h>
#include <metavision/hal/facilities/i_hw_register.h>
#include <metavision/hal/facilities/i_ll_biases.h>
#include <metavision/hal/facilities/i_monitoring.h>
#include <metavision/hal/facilities/i_plugin_software_info.h>
#include <metavision/hal/facilities/i_roi.h>
#include <metavision/hal/facilities/i_roi_pixel_mask.h>
#include <metavision/hal/facilities/i_trigger_in.h>
#include <metavision/hal/facilities/i_trigger_out.h>
#include <metavision/sdk/base/events/event_cd.h>
#include <metavision/sdk/stream/camera.h>

#include "eb_engine/sensor_subdev.h"

namespace eb {
namespace {

template <typename Facility>
void probe(Metavision::Device &device, const char *name, CameraInfo &info) {
    bool present = false;
    try {
        present = device.get_facility<Facility>() != nullptr;
    } catch (const std::exception &) {
    }
    info.facilities.emplace_back(name, present);
}

} // namespace

CameraInfo read_camera_info(Metavision::Camera &camera) {
    CameraInfo info;
    try {
        info.width  = camera.geometry().get_width();
        info.height = camera.geometry().get_height();
    } catch (const std::exception &) {
    }

    Metavision::Device *device = nullptr;
    try {
        device = &camera.get_device();
    } catch (const std::exception &) {
    }
    if (device) {
        try {
            if (auto *id = device->get_facility<Metavision::I_HW_Identification>()) {
                const auto sensor   = id->get_sensor_info();
                info.sensor_name    = sensor.name_;
                info.sensor_version = std::to_string(sensor.major_version_) + '.' + std::to_string(sensor.minor_version_);
                info.serial         = id->get_serial();
                info.integrator     = id->get_integrator();
                info.connection     = id->get_connection_type();
                // e.g. "EVT21;height=320;width=320": keep the format name.
                const std::string fmt = id->get_current_data_encoding_format();
                info.event_format     = fmt.substr(0, fmt.find(';'));
            }
            if (auto *sw = device->get_facility<Metavision::I_PluginSoftwareInfo>()) {
                info.plugin_name = sw->get_plugin_name();
            }
        } catch (const std::exception &) {
        }

        auto &d = *device;
        probe<Metavision::I_HW_Identification>(d, "HW identification", info);
        probe<Metavision::I_PluginSoftwareInfo>(d, "Plugin software info", info);
        probe<Metavision::I_Geometry>(d, "Geometry", info);
        probe<Metavision::I_EventsStream>(d, "Events stream", info);
        probe<Metavision::I_EventsStreamDecoder>(d, "Events stream decoder", info);
        probe<Metavision::I_EventDecoder<Metavision::EventCD>>(d, "CD event decoder", info);
        probe<Metavision::I_LL_Biases>(d, "Biases (LL biases)", info);
        probe<Metavision::I_ROI>(d, "ROI / RONI", info);
        probe<Metavision::I_RoiPixelMask>(d, "ROI pixel mask", info);
        probe<Metavision::I_ErcModule>(d, "ERC (event rate control)", info);
        probe<Metavision::I_CameraSynchronization>(d, "Camera synchronization", info);
        probe<Metavision::I_DigitalCrop>(d, "Digital crop", info);
        probe<Metavision::I_DigitalEventMask>(d, "Digital event mask", info);
        probe<Metavision::I_AntiFlickerModule>(d, "Anti-flicker (AFK)", info);
        probe<Metavision::I_EventTrailFilterModule>(d, "Event trail filter (STC/trail)", info);
        probe<Metavision::I_EventRateActivityFilterModule>(d, "Event rate activity filter", info);
        probe<Metavision::I_TriggerIn>(d, "Trigger in", info);
        probe<Metavision::I_TriggerOut>(d, "Trigger out", info);
        probe<Metavision::I_Monitoring>(d, "Monitoring", info);
        probe<Metavision::I_HW_Register>(d, "HW register access", info);
    }

    if (auto subdev = find_sensor_subdev()) {
        info.sensor_subdev     = subdev->string();
        info.link_frequency_hz = read_link_frequency(*subdev);
    }
    return info;
}

} // namespace eb
