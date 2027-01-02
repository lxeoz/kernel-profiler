#include "cli/network_report.h"
#include "analysis/network_text.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "base/text.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>

namespace kprof::cli
{
namespace
{
std::string amount(const NetworkAmount& a) { return a.bytes || a.packets ? sizeText(a.bytes) : "-"; }

void printPace(const Trace& trace, uint32_t process, bool local, size_t rows)
{
    const IncomingPace pace = incomingPace(trace, process, local);
    printf("\n== What reached %s (%u) ==\n  %.1f UDP packets per second on average: %s\n", printable(trace.processes[process].name).c_str(), trace.processes[process].pid, pace.packetsPerSecond, paceText(trace, pace).c_str());
    if (pace.gaps.empty()) return;
    printf("  %10s %10s %10s %12s %14s\n", "at s", "pause ms", "usual ms", "it sent", "others got");
    for (const NetworkGap& gap : std::span(pace.gaps).first(std::min(rows, pace.gaps.size())))
        printf("  %10.3f %10.1f %10.1f %12s %14s\n", trace.ms(gap.t0 - trace.start) / 1000, trace.ms(gap.t1 - gap.t0), trace.ms(gap.usual), std::format("{} packets", gap.sentMeanwhile).c_str(), sizeText(gap.othersReceived).c_str());
    if (pace.gaps.size() > rows) printf("  ... and %zu more (-n shows more rows)\n", pace.gaps.size() - rows);
    printf("  %s\n", std::string(gapMeaning()).c_str());
}
}

void printNetwork(const Trace& trace, const NetworkScope& scope, std::span<const uint32_t> paced, size_t rows)
{
    if (!trace.network.recorded)
    {
        const NotRecorded why = networkNotRecorded(trace);
        printf("%s. %s\n", why.title.c_str(), why.detail.c_str());
        return;
    }
    if (const std::string lost = lostTrafficText(trace); !lost.empty()) printf("Note: %s\n", lost.c_str());
    const double seconds = networkSeconds(trace, scope);
    const std::vector<ProgramTraffic> programs = trafficByProgram(trace, scope);
    printf("\n== %s, %.1f s ==\n", scope.local ? "Between programs of this PC" : "Network, by program", seconds);
    if (programs.empty()) printf("  No traffic.\n");
    else printf("  %9s %9s %11s %11s %11s | %9s %9s %9s %9s | %9s %9s %9s  %s\n", "received", "sent", "average in", "fastest in", "fastest out", "TCP in", "TCP out", "UDP in", "UDP out", "UDP pk/s", "pk/s out", "resent", "program");
    for (const ProgramTraffic& p : std::span(programs).first(std::min(rows, programs.size())))
        printf("  %9s %9s %11s %11s %11s | %9s %9s %9s %9s | %9.1f %9.1f %9s  %s\n", sizeText(p.received().bytes).c_str(), sizeText(p.sent().bytes).c_str(),
            rateText(seconds > 0 ? (double)p.received().bytes / seconds : 0).c_str(), rateText(p.fastestReceived).c_str(), rateText(p.fastestSent).c_str(),
            amount(p.tcpReceived).c_str(), amount(p.tcpSent).c_str(), amount(p.udpReceived).c_str(), amount(p.udpSent).c_str(),
            seconds > 0 ? (double)p.received().packets / seconds : 0, seconds > 0 ? (double)p.sent().packets / seconds : 0, amount(p.resent).c_str(), printable(processLabelWithPid(trace.processes[p.process])).c_str());
    if (programs.size() > rows) printf("  ... and %zu more programs (-n shows more rows)\n", programs.size() - rows);
    if (!scope.local)
        if (const ProgramTraffic local = trafficOf(trace, { .t0 = scope.t0, .t1 = scope.t1, .processes = scope.processes, .local = true }); local.bytes())
            printf("  Not counted: %s between programs of this PC (--local shows it).\n", sizeText(local.sent().bytes ? local.sent().bytes : local.received().bytes).c_str());
    for (uint32_t process : paced) printPace(trace, process, scope.local, rows);
}

void printNetworkSummary(const Trace& trace, uint32_t game)
{
    if (!trace.network.recorded) return;
    const std::vector<ProgramTraffic> programs = trafficByProgram(trace, {});
    printf("\n== Network ==\n");
    if (programs.empty()) printf("  No program used it.\n");
    const double seconds = std::max(networkSeconds(trace, {}), 0.001);
    auto print = [&](const ProgramTraffic& p) {
        printf("  %s: received %s and sent %s", printable(processLabel(trace.processes[p.process])).c_str(), sizeText(p.received().bytes).c_str(), sizeText(p.sent().bytes).c_str());
        if (p.received().packets) printf(", with %.0f UDP packets in and %.0f out per second", (double)p.received().packets / seconds, (double)p.sent().packets / seconds);
        printf(".\n");
    };
    constexpr size_t kOthers = 3;
    size_t others = 0;
    if (const auto own = std::ranges::find(programs, game, &ProgramTraffic::process); own != programs.end())
    {
        print(*own);
        if (const IncomingPace pace = incomingPace(trace, game); pace.steady || pace.incomplete) printf("    What reached it: %s\n", paceText(trace, pace).c_str());
    }
    for (const ProgramTraffic& p : programs)
        if (p.process != game && others++ < kOthers) print(p);
}

Result<void> writeNetworkCsv(const std::filesystem::path& file, const Trace& trace, const NetworkScope& scope)
{
    std::ofstream out(file, std::ios::binary);
    out << "second,program,pid,tcp_received_bytes,tcp_sent_bytes,udp_received_bytes,udp_received_packets,udp_sent_bytes,udp_sent_packets,resent_bytes\n";
    const int64_t end = std::min({ scope.t1, trace.network.t1 + 1, trace.end + 1 });
    for (int64_t t0 = std::max(scope.t0, trace.start); trace.network.recorded && t0 < end; t0 += trace.frequency)
    {
        NetworkScope second = scope;
        second.t0 = t0;
        second.t1 = std::min(end, t0 + trace.frequency);
        for (const ProgramTraffic& p : trafficByProgram(trace, second))
        {
            const std::string name = quoted(trace.processes[p.process].name);
            out << std::format("{:.0f},{},{},{},{},{},{},{},{},{}\n", trace.ms(t0 - trace.start) / 1000, name, trace.processes[p.process].pid, p.tcpReceived.bytes, p.tcpSent.bytes,
                p.udpReceived.bytes, p.udpReceived.packets, p.udpSent.bytes, p.udpSent.packets, p.resent.bytes);
        }
    }
    out.close();
    if (!out) return fail("Could not write " + narrow(file.wstring()));
    return {};
}
}
