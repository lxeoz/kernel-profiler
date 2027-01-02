#include "analysis/process_label.h"
#include "base/text.h"

#include <format>

namespace kprof
{
namespace
{
// Empty unless the name of the process says nothing.
std::string servicesText(const Process& process)
{
    const std::vector<std::string>& services = process.services;
    if (services.empty() || !equalsNoCase(process.name, "svchost.exe")) return {};
    if (services.size() == 1) return services[0];
    if (services.size() == 2) return services[0] + " and " + services[1];
    return std::format("{}, {} and {} more", services[0], services[1], services.size() - 2);
}
}

std::string processLabel(const Process& process)
{
    const std::string services = servicesText(process);
    return services.empty() ? process.name : std::format("{} ({})", process.name, services);
}

std::string processLabelWithPid(const Process& process)
{
    const std::string services = servicesText(process);
    return services.empty() ? std::format("{} ({})", process.name, process.pid) : std::format("{} ({}, {})", process.name, services, process.pid);
}
}
