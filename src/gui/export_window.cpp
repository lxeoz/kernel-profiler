#include "gui/export_window.h"
#include "analysis/frames_csv.h"
#include "analysis/json_report.h"
#include "analysis/program_choice.h"
#include "base/identity.h"
#include "base/text.h"
#include "gui/file_dialog.h"
#include "gui/start_page.h"
#include "gui/views/overview_data.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Export data";
constexpr float kWidth = 560;
constexpr char kResultsHelp[] = "What stands out, the figures, and each slow frame with its causes, for scripts and other tools.";
constexpr char kFramesHelp[] = "One row per frame, with the columns of PresentMon. CapFrameX and spreadsheets open it.";

struct Named { NamedPrograms programs; const char* label; };
constexpr Named kNamed[] = { { NamedPrograms::Relevant, "The game and those that matter" }, { NamedPrograms::OnlyGame, "Only the game" }, { NamedPrograms::All, "All of them" } };
}

std::string ExportWindow::write(const AnalysisContext& context, const Job& job, std::stop_token stop)
{
    const Trace& trace = context.trace();
    std::string text;
    if (job.format == Format::Frames)
    {
        FramesCsv csv = presentMonCsv(trace, job.process, privateNames(), job.picked ? job.picked->swapChain : 0);
        if (!csv.frames) return "There are no frames to export.";
        text = std::move(csv.text);
    }
    else
    {
        const GameStudy study = studyPicked(context, job.picked, stop);
        const Findings findings = findWhatStandsOut(trace, context.usage(), study, context.names(), stop);
        text = jsonReport(trace, context.usage(), study, findings, context.names(), { job.programs, privateNames() }, stop);
    }
    if (stop.stop_requested()) return {};
    std::ofstream out(job.file, std::ios::binary);
    out << text;
    out.close();
    return out ? std::string() : std::format("It could not be written to {}.", narrow(job.file.wstring()));
}

void ExportWindow::askWhere(HWND owner, const std::filesystem::path& capture)
{
    constexpr FileType kResults[] = { { L"JSON", L"*.json" } }, kFrames[] = { { L"CSV", L"*.csv" } };
    const bool results = format_ == Format::Results;
    const std::wstring name = capture.stem().wstring() + (results ? L".json" : L".csv");
    auto file = askWhereToSave(owner, L"Export data", results ? kResults : kFrames, name.c_str(), results ? L"json" : L"csv");
    if (!file) return;
    job_ = Job{ ++jobs_, std::move(*file), format_, programs_, process_, picked_ };
    started_ = false;
}

// The same program that Overview and the HTML report are about.
void ExportWindow::chooseProgram(Document& document)
{
    process_ = kNoIndex;
    picked_ = document.pickedProgram();
    if (picked_) process_ = picked_->process;
    else if (const ProgramFrames* game = document.programs().game()) process_ = game->process;
    if (process_ != kNoIndex) document.requestSymbols(process_);
    else format_ = Format::Results;
}

void ExportWindow::drawNamed()
{
    ImGui::Dummy({ 0, px(4) });
    heading("Programs that it names");
    const auto chosen = std::ranges::find(kNamed, programs_, &Named::programs);
    ImGui::SetNextItemWidth(px(280));
    if (!beginField("##named", chosen->label)) return;
    for (const Named& named : kNamed)
        if (ImGui::Selectable(named.label, named.programs == programs_)) programs_ = named.programs;
    ImGui::EndCombo();
}

void ExportWindow::drawProgress(Document& document)
{
    if (!job_) return;
    ImGui::Dummy({ 0, px(2) });
    // The results name the functions that slowed the game down, so it waits for the symbols.
    if (!started_ && job_->format == Format::Results && document.symbols().busy)
    {
        mutedText("Waiting for the names of the functions…");
        ImGui::SameLine();
        if (!ImGui::SmallButton("Save it without them")) return;
    }
    started_ = true;
    writing_.get(document, *job_, UsesNames::No, [job = *job_](const AnalysisContext& c, std::stop_token stop) { return write(c, job, stop); });
    if (!done()) return mutedText("Writing it…");
    if (const std::string& error = writing_.value() ? *writing_.value() : writing_.error(); !error.empty()) return wrapped(palette().critical, "⚠ " + error);
    wrapped(palette().good, std::format("✓ Saved: {}", narrow(job_->file.wstring())));
    if (ImGui::Button("Show it in its folder")) showInFolder(job_->file);
}

void ExportWindow::draw(Document& document)
{
    if (std::exchange(opening_, false))
    {
        if (settled()) job_.reset(), started_ = false;       // the outcome of the last one
        ImGui::OpenPopup(kTitle);
        chooseProgram(document);
    }
    if (!beginCenteredDialog(kTitle, px(kWidth))) return;

    const Trace& trace = document.trace();
    if (process_ == kNoIndex) wrapped(palette().text, "Nothing in this capture looks like a game. To export the frames of another program, choose it first at the top of Overview.");
    else wrapped(palette().text, std::format("For other programs to read what this capture says of {}.", trace.processes[process_].name));
    ImGui::Dummy({ 0, px(4) });

    const bool busy = job_ && !done();
    ImGui::BeginDisabled(busy);
    const bool frames = process_ != kNoIndex;
    const float gap = px(10), all = ImGui::GetContentRegionAvail().x, card = frames ? std::floor((all - gap) / 2) : all;
    const float height = frames ? std::max(choiceCardHeight(kResultsHelp, card), choiceCardHeight(kFramesHelp, card)) : 0;
    if (choiceCard("Results (JSON)", kResultsHelp, format_ == Format::Results, card, height)) format_ = Format::Results;
    if (frames)
    {
        ImGui::SameLine(0, gap);
        if (choiceCard("Frames (CSV)", kFramesHelp, format_ == Format::Frames, card, height)) format_ = Format::Frames;
    }
    if (format_ == Format::Results) drawNamed();
    ImGui::Dummy({ 0, px(4) });
    wrapped(palette().muted, format_ == Format::Results
        ? "It leaves out your name and that of the PC, folders and command lines. The names of files, threads and functions are the ones that the game gives them, so read it before making it public."
        : "Of the program, it holds its name and its number. What was not recorded says NA.");
    ImGui::Dummy({ 0, px(4) });
    if (primaryButton("Save…", !busy)) wantsFile_ = true;
    ImGui::EndDisabled();
    drawProgress(document);
    endDialog();
}
}
