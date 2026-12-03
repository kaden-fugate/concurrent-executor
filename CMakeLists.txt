cmake_minimum_required(VERSION 3.20)

project(concurrent_executor
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(EXECUTOR_ENABLE_SANITIZERS
    "Build with sanitizers enabled"
    OFF
)

set(EXECUTOR_SANITIZERS
    "address,undefined"
    CACHE STRING
    "Comma-separated sanitizers: address,undefined or thread"
)

function(enable_executor_sanitizers target_name)
    if (EXECUTOR_ENABLE_SANITIZERS)
        target_compile_options(${target_name} PRIVATE
            -fsanitize=${EXECUTOR_SANITIZERS}
            -fno-omit-frame-pointer
        )

        target_link_options(${target_name} PRIVATE
            -fsanitize=${EXECUTOR_SANITIZERS}
        )
    endif()
endfunction()

add_library(executor
    src/thread_pool.cpp
    src/task_group.cpp
    src/shared_queue_scheduler.cpp
    src/work_stealing_scheduler.cpp
    src/chase_lev_deque.cpp
    src/lock_free_scheduler.cpp
)

target_include_directories(executor
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(executor PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

add_executable(basic_thread_pool_execute
    examples/basic_thread_pool_execute.cpp
)

add_executable(basic_thread_pool_submit
    examples/basic_thread_pool_submit.cpp
)

add_executable(basic_task_group
    examples/basic_task_group.cpp
)

target_link_libraries(basic_thread_pool_execute PRIVATE executor)
target_link_libraries(basic_thread_pool_submit PRIVATE executor)
target_link_libraries(basic_task_group PRIVATE executor)

add_executable(thread_pool_tests_execute
    tests/thread_pool_tests_execute.cpp
)

add_executable(thread_pool_tests_submit
    tests/thread_pool_tests_submit.cpp
)

add_executable(concurrency_stress_tests
    tests/concurrency_stress_tests.cpp
)

add_executable(recursive_work_stealing_benchmark
    benchmarks/recursive_work_stealing_benchmark.cpp
)

add_executable(chunk_processing_benchmark
    benchmarks/chunk_processing_benchmark.cpp
)

add_executable(tiny_task_throughput_benchmark
    benchmarks/tiny_task_throughput_benchmark.cpp
)

add_executable(multi_producer_benchmark
    benchmarks/multi_producer_benchmark.cpp
)

add_executable(cpu_granularity_benchmark
    benchmarks/cpu_granularity_benchmark.cpp
)

target_link_libraries(thread_pool_tests_execute PRIVATE executor)
target_link_libraries(thread_pool_tests_submit PRIVATE executor)
target_link_libraries(concurrency_stress_tests PRIVATE executor)
target_link_libraries(recursive_work_stealing_benchmark PRIVATE executor)
target_link_libraries(chunk_processing_benchmark PRIVATE executor)
target_link_libraries(tiny_task_throughput_benchmark PRIVATE executor)
target_link_libraries(multi_producer_benchmark PRIVATE executor)
target_link_libraries(cpu_granularity_benchmark PRIVATE executor)

enable_executor_sanitizers(executor)

enable_executor_sanitizers(basic_thread_pool_execute)
enable_executor_sanitizers(basic_thread_pool_submit)
enable_executor_sanitizers(basic_task_group)

enable_executor_sanitizers(thread_pool_tests_execute)
enable_executor_sanitizers(thread_pool_tests_submit)
enable_executor_sanitizers(concurrency_stress_tests)

enable_testing()
add_test(
    NAME thread_pool_tests_execute
    COMMAND thread_pool_tests_execute
)

add_test(
    NAME thread_pool_tests_submit
    COMMAND thread_pool_tests_submit
)

add_test(
    NAME concurrency_stress_tests
    COMMAND concurrency_stress_tests
)

add_test(
    NAME recursive_work_stealing_benchmark
    COMMAND recursive_work_stealing_benchmark
)

set_tests_properties(concurrency_stress_tests PROPERTIES
    TIMEOUT 60
)