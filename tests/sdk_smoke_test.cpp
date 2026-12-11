// Smoke test: one header from each SDK module, plus a small use of each library,
// to prove the build finds, compiles against and links to OpenEB.
#include <iostream>
#include <iterator>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>                       // base
#include <metavision/sdk/core/algorithms/polarity_filter_algorithm.h>  // core
#include <metavision/sdk/stream/camera.h>                              // stream
#include <metavision/sdk/ui/utils/window.h>                            // ui
#include <metavision/hal/device/device_discovery.h>                    // hal
#include <metavision/sdk/version.h>

int main() {
    std::cout << "Metavision SDK " << METAVISION_SDK_VERSION_MAJOR << '.' << METAVISION_SDK_VERSION_MINOR << '.'
              << METAVISION_SDK_VERSION_PATCH << '\n';

    // base + core: keep only the positive-polarity events.
    const std::vector<Metavision::EventCD> events = {{10, 20, 1, 100}, {11, 21, 0, 200}, {12, 22, 1, 300}};
    std::vector<Metavision::EventCD> positive;
    Metavision::PolarityFilterAlgorithm filter(1);
    filter.process_events(events.cbegin(), events.cend(), std::back_inserter(positive));
    if (positive.size() != 2) {
        std::cerr << "FAIL: polarity filter kept " << positive.size() << " events, expected 2\n";
        return 1;
    }

    // stream: an unopened camera object (no hardware needed).
    Metavision::Camera camera;

    // hal: ask for the list of plugins/devices (an empty list is fine here).
    const auto devices = Metavision::DeviceDiscovery::list();

    std::cout << "PASS: base, core, stream, ui and hal found and linked (" << devices.size()
              << " device(s) visible)\n";
    return 0;
}
