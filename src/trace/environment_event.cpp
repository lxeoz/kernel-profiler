#include "trace/environment_event.h"
#include "base/event_sources.h"
#include "trace/clean_text.h"

#include <algorithm>
#include <charconv>
#include <string_view>

namespace kprof
{
namespace
{
constexpr uint16_t kEnvironmentId = 1, kWindowsId = 2, kServicesId = 3;
constexpr size_t kMaxEntries = 256, kMaxKey = 64, kMaxValue = 1024, kMaxServices = 4096, kMaxService = 256;
}

bool isEnvironmentEvent(const GUID& provider, uint16_t id) { return id == kEnvironmentId && provider == source::OwnEnvironment; }
bool isWindowsEvent(const GUID& provider, uint16_t id) { return id == kWindowsId && provider == source::OwnEnvironment; }
bool isServicesEvent(const GUID& provider, uint16_t id) { return id == kServicesId && provider == source::OwnEnvironment; }

std::vector<ServiceEntry> decodeServices(Payload data)
{
    std::vector<ServiceEntry> services;
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    while (!text.empty() && services.size() < kMaxServices)
    {
        const std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        ServiceEntry service;
        const auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), service.pid);
        const size_t digits = (size_t)(end - line.data());
        if (error != std::errc() || !service.pid || digits >= line.size() || line[digits] != ' ') continue;
        service.name = cleanText(line.substr(digits + 1), kMaxService);
        if (!service.name.empty()) services.push_back(std::move(service));
    }
    return services;
}

EnvironmentList decodeEnvironment(Payload data)
{
    EnvironmentList list;
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    while (!text.empty())
    {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        std::string key = cleanText(line.substr(0, equals), kMaxKey), value = cleanText(line.substr(equals + 1), kMaxValue);
        if (key.empty()) continue;
        auto known = std::ranges::find(list, key, &EnvironmentList::value_type::first);
        if (known != list.end()) known->second = std::move(value);
        else if (list.size() < kMaxEntries) list.emplace_back(std::move(key), std::move(value));
    }
    return list;
}
}
