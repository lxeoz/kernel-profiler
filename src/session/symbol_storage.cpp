#include "session/symbol_storage.h"
#include "symbols/symbolizer.h"

#include <utility>

namespace kprof
{
SymbolStorage::SymbolStorage(std::function<void()> onChange, std::filesystem::path folder)
    : onChange_(std::move(onChange)), folder_(folder.empty() ? defaultSymbolCache() : std::move(folder))
{
}

SymbolStorage::~SymbolStorage() = default;

void SymbolStorage::measure()
{
    {
        std::scoped_lock lock(mutex_);
        status_.emptied.reset();
        status_.busy = false;
    }
    ask(Work::Measuring);
}

void SymbolStorage::empty() { ask(Work::Emptying); }

void SymbolStorage::ask(Work work)
{
    {
        std::scoped_lock lock(mutex_);
        if (status_.work != Work::None) return;
        status_.work = work;
        if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    asked_.notify_one();
}

SymbolStorage::Status SymbolStorage::status() const
{
    std::scoped_lock lock(mutex_);
    return status_;
}

void SymbolStorage::run(std::stop_token stop)
{
    std::unique_lock lock(mutex_);
    while (asked_.wait(lock, stop, [this] { return status_.work != Work::None; }))
    {
        const Work work = status_.work;
        lock.unlock();
        std::optional<EmptiedSymbolCache> emptied;
        if (work == Work::Emptying) emptied = emptySymbolCache(folder_);
        const SymbolCacheUse use = measureSymbolCache(folder_, stop);
        lock.lock();
        if (work == Work::Emptying) status_.busy = !emptied, status_.emptied = emptied;
        if (!stop.stop_requested()) status_.use = use;
        status_.work = Work::None;
        lock.unlock();
        onChange_();
        lock.lock();
    }
}
}
