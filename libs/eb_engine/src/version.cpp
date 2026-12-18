#include "eb_engine/version.h"

#include <metavision/sdk/version.h>

namespace eb {

std::string engine_version() {
    return "0.0.1";
}

std::string openeb_version() {
    return std::to_string(METAVISION_SDK_VERSION_MAJOR) + '.' + std::to_string(METAVISION_SDK_VERSION_MINOR) + '.' +
           std::to_string(METAVISION_SDK_VERSION_PATCH);
}

} // namespace eb
