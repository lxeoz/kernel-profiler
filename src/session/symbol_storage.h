#pragma once
#include "symbols/symbol_cache.h"

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace kprof
{
// Measures and empties the folder of downloaded symbols on a thread of its own, because there can be thousands of files.
// It is only used with the default folder: one that the user chose can hold other files.
class SymbolStorage
{
public:
    enum class Work : uint8_t { None, Measuring, Emptying };
    struct Status
    {
        std::optional<SymbolCacheUse> use;              // empty until it is measured
        std::optional<EmptiedSymbolCache> emptied;      // the result of the last time, until it is measured again
        bool busy = false;                              // it could not be emptied because symbols were being loaded
        Work work = Work::None;
    };

    // onChange is called from any thread.
    explicit SymbolStorage(std::function<void()> onChange, std::filesystem::path folder = {});
    ~SymbolStorage();
    SymbolStorage(const SymbolStorage&) = delete;
    SymbolStorage& operator=(const SymbolStorage&) = delete;

    void measure();
    void empty();
    Status status() const;
    bool settled() const { return status().work == Work::None; }

private:
    void run(std::stop_token stop);
    void ask(Work work);

    std::function<void()> onChange_;
    std::filesystem::path folder_;
    mutable std::mutex mutex_;
    std::condition_variable_any asked_;
    Status status_;
    std::jthread thread_;                   // starts with the first request; last, because it uses the rest
};
}
