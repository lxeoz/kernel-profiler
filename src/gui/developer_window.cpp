#include "gui/developer_window.h"
#include "gui/file_dialog.h"
#include "gui/widgets.h"
#include "session/capture_copy.h"
#include "session/developer_file.h"

#include <format>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Send to the developer";
constexpr float kWidth = 560;
constexpr int kAround[] = { 2, 5, 10, 20 };
}

void DeveloperWindow::askWhere(HWND window, const std::filesystem::path& capture)
{
    constexpr FileType kZip[] = { { L"Compressed folder (*.zip)", L"*.zip" }, { L"Only the capture (*.etl)", L"*.etl" } };
    const std::wstring name = developerFileName(capture);
    const std::wstring extension = std::filesystem::path(name).extension().wstring().substr(1);
    if (auto file = askWhereToSave(window, L"Save the file for the developer", kZip, name.c_str(), extension.c_str())) save(std::move(*file));
}

void DeveloperWindow::drawProgress(Document& document, const NamingOptions& naming)
{
    const auto write = [frame = frame_, around = around_, source = document.file(), picked = document.pickedProgram(), naming](const std::filesystem::path& file, const AnalysisContext& c,
                           const FileWriting::Progress& progress, std::stop_token stop) -> FileWriting::Outcome {
        DeveloperFileOptions options{ .frame = frame, .around = (double)around, .symbols = symbolOptions(naming), .replace = true, .progress = progress };      // the system dialog has already asked
        if (picked) options.process = picked->process, options.swapChain = picked->swapChain;
        const auto made = saveForDeveloper(source, c.trace(), file, options, stop);
        if (!made) return { made.error().message };
        return { developerFileText(*made), true };
    };
    writing_.draw(document, "Cutting that moment, gathering names and checking the result…", write);
}

void DeveloperWindow::drawChoices()
{
    if (frame_)
    {
        ImGui::TextUnformatted(std::format("About frame {}, the selected one.", formatCount(*frame_)).c_str());
        ImGui::SameLine();
        if (link("Use the worst one")) frame_.reset();
    }
    else wrapped(palette().text, "About the worst slow frame of the game. To choose another, select it in Stutters.");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Seconds to keep before and after it");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(px(80));
    if (ImGui::BeginCombo("##around", std::to_string(around_).c_str()))
    {
        for (int seconds : kAround)
            if (ImGui::Selectable(std::to_string(seconds).c_str(), seconds == around_)) around_ = seconds;
        ImGui::EndCombo();
    }
    tooltip("More seconds make a bigger file. A frame is judged against the ones around it, so with very few the explanation can change.");
}

void DeveloperWindow::draw(Document& document, const NamingOptions& naming)
{
    if (std::exchange(opening_, false))
    {
        writing_.forget();
        ImGui::OpenPopup(kTitle);
    }
    if (!beginCenteredDialog(kTitle, px(kWidth))) return;

    wrapped(palette().text, "Makes one small file for you to attach when you report a problem to the developer of the game. The capture inside opens with this program and with Windows Performance Analyzer.");
    wrapped(palette().muted, kDeveloperFileHolds);
    wrapped(palette().muted, kDeveloperFileLeavesOut);
    wrapped(palette().text, kDeveloperFileStillSays);
    ImGui::Dummy({ 0, px(4) });
    const bool already = document.trace().piece.has_value();
    if (already) wrapped(palette().text, "This capture was already made for that: send this very file.");
    else drawChoices();
    if (primaryButton("Save…", !already && !writing_.working())) wantsFile_ = true;
    drawProgress(document, naming);
    endDialog();
}
}
