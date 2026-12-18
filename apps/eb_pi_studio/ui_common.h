#pragma once

// Small helpers shared by the UI source files.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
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

/// Position in a recording: "0:07.250", "12:03.004".
inline std::string format_time_us(long long us) {
    char buf[32];
    const long long ms = (us < 0 ? 0 : us) / 1000;
    std::snprintf(buf, sizeof(buf), "%lld:%02lld.%03lld", ms / 60'000, ms / 1000 % 60, ms % 1000);
    return buf;
}

/// "812 kB", "34.5 MB", "1.20 GB".
inline std::string format_bytes(std::uintmax_t bytes) {
    char buf[32];
    const double b = static_cast<double>(bytes);
    if (b >= 1e9) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", b / 1e9);
    } else if (b >= 1e6) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", b / 1e6);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f kB", b / 1e3);
    }
    return buf;
}

/// Where the app keeps its own files: ~/eb_pi_studio
inline std::filesystem::path app_dir() {
    const char *home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") / "eb_pi_studio";
}

/// A small heading with a line under it (ImGui 1.86 has no SeparatorText).
inline void section_title(const char *text) {
    ImGui::Spacing();
    ImGui::TextDisabled("%s", text);
    ImGui::Separator();
}

/// Two-column row in an info table.
inline void info_row(const char *label, const std::string &value) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextDisabled("%s", label);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextWrapped("%s", value.empty() ? "-" : value.c_str());
}

/// Hover tooltip for the last item.
inline void item_tooltip(const char *text) {
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", text);
    }
}

} // namespace eb_pi_studio
