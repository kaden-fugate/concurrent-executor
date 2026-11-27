#include "executor/detail/lock_free_scheduler.hpp"

#include <random>
#include <stdexcept>
#include <utility>

namespace {

thread_local std::mt19937 worker_rng {
    std::random_device()()
};

}

namespace executor::detail {

using lock_guard  = std::lock_guard<mutex>;
using unique_lock = std::unique_lock<mutex>;

LockFreeScheduler::LockFreeScheduler(std::size_t n_workers) 
    : _n_workers(n_workers) 
{
    if (n_workers == 0)
        throw std::invalid_argument("LockFreeScheduler needs greater than zero workers.");
    
    const size_t local_deque_capacity = 4096;

    _local_queues.reserve(n_workers);
    for (size_t worker_id = 0; worker_id < n_workers; worker_id++) {
        _local_queues.emplace_back(
            std::make_unique<ChaseLevDeque>(local_deque_capacity)
        );
    }
}

// enqueue into the global task deque. need to push to the BACK of the deque.
// increment _wake_generation as this is a reason for a worker to wake up.
void LockFreeScheduler::enqueue_global(Task task) {
    if (!task)
        throw std::invalid_argument("Cannot execute an empty task");

    {
        lock_guard state_lock(_state_mutex);
        if (!_accepting_tasks)
            throw std::invalid_argument("Cannot submit work after shutdown.");
        
        {
            lock_guard global_lock(_global_mutex);
            _global_tasks.push_back(std::move(task));
        }

        ++_wake_generation;
    }

    _task_available.notify_one();
}

//
void LockFreeScheduler::enqueue_local(size_t worker_id, Task task) {
    if (!task)
        throw std::invalid_argument("Cannot execute an empty task");

    {
        lock_guard state_lock(_state_mutex);
        if (!_accepting_tasks)
            throw std::invalid_argument("Cannot submit work after shutdown.");

        ChaseLevDeque &deque = *_local_queues[worker_id];
        if (!deque.push_bottom(task)) {
            lock_guard global_lock(_global_mutex);
            _global_tasks.push_back(std::move(task));
        }

        ++_wake_generation;
    }

    _task_available.notify_one();
}

bool LockFreeScheduler::wait_and_take(Task &task, std::size_t worker_id) {

    if (worker_id >= _n_workers)
        throw std::out_of_range("Invalid worker id.");

    std::uniform_int_distribution<size_t> victim_distribution{
        0,
        _n_workers - 1
    };
    
    std::size_t observed_generation = 0;
    while (true) {
        const size_t victim = victim_distribution(worker_rng);

        {
            lock_guard state_lock(_state_mutex);
            observed_generation = _wake_generation;
        }

        std::unique_ptr<ChaseLevDeque> &deque = _local_queues[worker_id];
        auto local_task = deque->pop_bottom();

        // try to do some local work
        if (local_task.has_value()) {
            task = std::move(*local_task);
            return true;
        }

        // try to do some global work
        {
            lock_guard global_lock(_global_mutex);
            if (!_global_tasks.empty()) {
                task = std::move(_global_tasks.front());
                _global_tasks.pop_front();
                return true;
            }
        }

        // try to steal some work
        for (size_t attempt = 0; attempt < _n_workers; attempt++) {
            const size_t victim_id = (victim + attempt) % _n_workers;
            if (victim_id == worker_id) continue;
            
            std::unique_ptr<ChaseLevDeque> &deque = _local_queues[victim_id];
            auto stolen_task = deque->steal_top();
            
            if (stolen_task.has_value()) {
                task = std::move(*stolen_task);
                return true;
            }
        }

        // no work, wait
        {
            unique_lock state_lock(_state_mutex);
            if (!_accepting_tasks)
                return false;

            _task_available.wait(state_lock, [this, observed_generation] {
                return observed_generation != _wake_generation || !_accepting_tasks;
            });
        }
    }
}

void LockFreeScheduler::close() {

    {
        lock_guard state_lock(_state_mutex);
        if (!_accepting_tasks) return;

        _accepting_tasks = false;
        ++_wake_generation;
    }

    _task_available.notify_all();
}

} // namespace