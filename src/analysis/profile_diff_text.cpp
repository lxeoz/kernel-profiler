#include "analysis/profile_diff_text.h"
#include "analysis/diagnosis_text.h"
#include "base/text.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <map>

namespace kprof
{
namespace
{
constexpr size_t kFewestSamples = 500;
constexpr double kOtherStacks = 0.05;       // difference in the share of samples without a stack

// One decimal more than usual for small values, and one less for large ones.
int decimalsFor(double value, int usual)
{
    value = std::abs(value);
    return value >= 100 ? std::max(usual - 1, 0) : value >= 0.0995 || value < 0.00005 ? usual : usual + 1;
}

std::string number(double value, int decimals, bool sign)
{
    if (std::abs(value) < 0.5 * std::pow(10.0, -decimals)) value = 0;       // never "-0.00"
    return sign ? std::format("{:+.{}f}", value, decimals) : std::format("{:.{}f}", value, decimals);
}

std::string joined(const std::vector<std::string>& items, size_t most = 6)
{
    std::string text;
    for (size_t i = 0; i < std::min(items.size(), most); ++i) text += (i ? ", " : "") + items[i];
    return items.size() > most ? text + std::format(" and {} more", items.size() - most) : text;
}

// Whether an entry of the environment describes how the capture was made and not the PC. Recording takes time itself,
// so a difference there can change the figures.
bool isRecordingKey(std::string_view key)
{
    static constexpr std::string_view kKeys[] = { "sample_hz", "hardware_counters", "sampled_counter" };
    return std::ranges::contains(kKeys, key) || key.starts_with("capture_");
}

void noteSettings(const StackProfile& before, const StackProfile& now, std::vector<DiffNote>& notes)
{
    if (before.environment.empty() || now.environment.empty())
    {
        notes.push_back({ "Settings unknown", "One of the captures did not store the settings of the PC, so there is no telling whether something else changed between them.", false });
        return;
    }
    const std::map<std::string, std::string> a(before.environment.begin(), before.environment.end()), b(now.environment.begin(), now.environment.end());
    std::vector<std::string> machine, recording;
    auto add = [&](const std::string& key, const std::string& from, const std::string& to) {
        (isRecordingKey(key) ? recording : machine).push_back(std::format("{}: {} before, {} now", settingTitle(key), from, to));
    };
    // A setting that is missing on one side was not recorded, which does not mean that it changed.
    for (const auto& [key, value] : a)
        if (const auto other = b.find(key); other != b.end() && other->second != value) add(key, value, other->second);
    // These two are only recorded when they are used, so a missing one does mean a change.
    for (const std::string key : { "hardware_counters", "sampled_counter" })
        if (a.contains(key) != b.contains(key)) add(key, a.contains(key) ? a.at(key) : "none", b.contains(key) ? b.at(key) : "none");
    if (!machine.empty())
        notes.push_back({ machine.size() == 1 ? "A setting of the PC changed" : std::format("{} settings of the PC changed", machine.size()), "They were not the same in both captures. If one of them is what you are testing, this is as expected; otherwise it may be the cause of what you see.\n" + joined(machine, 12) });
    if (!recording.empty())
        notes.push_back({ "Not recorded in the same way", "Recording takes some time itself, so part of the difference may come from that.\n" + joined(recording, 12) });
}

void noteBuilds(const StackProfile& now, const ProfileDiff& diff, std::vector<DiffNote>& notes)
{
    std::vector<std::string> updated = diff.updated;
    std::ranges::sort(updated);
    const auto game = now.game() ? std::ranges::find_if(updated, [&](const std::string& file) { return equalsNoCase(now.processes[now.game()->process].name, file); }) : updated.end();
    const bool gameUpdated = game != updated.end();
    if (gameUpdated) std::rotate(updated.begin(), game, game + 1);
    const std::string together = diff.grouped.empty() ? "" : " Functions that have no name in one of the two versions cannot be paired, so they are added up: " + joined(diff.grouped) + ".";
    if (!updated.empty())
        notes.push_back({ gameUpdated ? "The game was updated in between" : updated.size() == 1 ? "A program file was updated in between" : std::format("{} program files were updated in between", updated.size()),
            "These files are not the same version in both captures: " + joined(updated) + ". Functions are compared by name." + together, gameUpdated });
    else if (!together.empty())
        notes.push_back({ "Some functions are added up", "Not all the functions have a name in both captures." + together, false });
}

void noteGeneration(const StackProfile& before, const StackProfile& now, std::vector<DiffNote>& notes)
{
    if (!before.game() || !now.game()) return;
    const FrameGeneration &a = before.game()->generation, &b = now.game()->generation;
    const bool onA = a.state == GenerationState::Yes, onB = b.state == GenerationState::Yes;
    if (onA != onB)
        notes.push_back({ "Frame generation on one side only", std::format("It was only on {}. Only the frames that the game rendered are counted, but generating the others takes time too.", onA ? "before" : "now") });
    else if (a.state == GenerationState::Possible || b.state == GenerationState::Possible)
        notes.push_back({ "Frame generation may have been on", "The capture does not say. If it was only on in one of them, the time per frame of that one looks smaller than it is." });
}
}

std::string diffValue(DiffUnit unit, double value)
{
    if (unit == DiffUnit::PerFrame) return number(value, decimalsFor(value, 2), false) + " ms";
    return number(100 * value, decimalsFor(100 * value, 1), false) + "%";
}

std::string diffAmount(DiffUnit unit, double difference)
{
    if (unit == DiffUnit::PerFrame) return number(difference, decimalsFor(difference, 2), true) + " ms";
    return number(100 * difference, decimalsFor(100 * difference, 1), true) + " points";
}

std::string diffPercent(const DiffChange& change)
{
    // Without samples, it may still have run: only a proven change is called new or gone.
    if (!change.before) return change.now && change.proven ? "new" : "";
    if (!change.now) return change.proven ? "gone" : "";
    const double times = change.now / change.before;
    if (times >= 10) return std::format("{:.0f} times", times);
    return times < 0.005 ? "almost gone" : number(100 * (times - 1), 0, true) + "%";
}

std::string diffHeadline(const ProfileDiff& diff)
{
    if (!diff.problem.empty()) return diff.problem;
    if (diff.unit == DiffUnit::Share) return "Each part as a share of the CPU time used, so the whole is always 100%";
    const double difference = diff.whole.difference();
    std::string text = diffValue(diff.unit, diff.whole.now) + " of CPU per frame, ";
    if (!diff.whole.proven) return text + "about the same as before (" + diffValue(diff.unit, diff.whole.before) + ")";
    return text + std::format("{} {} than before ({})", diffAmount(diff.unit, std::abs(difference)).substr(1), difference > 0 ? "more" : "less", diffPercent(diff.whole));
}

std::string notProvenText(DiffUnit unit, const DiffChange& change)
{
    if (change.proven) return {};
    if (!change.needed) return "Too few samples to tell a change from chance.";
    return "It may be chance: with these captures, only a change of about " + diffAmount(unit, change.needed).substr(1) + " or more could be told apart.";
}

std::vector<DiffNote> diffNotes(const StackProfile& before, const StackProfile& now, const ProfileDiff& diff)
{
    std::vector<DiffNote> notes;
    if (before.game() && now.game())
        if (const std::string &a = before.processes[before.game()->process].name, &b = now.processes[now.game()->process].name; !equalsNoCase(a, b))
            notes.push_back({ "Different games", std::format("The game was {} before and is {} now. Only what they share, such as Windows and the drivers, can really be compared.", a, b) });
    for (const auto& [profile, when] : { std::pair{ &before, "before" }, std::pair{ &now, "now" } })
        if (!profile->complete())
            notes.push_back({ std::format("The capture used as \"{}\" is incomplete", when), profile->fileEnd == FileEnd::Complete
                ? "Part of its events were lost, so it counts less time than there was, and what looks like a difference may be what is missing."
                : "It was still being recorded, its recording was interrupted, or the file was copied only in part. What is missing may look like a difference." });
    if (diff.noStacks) notes.push_back({ "Without call stacks", "One of the captures has no call stacks, so each function is compared on its own, whoever called it." });
    else if (std::abs(diff.before.withoutStack - diff.now.withoutStack) > kOtherStacks)
        notes.push_back({ "Part of the stacks are missing", std::format("{:.0f}% of the samples had no call stack before and {:.0f}% have none now. Their functions appear at the top and not under who called them.", 100 * diff.before.withoutStack, 100 * diff.now.withoutStack) });
    if (std::min(diff.before.samples, diff.now.samples) < kFewestSamples)
        notes.push_back({ "Few samples", std::format("There are {} samples before and {} now. With so few, only large differences can be told from chance. Record for longer.", diff.before.samples, diff.now.samples) });
    if (diff.unit == DiffUnit::Share && (before.msPerSample <= 0 || now.msPerSample <= 0))
        notes.push_back({ "The sampling rate changed", "It changed in the middle of one of the captures, so the parts of it that were sampled more often weigh more than they should." });
    noteGeneration(before, now, notes);
    noteBuilds(now, diff, notes);
    noteSettings(before, now, notes);
    return notes;
}

std::string differentialStacks(const ProfileDiff& diff)
{
    std::vector<std::string> names = diff.names;
    for (std::string& name : names)
    {
        // The format has no way to escape its separator.
        std::ranges::replace_if(name, [](unsigned char c) { return c < 0x20; }, ' ');
        std::ranges::replace(name, ';', ':');
    }
    auto whole = [](double value) { return std::llround(value * 1e6); };
    std::string text;
    std::vector<uint32_t> way;
    for (uint32_t i = 1; i < diff.stacks.size(); ++i)
    {
        const long long before = whole(diff.stacks[i].before), now = whole(diff.stacks[i].now);
        if (!before && !now) continue;
        way.clear();
        for (uint32_t at = i; at; at = diff.stacks[at].parent) way.push_back(at);
        for (size_t k = way.size(); k-- > 0;) (text += names[diff.stacks[way[k]].function]) += k ? ";" : "";
        std::format_to(std::back_inserter(text), " {} {}\n", before, now);
    }
    return text;
}

std::string diffCsv(const ProfileDiff& diff)
{
    // Always quoted. A spreadsheet runs text that starts with = + - @ as a formula.
    auto cell = [](std::string text) {
        std::ranges::replace_if(text, [](unsigned char c) { return c < 0x20; }, ' ');
        if (!text.empty() && std::string_view("=+-@").contains(text[0])) text.insert(0, 1, '\'');
        for (size_t at = 0; (at = text.find('"', at)) != std::string::npos; at += 2) text.insert(at, 1, '"');
        return '"' + text + '"';
    };
    std::string text = "function,unit,own_before,own_now,own_change,own_proven,total_before,total_now,total_change,total_proven\n";
    const double scale = diff.unit == DiffUnit::PerFrame ? 1 : 100;
    for (const DiffFunction& f : diff.functions)
    {
        (text += cell(diff.names[f.function])) += diff.unit == DiffUnit::PerFrame ? ",\"ms\"" : ",\"%\"";
        for (const DiffChange* change : { &f.own, &f.total })
            std::format_to(std::back_inserter(text), ",{:.6f},{:.6f},{:.6f},{:d}", change->before * scale, change->now * scale, change->difference() * scale, change->proven);
        text += '\n';
    }
    return text;
}
}
