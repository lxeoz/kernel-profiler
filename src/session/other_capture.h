#pragma once
#include "analysis/stack_profile.h"
#include "session/query.h"

namespace kprof
{
// The capture that the open one is compared with. It is read whole, but only its profile is kept, so two
// captures hardly take more memory than one. Destroying it cancels what it was doing, without waiting.
// For the interface thread.
class OtherCapture
{
public:
    enum class Stage : uint8_t { Reading, Naming, AddingUp, Ready, Failed };

    OtherCapture(std::filesystem::path file, DocumentOptions options);

    void poll();                                        // call it on every frame
    Stage stage() const { return stage_; }
    bool settled() const { return stage_ == Stage::Ready || stage_ == Stage::Failed; }
    double progress() const { return progress_; }       // of the stage, 0 to 1; negative if unknown
    const std::filesystem::path& file() const { return file_; }
    const std::string& error() const { return error_; }
    const std::shared_ptr<const StackProfile>& profile() const { return profile_; }      // with Ready

private:
    struct Working
    {
        Document document;
        Query<int, std::shared_ptr<const StackProfile>> profile;
        Working(const std::filesystem::path& file, DocumentOptions options) : document(file, std::move(options)) {}
    };
    void finish(Stage stage, std::string error = {});

    std::filesystem::path file_;
    std::unique_ptr<Working> working_;                  // empty once settled
    Stage stage_ = Stage::Reading;
    double progress_ = -1;
    std::string error_;
    std::shared_ptr<const StackProfile> profile_;
};
}
