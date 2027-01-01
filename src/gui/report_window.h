#pragma once
#include "analysis/html_report.h"
#include "session/query.h"

#include <filesystem>
#include <optional>
#include <string>

namespace kprof::gui
{
// The dialog that saves the open capture as a page to share. It says what the page will hold before
// saving anything. Lives as long as the document.
class ReportWindow
{
public:
    void open() { opening_ = true; }
    void draw(Document& document);
    // True once after the save button is clicked. The caller then asks for the file, outside the frame, and calls save.
    bool wantsFile() { return std::exchange(wantsFile_, false); }
    void save(std::filesystem::path file);
    bool settled() const { return !opening_ && (!file_ || done()); }

private:
    struct Job
    {
        uint32_t number = 0;
        std::filesystem::path file;
        NamedPrograms programs = NamedPrograms::Relevant;
        std::optional<Document::ProgramPick> about;     // empty = the game that was found
        bool operator==(const Job&) const = default;
    };
    static std::string write(const AnalysisContext& context, const Job& job, std::stop_token stop);     // the error, or empty
    bool done() const { return started_ && writing_.generation() == job_.number; }
    void start(const Document& document);
    void drawProgress(Document& document);

    bool opening_ = false, wantsFile_ = false;
    NamedPrograms programs_ = NamedPrograms::Relevant;
    std::string about_;                             // which program it will be about, in a sentence
    std::optional<std::filesystem::path> file_;     // chosen and not written yet, or the last one written
    Job job_;                                       // the last one started
    bool started_ = false;
    Query<Job, std::string> writing_;
};
}
