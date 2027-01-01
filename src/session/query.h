#pragma once
#include "session/document.h"

namespace kprof
{
enum class UsesNames : uint8_t { No, Yes };

// A calculation that depends on a key (the selection, an option...) and runs again when the key
// changes. Call get() on every frame:
//
//     const auto* costs = query_.get(document, selection.range, UsesNames::Yes,
//         [range](const AnalysisContext& c, std::stop_token stop) { return compute(c.trace(), range, c.names(), stop); });
//
// It never waits: it returns the last value calculated, which may belong to an earlier key
// (stale()), or nullptr if there is none yet or it failed (error()). The pointer is valid until
// the next get(). A new key cancels the running calculation. With UsesNames::Yes it also runs
// again as more symbols are resolved, without cancelling the current one.
// The function runs on another thread, so it must capture by value.
template <class Key, class Value> class Query
{
public:
    Query() = default;
    ~Query() { cancel_.request_stop(); }
    Query(const Query&) = delete;
    Query& operator=(const Query&) = delete;

    template <class Work> const Value* get(Document& document, const Key& key, UsesNames usesNames, Work work)
    {
        if (document_ != document.id()) reset();
        collect();

        bool keyChanged = !key_ || !(*key_ == key);
        bool renamed = usesNames == UsesNames::Yes && namesRevision_ != document.namesRevision();
        if (keyChanged || (renamed && !running()))
        {
            document_ = document.id();
            key_ = key;
            namesRevision_ = document.namesRevision();
            if (keyChanged) keyGeneration_ = requested_ + 1;
            start(document, std::move(work));
        }
        return value();
    }

    const Value* value() const { return shown_ && shown_->value ? &*shown_->value : nullptr; }
    bool running() const { return finished_ != requested_; }
    // Whether what is shown belongs to an earlier key than the last one requested.
    bool stale() const { return running() && generation() < keyGeneration_; }
    uint64_t generation() const { return shown_ ? shown_->generation : 0; }     // of what is shown; always grows
    const std::string& error() const { static const std::string none; return shown_ ? shown_->error : none; }

private:
    struct Finished
    {
        uint64_t generation = 0;
        // Declared before value, which may hold references to the trace or the names.
        AnalysisContext context;
        std::optional<Value> value;
        std::string error;
    };
    struct Inbox
    {
        std::mutex mutex;
        std::unique_ptr<Finished> finished;
    };

    void reset()
    {
        cancel_.request_stop();
        shown_.reset();
        key_.reset();
        finished_ = requested_;
    }

    void collect()
    {
        std::unique_ptr<Finished> arrived;
        {
            std::scoped_lock lock(inbox_->mutex);
            arrived = std::move(inbox_->finished);
        }
        // A cancelled calculation may have finished anyway. Only the last request counts.
        if (!arrived || arrived->generation != requested_ || !running()) return;
        finished_ = requested_;
        shown_ = std::move(arrived);
    }

    template <class Work> void start(Document& document, Work work)
    {
        cancel_.request_stop();
        cancel_ = std::stop_source();
        ++requested_;
        document.submit(cancel_, [inbox = inbox_, generation = requested_, context = document.context(), notify = document.notifier(),
                                     work = std::move(work)](std::stop_token stop) {
            auto done = std::make_unique<Finished>();
            done->generation = generation;
            done->context = context;
            try { done->value.emplace(work(context, stop)); }
            catch (const std::exception& e) { done->error = e.what(); }
            if (stop.stop_requested()) return;
            {
                std::scoped_lock lock(inbox->mutex);
                // An earlier calculation that finishes late must not overwrite a newer one.
                if (!inbox->finished || inbox->finished->generation < generation) inbox->finished.swap(done);
            }
            notify();
        });
    }

    std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
    std::stop_source cancel_;
    std::unique_ptr<Finished> shown_;
    std::optional<Key> key_;
    uint64_t document_ = 0;
    uint64_t namesRevision_ = 0;
    uint64_t requested_ = 0, finished_ = 0;
    uint64_t keyGeneration_ = 0;            // first request with the current key
};
}
