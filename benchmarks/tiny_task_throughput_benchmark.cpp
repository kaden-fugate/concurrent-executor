#include "executor/thread_pool.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

constexpr std::array<std::size_t, 4> task_counts{
    1 << 12, 
    1 << 14, 
    1 << 16, 
    1 << 18, 
};

constexpr std::size_t min_worker_count = 1;
constexpr std::size_t max_worker_count = 8;

constexpr std::size_t warmup_runs = 10;
constexpr std::size_t measured_runs = 100;

struct SchedulerCase {
    executor::SchedulerType type;
    const char* name;
};

struct RunResult {
    long long elapsed_ns;
    std::size_t completed;
};

// Each task writes to a different cache line. This avoids turning the
// benchmark into a false-sharing benchmark on a shared completion counter.
struct alignas(128) Completion {
    std::uint8_t done = 0;
    std::byte padding[120]{};
};

RunResult run_once(
    executor::SchedulerType scheduler_type,
    std::size_t worker_count,
    std::size_t task_count
) {
    std::vector<Completion> completions(task_count);

    // Pool creation is outside the timed region.
    executor::ThreadPool pool{worker_count, scheduler_type};

    const auto start = std::chrono::steady_clock::now();

    for (std::size_t task_id = 0;
         task_id < task_count;
         ++task_id) {

        pool.execute([task_id, &completions] {
            // A tiny independent task with a visible result.
            completions[task_id].done = 1;
        });
    }

    // Includes draining all work and joining workers.
    pool.shutdown();

    const auto end = std::chrono::steady_clock::now();

    std::size_t completed = 0;

    for (const Completion& completion : completions) {
        completed += completion.done;
    }

    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end - start
        ).count();

    return {
        .elapsed_ns = elapsed_ns,
        .completed = completed,
    };
}

} // namespace

int main() {
    const std::array<SchedulerCase, 3> schedulers{{
        {executor::SHARED_QUEUE,        "shared"},
        {executor::WORK_STEALING_QUEUE, "work_stealing"},
        {executor::LOCK_FREE_QUEUE,     "lock_free"},
    }};

    std::ofstream results("tiny_task_throughput_results.csv");

    if (!results) {
        std::cerr
            << "Could not open tiny_task_throughput_results.csv\n";

        return EXIT_FAILURE;
    }

    results
        << "task_count,"
        << "thread_count,"
        << "scheduler,"
        << "trial,"
        << "time_ns,"
        << "throughput_tasks_per_sec\n";

    for (std::size_t worker_count = min_worker_count;
         worker_count <= max_worker_count;
         ++worker_count) {

        for (const std::size_t task_count : task_counts) {
            std::cout
                << "\nWorkers: " << worker_count
                << ", tasks: " << task_count
                << '\n';

            const std::size_t total_runs =
                warmup_runs + measured_runs;

            for (std::size_t run = 0;
                 run < total_runs;
                 ++run) {

                // Rotate scheduler order so one scheduler is not always
                // measured while the CPU is colder or warmer than others.
                for (std::size_t offset = 0;
                     offset < schedulers.size();
                     ++offset) {

                    const SchedulerCase& scheduler =
                        schedulers[
                            (run + offset) % schedulers.size()
                        ];

                    const RunResult result = run_once(
                        scheduler.type,
                        worker_count,
                        task_count
                    );

                    if (result.completed != task_count) {
                        std::cerr
                            << "Task completion mismatch for "
                            << scheduler.name
                            << ". Expected " << task_count
                            << ", got " << result.completed
                            << '\n';

                        return EXIT_FAILURE;
                    }

                    const double throughput =
                        static_cast<double>(task_count) *
                        1000000000.0 /
                        static_cast<double>(result.elapsed_ns);

                    const bool is_warmup = run < warmup_runs;

                    std::cout
                        << "  " << scheduler.name
                        << ": " << result.elapsed_ns / 1000000.0
                        << " ms, "
                        << throughput / 1000000.0
                        << " million tasks/sec";

                    if (is_warmup) {
                        std::cout << " (warmup)";
                    }

                    std::cout << '\n';

                    if (!is_warmup) {
                        results
                            << task_count << ','
                            << worker_count << ','
                            << scheduler.name << ','
                            << (run - warmup_runs) << ','
                            << result.elapsed_ns << ','
                            << throughput
                            << '\n';
                    }
                }
            }
        }
    }

    std::cout
        << "\nBenchmark complete.\n"
        << "Raw samples: tiny_task_throughput_results.csv\n";

    return EXIT_SUCCESS;
}