import csv
import math
import statistics
from collections import defaultdict

import matplotlib.pyplot as plt


INPUT_FILE = "multi_producer_results.csv"
OUTPUT_IMAGE = "multi_producer_benchmark.png"
OUTPUT_SUMMARY = "multi_producer_summary.csv"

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


# (scheduler, producer_count, tasks_per_producer) -> [throughput, ...]
samples = defaultdict(list)
worker_counts = set()

with open(INPUT_FILE, newline="") as file:
    for row in csv.DictReader(file):
        key = (
            row["scheduler"],
            int(row["producer_count"]),
            int(row["tasks_per_producer"]),
        )

        samples[key].append(
            float(row["throughput_tasks_per_sec"])
        )

        worker_counts.add(int(row["worker_count"]))

if not samples:
    raise RuntimeError(f"No data found in {INPUT_FILE}")

if len(worker_counts) != 1:
    raise RuntimeError(
        "This plot expects one fixed worker count in the CSV."
    )

worker_count = worker_counts.pop()

schedulers = [
    scheduler
    for scheduler in SCHEDULER_ORDER
    if any(key[0] == scheduler for key in samples)
]

producer_counts = sorted({
    key[1]
    for key in samples
})

tasks_per_producer_values = sorted({
    key[2]
    for key in samples
})


# Key -> (p10, median, p90), all in millions of tasks/sec.
stats_by_config = {}

for key, values in samples.items():
    values.sort()

    stats_by_config[key] = (
        percentile(values, 0.10) / 1000000.0,
        statistics.median(values) / 1000000.0,
        percentile(values, 0.90) / 1000000.0,
    )


with open(OUTPUT_SUMMARY, "w", newline="") as file:
    writer = csv.writer(file)

    writer.writerow([
        "scheduler",
        "producer_count",
        "worker_count",
        "tasks_per_producer",
        "sample_count",
        "p10_million_tasks_per_sec",
        "median_million_tasks_per_sec",
        "mean_million_tasks_per_sec",
        "p90_million_tasks_per_sec",
    ])

    for key in sorted(samples):
        scheduler, producers, tasks_per_producer = key
        values = sorted(samples[key])

        writer.writerow([
            scheduler,
            producers,
            worker_count,
            tasks_per_producer,
            len(values),
            f"{percentile(values, 0.10) / 1000000.0:.3f}",
            f"{statistics.median(values) / 1000000.0:.3f}",
            f"{statistics.fmean(values) / 1000000.0:.3f}",
            f"{percentile(values, 0.90) / 1000000.0:.3f}",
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

    for producers in producer_counts:
        median_row = []
        p10_row = []
        p90_row = []

        for tasks_per_producer in tasks_per_producer_values:
            p10, median_value, p90 = stats_by_config[
                (scheduler, producers, tasks_per_producer)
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
    axis.set_xlabel("Tasks per producer")

    axis.set_xticks(range(len(tasks_per_producer_values)))
    axis.set_xticklabels([
        f"{count:,}"
        for count in tasks_per_producer_values
    ])

    axis.set_yticks(range(len(producer_counts)))
    axis.set_yticklabels(producer_counts)

    for row, producers in enumerate(producer_counts):
        for column, tasks_per_producer in enumerate(
            tasks_per_producer_values
        ):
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
                f"{median_value:.1f}\n"
                f"{p10:.1f}–{p90:.1f}",
                ha="center",
                va="center",
                fontsize=9,
                fontweight="bold",
                color=text_color,
            )

axes[0].set_ylabel("Concurrent producer threads")

colorbar = fig.colorbar(
    image,
    ax=axes,
    shrink=0.82,
    pad=0.02,
)

colorbar.set_label(
    "Median throughput (million tasks / second)"
)

fig.suptitle(
    "Multi-producer submission throughput benchmark\n"
    f"{worker_count} pool workers; each cell is median, then p10–p90",
    fontsize=16,
)

fig.savefig(OUTPUT_IMAGE, dpi=180)

print(f"Wrote plot: {OUTPUT_IMAGE}")
print(f"Wrote summary: {OUTPUT_SUMMARY}")

plt.show()