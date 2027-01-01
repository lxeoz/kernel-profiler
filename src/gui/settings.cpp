#include "gui/settings.h"
#include "base/data_folder.h"
#include "base/text.h"

#include <charconv>
#include <cstdio>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
constexpr size_t kMaxRecent = 10, kMaxViews = 64, kMaxViewId = 32, kMaxFile = 1 << 20;
constexpr std::string_view kRecordingPrefix = "record.";
constexpr float kMinScale = 0.5f, kMaxScale = 4;
}

// One line per item, key=value in UTF-8. "recent" is repeated.
Settings Settings::load(const fs::path& file)
{
    Settings out;
    std::error_code unknown;
    if (const auto size = fs::file_size(file, unknown); unknown || size > kMaxFile) return out;    // this program never writes one so large
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
    {
        size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (key == "recent" && !value.empty() && out.recent.size() < kMaxRecent) out.recent.push_back(widen(value));
        else if (key == "switched_view" && !value.empty() && value.size() <= kMaxViewId && out.switchedViews.size() < kMaxViews) out.switchedViews.push_back(value);
        else if (key == "symbols_path") out.symbolPath = widen(value);
        else if (key == "captures") out.captures = widen(value);
        else if (key == "ready_at_start") out.readyAtStart = value == "1";
        else if (key == "sounds") out.sounds = value != "0";
        else if (key == "scale")
        {
            float scale = 0;
            if (std::from_chars(value.data(), value.data() + value.size(), scale).ec == std::errc() && scale >= kMinScale && scale <= kMaxScale) out.scale = scale;
        }
        // Applied one by one, so that a damaged value does not discard the others.
        else if (key.starts_with(kRecordingPrefix)) apply(remote::Message("settings").set(key.substr(kRecordingPrefix.size()), value), out.recording);
        else if (key == "download") out.downloadSymbols = value != "0";
        else if (key == "source_path") out.sourcePath = widen(value);
        else if (key == "window")
        {
            WindowPlacement w;
            int maximized = 0;
            if (sscanf_s(value.c_str(), "%d %d %d %d %d", &w.x, &w.y, &w.width, &w.height, &maximized) != 5) continue;
            w.maximized = maximized != 0;
            if (w.width > 0 && w.height > 0) out.window = w;
        }
    }
    return out;
}

void Settings::save(const fs::path& file) const
{
    std::error_code ignored;
    fs::create_directories(file.parent_path(), ignored);
    // Written to another file and renamed, so that an interruption never leaves a half-written one.
    fs::path part = file;
    part += L".part";
    {
        std::ofstream out(part, std::ios::trunc);
        out << "download=" << (downloadSymbols ? 1 : 0) << '\n';
        out << "symbols_path=" << narrow(symbolPath) << '\n' << "captures=" << narrow(captures.wstring()) << '\n';
        if (!sourcePath.empty()) out << "source_path=" << narrow(sourcePath) << '\n';
        out << "sounds=" << (sounds ? 1 : 0) << '\n' << "ready_at_start=" << (readyAtStart ? 1 : 0) << '\n' << "scale=" << scale << '\n';
        const remote::Message options = toMessage("settings", recording);
        for (const auto& [key, value] : options.fields()) out << kRecordingPrefix << key << '=' << value << '\n';
        out << "window=" << window.x << ' ' << window.y << ' ' << window.width << ' ' << window.height << ' ' << (window.maximized ? 1 : 0) << '\n';
        for (const std::string& id : switchedViews) out << "switched_view=" << id << '\n';
        for (const fs::path& path : recent) out << "recent=" << narrow(path.wstring()) << '\n';
        if (!out.flush()) return;
    }
    fs::rename(part, file, ignored);
}

fs::path Settings::capturesFolder() const { return captures.empty() ? dataFolder() / L"captures" : captures; }

void Settings::removeRecent(const fs::path& file) { std::erase(recent, file); }

void Settings::addRecent(const fs::path& file)
{
    std::error_code failed;
    fs::path full = fs::absolute(file, failed);
    if (failed) full = file;
    removeRecent(full);
    recent.insert(recent.begin(), full);
    if (recent.size() > kMaxRecent) recent.resize(kMaxRecent);
}

void SettingsWriter::save(const Settings& settings)
{
    {
        std::scoped_lock lock(mutex_);
        pending_ = settings;
    }
    asked_.notify_one();
}

void SettingsWriter::run(std::stop_token stop)
{
    std::unique_lock lock(mutex_);
    // When asked to stop, it only leaves the loop once there is nothing left to write.
    while (asked_.wait(lock, stop, [this] { return pending_.has_value(); }))
    {
        const Settings next = std::move(*pending_);
        pending_.reset();
        lock.unlock();
        next.save(file_);
        lock.lock();
    }
}
}
