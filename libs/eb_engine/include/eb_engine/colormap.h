#pragma once

#include <array>

#include "eb_engine/event_frame.h"

namespace eb {

/// Colour maps for values in 0..255 (OpenCV's).
enum class Colormap { Jet, Turbo, Inferno, Gray };

/// 256 colours, index 0 = lowest value.
const std::array<Rgba, 256> &colormap_lut(Colormap map);

} // namespace eb
