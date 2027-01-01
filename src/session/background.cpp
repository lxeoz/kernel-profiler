#include "session/background.h"

#include <algorithm>

namespace kprof
{
WorkerPool::WorkerPool(unsigned threads)
{
    for (unsigned i = 0; i < threads; ++i) threads_.emplace_back([this](std::stop_token stop) { run(std::move(stop)); });
}

WorkerPool::~WorkerPool()
{
    for (auto& thread : threads_) thread.request_stop();
    cancelAll();
}

void WorkerPool::submit(std::stop_source cancel, Work work)
{
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back({ std::move(cancel), std::move(work) });
    }
    changed_.notify_one();
}

void WorkerPool::cancelAll()
{
    std::deque<Task> dropped;               // destroyed outside the lock
    std::scoped_lock lock(mutex_);
    for (auto& source : running_) source.request_stop();
    dropped.swap(queue_);
}

bool WorkerPool::idle() const
{
    std::scoped_lock lock(mutex_);
    return queue_.empty() && running_.empty();
}

void WorkerPool::run(std::stop_token stop)
{
    std::unique_lock lock(mutex_);
    while (changed_.wait(lock, stop, [&] { return !queue_.empty(); }))
    {
        // wait returns the condition and not the stop, so it is also true after a stop while there is work left.
        if (stop.stop_requested()) return;
        Task task = std::move(queue_.front());
        queue_.pop_front();
        running_.push_back(task.cancel);
        lock.unlock();

        if (!task.cancel.stop_requested()) task.work(task.cancel.get_token());
        task.work = nullptr;                // its data is also released without the lock

        lock.lock();
        running_.erase(std::ranges::find(running_, task.cancel));
    }
}

namespace background
{
namespace
{
class Disposer
{
public:
    ~Disposer() { wait(); }

    void add(std::function<void()> work)
    {
        {
            std::scoped_lock lock(mutex_);
            queue_.push_back(std::move(work));
        }
        changed_.notify_all();
    }

    void wait()
    {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return queue_.empty() && !busy_; });
    }

private:
    void run(std::stop_token stop)
    {
        std::unique_lock lock(mutex_);
        while (changed_.wait(lock, stop, [&] { return !queue_.empty(); }))
        {
            busy_ = true;
            auto work = std::move(queue_.front());
            queue_.pop_front();
            lock.unlock();
            work();
            work = nullptr;
            lock.lock();
            busy_ = false;
            changed_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<std::function<void()>> queue_;
    bool busy_ = false;
    std::jthread thread_{ [this](std::stop_token stop) { run(std::move(stop)); } };
};

Disposer& disposer()
{
    static Disposer instance;
    return instance;
}
}

void dispose(std::function<void()> work) { disposer().add(std::move(work)); }
void waitForDisposals() { disposer().wait(); }
}
}
