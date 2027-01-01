#include "gui/copy_window.h"
#include "base/text.h"
#include "gui/widgets.h"
#include "session/capture_copy.h"

#include <format>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Save a copy with names";
constexpr float kWidth = 520;
}

void CopyWindow::drawProgress(Document& document, const NamingOptions& naming)
{
    const auto write = [source = document.file(), naming](const std::filesystem::path& file, const AnalysisContext& c, const FileWriting::Progress& progress, std::stop_token stop) -> FileWriting::Outcome {
        const CaptureCopyOptions options{ .symbols = symbolOptions(naming), .replace = true, .progress = progress };       // the system dialog has already asked
        const auto copy = saveWithNames(source, c.trace(), file, options, stop);
        if (!copy) return { copy.error().message };
        std::string text = std::format("Saved: {} ({:.1f} MB), with the names of {} functions.", narrow(file.wstring()), (double)copy->bytes / (1 << 20), formatCount(copy->functions));
        if (copy->unnamed) text += std::format(" {} files of the capture have none: they changed since then or are not on this PC.", copy->unnamed);
        return { std::move(text), true };
    };
    writing_.draw(document, "Gathering names and writing it…", write);
}

void CopyWindow::draw(Document& document, const NamingOptions& naming)
{
    if (std::exchange(opening_, false))
    {
        writing_.forget();
        ImGui::OpenPopup(kTitle);
    }
    if (!beginCenteredDialog(kTitle, px(kWidth))) return;

    wrapped(palette().text, "Names of functions are taken from the programs of this PC. This saves a copy of the capture that brings them, so that it can be opened on another PC with the same names. "
        "The Code view will still need the program itself.");
    wrapped(palette().muted, kCopyIsWholeCapture);
    wrapped(palette().muted, "To send only the results, use Export report… instead.");
    ImGui::Dummy({ 0, px(4) });
    const bool already = !document.trace().packedNames.empty();
    if (already) wrapped(palette().text, "This capture already brings its names: send this very file.");
    if (primaryButton("Save…", !already && !writing_.working())) wantsFile_ = true;
    drawProgress(document, naming);
    endDialog();
}
}
