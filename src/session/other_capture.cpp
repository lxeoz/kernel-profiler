#include "session/other_capture.h"

namespace kprof
{
OtherCapture::OtherCapture(std::filesystem::path file, DocumentOptions options) : file_(std::move(file)), working_(std::make_unique<Working>(file_, std::move(options))) {}

void OtherCapture::finish(Stage stage, std::string error)
{
    stage_ = stage;
    error_ = std::move(error);
    working_.reset();
}

void OtherCapture::poll()
{
    if (!working_) return;
    Document& document = working_->document;
    document.poll();
    if (document.stage() == LoadStage::Failed) return finish(Stage::Failed, document.error());
    progress_ = document.progress();
    if (document.stage() == LoadStage::Loading) return;

    // Waits for all the names: a missing one would look like a difference.
    if (const SymbolStatus& symbols = document.symbols(); symbols.busy)
    {
        stage_ = Stage::Naming;
        progress_ = symbols.total ? (double)symbols.resolved / symbols.total : -1;
        return;
    }
    stage_ = Stage::AddingUp;
    progress_ = -1;
    const auto* profile = working_->profile.get(document, 0, UsesNames::No,
        [](const AnalysisContext& c, std::stop_token stop) { return std::make_shared<const StackProfile>(profileStacks(c.trace(), c.names(), stop)); });
    if (profile)
    {
        profile_ = *profile;
        finish(Stage::Ready);
    }
    else if (const std::string error = working_->profile.error(); !error.empty()) finish(Stage::Failed, error);
}
}
