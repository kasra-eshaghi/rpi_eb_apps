#pragma once

// Small helpers shared by the UI source files.

#include <cstdint>
#include <cstdio>
#include <string>

#include <imgui.h>

namespace eb_pi_studio {

inline const ImVec4 kErrorColour(0.95f, 0.35f, 0.30f, 1.0f);
inline const ImVec4 kOkColour(0.35f, 0.80f, 0.40f, 1.0f);
inline const ImVec4 kWarnColour(1.0f, 0.6f, 0.1f, 1.0f);

/// "2.75 Mev/s", "412 kev/s", "12 ev/s".
inline std::string format_rate(double ev_per_s) {
    char buf[32];
    if (ev_per_s >= 1e6) {
        std::snprintf(buf, sizeof(buf), "%.2f Mev/s", ev_per_s / 1e6);
    } else if (ev_per_s >= 1e3) {
        std::snprintf(buf, sizeof(buf), "%.0f kev/s", ev_per_s / 1e3);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f ev/s", ev_per_s);
    }
    return buf;
}

/// "250 us", "33.0 ms", "1.50 s".
inline std::string format_duration_us(long long us) {
    char buf[32];
    if (us >= 1'000'000) {
        std::snprintf(buf, sizeof(buf), "%.2f s", static_cast<double>(us) / 1e6);
    } else if (us >= 1000) {
        std::snprintf(buf, sizeof(buf), "%.1f ms", static_cast<double>(us) / 1e3);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld us", us);
    }
    return buf;
}

/// 1234567 -> "1,234,567".
inline std::string format_count(std::uint64_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) {
            out += ',';
        }
        out += digits[i];
    }
    return out;
}

/// Hover tooltip for the last item.
inline void item_tooltip(const char *text) {
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", text);
    }
}

} // namespace eb_pi_studio
