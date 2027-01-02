#include "analysis/finding_rules.h"
#include "analysis/formatters.h"
#include "analysis/network_use.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <map>

// Findings about the network: other programs that were using it, and moments when nothing reached the game.
namespace kprof
{
namespace
{
struct OtherProgram
{
    std::vector<uint32_t> processes;        // all with the same name, most traffic first
    uint64_t received = 0, sent = 0;
    double fastestReceived = 0, fastestSent = 0;
    uint64_t bytes() const { return received + sent; }
};

// A little traffic does not affect the game. The limits for sending are lower because most connections upload much more
// slowly than they download.
bool worthSaying(const OtherProgram& p)
{
    constexpr uint64_t kReceived = 25 << 20, kSent = 5 << 20;
    constexpr double kFastReceived = 3 << 20, kFastSent = 1 << 20;
    return (p.received >= kReceived && p.fastestReceived >= kFastReceived) || (p.sent >= kSent && p.fastestSent >= kFastSent);
}

struct Slowness
{
    uint32_t slow = 0;
    int64_t time = 0;                       // of the frames that count
    double perSecond(const Trace& trace) const { return time ? slow * 1000.0 / trace.ms(time) : 0; }
};

// The slow frames of the game while the other program was busy with the network, and the rest of the time.
struct Together
{
    Slowness busy, rest;
};
Together compareFrames(const FindingInput& in, const std::vector<uint32_t>& processes)
{
    const Trace& trace = in.trace;
    constexpr double kBusy = 1 << 20;       // bytes per second
    const NetworkScope scope{ .t0 = trace.start, .t1 = trace.end, .processes = processes };
    const auto points = (size_t)std::clamp(trace.seconds(), 1.0, 1e6);
    const std::vector<TrafficPoint> seconds = trafficOverTime(trace, scope, points);
    const double length = (double)(trace.end - trace.start) / (double)points;
    Together together;
    for (const FrameWindow& frame : in.study.frames().sequence.frames)
    {
        if (frame.t1 <= frame.t0 || frame.t0 < trace.network.t0 || frame.t1 > trace.network.t1 || (frame.verdict != FrameVerdict::Normal && frame.verdict != FrameVerdict::Slow)) continue;
        const TrafficPoint& point = seconds[std::min(points - 1, (size_t)((double)(frame.t0 - trace.start) / length))];
        const bool busy = (double)(point.received.bytes + point.sent.bytes) >= kBusy * length / (double)trace.frequency;
        Slowness& part = busy ? together.busy : together.rest;
        part.time += frame.t1 - frame.t0;
        part.slow += frame.verdict == FrameVerdict::Slow;
    }
    return together;
}

// It only says that the slow frames and the traffic came together if there is enough of both to compare. The cause of each
// slow frame is a matter for other rules.
void addCost(const FindingInput& in, const OtherProgram& other, Finding& finding)
{
    constexpr double kLeastMs = 5000, kMoreOften = 3;
    constexpr uint32_t kLeastSlow = 8;
    const auto [busy, rest] = compareFrames(in, other.processes);
    const Trace& trace = in.trace;
    const double often = busy.perSecond(trace), otherwise = rest.perSecond(trace);
    if (trace.ms(busy.time) < kLeastMs || trace.ms(rest.time) < kLeastMs)
        finding.cost = "What it did to the frames is not known: there is too little of the game with it, or without it, to compare.";
    else if (busy.slow >= kLeastSlow && often >= kMoreOften * otherwise)
    {
        finding.cost = std::format("There were {:.1f} slow frames per second while it was using the network, and {:.1f} the rest of the time.", often, otherwise);
        finding.doubt = "They happened at the same time, which does not prove that it was the cause.";
    }
    else finding.cost = "No measured effect on the frames: there were no more slow ones while it was using the network.";
    finding.cost += " In an online game it can also make the answers of the server arrive later, which this program cannot measure.";
}

void findOtherTraffic(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    const std::string& game = trace.processes[in.study.process].name;
    std::map<std::string, OtherProgram> byName;
    for (const ProgramTraffic& traffic : trafficByProgram(trace, {}, in.stop))
    {
        const std::string& name = trace.processes[traffic.process].name;
        if (equalsNoCase(name, game)) continue;
        OtherProgram& program = byName[processLabel(trace.processes[traffic.process])];
        program.processes.push_back(traffic.process);
        program.received += traffic.received().bytes;
        program.sent += traffic.sent().bytes;
        // Of the fastest process, not the sum: their peaks may have come at different moments.
        program.fastestReceived = std::max(program.fastestReceived, traffic.fastestReceived);
        program.fastestSent = std::max(program.fastestSent, traffic.fastestSent);
    }
    std::vector<OtherProgram> others;
    for (auto& [name, program] : byName)
        if (worthSaying(program)) others.push_back(std::move(program));
    std::ranges::stable_sort(others, std::greater{}, &OtherProgram::bytes);
    constexpr size_t kMost = 3;
    if (others.size() > kMost) others.resize(kMost);

    for (const OtherProgram& other : others)
    {
        const uint32_t process = other.processes[0];
        const std::string name = programName(trace, process);
        const bool down = other.received >= other.sent;
        Finding finding{ .kind = FindingKind::OtherTraffic, .confidence = Confidence::High, .processes = { process } };
        finding.title = down ? std::format("{} received {} while the game was running", name, sizeText(other.received)) : std::format("{} sent {} while the game was running", name, sizeText(other.sent));
        finding.evidence.push_back(std::format("In its busiest second it {} at {}.", down ? "received" : "sent", rateText(down ? other.fastestReceived : other.fastestSent)));
        const ProgramTraffic own = trafficOf(trace, { .processes = { in.study.process } });
        finding.evidence.push_back(own.bytes() ? std::format("In all that time the game received {} and sent {}.", sizeText(own.received().bytes), sizeText(own.sent().bytes))
            : std::string("The game itself did not use the network."));
        addCost(in, other, finding);
        if (isWindowsItself(trace, process))
            finding.evidence.emplace_back("It is a part of Windows, which may have been downloading updates.");
        finding.show = { .place = EvidencePlace::Network, .process = process };
        out.push_back(std::move(finding));
    }
}

void findIncomingGaps(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    const IncomingPace pace = incomingPace(trace, in.study.process);
    if (pace.gaps.empty()) return;
    const NetworkGap& longest = *std::ranges::max_element(pace.gaps, {}, [](const NetworkGap& g) { return g.t1 - g.t0; });
    const size_t count = pace.gaps.size();
    Finding finding{ .kind = FindingKind::IncomingGap, .confidence = Confidence::Medium };
    finding.title = count == 1 ? std::format("Nothing from the network reached the game for {}", timeText(trace, longest.t1 - longest.t0))
        : std::format("{} times, nothing from the network reached the game for a moment, up to {}", count, timeText(trace, longest.t1 - longest.t0));
    finding.cost = "It does not make the frames slower. In an online game it can be felt as lag: others freeze or jump, or what you do takes effect late.";
    finding.evidence.push_back(std::format("Around it, the game was getting a packet about every {}. The longest pause was {:.2f} s into the capture.", timeText(trace, longest.usual), trace.ms(longest.t0 - trace.start) / 1000));
    constexpr uint32_t kClearlySending = 2;
    if (longest.sentMeanwhile >= kClearlySending) finding.evidence.push_back(std::format("The game was not stopped meanwhile: it kept sending, {}.", countText(longest.sentMeanwhile, "packet", "packets")));
    constexpr uint64_t kClearlyWorking = 64 << 10;
    if (longest.othersReceived >= kClearlyWorking) finding.evidence.push_back(std::format("The connection was not down: other programs received {} in that time.", sizeText(longest.othersReceived)));
    finding.doubt = "It is a gap in what arrived at this PC, and does not say whose fault it was: the server, the line or the Wi-Fi, or simply that there was nothing to send. It is not the ping either, which cannot be measured this way.";
    const int64_t around = trace.frequency;
    finding.show = { .place = EvidencePlace::Network, .process = in.study.process, .t0 = std::max(trace.start, longest.t0 - around), .t1 = std::min(trace.end, longest.t1 + around) };
    out.push_back(std::move(finding));
}
}

void findNetwork(const FindingInput& in, std::vector<Finding>& out)
{
    if (!in.trace.network.recorded) return;
    findOtherTraffic(in, out);
    findIncomingGaps(in, out);
}
}
