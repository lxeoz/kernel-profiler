#pragma once
#include "session/query.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace kprof::gui
{
// A file that a dialog writes in the background: how far it is, and how it ended. Lives as long as the document.
class FileWriting
{
public:
    struct Outcome { std::string text; bool saved = false; };
    using Progress = std::function<void(double)>;       // from 0 to 1
    using Write = std::function<Outcome(const std::filesystem::path&, const AnalysisContext&, const Progress&, std::stop_token)>;

    void start(std::filesystem::path file);
    void forget();                          // the result of the last one; does nothing while it is working
    bool working() const { return job_ && !outcome_; }
    // doing: the text shown while it works. `write` runs on another thread and once per file, so it must capture by value.
    void draw(Document& document, std::string_view doing, Write write);

private:
    struct Job
    {
        std::filesystem::path file;
        std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0);
        std::unique_ptr<Query<int, Outcome>> writing = std::make_unique<Query<int, Outcome>>();     // destroying it stops it
    };
    std::optional<Job> job_;                // the last one
    std::optional<Outcome> outcome_;        // of job_, once it ends
};
}
