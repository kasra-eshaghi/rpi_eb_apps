#include "eb_engine/colormap.h"

#include <opencv2/imgproc.hpp>

namespace eb {
namespace {

std::array<Rgba, 256> make_lut(Colormap map) {
    cv::Mat gray(1, 256, CV_8UC1), bgr;
    for (int i = 0; i < 256; ++i) {
        gray.at<std::uint8_t>(0, i) = static_cast<std::uint8_t>(i);
    }
    if (map == Colormap::Gray) {
        cv::cvtColor(gray, bgr, cv::COLOR_GRAY2BGR);
    } else {
        cv::applyColorMap(gray, bgr,
                          map == Colormap::Turbo     ? cv::COLORMAP_TURBO
                          : map == Colormap::Inferno ? cv::COLORMAP_INFERNO
                                                     : cv::COLORMAP_JET);
    }
    std::array<Rgba, 256> lut;
    for (int i = 0; i < 256; ++i) {
        const auto &c = bgr.at<cv::Vec3b>(0, i);
        lut[i]        = {c[2], c[1], c[0], 255};
    }
    return lut;
}

} // namespace

const std::array<Rgba, 256> &colormap_lut(Colormap map) {
    static const std::array<std::array<Rgba, 256>, 4> luts = {make_lut(Colormap::Jet), make_lut(Colormap::Turbo),
                                                              make_lut(Colormap::Inferno), make_lut(Colormap::Gray)};
    return luts[static_cast<std::size_t>(map)];
}

} // namespace eb
