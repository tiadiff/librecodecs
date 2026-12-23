#pragma once

#include <functional>

namespace lc
{

// A Media Foundation work queue with a thread of its own, on which everything runs in order.
class WorkQueue
{
public:
    WorkQueue();
    ~WorkQueue();

    WorkQueue(const WorkQueue&) = delete;
    WorkQueue& operator=(const WorkQueue&) = delete;

    // Runs the function later. It must not throw.
    void Post(std::function<void()> work);

private:
    DWORD m_id = 0;
};

} // namespace lc
