import csv
import math
import statistics
from collections import defaultdict

import matplotlib.pyplot as plt
from matplotlib.colors import LogNorm

INPUT_FILE = "cpu_granularity_results.csv"
OUTPUT_IMAGE = "cpu_granularity_benchmark.png"
OUTPUT_SUMMARY = "cpu_granularity_summary.csv"

SCHEDULER_ORDER = [
    "shared",
    "work_stealing",
    "lock_free",
]

DISPLAY_NAMES = {
    "shared": "Shared queue",
    "work_stealing": "Work stealing",
    "lock_free": "Lock-free prototype",
}


def percentile(sorted_values, fraction):
    if not sorted_values:
        raise ValueError("Cannot calculate a percentile of no values")

    if len(sorted_values) == 1:
        return sorted_values[0]

    index = (len(sorted_values) - 1) * fraction
    lower = math.floor(index)
    upper = math.ceil(index)

    if lower == upper:
        return sorted_values[lower]

    weight = index - lower

    return (
        sorted_values[lower] * (1.0 - weight)
        + sorted_values[upper] * weight
    )


# (scheduler, workers, iterations) -> [time_ms, ...]
samples = defaultdict(list)
task_counts = set()

with open(INPUT_FILE, newline="") as file:
    for row in csv.DictReader(file):
        key = (
            row["scheduler"],
            int(row["thread_count"]),
            int(row["iterations_per_task"]),
        )

        samples[key].append(
            float(row["time_ns"]) / 1000000.0
        )

        task_counts.add(int(row["task_count"]))

if not samples:
    raise RuntimeError(f"No data found in {INPUT_FILE}")

if len(task_counts) != 1:
    raise RuntimeError(
        "This plot expects one fixed task count in the CSV."
    )

task_count = task_counts.pop()

schedulers = [
    scheduler
    for scheduler in SCHEDULER_ORDER
    if any(key[0] == scheduler for key in samples)
]

worker_counts = sorted({
    key[1]
    for key in samples
})

iteration_counts = sorted({
    key[2]
    for key in samples
})


# Key -> (p10_ms, median_ms, p90_ms)
stats_by_config = {}

for key, values in samples.items():
    values.sort()

    stats_by_config[key] = (
        percentile(values, 0.10),
        statistics.median(values),
        percentile(values, 0.90),
    )


with open(OUTPUT_SUMMARY, "w", newline="") as file:
    writer = csv.writer(file)

    writer.writerow([
        "scheduler",
        "worker_count",
        "iterations_per_task",
        "task_count",
        "sample_count",
        "p10_ms",
        "median_ms",
        "mean_ms",
        "p90_ms",
    ])

    for key in sorted(samples):
        scheduler, workers, iterations = key
        values = sorted(samples[key])

        writer.writerow([
            scheduler,
            workers,
            iterations,
            task_count,
            len(values),
            f"{percentile(values, 0.10):.6f}",
            f"{statistics.median(values):.6f}",
            f"{statistics.fmean(values):.6f}",
            f"{percentile(values, 0.90):.6f}",
        ])


all_medians = [
    median
    for _, median, _ in stats_by_config.values()
]

color_min = min(all_medians)
color_max = max(all_medians)

fig, axes = plt.subplots(
    nrows=1,
    ncols=len(schedulers),
    figsize=(18, 7),
    sharey=True,
    constrained_layout=True,
)

if len(schedulers) == 1:
    axes = [axes]

image = None

for axis, scheduler in zip(axes, schedulers):
    median_matrix = []
    p10_matrix = []
    p90_matrix = []

    for workers in worker_counts:
        median_row = []
        p10_row = []
        p90_row = []

        for iterations in iteration_counts:
            p10, median_value, p90 = stats_by_config[
                (scheduler, workers, iterations)
            ]

            p10_row.append(p10)
            median_row.append(median_value)
            p90_row.append(p90)

        p10_matrix.append(p10_row)
        median_matrix.append(median_row)
        p90_matrix.append(p90_row)

    image = axis.imshow(
        median_matrix,
        origin="lower",
        aspect="auto",
        cmap="viridis",
        norm=LogNorm(vmin=color_min, vmax=color_max),
    )

    axis.set_title(DISPLAY_NAMES.get(scheduler, scheduler))
    axis.set_xlabel("CPU iterations per task")

    axis.set_xticks(range(len(iteration_counts)))
    axis.set_xticklabels([
        f"{count:,}"
        for count in iteration_counts
    ])

    axis.set_yticks(range(len(worker_counts)))
    axis.set_yticklabels(worker_counts)

    for row, workers in enumerate(worker_counts):
        for column, iterations in enumerate(iteration_counts):
            median_value = median_matrix[row][column]
            p10 = p10_matrix[row][column]
            p90 = p90_matrix[row][column]

            text_color = (
                "black"
                if median_value > (color_min + color_max) / 2
                else "white"
            )

            axis.text(
                column,
                row,
                f"{median_value:.2f}\n"
                f"{p10:.2f}–{p90:.2f}",
                ha="center",
                va="center",
                fontsize=8,
                fontweight="bold",
                color="white",
            )

axes[0].set_ylabel("Configured worker count")

colorbar = fig.colorbar(
    image,
    ax=axes,
    shrink=0.82,
    pad=0.02,
)

colorbar.set_label(
    "Median completion time in milliseconds (logarithmic scale)"
)

fig.suptitle(
    "CPU task-granularity benchmark\n"
    f"{task_count:,} independent tasks; each cell is median, then p10–p90",
    fontsize=16,
)

fig.savefig(OUTPUT_IMAGE, dpi=180)

print(f"Wrote plot: {OUTPUT_IMAGE}")
print(f"Wrote summary: {OUTPUT_SUMMARY}")

plt.show()