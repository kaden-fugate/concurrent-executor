# Concurrent Executor

A C++20 fixed-size thread-pool library with configurable scheduling strategies.

The project explores the tradeoffs between a simple shared task queue, mutex-based work stealing, and an atomic Chase–Lev-style work-stealing prototype (Chase-Lev work-stealing prototype is lock-free on a local-queue level but there is still a mutex-protected global queue and mutex protecting the thread pool state).

## Features

- Fixed-size worker pool
- Generic task submission with `std::future`
- Exception propagation through futures
- `TaskGroup` coordination and waiting
- Graceful shutdown
- Shared-queue scheduler
- Mutex-based work-stealing scheduler
- Atomic Chase–Lev-style local-deque prototype
- Stress tests and sanitizer support
- Benchmark suite for multiple workload shapes

## Quick example

```cpp
#include "executor/thread_pool.hpp"

#include <iostream>

int main() {
    executor::ThreadPool pool{
        4,
        executor::WORK_STEALING_QUEUE
    };

    auto answer = pool.submit([] {
        return 20 + 22;
    });

    std::cout << answer.get() << '\n';

    pool.shutdown();
}
```

`submit()` returns immediately with a `std::future`. Calling `future.get()` waits for the task if necessary, returns its result, and rethrows any exception produced by the task.

## Task groups

`TaskGroup` lets a caller submit related tasks and wait until all of them have completed.

```cpp
#include "executor/task_group.hpp"
#include "executor/thread_pool.hpp"

#include <atomic>
#include <iostream>

int main() {
    executor::ThreadPool pool{4};
    executor::TaskGroup group{pool};

    std::atomic<int> completed{0};

    for (int i = 0; i < 100; ++i) {
        group.submit([&completed] {
            completed.fetch_add(1, std::memory_order_relaxed);
        });
    }

    group.wait();

    std::cout << completed.load() << '\n';
}
```

Tasks submitted to a group may have different argument and return types. `TaskGroup::wait()` only coordinates completion; task results and exceptions remain available through each task’s `std::future`.

**Note for the above example:** As you scale this code to more threads and iterations, you may find that it does not scale as you would expect. This is due to false-sharing! You can solve this by ensuring each thread modifies its own `completed` variable that will be on its own cache line.

## Scheduler types

```cpp
executor::ThreadPool pool{
    worker_count,
    executor::WORK_STEALING_QUEUE
};
```

| Scheduler | Design | Best fit |
|---|---|---|
| `SHARED_QUEUE` | One mutex-protected global FIFO queue | Simple, externally submitted work |
| `WORK_STEALING_QUEUE` | Global queue plus a mutex-protected local deque per worker | Nested, irregular workloads |
| `LOCK_FREE_QUEUE` | Global locked queue plus atomic Chase–Lev-style local deques | Experimental / educational prototype |

### Shared queue

All tasks enter one global queue. This is simple and competitive for workloads submitted from external application threads. For relatively small externally submitted tasks, this scheduler has the least overhead of the 3 and will likely be the best choice for these cases.

### Work stealing

A worker that submits child tasks to its own pool places them in its local deque. The owner works from the back of that deque; idle workers steal from the front of another worker’s deque.

This reduces contention on nested workloads and improves load balancing when tasks take uneven amounts of time.

For tasks that can spawn many other unbalanced task loads, this method is best. These cases will expose the true strengths of this type of thread pool. Queues local to a thread will have less contention than the shared queue thread pool which leads to less contention when threads are grabbing/inserting new tasks.

### Atomic deque prototype

The `LOCK_FREE_QUEUE` scheduler uses atomic indices and CAS-based stealing for its local deques. It is a hybrid prototype, not a strict end-to-end lock-free scheduler:

- the global queue is still mutex-protected;
- scheduler state and sleeping use a mutex and condition variable;
- task handles use safe shared ownership, which may incur allocation and atomic reference-count overhead.

