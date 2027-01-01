#pragma once
#include "gui/window.h"
#include "remote/recording_messages.h"
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace kprof::gui
{
// What is remembered between runs. If the file is missing or damaged, the defaults are used: it
// never stops the program from starting.
struct Settings
{
    std::vector<std::filesystem::path> recent;      // most recently opened first
    bool downloadSymbols = true;
    std::wstring symbolPath, sourcePath;            // the user's folders with PDBs and with sources, separated by semicolons
    float scale = 0;                                // of the interface; 0 = the monitor's

    std::filesystem::path captures;                 // empty = the usual folder
    remote::RecordingSettings recording;
    bool sounds = true;                             // when a recording starts, ends, is saved...
    bool readyAtStart = false;                      // asks for permission as soon as the program opens

    WindowPlacement window;
    std::vector<std::string> switchedViews;         // ids of the views whose state is not the default: open by default and closed by the user, or the reverse

    static Settings load(const std::filesystem::path& file);
    void save(const std::filesystem::path& file) const;
    std::filesystem::path capturesFolder() const;
    void addRecent(const std::filesystem::path& file);
    void removeRecent(const std::filesystem::path& file);
};

// Writes them on another thread: on a busy disk, creating a small file can take many seconds, and the
// window would freeze meanwhile.
class SettingsWriter
{
public:
    explicit SettingsWriter(std::filesystem::path file) : file_(std::move(file)) {}

    const std::filesystem::path& file() const { return file_; }
    void save(const Settings& settings);        // the latest ones are always written, even if the program is closing

private:
    void run(std::stop_token stop);

    std::filesystem::path file_;
    std::mutex mutex_;
    std::condition_variable_any asked_;
    std::optional<Settings> pending_;
    std::jthread thread_{ [this](std::stop_token stop) { run(std::move(stop)); } };     // declared last, because it uses the other members
};
}
