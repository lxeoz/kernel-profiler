#pragma once
#include "analysis/report_scope.h"
#include "session/document.h"
#include "session/query.h"

#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace kprof::gui
{
// The dialog that saves the results or the frames for other programs to read. Lives as long as the document.
class ExportWindow
{
public:
    void open() { opening_ = true; }
    void draw(Document& document);
    // True once after the save button is clicked. The caller then calls askWhere, outside the frame.
    bool wantsFile() { return std::exchange(wantsFile_, false); }
    void askWhere(HWND owner, const std::filesystem::path& capture);
    bool settled() const { return !opening_ && (!job_ || done()); }

private:
    enum class Format : uint8_t { Results, Frames };
    struct Job
    {
        uint32_t number = 0;
        std::filesystem::path file;
        Format format = Format::Results;
        NamedPrograms programs = NamedPrograms::Relevant;
        uint32_t process = kNoIndex;
        std::optional<Document::ProgramPick> picked;    // the program and window that the user chose, if any
        bool operator==(const Job&) const = default;
    };
    static std::string write(const AnalysisContext& context, const Job& job, std::stop_token stop);     // the error, or empty
    bool done() const { return started_ && writing_.generation() == job_->number; }
    void chooseProgram(Document& document);
    void drawNamed();
    void drawProgress(Document& document);

    bool opening_ = false, wantsFile_ = false;
    Format format_ = Format::Results;
    NamedPrograms programs_ = NamedPrograms::Relevant;
    std::optional<Document::ProgramPick> picked_;
    uint32_t process_ = kNoIndex;           // the program it will be about; kNoIndex = nothing looks like a game
    std::optional<Job> job_;                // the last one
    uint32_t jobs_ = 0;                     // started so far; the key of writing_, so that each one runs
    bool started_ = false;
    Query<Job, std::string> writing_;
};
}