It is included to explore Chase–Lev-style deque mechanics and the practical cost of safe atomic task ownership. In current benchmarks, the mutex-based work-stealing scheduler is generally faster (as well as the shared queue thread pool...).

Mostly, this thread pool is here as a learning experience surrounding lock-free queues and atomics in general. In future updates, I will be able to allocate time to making this thread pool ***truly*** lock-free.

## Build

```sh
cmake -S . -B build/debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug -j
ctest --test-dir build/debug --output-on-failure
```

Release build:

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release
cmake --build build/release -j
```

## Tests

The test suite covers:

- task execution and completion
- future return values
- future exception propagation
- graceful shutdown
- repeated pool construction and destruction
- concurrent producers
- task-group completion and exception bookkeeping

Run tests with:

```sh
ctest --test-dir build/debug --output-on-failure
```

## Benchmarks

The benchmark suite measures five distinct workload shapes.

| Benchmark | What it measures |
|---|---|
| Matrix chunk processing | Regular, memory-heavy data-parallel work and chunk-size effects |
| Recursive branching | Nested task submission, irregular work, and stealing |
| Small task throughput | Raw scheduling and dispatch overhead |
| Multi producer | Concurrent external submission contention |
| CPU granularity | Crossover between scheduling overhead and useful CPU work |

## Benchmark findings

These benchmarks were run on an eight-logical-core machine (Apple M1 CPU... I know... but it's the best I have right now) in a release build. Results are machine-dependent; benchmark figures should be interpreted as comparisons between scheduler designs on the same system, not universal performance claims.

### Matrix chunking

![Matrix chunking benchmark](docs/images/matrix_chunking_benchmark.png)

This workload processes a large matrix in independent chunks. It is regular and increasingly memory-bandwidth-bound as chunk sizes grow.

Observed behavior:

- Increasing the worker count improves performance until available CPU and memory bandwidth are saturated.
- Larger chunk sizes reduce scheduling overhead because fewer tasks are submitted.
- Past a certain chunk size, results flatten: the runtime is limited more by memory throughput than scheduling policy.
- The three schedulers perform similarly here because work is externally submitted and evenly distributed.
- On all chunk-sizes, as worker count increases to a sufficient size, scheduling overhead will outweigh the benefits of increasing worker count- causing longer runtimes. This effect is more apparent for smaller chunk-sizes.

### Recursive fan-out

![Recursive work-stealing benchmark](docs/images/recursive_work_stealing_benchmark.png)

This workload recursively creates child tasks from inside pool workers. Most tasks are cheap, while selected tasks are deliberately expensive.

Observed behavior:

- Mutex-based work stealing is the clear winner: median completion time was approximately `1.57 ms`.
- The shared queue completed the same work in approximately `2.16 ms`.
- The atomic deque prototype completed the same work in approximately `2.48 ms`.
- Worker-local submission and stealing help because idle workers can steal child tasks created by busy workers.
- The largely separated timing distributions indicate that the work-stealing advantage is structural rather than random noise.

### Tiny-task throughput

![Tiny-task throughput benchmark](docs/images/tiny_task_throughput_heatmap.png)

This benchmark submits independent tasks whose bodies do almost no work.

Observed behavior:

- One worker provides the highest throughput, roughly `15–18 million tasks/second` depending on scheduler and task count.
- Adding workers reduces throughput for these nearly empty tasks because queue contention, wakeups, synchronization, and context switching dominate.
- The shared queue is competitive or best in several configurations because external submission does not benefit from local worker queues.
- This establishes a practical rule: tasks need enough useful work to justify scheduling them separately.

### Multi-producer submission

![Multi-producer submission benchmark](docs/images/multi_producer_benchmark.png)

Several external producer threads begin submitting tasks simultaneously to one pool.

Observed behavior:

- Throughput rises as producer count increases because the pool receives work faster.
- The shared queue performs best under the highest producer counts in this implementation.
- Work stealing does not have its usual local-queue advantage because producers are external threads, so all schedulers use their global submission path.
- This benchmark highlights global-queue and scheduler-state contention.
- Work stealing and lock-free prototype spend more effort on their global queue submissions which is why shared queue dominates here.

### CPU task granularity

![CPU task-granularity benchmark](docs/images/cpu_granularity_benchmark.png)

This benchmark keeps task count fixed while increasing useful CPU work inside every task.

Observed behavior:

- At zero or very low iteration counts, one worker is fastest because scheduler overhead dominates.
- As work per task grows, additional workers provide clear speedups.
- At `16,384` iterations per task, eight workers reduce completion time from roughly `254 ms` to `46–47 ms`.
- Scheduler differences become relatively small for expensive tasks because useful computation dominates dispatch overhead.

## Overall conclusion

The shared queue is a simple, competitive baseline for regular and externally submitted work. Mutex-based work stealing is the strongest scheduler in this project for recursive, irregular workloads because it combines worker-local submission with load balancing through stealing.

The atomic Chase–Lev-style prototype demonstrates that lock-free-style coordination does not automatically improve performance. Its additional allocation, shared ownership, atomic operations, fences, and remaining global synchronization outweigh its potential local-queue benefits in the current implementation.

### Summary of observed behavior

- A shared queue is a strong baseline and performs well for externally submitted tasks.
- Mutex-based work stealing performs best for recursive, uneven workloads.
- Tiny tasks often do not benefit from additional workers because scheduling overhead dominates.
- Larger CPU-bound tasks scale better as useful work outweighs scheduler overhead.
- The atomic deque prototype is currently slower than mutex-based stealing due to allocation, shared ownership, fences, and remaining global synchronization.

Benchmark results are machine-dependent. Record the CPU model, logical-core count, compiler, build mode, and benchmark settings when comparing runs.

## Design notes

- Worker threads share an address space, but each has its own stack.
- The operating system schedules worker threads onto available CPU cores.
- Independent CPU-bound tasks can run in parallel when cores are available.
- Tasks that access shared mutable data must provide their own synchronization.
- `shutdown()` stops acceptance of new tasks, drains already queued tasks, wakes workers, then joins them.

## Current limitations

- No task cancellation API
- No task dependencies or DAG execution
- No priorities
- No dynamic worker resizing
- No strict lock-free end-to-end scheduler
- Fixed-capacity local deque behavior in the atomic prototype
- No production-grade memory-reclamation system for a fully lock-free deque

## Future work

- Task cancellation tokens
- Dependency-aware task graphs / DAG execution
- Task priorities
- Dynamic queue growth
- Epoch-based or hazard-pointer memory reclamation
- Strict lock-free local deque implementation
- More scheduler instrumentation and profiling

## Time allocation

![Time allocation for version 1.00](docs/images/project-timelog.png)

This project was the product of ~26 hours of work over the course of ~1 month between shifts at TSMC working as an MES engineer. It could've been done in less time (heck, anyone reading this could probably do it in less time!)- but nonetheless, it was a great learning experience.

For useful studying links about atomics, mutexs, and caches, take a look at the following links. I found them to be very informative!:

- [Fedor Pikus: “C++ atomics, from basic to advanced. What do they really do?”](https://www.youtube.com/watch?v=ZQFzMfHIxng)
- [Scott Meyers: Cpu Caches and Why You Care](https://www.youtube.com/watch?v=WDIkqP4JbkE)
- [Jonathan Müller: Cache-Friendly C++](https://www.youtube.com/watch?v=g_X5g3xw43Q)

***Final Note:*** Are you looking at my benchmarking/testing cpp's and thinking "why is the coding style so different from his actual source code"? Well, I got AI to help me write it... sorry. I knew what kinds of tests/benchmarks I wanted to make but it became too tedious to write so I got some assistance. Don't worry, I thoroughly tested it and read through the code to make sure it didn't do something crazy. Sorry to disappoint (and thanks for your understanding)!

Never blindly use AI! Always strive to learn from it. :)

Thank you for taking the time to look at my project and read this README. I hope you have a good day!