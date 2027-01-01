#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

// Internal to session: the threads that keep the interface thread free.
namespace kprof
{
// A few threads for the calculations of one document. Destroying it cancels what is left.
class WorkerPool
{
public:
    using Work = std::function<void(std::stop_token)>;

    explicit WorkerPool(unsigned threads);
    ~WorkerPool();
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    // Keep a copy of `cancel` to cancel only this task.
    void submit(std::stop_source cancel, Work work);
    void cancelAll();                       // does not wait
    bool idle() const;

private:
    struct Task
    {
        std::stop_source cancel;
        Work work;
    };
    void run(std::stop_token stop);

    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<Task> queue_;
    std::vector<std::stop_source> running_;
    std::vector<std::jthread> threads_;     // last: destroyed before the things they use
};

// A single thread for the whole process, for the slow parts of closing a document: waiting for its threads and freeing
// its memory. Work that is still pending is finished when the program exits.
namespace background
{
void dispose(std::function<void()> work);
void waitForDisposals();
}
}
