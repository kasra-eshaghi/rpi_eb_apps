#pragma once

#include <string>

namespace eb {

/// Version of the eb_engine library.
std::string engine_version();

/// Version of the OpenEB (Metavision SDK) the engine was built against, e.g. "5.1.1".
std::string openeb_version();

} // namespace eb
