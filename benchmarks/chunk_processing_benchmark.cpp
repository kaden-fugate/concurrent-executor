#include "executor/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

constexpr std::size_t max_thread_count = 8;

constexpr std::size_t matrix_rows = 16384;
constexpr std::size_t matrix_cols = 16384;

constexpr std::size_t min_chunk_size = 1 << 13;  // 8   KiB elements
constexpr std::size_t max_chunk_size = 1 << 17;  // 128 KiB elements

constexpr std::size_t warmup_runs = 5;
constexpr std::size_t measured_runs = 50;

using Value = std::uint16_t;

Value matrix[matrix_rows][matrix_cols];

// Each result gets a separate cache line so workers do not false-share.
struct alignas(128) PartialSum {
    std::uint64_t value = 0;
    std::byte padding[120]{};
};

struct RunResult {
    long long elapsed_us;
    std::uint64_t sum;
};

struct SchedulerCase {
    executor::SchedulerType type;
    const char* name;
};

void prepare_matrix() {
    for (std::size_t row = 0; row < matrix_rows; ++row) {
        for (std::size_t col = 0; col < matrix_cols; ++col) {
            matrix[row][col] = (row + col) % 2;
        }
    }
}

RunResult run_once(
    executor::SchedulerType scheduler_type,
    std::size_t chunk_size,
    std::size_t thread_count
) {
    const std::size_t total_elements = matrix_rows * matrix_cols;
    const std::size_t task_count =
        (total_elements + chunk_size - 1) / chunk_size;

    std::vector<PartialSum> partial_sums(task_count);

    // Intentionally outside the timed region: this benchmark measures
    // submission + scheduling + execution + shutdown, not construction.
    executor::ThreadPool pool(thread_count, scheduler_type);

    const auto start = std::chrono::steady_clock::now();

    for (std::size_t begin = 0, task_id = 0;
         begin < total_elements;
         begin += chunk_size, ++task_id) {

        const std::size_t end =
            std::min(begin + chunk_size, total_elements);

        pool.submit([begin, end, task_id, &partial_sums] {
            std::uint64_t local_sum = 0;

            for (std::size_t position = begin;
                 position < end;
                 ++position) {

                const std::size_t row = position / matrix_cols;
                const std::size_t col = position % matrix_cols;

                local_sum += matrix[row][col];
            }

            partial_sums[task_id].value = local_sum;
        });
    }

    // Returns only after every queued task has completed.
    pool.shutdown();

    const auto end = std::chrono::steady_clock::now();

    std::uint64_t sum = 0;

    for (const PartialSum& partial : partial_sums) {
        sum += partial.value;
    }

    const auto elapsed_us =
        std::chrono::duration_cast<std::chrono::microseconds>(
            end - start
        ).count();

    return {
        .elapsed_us = elapsed_us,
        .sum = sum,
    };
}

int main() {
    prepare_matrix();

    // The matrix dimensions are both even, so exactly half its values are one.
    const std::uint64_t expected_sum =
        (std::uint64_t(matrix_rows) * std::uint64_t(matrix_cols)) / 2;

    const std::array<SchedulerCase, 3> schedulers{{
        {executor::SHARED_QUEUE,        "shared"},
        {executor::WORK_STEALING_QUEUE, "work_stealing"},
        {executor::LOCK_FREE_QUEUE,     "lock_free"},
    }};

    std::ofstream results("results.csv");

    if (!results) {
        std::cerr << "Could not open results.csv\n";
        return EXIT_FAILURE;
    }

    // Keep raw samples. Python will calculate median and percentiles.
    results << "chunk_size,thread_count,scheduler,trial,time_us\n";

    for (std::size_t thread_count = 1;
         thread_count <= max_thread_count;
         thread_count *= 2) {

        for (std::size_t chunk_size = min_chunk_size;
             chunk_size <= max_chunk_size;
             chunk_size *= 2) {

            std::cout << "\nThreads: " << thread_count
                      << ", chunk size: " << chunk_size << '\n';

            const std::size_t total_runs =
                warmup_runs + measured_runs;

            for (std::size_t run = 0;
                 run < total_runs;
                 ++run) {

                // Rotate scheduler order each repetition:
                //
                // run 0: shared, work stealing, lock free
                // run 1: work stealing, lock free, shared
                // run 2: lock free, shared, work stealing
                //
                // This reduces systematic first/last-run bias.
                for (std::size_t offset = 0;
                     offset < schedulers.size();
                     ++offset) {

                    const SchedulerCase& scheduler =
                        schedulers[
                            (run + offset) % schedulers.size()
                        ];

                    const RunResult result = run_once(
                        scheduler.type,
                        chunk_size,
                        thread_count
                    );

                    if (result.sum != expected_sum) {
                        std::cerr
                            << "Incorrect sum from "
                            << scheduler.name
                            << ". Expected " << expected_sum
                            << ", got " << result.sum
                            << '\n';

                        return EXIT_FAILURE;
                    }

                    std::cout
                        << "  " << scheduler.name
                        << ": " << result.elapsed_us / 1000.0
                        << " ms";

                    if (run < warmup_runs) {
                        std::cout << " (warmup)";
                    }

                    std::cout << '\n';

                    // Warmup timings are displayed but not written.
                    if (run >= warmup_runs) {
                        results
                            << chunk_size << ','
                            << thread_count << ','
                            << scheduler.name << ','
                            << (run - warmup_runs) << ','
                            << result.elapsed_us << '\n';
                    }
                }
            }
        }
    }

    std::cout << "\nBenchmark complete. Results written to results.csv\n";
    return EXIT_SUCCESS;
}