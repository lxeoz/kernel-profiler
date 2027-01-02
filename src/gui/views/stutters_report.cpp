#include "gui/views/stutters_report.h"

#include "analysis/cause_evidence.h"
#include "base/text.h"
#include "gui/views/table_text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>
#include <ranges>

namespace kprof::gui
{
namespace
{
void join(std::string& text, std::string_view separator, std::string_view more)
{
    if (!more.empty()) text += std::format("{}{}", text.empty() ? "" : separator, more);
}

// Adds what is known beyond the category: a few words next to the culprit, and all of it for the tooltip.
void addEvidence(const Trace& trace, const CauseEvidence& evidence, std::string& who, std::string& full)
{
    const std::vector<FileShare> files = evidence.files();
    if (std::ranges::any_of(files, [](const FileShare& f) { return f.file != kNoIndex; }))
    {
        std::string brief = filesText(trace, files);
        std::string list;
        constexpr size_t kListed = 6;
        for (const FileShare& f : files | std::views::take(kListed)) join(list, "\n", std::format("{}: {}", f.file == kNoIndex ? "Unknown file" : fileTitle(trace, f.file), timeText(trace, f.ticks)));
        if (files.size() > kListed) list += std::format("\nand {} more", files.size() - kListed);
        who = who.empty() ? brief : brief + " · " + who;
        join(full, "\n", list);
    }
    if (auto recognized = evidence.recognize())
    {
        std::string brief(activityTitle(recognized->activity));
        join(who, " · ", brief);
        join(full, "\n", recognized->text);
    }
}

// Who was behind a cause, complete: the process and the thread, and the part of each one if there were several.
std::string fullCulprit(const Trace& trace, const FrameCause& cause, FrameNamer& namer)
{
    std::string text = culpritText(trace, cause.process, cause.thread, cause.routine, cause.category, namer);
    if (const std::string split = threadSplitText(trace, cause); !split.empty()) join(text, "\n", "By thread: " + split);
    return text;
}

// Uses the same measure as Overview: how many of its frames have a conclusive diagnosis. Counts the frames where it is the
// main cause, or all of them if it never is.
void addDoubt(const Trace& trace, const SequenceBlame& blame, CauseRow& row)
{
    uint32_t frames = 0, conclusive = 0;
    for (const SlowFrame& slow : blame.slow)
    {
        const bool counts = row.leading ? slow.category != CauseCategory::Unknown && !slow.causes.empty() && idOf(slow.causes[0]) == row.id
            : std::ranges::any_of(slow.causes, [&](const FrameCause& c) { return !c.induced && idOf(c) == row.id; });
        if (!counts) continue;
        ++frames;
        conclusive += slow.conclusive();
    }
    if (!frames) return;
    const bool notSeen = blame.display.rhythmDiffers, incomplete = !trace.nearlyComplete();
    const Confidence confidence = notSeen || incomplete ? Confidence::Low : confidenceOf(conclusive, frames);
    if (confidence == Confidence::High) return;
    row.doubt = confidenceText(confidence);
    row.doubtHelp = notSeen ? "The screen kept its usual pace during many of these frames: part of this delay was probably never seen."
        : incomplete ? "Part of the recording is missing."
        : frames == 1 ? "The diagnosis of its frame is not conclusive."
        : std::format("In {} of its {} frames the diagnosis is not conclusive.", formatCount(frames - conclusive), formatCount(frames));
}

SequenceReport reportOf(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop)
{
    const SequenceBlame& blame = study.blame.sequences[study.main];
    SequenceReport report;
    report.costs = whatCostTime(trace, usage, study, namer, stop);
    report.verdict = stutterVerdict(trace, blame, namer, study.seen, report.costs);
    report.names = kernelNamesNote(blame);
    StackReader reader(trace, namer);

    for (const CauseTotal& total : blame.causes)
    {
        const FrameCause same = asCause(total);
        const Presenter presenter = presenterOf(trace, blame.slow[0]);
        CauseRow row{ .id = idOf(same), .title = std::string(causeTitle(same, presenter)), .excess = total.excess, .frames = total.frames, .leading = total.leading };
        row.who = culpritShortText(trace, presenter, same, namer);
        // The name of the thread helps to tell several copies of the same program apart.
        if (total.process != presenter.process && total.thread < trace.threads.size() && !trace.threads[total.thread].name.empty()) row.who += ", " + trace.threads[total.thread].name;
        const bool several = splitByThread(trace, total.threads).several;
        if (!row.who.empty() && several && !row.who.ends_with(" and others")) row.who += " and others";
        row.culprit = fullCulprit(trace, same, namer);
        row.meaning = causeMeaning(same, presenter, several);
        row.rhythm = rhythmText(trace, total.period);
        addEvidence(trace, evidenceOf(trace, blame, total, reader), row.who, row.evidence);
        addDoubt(trace, blame, row);
        report.causes.push_back(std::move(row));
    }
    if (blame.unexplained > 0)
    {
        CauseRow row{ .title = "Unexplained", .meaning = std::string(causeMeaning(FrameCause{}, {})), .evidence = unexplainedReason(trace, blame.slow), .excess = blame.unexplained };
        for (const SlowFrame& slow : blame.slow)
        {
            row.frames += slow.unexplained.excess > 0;
            row.leading += slow.category == CauseCategory::Unknown && isMostlyUnexplained(slow);
        }
        report.causes.insert(std::ranges::find_if(report.causes, [&](const CauseRow& r) { return r.excess < row.excess; }), std::move(row));
    }
    for (CauseRow& row : report.causes)
        if (const auto cost = std::ranges::find_if(report.costs, [&](const Finding& f) { return std::ranges::contains(f.causes, row.id); }); cost != report.costs.end())
            row.cost = (size_t)(cost - report.costs.begin());

    for (const SlowFrame& slow : blame.slow)
    {
        FrameRow row;
        if (slow.category == CauseCategory::Unknown)
        {
            row.title = row.label = row.help = noCauseTitle(slow);
            if (isMostlyUnexplained(slow)) join(row.help, "\n", causeMeaning(slow.unexplained, {}));
            else
            {
                // None of them stands for the frame, so the largest are listed with what each one took.
                constexpr size_t kListed = 4;
                const Presenter presenter = presenterOf(trace, slow);
                join(row.help, "\n", std::format("Unexplained: {}", timeText(trace, lostTo(slow, slow.unexplained))));
                for (const FrameCause& c : slow.causes | std::views::take(kListed))
                    if (!c.induced) join(row.help, "\n", std::format("{}: {}", causeLabel(c.category, causeTitle(c, presenter), culpritShortText(trace, presenter, c, namer)), timeText(trace, lostTo(slow, c))));
            }
            join(row.help, "\n", unexplainedReason(trace, { &slow, 1 }));
        }
        else
        {
            const FrameCause& c = slow.causes[0];
            row.cause = idOf(c);
            row.title = causeShortTitle(c.category, c.what);
            const Presenter presenter = presenterOf(trace, slow);
            const std::string culprit = culpritShortText(trace, presenter, c, namer);
            row.help = causeTitle(c, presenter);
            join(row.help, "\n", fullCulprit(trace, c, namer));
            join(row.help, "\n", causeMeaning(c, presenter, splitByThread(trace, c.threads).several));
            CauseEvidence evidence(trace, reader);
            evidence.add(slow, c);
            std::string more, details;
            addEvidence(trace, evidence, more, details);
            join(row.help, "\n", details);
            // A file says more than the thread that asked for it.
            const bool file = c.category == CauseCategory::Disk || c.category == CauseCategory::HardFault;
            row.who = file ? more : culprit;
            join(row.who, " · ", file ? culprit : more);
            row.label = causeLabel(c.category, row.title, culprit);
            if (file || culprit.empty()) { row.label = row.title; join(row.label, ": ", row.who); }
            else join(row.label, " · ", more);
        }
        report.frames.push_back(std::move(row));
    }
    return report;
}
}

SharedReport stutterReport(const AnalysisContext& context, uint32_t process, std::stop_token stop)
{
    auto report = std::make_shared<StutterReport>();
    GameStudy study = studyGame(context.trace(), context.names(), process, stop);
    for (size_t i = 0; i < study.blame.sequences.size(); ++i)
    {
        if (stop.stop_requested()) return report;
        if (i != study.main) studyWindow(study, context.trace(), context.names(), i, stop);
        const SequenceBlame& blame = study.blame.sequences[i];
        report->sequences.push_back(reportOf(context.trace(), context.usage(), study, context.names(), stop));
        // Only the processes that caused a stutter, because resolving names takes time and downloads.
        for (const CauseTotal& cause : blame.causes)
            if (cause.leading && cause.process != kNoIndex && !std::ranges::contains(report->culprits, cause.process)) report->culprits.push_back(cause.process);
    }
    report->blame = std::move(study.blame);
    return report;
}

std::string mainCauseLabel(const SlowFrame& slow, const FrameRow& row, bool withWho)
{
    return (slow.conclusive() || slow.category == CauseCategory::Unknown ? "" : "Maybe: ") + (withWho ? row.label : row.title);
}

std::string framesTable(const Trace& trace, const SequenceBlame& blame, const SequenceReport& sequence, std::span<const uint32_t> rows)
{
    std::vector<std::vector<std::string>> cells;
    cells.reserve(rows.size());
    for (uint32_t row : rows)
    {
        const SlowFrame& slow = blame.slow[row];
        cells.push_back({ std::format("{:.3f}", trace.ms(slow.window.t0 - trace.start) / 1000), std::format("{:.1f}", trace.ms(slow.window.t1 - slow.window.t0)),
            std::format("{:.1f}", trace.ms(slow.excess)), mainCauseLabel(slow, sequence.frames[row]), sequence.frames[row].who });
    }
    return tableText({ "At (s)", "Took (ms)", "Late by (ms)", "Main cause", "Who or what" }, cells);
}
}
