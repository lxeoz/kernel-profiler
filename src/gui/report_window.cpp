#include "gui/report_window.h"
#include "analysis/program_choice.h"
#include "base/identity.h"
#include "base/text.h"
#include "gui/start_page.h"
#include "gui/views/overview_data.h"
#include "gui/widgets.h"

#include <windows.h>
#include <shellapi.h>
#include <format>
#include <fstream>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Export report";
constexpr float kWidth = 520;

struct Choice
{
    NamedPrograms programs;
    const char* label;
    const char* help;
};
constexpr Choice kChoices[] = {
    { NamedPrograms::Relevant, "The game and those that matter", "The ones that a finding is about and the ones that used the CPU most." },
    { NamedPrograms::OnlyGame, "Only the game", "The others appear as \"another program\"." },
    { NamedPrograms::All, "All of them", "Everything that was running can be named." } };

// With a border like the checkboxes, because the empty ones are hard to see without it.
bool radio(const char* label, const char* help, bool chosen)
{
    const float inset = px(1);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, px(1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { inset, inset });
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, px(2));
    ImGui::PushStyleColor(ImGuiCol_Border, palette().waiting);
    const bool pressed = ImGui::RadioButton(label, chosen);
    ImGui::PopStyleColor();
    const float indent = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PopStyleVar(3);
    ImGui::Indent(indent);
    wrapped(palette().muted, help, kSmallSize);
    ImGui::Unindent(indent);
    ImGui::Dummy({ 0, 0 });
    return pressed;
}
}

void ReportWindow::save(std::filesystem::path file)
{
    file_ = std::move(file);
    started_ = false;
}

std::string ReportWindow::write(const AnalysisContext& context, const Job& job, std::stop_token stop)
{
    const Trace& trace = context.trace();
    const GameStudy study = studyPicked(context, job.about, stop);
    const Findings findings = findWhatStandsOut(trace, context.usage(), study, context.names(), stop);
    const std::string page = htmlReport(trace, context.usage(), study, findings, context.names(), { .programs = job.programs, .privateWords = privateNames() }, stop);
    if (stop.stop_requested()) return {};
    std::ofstream out(job.file, std::ios::binary);
    out << page;
    out.close();
    return out ? std::string() : "It could not be written to " + narrow(job.file.wstring()) + ".";
}

void ReportWindow::start(const Document& document)
{
    started_ = true;
    job_ = { job_.number + 1, *file_, programs_, document.pickedProgram() };
}

void ReportWindow::drawProgress(Document& document)
{
    if (!file_) return;
    ImGui::Dummy({ 0, px(2) });
    // Much of the report is names of functions, so it waits for the symbols.
    if (!started_ && document.symbols().busy)
    {
        mutedText("Waiting for the names of the functions…");
        ImGui::SameLine();
        if (ImGui::SmallButton("Save it without them")) start(document);
        return;
    }
    if (!started_) start(document);
    writing_.get(document, job_, UsesNames::No, [job = job_](const AnalysisContext& c, std::stop_token stop) { return write(c, job, stop); });
    if (!done())
    {
        mutedText("Writing it…");
        return;
    }
    if (const std::string& error = writing_.value() ? *writing_.value() : writing_.error(); !error.empty())
    {
        wrapped(palette().critical, "⚠ " + error);
        return;
    }
    wrapped(palette().good, "✓ Saved: " + narrow(file_->wstring()));
    if (ImGui::Button("Open it")) ShellExecuteW(nullptr, L"open", file_->c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    tooltip("In your browser. Read it before sending it to anybody.");
    ImGui::SameLine();
    if (ImGui::Button("Show it in its folder")) showInFolder(*file_);
}

void ReportWindow::draw(Document& document)
{
    if (std::exchange(opening_, false))
    {
        if (settled()) file_.reset();       // the outcome of the last one
        ImGui::OpenPopup(kTitle);
        const Trace& trace = document.trace();
        const ProgramChoice& choice = document.programs();
        const auto& picked = document.pickedProgram();
        const uint32_t process = picked ? picked->process : choice.game() ? choice.game()->process : kNoIndex;
        if (process < trace.processes.size())
        {
            document.requestSymbols(process);
            const Process& p = trace.processes[process];
            about_ = !picked ? choice.programs.size() > 1 ? std::format("It is about {} ({}), the one that looks like the game. To make it about another program, choose it at the top of Overview.", p.name, p.pid)
                    : std::format("It is about {} ({}).", p.name, p.pid)
                : std::format("It is about {} ({}), the program that you chose. To make it about another, choose it at the top of Overview.", p.name, p.pid);
        }
        else about_ = noGameText(trace, choice) + (choice.programs.empty() ? " The page will only speak of the recording and the PC."
            : " The page will only speak of the recording and the PC. To make it about one of them, choose it at the top of Overview.");
    }
    if (!beginCenteredDialog(kTitle, px(kWidth))) return;

    wrapped(palette().text, "Saves one page that opens in any browser, to send to a friend or to whoever helps you. It holds what stands out, the figures and the chart of the frames, the slow frames and "
        "their causes, functions, drivers, names of the files of the game, hardware counters and the settings of the PC.");
    wrapped(palette().muted, "It leaves out your name and that of the PC, folders, command lines and serial numbers. The names of files, threads and functions are the ones that the game gives them, "
        "so read it before making it public.");

    ImGui::Dummy({ 0, px(10) });
    heading("Program");
    wrapped(palette().text, about_);

    ImGui::Dummy({ 0, px(10) });
    heading("Programs that it names");
    const bool busy = !settled();
    ImGui::BeginDisabled(busy);
    for (const Choice& choice : kChoices)
        if (radio(choice.label, choice.help, programs_ == choice.programs)) programs_ = choice.programs;
    ImGui::Dummy({ 0, px(4) });
    if (primaryButton("Save…", !busy)) wantsFile_ = true;
    ImGui::EndDisabled();
    drawProgress(document);
    endDialog();
}
}
