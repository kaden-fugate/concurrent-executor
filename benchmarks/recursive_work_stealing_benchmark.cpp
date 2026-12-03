#include "executor/thread_pool.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>

namespace {

constexpr std::size_t worker_count = 8;

constexpr int branch_factor = 4;

// Total tasks:
// depth 4:   341
// depth 5: 1,365
// depth 6: 5,461
//
// Depth 5 gives enough recursive local submissions and stealing
// opportunities without making every benchmark run excessively long.
constexpr int tree_depth = 5;

constexpr std::size_t warmup_runs = 10;
constexpr std::size_t measured_runs = 100;

struct SchedulerCase {
    executor::SchedulerType type;
    const char* name;
};

struct RunResult {
    long long elapsed_ns;
    std::uint64_t checksum;
};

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

std::size_t task_count_for_tree(int depth) {
    std::size_t total = 0;
    std::size_t nodes_at_level = 1;

    for (int level = 0; level <= depth; ++level) {
        total += nodes_at_level;
        nodes_at_level *= branch_factor;
    }

    return total;
}

class RecursiveWork {
public:
    explicit RecursiveWork(executor::ThreadPool& pool)
        : _pool(pool) {}

    void start() {
        schedule(tree_depth, 1);
    }

    void wait() {
        while (_outstanding.load(std::memory_order_acquire) != 0) {
            const std::size_t observed =
                _outstanding.load(std::memory_order_relaxed);

            _outstanding.wait(
                observed,
                std::memory_order_relaxed
            );
        }
    }

    [[nodiscard]] std::uint64_t checksum() const {
        return _checksum.load(std::memory_order_relaxed);
    }

private:
    void schedule(int depth, std::uint64_t seed) {
        // This task may run on any worker. When it recursively calls
        // schedule(), its children are submitted by that worker thread.
        _pool.execute([this, depth, seed] {
            // Intentionally uneven work:
            //
            // Most tasks are quick. Roughly one in seventeen is much more
            // expensive, so some workers finish early and need useful work
            // to steal from busy workers.
            const std::size_t iterations =
                (seed % 256 == 0) ? 100000 : 1000;

            const std::uint64_t result =
                cpu_work(seed, iterations);

            // XOR is commutative, so the final checksum is independent of
            // nondeterministic task execution order.
            _checksum.fetch_xor(
                result,
                std::memory_order_relaxed
            );

            if (depth > 0) {
                // Account for children before submitting any of them.
                _outstanding.fetch_add(
                    branch_factor,
                    std::memory_order_relaxed
                );

                for (int child = 0;
                     child < branch_factor;
                     ++child) {

                    const std::uint64_t child_seed =
                        result +
                        static_cast<std::uint64_t>(child) +
                        1;

                    schedule(depth - 1, child_seed);
                }
            }

            const std::size_t remaining =
                _outstanding.fetch_sub(
                    1,
                    std::memory_order_release
                ) - 1;

            if (remaining == 0) {
                _outstanding.notify_one();
            }
        });
    }

    executor::ThreadPool& _pool;

    // Starts at one because the root task is outstanding.
    std::atomic<std::size_t> _outstanding{1};
    std::atomic<std::uint64_t> _checksum{0};
};

RunResult run_once(executor::SchedulerType scheduler_type) {
    // Pool construction is deliberately excluded from timing.
    executor::ThreadPool pool{worker_count, scheduler_type};
    RecursiveWork work{pool};

    const auto start = std::chrono::steady_clock::now();

    work.start();
    work.wait();

    const auto end = std::chrono::steady_clock::now();

    // All recursive tasks have finished when work.wait() returns.
    // Shutdown is therefore outside the timed workload.
    pool.shutdown();

    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end - start
        ).count();

    return {
        .elapsed_ns = elapsed_ns,
        .checksum = work.checksum(),
    };
}

} // namespace

int main() {
    const std::array<SchedulerCase, 3> schedulers{{
        {executor::SHARED_QUEUE,        "shared"},
        {executor::WORK_STEALING_QUEUE, "work_stealing"},
        {executor::LOCK_FREE_QUEUE,     "lock_free"},
    }};

    const std::size_t task_count =
        task_count_for_tree(tree_depth);

    std::cout
        << "Recursive fan-out benchmark\n"
        << "Workers: " << worker_count << '\n'
        << "Branch factor: " << branch_factor << '\n'
        << "Tree depth: " << tree_depth << '\n'
        << "Total tasks: " << task_count << '\n'
        << "Warmups per scheduler: " << warmup_runs << '\n'
        << "Measured runs per scheduler: " << measured_runs << "\n\n";

    std::ofstream results("recursive_work_stealing_results.csv");

    if (!results) {
        std::cerr
            << "Could not open recursive_work_stealing_results.csv\n";

        return EXIT_FAILURE;
    }

    results
        << "scheduler,"
        << "worker_count,"
        << "branch_factor,"
        << "tree_depth,"
        << "task_count,"
        << "trial,"
        << "time_ns,"
        << "checksum\n";

    std::optional<std::uint64_t> expected_checksum;

    const std::size_t total_runs =
        warmup_runs + measured_runs;

    for (std::size_t run = 0;
         run < total_runs;
         ++run) {

        // Rotate the order so no scheduler is always first or last.
        for (std::size_t offset = 0;
             offset < schedulers.size();
             ++offset) {

            const SchedulerCase& scheduler =
                schedulers[
                    (run + offset) % schedulers.size()
                ];

            const RunResult result =
                run_once(scheduler.type);

            if (!expected_checksum.has_value()) {
                expected_checksum = result.checksum;
            }

            if (result.checksum != *expected_checksum) {
                std::cerr
                    << "Checksum mismatch in " << scheduler.name
                    << ". Expected " << *expected_checksum
                    << ", got " << result.checksum << '\n';

                return EXIT_FAILURE;
            }

            const bool is_warmup = run < warmup_runs;

            std::cout
                << scheduler.name
                << ": " << result.elapsed_ns / 1000000.0
                << " ms";

            if (is_warmup) {
                std::cout << " (warmup)";
            }

            std::cout << '\n';

            // Keep only real measurements in the CSV.
            if (!is_warmup) {
                results
                    << scheduler.name << ','
                    << worker_count << ','
                    << branch_factor << ','
                    << tree_depth << ','
                    << task_count << ','
                    << (run - warmup_runs) << ','
                    << result.elapsed_ns << ','
                    << result.checksum
                    << '\n';
            }
        }
    }

    std::cout
        << "\nCompleted successfully.\n"
        << "Raw results: recursive_work_stealing_results.csv\n"
        << "Checksum: " << *expected_checksum << '\n';

    return EXIT_SUCCESS;
}