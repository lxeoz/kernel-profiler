#include "gui/share_window.h"
#include "base/identity.h"
#include "base/text.h"
#include "gui/clipboard_image.h"
#include "gui/file_dialog.h"
#include "gui/start_page.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Share as an image";
constexpr float kWidth = 760, kLeastWidth = 360;            // px at 96 DPI
constexpr float kUsualHeight = 750;                         // of the image; this much space is reserved until it is ready
constexpr int kMostFailures = 3;
}

bool ShareWindow::render(Renderer& renderer)
{
    if (!list_.list) return false;
    auto image = renderer.render(*list_.list, (uint32_t)kCardWidth, list_.height, palette().surface);
    list_ = {};
    if (!image && ++failures_ < kMostFailures) return true;     // the next frame lays it out again
    pending_ = false;
    if (image) image_ = std::move(*image);
    else image_ = {}, problem_ = image.error().message;
    renderer.setPicture(image_);
    return true;
}

void ShareWindow::act(HWND window, const std::filesystem::path& capture)
{
    const Action action = std::exchange(wanted_, Action::None);
    if (action == Action::None || image_.rgba.empty()) return;
    said_.clear();
    error_.clear();
    saved_.clear();
    if (action == Action::Copy)
    {
        if (const auto copied = copyImage(window, image_)) said_ = "✓ Copied. Paste it where you want.";
        else error_ = copied.error().message;
        return;
    }
    constexpr FileType kImages[] = { { L"Image", L"*.png" } };
    const std::wstring name = capture.stem().wstring() + L".png";
    const auto file = askWhereToSave(window, L"Save image", kImages, name.c_str(), L"png");
    if (!file) return;
    if (const auto saved = savePng(image_, *file)) saved_ = *file, said_ = "✓ Saved: " + narrow(file->wstring());
    else error_ = saved.error().message;
}

void ShareWindow::close(Renderer& renderer)
{
    shown_ = pending_ = working_ = false;
    made_.reset();
    list_ = {};
    image_ = {};
    renderer.setPicture({});
}

// Takes the same space before the image is ready, so that nothing moves when it arrives.
void ShareWindow::drawPreview(Renderer& renderer, float width)
{
    const float rows = image_.rgba.empty() ? kUsualHeight : (float)image_.height, height = std::round(width * rows / kCardWidth);
    const ImVec2 at = ImGui::GetCursorScreenPos(), end{ at.x + width, at.y + height };
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, end, palette().surface);
    const ImTextureID picture = image_.rgba.empty() || !problem_.empty() ? 0 : renderer.picture();
    if (picture) list->AddImage(picture, at, end, { 0, 0 }, { 1, 1 }, pending_ ? IM_COL32(255, 255, 255, 110) : IM_COL32_WHITE);
    list->AddRect(at, end, palette().grid);
    ImGui::BeginChild("image", { width, height }, ImGuiChildFlags_NavFlattened);
    if (!problem_.empty()) emptyState("There is nothing to make an image of", problem_);
    else if (!picture) emptyState("Making the image…", "Following what each frame was waiting for.");
    ImGui::EndChild();
}

void ShareWindow::draw(Document& document, Renderer& renderer)
{
    if (std::exchange(opening_, false))
    {
        ImGui::OpenPopup(kTitle);
        close(renderer);
        shown_ = working_ = true;
        waited_ = false;
        said_.clear();
        error_.clear();
        saved_.clear();
        problem_.clear();
    }
    if (!shown_) return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // The whole image must be visible, with the buttons below it.
    const float around = px(210), tallest = std::max(viewport->WorkSize.y - around, px(120));
    const float width = std::clamp(tallest * kCardWidth / kUsualHeight + ImGui::GetStyle().WindowPadding.x * 2, std::min(px(kLeastWidth), viewport->WorkSize.x), std::min(px(kWidth), viewport->WorkSize.x));
    if (!beginCenteredDialog(kTitle, width)) return close(renderer);

    const Cards* cards = cards_.get(document, document.pickedProgram(), UsesNames::Yes, [picked = document.pickedProgram()](const AnalysisContext& c, std::stop_token stop) {
        const OverviewData data = studyOverview(c, picked, stop);
        const std::vector<std::string> names = privateNames();
        return Cards{ resultCard(c.trace(), data, { NamedPrograms::Relevant, names }), resultCard(c.trace(), data, { NamedPrograms::OnlyGame, names }), data.names };
    });
    if (cards_.stale()) cards = nullptr;
    working_ = cards_.running();
    if (!cards && !working_ && !cards_.error().empty()) problem_ = cards_.error();
    if (cards && made_ != std::pair(cards_.generation(), onlyGame_))
    {
        made_ = std::pair(cards_.generation(), onlyGame_);
        failures_ = 0;
        problem_ = (onlyGame_ ? cards->onlyGame : cards->relevant).problem;
        pending_ = problem_.empty();
        if (!pending_) image_ = {};
    }
    if (pending_ && cards) list_ = drawCard(onlyGame_ ? cards->onlyGame : cards->relevant);

    drawPreview(renderer, ImGui::GetContentRegionAvail().x);
    ImGui::Dummy({ 0, px(2) });
    // The image also says that names are missing, but not what to do about it. Once they are loaded, a line in the same place explains why the image changed.
    if (cards)
    {
        waited_ |= cards->names.loading();
        if (cards->names.loading()) wrapped(palette().text, namesNoteText(document, cards->names) + " So may the image.");
        else if (cards->names.needed()) warningBanner("names", namesNoteText(document, cards->names), false);
        else if (waited_) wrapped(palette().text, "The function names of Windows are loaded, and the image is made with them.");
    }
    // Not while it is being made again with more names, so that what is copied is always what is on screen.
    const bool ready = !image_.rgba.empty() && problem_.empty() && !pending_;
    ImGui::BeginDisabled(!problem_.empty());
    if (checkbox("Name only the game", onlyGame_)) said_.clear(), error_.clear(), saved_.clear();
    ImGui::EndDisabled();
    tooltip("The programs behind a cause appear as \"another program\".");
    wrapped(palette().muted, "It leaves out your name and that of the PC, folders and the titles of windows. The names of threads and drivers are the ones that the game and the PC give them.", kSmallSize);
    ImGui::Dummy({ 0, px(2) });
    if (primaryButton("Copy image", ready)) wanted_ = Action::Copy;
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(14), px(8) });
    if (ImGui::Button("Save image…")) wanted_ = Action::Save;
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (!error_.empty()) wrapped(palette().critical, "⚠ " + error_);
    if (!said_.empty()) wrapped(palette().good, said_);
    if (!saved_.empty() && ImGui::Button("Show it in its folder")) showInFolder(saved_);
    endDialog();
}
}
