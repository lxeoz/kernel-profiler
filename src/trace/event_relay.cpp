#include "trace/event_relay.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace kprof
{
namespace
{
constexpr size_t kBlocks = 6, kBlockSize = 1 << 20;

constexpr size_t aligned(size_t size) { return (size + 15) & ~size_t{ 15 }; }
}

EventRelay::EventRelay(std::function<void(EVENT_RECORD&)> handler) : handler_(std::move(handler))
{
    for (size_t i = 0; i < kBlocks; ++i)
    {
        empty_.push_back(std::make_unique<Block>());
        empty_.back()->bytes.resize(kBlockSize);
    }
    filling_ = std::move(empty_.front());
    empty_.pop_front();
    thread_ = std::jthread([this] { run(); });
}

EventRelay::~EventRelay()
{
    std::scoped_lock lock(mutex_);
    leaving_ = true;
    changed_.notify_all();
}

size_t EventRelay::sizeOf(const EVENT_RECORD& record)
{
    size_t size = aligned(sizeof(record)) + aligned(record.UserDataLength) + aligned(record.ExtendedDataCount * sizeof(EVENT_HEADER_EXTENDED_DATA_ITEM));
    for (USHORT i = 0; i < record.ExtendedDataCount; ++i) size += aligned(record.ExtendedData[i].DataSize);
    return size;
}

void EventRelay::copy(const EVENT_RECORD& record, Block& block)
{
    auto place = [&](const void* data, size_t size) {
        std::byte* to = block.bytes.data() + block.used;
        if (size) memcpy(to, data, size);
        block.used += aligned(size);
        return to;
    };
    auto* event = reinterpret_cast<EVENT_RECORD*>(place(&record, sizeof(record)));
    event->UserData = place(record.UserData, record.UserDataLength);
    event->ExtendedData = reinterpret_cast<EVENT_HEADER_EXTENDED_DATA_ITEM*>(place(record.ExtendedData, record.ExtendedDataCount * sizeof(EVENT_HEADER_EXTENDED_DATA_ITEM)));
    for (USHORT i = 0; i < record.ExtendedDataCount; ++i)
    {
        EVENT_HEADER_EXTENDED_DATA_ITEM& item = event->ExtendedData[i];
        item.DataPtr = reinterpret_cast<ULONGLONG>(place(reinterpret_cast<const void*>(item.DataPtr), item.DataSize));
    }
    block.events.push_back(event);
}

void EventRelay::post(const EVENT_RECORD& record)
{
    const size_t size = sizeOf(record);
    if (filling_->used + size > filling_->bytes.size() && filling_->used) send();
    // Cannot happen with the sizes that Windows documents, but the file decides them.
    if (size > filling_->bytes.size()) filling_->bytes.resize(size);
    copy(record, *filling_);
}

void EventRelay::send()
{
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return failure_ || !empty_.empty(); });
    if (failure_) std::rethrow_exception(failure_);
    full_.push_back(std::exchange(filling_, std::move(empty_.front())));
    empty_.pop_front();
    changed_.notify_all();
}

void EventRelay::finish()
{
    if (filling_->used) send();
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return failure_ || (full_.empty() && !busy_); });
    if (failure_) std::rethrow_exception(failure_);
}

void EventRelay::run()
{
    for (;;)
    {
        std::unique_ptr<Block> block;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return leaving_ || !full_.empty(); });
            if (leaving_) return;
            block = std::move(full_.front());
            full_.pop_front();
            busy_ = true;
        }
        std::exception_ptr failure;
        try
        {
            for (EVENT_RECORD* event : block->events) handler_(*event);
        }
        catch (...) { failure = std::current_exception(); }
        block->events.clear();
        block->used = 0;

        std::scoped_lock lock(mutex_);
        busy_ = false;
        empty_.push_back(std::move(block));
        failure_ = failure;
        changed_.notify_all();
        if (failure) return;
    }
}
}
