#include "executor/thread_pool.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace {

constexpr std::size_t worker_count = 8;

constexpr std::array<std::size_t, 4> producer_counts{
    1, 2, 4, 8,
};

constexpr std::array<std::size_t, 4> tasks_per_producer_values{
    1 << 10, 
    1 << 12, 
    1 << 14, 
    1 << 16, 
};

constexpr std::size_t warmup_runs = 5;
constexpr std::size_t measured_runs = 50;

struct SchedulerCase {
    executor::SchedulerType type;
    const char* name;
};

struct RunResult {
    long long elapsed_ns;
    std::size_t completed;
};

// Each task has its own cache line for completion bookkeeping.
// This avoids a shared atomic counter becoming the actual benchmark.
struct alignas(128) Completion {
    std::uint8_t done = 0;
    std::byte padding[127]{};
};

static_assert(sizeof(Completion) == 128);

RunResult run_once(
    executor::SchedulerType scheduler_type,
    std::size_t producer_count,
    std::size_t tasks_per_producer
) {
    const std::size_t total_tasks =
        producer_count * tasks_per_producer;

    std::vector<Completion> completions(total_tasks);

    // Pool setup is intentionally outside the timed region.
    executor::ThreadPool pool{worker_count, scheduler_type};

    std::atomic<std::size_t> ready_producers{0};
    std::atomic<bool> start_submitting{false};

    std::vector<std::thread> producers;
    producers.reserve(producer_count);

    for (std::size_t producer_id = 0;
         producer_id < producer_count;
         ++producer_id) {

        producers.emplace_back([
            &pool,
            &completions,
            &ready_producers,
            &start_submitting,
            producer_id,
            tasks_per_producer
        ] {
            // Tell main that this producer is created and ready.
            ready_producers.fetch_add(
                1,
                std::memory_order_release
            );

            ready_producers.notify_one();

            // Wait for all producers to be ready, then submit together.
            while (!start_submitting.load(std::memory_order_acquire)) {
                start_submitting.wait(
                    false,
                    std::memory_order_relaxed
                );
            }

            const std::size_t first_task =
                producer_id * tasks_per_producer;

            for (std::size_t offset = 0;
                 offset < tasks_per_producer;
                 ++offset) {

                const std::size_t task_id =
                    first_task + offset;

                pool.execute([task_id, &completions] {
                    completions[task_id].done = 1;
                });
            }
        });
    }

    std::size_t ready =
    ready_producers.load(std::memory_order_acquire);

    while (ready < producer_count) {
        ready_producers.wait(
            ready,
            std::memory_order_relaxed
        );

        ready = ready_producers.load(
            std::memory_order_acquire
        );
    }

    //std::cerr << "All producers ready\n";

    const auto start = std::chrono::steady_clock::now();

    start_submitting.store(true, std::memory_order_release);
    start_submitting.notify_all();

    // std::cerr << "Producers released\n";

    for (std::thread& producer : producers) {
        producer.join();
    }

    // std::cerr << "All producers joined\n";
    // std::cerr << "Calling pool.shutdown()\n";

    pool.shutdown();

    // std::cerr << "pool.shutdown() returned\n";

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

    std::ofstream results("multi_producer_results.csv");

    if (!results) {
        std::cerr << "Could not open multi_producer_results.csv\n";
        return EXIT_FAILURE;
    }

    results
        << "producer_count,"
        << "worker_count,"
        << "tasks_per_producer,"
        << "total_tasks,"
        << "scheduler,"
        << "trial,"
        << "time_ns,"
        << "throughput_tasks_per_sec\n";

    for (const std::size_t producer_count : producer_counts) {
        for (const std::size_t tasks_per_producer :
             tasks_per_producer_values) {

            const std::size_t total_tasks =
                producer_count * tasks_per_producer;

            std::cout
                << "\nWorkers: " << worker_count
                << ", producers: " << producer_count
                << ", tasks/producer: " << tasks_per_producer
                << ", total tasks: " << total_tasks
                << '\n';

            const std::size_t total_runs =
                warmup_runs + measured_runs;

            for (std::size_t run = 0;
                 run < total_runs;
                 ++run) {

                // Rotate scheduler order to reduce first/last-run bias.
                for (std::size_t offset = 0;
                     offset < schedulers.size();
                     ++offset) {

                    const SchedulerCase& scheduler =
                        schedulers[
                            (run + offset) % schedulers.size()
                        ];
                    
                    // std::cerr
                    //     << "\nBEGIN"
                    //     << " | scheduler=" << scheduler.name
                    //     << " | producers=" << producer_count
                    //     << " | tasks_per_producer=" << tasks_per_producer
                    //     << " | trial=" << run
                    //     << '\n';

                    const RunResult result = run_once(
                        scheduler.type,
                        producer_count,
                        tasks_per_producer
                    );

                    // std::cerr
                    //     << "END"
                    //     << " | scheduler=" << scheduler.name
                    //     << " | trial=" << run
                    //     << '\n';

                    if (result.completed != total_tasks) {
                        std::cerr
                            << "Completion mismatch for "
                            << scheduler.name
                            << ". Expected " << total_tasks
                            << ", got " << result.completed
                            << '\n';

                        return EXIT_FAILURE;
                    }

                    const double throughput =
                        static_cast<double>(total_tasks) *
                        1'000'000'000.0 /
                        static_cast<double>(result.elapsed_ns);

                    const bool is_warmup = run < warmup_runs;

                    std::cout
                        << "  " << scheduler.name
                        << ": " << result.elapsed_ns / 1'000'000.0
                        << " ms, "
                        << throughput / 1'000'000.0
                        << " million tasks/sec";

                    if (is_warmup) {
                        std::cout << " (warmup)";
                    }

                    std::cout << '\n';

                    if (!is_warmup) {
                        results
                            << producer_count << ','
                            << worker_count << ','
                            << tasks_per_producer << ','
                            << total_tasks << ','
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
        << "Raw samples: multi_producer_results.csv\n";

    return EXIT_SUCCESS;
}