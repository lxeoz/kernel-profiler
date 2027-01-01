#include "analysis/network_text.h"
#include "analysis/formatters.h"

#include <algorithm>
#include <format>

namespace kprof
{
NotRecorded networkNotRecorded(const Trace& trace)
{
    const std::string* profile = trace.setting("capture_profile");
    if (profile && *profile != "diagnose")
        return { "The network was not recorded", "Only \"Everything\" (diagnose) records how much each program sends and receives." };
    return { "The network was not recorded", "It was turned off in the options. To see it, record again with \"Network traffic\" on." };
}

std::string lostTrafficText(const Trace& trace)
{
    if (!trace.network.lost && trace.complete()) return {};
    return "Part of the traffic was not recorded: there was at least as much as shown here, and pauses are not looked for, because they could be just that.";
}

std::string paceText(const Trace& trace, const IncomingPace& pace)
{
    if (pace.incomplete) return "part of the traffic was not recorded, so pauses cannot be told from what is missing.";
    if (!pace.steady) return "it did not get UDP packets at a steady pace, as online games do, so there are no pauses to look for.";
    if (pace.gaps.empty()) return "it got UDP packets at a steady pace, without pauses.";
    const NetworkGap& longest = *std::ranges::max_element(pace.gaps, {}, [](const NetworkGap& g) { return g.t1 - g.t0; });
    const std::string lasted = timeText(trace, longest.t1 - longest.t0), usual = timeText(trace, longest.usual);
    if (pace.gaps.size() == 1) return std::format("nothing arrived for {} once, when a packet usually came every {}.", lasted, usual);
    return std::format("nothing arrived for a moment {} times, up to {}, when a packet usually came every {}.", pace.gaps.size(), lasted, usual);
}

std::string_view gapMeaning()
{
    return "A pause is a moment in which nothing arrived, although packets were coming at a steady pace. It can be what is felt as lag, but it does not say whose fault it was, "
        "and sometimes there is simply nothing to send. It is not the ping, which cannot be measured this way.";
}
}
