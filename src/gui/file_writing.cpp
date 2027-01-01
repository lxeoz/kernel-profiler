#include "gui/file_writing.h"
#include "gui/start_page.h"
#include "gui/widgets.h"

#include <algorithm>

namespace kprof::gui
{
namespace
{
constexpr double kStep = 0.01;              // of progress worth drawing
}

void FileWriting::start(std::filesystem::path file)
{
    outcome_.reset();
    job_.emplace().file = std::move(file);
}

void FileWriting::forget()
{
    if (!working()) job_.reset(), outcome_.reset();
}

void FileWriting::draw(Document& document, std::string_view doing, Write write)
{
    if (!job_) return;
    ImGui::Dummy({ 0, px(2) });
    if (!outcome_)
    {
        const auto work = [file = job_->file, write = std::move(write), progress = job_->progress, notify = document.notifier()](const AnalysisContext& c, std::stop_token stop) {
            const Progress advance = [&](double done) {
                if (done - *progress < kStep) return;
                *progress = done;
                notify();
            };
            return write(file, c, advance, stop);
        };
        const Outcome* done = job_->writing->get(document, 0, UsesNames::No, work);
        if (done) outcome_ = *done;
        else if (!job_->writing->error().empty()) outcome_ = Outcome{ job_->writing->error() };
    }
    if (!outcome_)
    {
        ImGui::ProgressBar((float)std::clamp(job_->progress->load(), 0.0, 1.0), { -1, px(6) }, "");
        mutedText(doing);
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) job_.reset();
        return;
    }
    wrapped(outcome_->saved ? palette().good : palette().critical, (outcome_->saved ? "✓ " : "⚠ ") + outcome_->text);
    if (outcome_->saved && ImGui::Button("Show it in its folder")) showInFolder(job_->file);
}
}
