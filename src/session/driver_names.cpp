#include "session/driver_names.h"
#include "analysis/known_software.h"
#include "base/text.h"
#include "symbols/image_description.h"

#include <algorithm>

namespace kprof
{
std::string driverDescription(const Trace& trace, std::string_view routine)
{
    const std::string_view name = routine.substr(0, std::min(routine.find('!'), routine.size()));
    if (name.size() == routine.size()) return {};
    if (const Known* known = knownModule(name)) return std::string(known->label);
    auto module = std::ranges::find_if(trace.modules, [&](const Module& m) { return equalsNoCase(narrow(fileNameOf(m.path)), name); });
    if (module == trace.modules.end()) return {};
    std::string description = describeImage(*module);
    // The file may be on another PC, but its description can come with the capture.
    if (const auto packed = trace.packedNames.find((uint32_t)(module - trace.modules.begin())); description.empty() && packed != trace.packedNames.end())
        description = packed->second.description;
    return description;
}
}
