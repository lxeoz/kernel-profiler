#pragma once
#include "base/error.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The captures in the user's folder, and a note with what is known about each one without opening it.
// The notes are only shown: a capture opens the same if its note is missing or wrong.
namespace kprof
{
struct CaptureNote
{
    std::string game;                   // empty = unknown
    double seconds = 0;                 // 0 = unknown
    double slowMs = 0;                  // saved automatically because of a frame this long; 0 = it was not
};

struct CaptureFile
{
    std::filesystem::path path;
    uint64_t bytes = 0;
    int64_t written = 0;                // last change, in ticks of the file system
    CaptureNote note;
};

std::vector<CaptureFile> listCaptures(const std::filesystem::path& folder);         // latest first; without notes
// Length according to the header of the file. 0 = unknown, as in the captures that were recorded in memory.
double recordedSeconds(const std::filesystem::path& file);

// These two only touch an .etl that is directly in the folder.
Result<void> deleteCapture(const std::filesystem::path& folder, const std::filesystem::path& file);
Result<std::filesystem::path> renameCapture(const std::filesystem::path& folder, const std::filesystem::path& file, std::string_view name);

// The notes, in a small text file. Each one is matched to its capture by size and date, which do not
// change when the file is renamed.
class CaptureNotes
{
public:
    static CaptureNotes load(const std::filesystem::path& file);
    void save(const std::filesystem::path& file) const;

    const CaptureNote* find(const CaptureFile& capture) const;
    void set(const CaptureFile& capture, CaptureNote note);

private:
    struct Entry
    {
        uint64_t bytes = 0;
        int64_t written = 0;
        CaptureNote note;
    };
    std::vector<Entry> entries_;        // the latest last
};

// Does all of the above on a thread of its own, because the folder can be on a disk that is asleep.
class CaptureLibrary
{
public:
    // onChange is called from any thread when there is something for poll() to collect.
    CaptureLibrary(std::filesystem::path notesFile, std::function<void()> onChange);
    ~CaptureLibrary();
    CaptureLibrary(const CaptureLibrary&) = delete;
    CaptureLibrary& operator=(const CaptureLibrary&) = delete;

    void open(std::filesystem::path folder);            // the folder to show; call it again to refresh
    void remember(std::filesystem::path file, CaptureNote note);
    void remove(std::filesystem::path file);
    void rename(std::filesystem::path file, std::string name);

    bool poll();                                        // whether there is anything new
    const std::vector<CaptureFile>& files() const { return shown_; }
    uint64_t bytes() const;
    std::string takeError();
    bool settled() const;

private:
    using Work = std::function<Result<void>()>;
    void submit(Work work);
    void run(std::stop_token stop);

    std::filesystem::path notesFile_;
    std::function<void()> onChange_;
    std::vector<CaptureFile> shown_;                    // interface thread only

    CaptureNotes notes_;                                // working thread only, like the next one
    std::filesystem::path folder_;

    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::vector<Work> queue_;
    bool working_ = false, fresh_ = false;
    std::vector<CaptureFile> found_;
    std::string error_;
    std::jthread thread_;                               // last, because it uses the rest
};
}
