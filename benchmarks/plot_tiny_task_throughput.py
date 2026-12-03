import csv
import math
import statistics
from collections import defaultdict

import matplotlib.pyplot as plt


INPUT_FILE = "tiny_task_throughput_results.csv"
OUTPUT_IMAGE = "tiny_task_throughput_heatmap.png"
OUTPUT_SUMMARY = "tiny_task_throughput_summary.csv"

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


# (scheduler, worker_count, task_count) -> [throughput, ...]
samples = defaultdict(list)

with open(INPUT_FILE, newline="") as file:
    for row in csv.DictReader(file):
        key = (
            row["scheduler"],
            int(row["thread_count"]),
            int(row["task_count"]),
        )

        samples[key].append(
            float(row["throughput_tasks_per_sec"])
        )

if not samples:
    raise RuntimeError(f"No data found in {INPUT_FILE}")


schedulers = [
    scheduler
    for scheduler in SCHEDULER_ORDER
    if any(key[0] == scheduler for key in samples)
]

worker_counts = sorted({
    key[1]
    for key in samples
})

task_counts = sorted({
    key[2]
    for key in samples
})


# (scheduler, workers, tasks) ->
#     (p10_millions, median_millions, p90_millions)
statistics_by_config = {}

for key, values in samples.items():
    values.sort()

    statistics_by_config[key] = (
        percentile(values, 0.10) / 1000000.0,
        statistics.median(values) / 1000000.0,
        percentile(values, 0.90) / 1000000.0,
    )


# Write a reusable numeric summary.
with open(OUTPUT_SUMMARY, "w", newline="") as file:
    writer = csv.writer(file)

    writer.writerow([
        "scheduler",
        "worker_count",
        "task_count",
        "sample_count",
        "p10_million_tasks_per_sec",
        "median_million_tasks_per_sec",
        "mean_million_tasks_per_sec",
        "p90_million_tasks_per_sec",
    ])

    for key in sorted(samples):
        scheduler, workers, tasks = key
        values = sorted(samples[key])

        writer.writerow([
            scheduler,
            workers,
            tasks,
            len(values),
            f"{percentile(values, 0.10) / 1000000.0:.3f}",
            f"{statistics.median(values) / 1000000.0:.3f}",
            f"{statistics.fmean(values) / 1000000.0:.3f}",
            f"{percentile(values, 0.90) / 1000000.0:.3f}",
        ])


# Use one shared color scale, so colors are comparable across schedulers.
all_medians = [
    values[1]
    for values in statistics_by_config.values()
]

color_min = min(all_medians)
color_max = max(all_medians)

fig, axes = plt.subplots(
    nrows=1,
    ncols=len(schedulers),
    figsize=(18, 8),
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

        for tasks in task_counts:
            p10, median_value, p90 = statistics_by_config[
                (scheduler, workers, tasks)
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
        vmin=color_min,
        vmax=color_max,
    )

    axis.set_title(DISPLAY_NAMES.get(scheduler, scheduler))
    axis.set_xlabel("Submitted task count")

    axis.set_xticks(range(len(task_counts)))
    axis.set_xticklabels([
        f"{count:,}"
        for count in task_counts
    ])

    axis.set_yticks(range(len(worker_counts)))
    axis.set_yticklabels(worker_counts)

    # Every cell has:
    #
    # median
    # p10–p90
    #
    # in millions of tasks per second.
    for row_index, workers in enumerate(worker_counts):
        for column_index, tasks in enumerate(task_counts):
            median_value = median_matrix[row_index][column_index]
            p10 = p10_matrix[row_index][column_index]
            p90 = p90_matrix[row_index][column_index]

            text_color = (
                "black"
                if median_value > (color_min + color_max) / 2
                else "white"
            )

            axis.text(
                column_index,
                row_index,
                f"{median_value:.1f}\n"
                f"{p10:.1f}–{p90:.1f}",
                ha="center",
                va="center",
                color=text_color,
                fontsize=8,
                fontweight="bold",
            )

axes[0].set_ylabel("Configured worker count")

colorbar = fig.colorbar(
    image,
    ax=axes,
    shrink=0.80,
    pad=0.02,
)

colorbar.set_label(
    "Median throughput (million tasks / second)"
)

fig.suptitle(
    "Tiny-task throughput benchmark\n"
    "Each cell: median throughput, then p10–p90 range",
    fontsize=16,
)

fig.savefig(OUTPUT_IMAGE, dpi=180)

print(f"Wrote heatmap: {OUTPUT_IMAGE}")
print(f"Wrote summary: {OUTPUT_SUMMARY}")

plt.show()