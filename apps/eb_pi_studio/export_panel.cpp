// Exporting the open recording to other formats, and cutting a time range out of it.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

#include "studio_ui.h"
#include "ui_common.h"

namespace eb_pi_studio {
namespace {

using Format = eb::ExportFormat;

constexpr std::pair<Format, const char *> kFormats[] = {{Format::Hdf5, "HDF5 (.hdf5)"},
                                                        {Format::Dat, "DAT (.dat)"},
                                                        {Format::Csv, "CSV (.csv)"},
                                                        {Format::Avi, "Video (.avi)"},
                                                        {Format::Cut, "Cut a time range"}};

const char *format_name(Format f) {
    for (const auto &[format, name] : kFormats) {
        if (format == f) {
            return name;
        }
    }
    return "";
}

/// Output bytes per event, measured on real recordings; 0 if it varies too much to say.
double bytes_per_event(Format f) {
    return f == Format::Csv ? 17.0 : f == Format::Dat ? 8.0 : 0.0;
}

void wrapped(const ImVec4 &colour, const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

} // namespace

void StudioUi::update_export() {
    if (!exporting()) {
        return;
    }
    const auto state = export_job_->poll();
    if (state == eb::ExportJob::State::Running) {
        return;
    }
    if (state == eb::ExportJob::State::Done) {
        char took[32];
        std::snprintf(took, sizeof(took), ", in %.1f s", export_job_->seconds());
        for (const auto &f : export_job_->outputs()) {
            log("Exported " + f.string());
        }
        log("Export finished: " + format_bytes(export_job_->bytes()) + took);
    } else if (state == eb::ExportJob::State::Cancelled) {
        log("Export cancelled");
    } else {
        log("Export failed: " + export_job_->error());
    }
    refresh_files();
}

void StudioUi::reset_export_choices() {
    cut_begin_      = 0;
    cut_end_        = -1;
    cut_dragging_   = false;
    export_name_[0] = '\0';
    export_error_.clear();
    if (!exporting()) {
        export_job_.reset(); // the last result was about another file
    }
    if (!eb::export_supported(player_->info().path, export_format_)) {
        for (const auto &f : kFormats) {
            if (eb::export_supported(player_->info().path, f.first)) {
                export_format_ = f.first;
                break;
            }
        }
    }
}

eb::ExportRequest StudioUi::export_request() const {
    eb::ExportRequest r;
    r.input           = player_->info().path;
    r.format          = export_format_;
    r.out_dir         = r.input.parent_path().empty() ? std::filesystem::path(".") : r.input.parent_path();
    r.accumulation_us = video_accumulation_us_;
    r.slow_motion     = static_cast<double>(video_slow_motion_);
    const long long start = player_->start_time(), end = player_->end_time();
    r.cut_begin = start + cut_begin_;
    // The end is exclusive: one more µs to keep the very last event.
    r.cut_end = cut_end_ < 0 || start + cut_end_ >= end ? end + 1 : start + cut_end_;
    r.name    = export_name_;
    if (r.name.empty()) {
        r.name = eb::free_export_name(r, r.input.stem().string() + (r.format == Format::Cut ? "_cut" : ""));
    }
    return r;
}

void StudioUi::start_export() {
    export_error_.clear();
    try {
        const auto request = export_request();
        export_job_        = std::make_unique<eb::ExportJob>(request);
        export_name_[0]    = '\0';
        log("Exporting " + request.input.filename().string() + " to " + eb::export_output(request).string());
    } catch (const std::exception &e) {
        export_job_.reset();
        export_error_ = e.what();
        log("Export failed: " + export_error_);
    }
}

void StudioUi::draw_export_section() {
    if (exporting()) {
        const auto &job   = *export_job_;
        const auto target = eb::export_output(job.request()).filename().string();
        ImGui::TextWrapped("Making %s", target.c_str());
        char text[96];
        if (job.progress() >= 0.0f) {
            std::snprintf(text, sizeof(text), "%.0f%%", job.progress() * 100.0f);
            ImGui::ProgressBar(job.progress(), ImVec2(-1, 0), text);
        } else {
            // The HDF5 library doesn't tell how far it is: a bar that moves back and forth.
            const float phase = static_cast<float>(std::fmod(ImGui::GetTime() * 0.5, 1.0));
            ImGui::ProgressBar(1.0f - std::abs(2.0f * phase - 1.0f), ImVec2(-1, 0), "working...");
        }
        ImGui::TextDisabled("%.0f s, %s written", job.seconds(), format_bytes(job.bytes()).c_str());
        if (ImGui::Button("Cancel export", ImVec2(-1, 0))) {
            export_job_->cancel();
        }
        return;
    }

    const auto &input = player_->info().path;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##export_format", format_name(export_format_))) {
        for (const auto &[format, name] : kFormats) {
            ImGui::BeginDisabled(!eb::export_supported(input, format));
            if (ImGui::Selectable(name, format == export_format_)) {
                export_format_ = format;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    if (export_format_ == Format::Avi) {
        draw_export_video_options();
    } else if (export_format_ == Format::Cut) {
        draw_export_cut_options();
    }

    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##export_name", "name (empty: from the recording)", export_name_, sizeof(export_name_));
    const auto request = export_request();
    const auto target  = eb::export_output(request);
    ImGui::TextDisabled("Makes: %s", target.filename().c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", target.c_str());
    }
    const auto scan = player_->scan();
    if (const double size = bytes_per_event(export_format_) * static_cast<double>(scan.events); scan.done && size > 0.0) {
        const auto bytes = static_cast<std::uintmax_t>(size);
        const auto free  = eb::free_space(request.out_dir);
        ImGui::TextColored(bytes < free ? ImGui::GetStyle().Colors[ImGuiCol_TextDisabled] : kErrorColour,
                           "About %s (%s free)", format_bytes(bytes).c_str(), format_bytes(free).c_str());
    }

    const bool need_length = export_format_ == Format::Cut && player_->end_time() <= player_->start_time();
    const std::string wrong = need_length ? "" : eb::check_export(request);
    ImGui::BeginDisabled(need_length || !wrong.empty());
    if (ImGui::Button(export_format_ == Format::Cut ? "Cut###export" : "Export###export", ImVec2(-1, 0))) {
        start_export();
    }
    ImGui::EndDisabled();
    if (!wrong.empty()) {
        wrapped(kWarnColour, wrong);
    }

    // How the last one went.
    if (!export_error_.empty()) {
        wrapped(kErrorColour, export_error_);
    } else if (export_job_ && export_job_->state() == eb::ExportJob::State::Done) {
        wrapped(kOkColour, "Saved " + export_job_->outputs().front().filename().string() + " (" +
                               format_bytes(export_job_->bytes()) + ")");
        item_tooltip(export_job_->outputs().front().c_str());
    } else if (export_job_ && export_job_->state() == eb::ExportJob::State::Failed) {
        wrapped(kErrorColour, "Export failed: " + export_job_->error());
    } else if (export_job_) {
        ImGui::TextDisabled("Export cancelled.");
    }
}

void StudioUi::draw_export_video_options() {
    const float width = ImGui::GetContentRegionAvail().x * 0.45f;
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat("slow motion", &video_slow_motion_, 0.1f, 100.0f, "%.3gx",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    item_tooltip("10x: one second of the recording lasts 10 seconds in the video.\n"
                 "Below 1x the video is faster than real time.");
    for (const float v : {1.0f, 2.0f, 10.0f, 50.0f}) {
        char label[16];
        std::snprintf(label, sizeof(label), "%.0fx", v);
        if (ImGui::SmallButton(label)) {
            video_slow_motion_ = v;
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();

    const long long step = 1000, step_fast = 10'000;
    ImGui::SetNextItemWidth(width);
    ImGui::InputScalar("accumulation (us)", ImGuiDataType_S64, &video_accumulation_us_, &step, &step_fast);
    video_accumulation_us_ = std::clamp(video_accumulation_us_, 1LL, 10'000'000LL);
    item_tooltip("Events shown in each video frame.");

    // The video always has 30 frames/s, so slow motion sets how far apart its frames are.
    const double apart = 1e6 / (eb::kVideoFps * static_cast<double>(video_slow_motion_));
    const double ratio = static_cast<double>(video_accumulation_us_) / apart;
    const std::string apart_text = format_duration_us(std::llround(apart));
    if (ImGui::SmallButton("Show every event once")) {
        video_accumulation_us_ = std::max(1LL, std::llround(apart));
    }
    if (ratio < 0.99) {
        ImGui::TextWrapped("Frames are %s apart: about %.0f%% of the events are shown.", apart_text.c_str(), ratio * 100.0);
    } else if (ratio > 1.01) {
        ImGui::TextWrapped("Frames are %s apart: each event shows in about %.1f frames (trails).", apart_text.c_str(), ratio);
    } else {
        ImGui::TextWrapped("Every event is shown in exactly one frame.");
    }
    if (const long long length = player_->end_time() - player_->start_time(); player_->end_time() >= 0) {
        ImGui::TextDisabled("Video length %s at %d frames/s",
                            format_time_us(std::llround(static_cast<double>(length) * static_cast<double>(video_slow_motion_))).c_str(),
                            eb::kVideoFps);
    }
}

void StudioUi::draw_export_cut_options() {
    const long long start = player_->start_time(), length = player_->end_time() - start;
    if (player_->end_time() < 0 || length <= 0) {
        ImGui::TextDisabled("Waiting for the recording's length...");
        return;
    }
    long long end = cut_end_ < 0 ? length : cut_end_;
    ImGui::TextWrapped("Right-drag on the seek bar to choose the range, or set it here:");
    const float width = ImGui::GetContentRegionAvail().x * 0.38f;

    auto edit = [&](const char *label, long long &us) {
        double s = static_cast<double>(us) / 1e6;
        ImGui::SetNextItemWidth(width);
        if (ImGui::InputDouble(label, &s, 0.1, 1.0, "%.3f")) {
            us = std::clamp(std::llround(std::clamp(s, 0.0, 1e9) * 1e6), 0LL, length);
            return true;
        }
        return false;
    };
    edit("start (s)", cut_begin_);
    ImGui::SameLine();
    ImGui::BeginDisabled(!have_frame_);
    if (ImGui::SmallButton("here##begin")) {
        cut_begin_ = std::clamp<long long>(shown_.t_begin - start, 0, length);
    }
    ImGui::EndDisabled();
    item_tooltip("The start of the frame on screen");
    if (edit("end (s)  ", end)) {
        cut_end_ = end;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!have_frame_);
    if (ImGui::SmallButton("here##end")) {
        cut_end_ = end = std::clamp<long long>(shown_.t_end - start, 0, length);
    }
    ImGui::EndDisabled();
    item_tooltip("The end of the frame on screen");
    if (ImGui::SmallButton("Whole recording")) {
        cut_begin_ = 0;
        cut_end_   = -1;
        end        = length;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("length %s", format_time_us(end - cut_begin_).c_str());
}

void StudioUi::draw_cut_range(const ImVec2 &seek_min, const ImVec2 &seek_max) {
    if (export_format_ != Format::Cut || exporting()) {
        cut_dragging_ = false;
        return;
    }
    const long long length = player_->end_time() - player_->start_time(); // > 0: the seek bar is active
    // Where the slider puts the middle of its grab for the first and the last value.
    const float margin = 2.0f + ImGui::GetStyle().GrabMinSize * 0.5f;
    const float x0 = seek_min.x + margin, x1 = std::max(x0 + 1.0f, seek_max.x - margin);
    const double at_mouse = std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - x0) / (x1 - x0)), 0.0, 1.0);
    const long long t     = std::llround(at_mouse * static_cast<double>(length));
    if (ImGui::IsItemHovered()) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            cut_dragging_  = true;
            cut_drag_from_ = t;
        } else if (!seek_dragging_ && !cut_dragging_) {
            ImGui::SetTooltip("Right-drag to choose the range to cut");
        }
    }
    if (cut_dragging_) {
        if (t != cut_drag_from_) { // a plain right-click changes nothing
            cut_begin_ = std::min(t, cut_drag_from_);
            cut_end_   = std::max(t, cut_drag_from_);
            ImGui::SetTooltip("%s to %s", format_time_us(cut_begin_).c_str(), format_time_us(cut_end_).c_str());
        }
        cut_dragging_ = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    }

    auto x_of = [&](long long us) {
        return x0 + static_cast<float>(static_cast<double>(std::clamp(us, 0LL, length)) / static_cast<double>(length)) * (x1 - x0);
    };
    const float a = x_of(cut_begin_), b = x_of(cut_end_ < 0 ? length : cut_end_);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (b > a) {
        dl->AddRectFilled(ImVec2(a, seek_min.y), ImVec2(b, seek_max.y), IM_COL32(255, 190, 0, 70));
    }
    for (const float x : {a, b}) {
        dl->AddLine(ImVec2(x, seek_min.y), ImVec2(x, seek_max.y), IM_COL32(255, 190, 0, 255), 2.0f);
    }
}

} // namespace eb_pi_studio
