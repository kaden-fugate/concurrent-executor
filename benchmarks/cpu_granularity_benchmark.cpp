#include "executor/thread_pool.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <vector>

namespace {

constexpr std::size_t task_count = 8192;

constexpr std::array<std::size_t, 4> worker_counts{
    1, 2, 4, 8,
};

// CPU work performed by each submitted task.
constexpr std::array<std::size_t, 5> iterations_per_task_values{
    0,
    32,
    256,
    2048,
    16384,
};

constexpr std::size_t warmup_runs = 2;
constexpr std::size_t measured_runs = 50;

struct SchedulerCase {
    executor::SchedulerType type;
    const char* name;
};

struct RunResult {
    long long elapsed_ns;
    std::uint64_t checksum;
};

// Each task writes its result into a separate cache line.
struct alignas(128) TaskResult {
    std::uint64_t value = 0;
    std::byte padding[120]{};
};

static_assert(sizeof(TaskResult) == 128);

std::uint64_t cpu_work(
    std::uint64_t value,
    std::size_t iterations
) {
    for (std::size_t i = 0; i < iterations; ++i) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
    }

    return value;
}

RunResult run_once(
    executor::SchedulerType scheduler_type,
    std::size_t worker_count,
    std::size_t iterations_per_task
) {
    std::vector<TaskResult> results(task_count);

    // Pool construction and result allocation are intentionally excluded.
    executor::ThreadPool pool{worker_count, scheduler_type};

    const auto start = std::chrono::steady_clock::now();

    for (std::size_t task_id = 0;
         task_id < task_count;
         ++task_id) {

        pool.execute([
            task_id,
            iterations_per_task,
            &results
        ] {
            const std::uint64_t seed =
                0x9E3779B97F4A7C15ULL ^
                static_cast<std::uint64_t>(task_id);

            results[task_id].value =
                cpu_work(seed, iterations_per_task);
        });
    }

    // Includes task submission, scheduling, execution, and draining work.
    pool.shutdown();

    const auto end = std::chrono::steady_clock::now();

    std::uint64_t checksum = 0;

    for (const TaskResult& result : results) {
        checksum += result.value;
    }

    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end - start
        ).count();

    return {
        .elapsed_ns = elapsed_ns,
        .checksum = checksum,
    };
}

} // namespace

int main() {
    const std::array<SchedulerCase, 3> schedulers{{
        {executor::SHARED_QUEUE,        "shared"},
        {executor::WORK_STEALING_QUEUE, "work_stealing"},
        {executor::LOCK_FREE_QUEUE,     "lock_free"},
    }};

    std::ofstream results("cpu_granularity_results.csv");

    if (!results) {
        std::cerr << "Could not open cpu_granularity_results.csv\n";
        return EXIT_FAILURE;
    }

    results
        << "iterations_per_task,"
        << "task_count,"
        << "thread_count,"
        << "scheduler,"
        << "trial,"
        << "time_ns,"
        << "throughput_tasks_per_sec\n";

    // Each iteration count has one expected checksum. This validates that
    // all schedulers and all worker counts produce equivalent work.
    std::map<std::size_t, std::uint64_t> expected_checksums;

    for (const std::size_t worker_count : worker_counts) {
        for (const std::size_t iterations_per_task :
             iterations_per_task_values) {

            std::cout
                << "\nWorkers: " << worker_count
                << ", tasks: " << task_count
                << ", iterations/task: " << iterations_per_task
                << '\n';

            const std::size_t total_runs =
                warmup_runs + measured_runs;

            for (std::size_t run = 0;
                 run < total_runs;
                 ++run) {

                // Rotate scheduler order every repetition.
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
                        iterations_per_task
                    );

                    auto [iterator, inserted] =
                        expected_checksums.emplace(
                            iterations_per_task,
                            result.checksum
                        );

                    if (!inserted &&
                        result.checksum != iterator->second) {

                        std::cerr
                            << "Checksum mismatch for "
                            << scheduler.name
                            << ". Expected " << iterator->second
                            << ", got " << result.checksum
                            << '\n';

                        return EXIT_FAILURE;
                    }

                    const double throughput =
                        static_cast<double>(task_count) *
                        1'000'000'000.0 /
                        static_cast<double>(result.elapsed_ns);

                    const bool is_warmup = run < warmup_runs;

                    std::cout
                        << "  " << scheduler.name
                        << ": " << result.elapsed_ns / 1'000'000.0
                        << " ms";

                    if (is_warmup) {
                        std::cout << " (warmup)";
                    }

                    std::cout << '\n';

                    if (!is_warmup) {
                        results
                            << iterations_per_task << ','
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
        << "Raw samples: cpu_granularity_results.csv\n";

    return EXIT_SUCCESS;
}