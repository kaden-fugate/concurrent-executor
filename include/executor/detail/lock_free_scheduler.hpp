#ifndef LOCK_FREE_SCHEDULER_HPP
#define LOCK_FREE_SCHEDULER_HPP

#include "executor/detail/chase_lev_deque.hpp"
#include "executor/detail/scheduler.hpp"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace executor::detail {

using condition_variable = std::condition_variable;
using ChaseLevDeques     = std::vector<std::unique_ptr<ChaseLevDeque>>;
using mutex              = std::mutex;
using size_t             = std::size_t;
using Tasks              = std::deque<Task>;

class LockFreeScheduler : public Scheduler {
public:
    LockFreeScheduler(size_t);
    void enqueue_global(Task)         override;
    void enqueue_local(size_t, Task)  override;
    bool wait_and_take(Task&, size_t) override;
    void close()                      override;

private:
    size_t _n_workers;            // amount of workers
    size_t _wake_generation{0};   // records things that can give a reason to wake
    
    Tasks  _global_tasks;         // global task deque
    
    mutex  _global_mutex;         // protects _global_tasks
    mutex  _state_mutex;          // protects _accepting_tasks and _wake_generation 

    ChaseLevDeques     _local_queues;   // each worker has chase lev deque
    condition_variable _task_available;

    bool _accepting_tasks{true};
};

} // namespace

#endif