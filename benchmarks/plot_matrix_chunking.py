import csv
import math
import statistics
from collections import defaultdict

import matplotlib.pyplot as plt
from matplotlib.colors import LogNorm


INPUT_FILE = "results.csv"
OUTPUT_IMAGE = "matrix_chunking_benchmark.png"
OUTPUT_SUMMARY = "matrix_chunking_summary.csv"

SCHEDULER_ORDER = [
    "shared",
    "work_stealing",
    "lock_free",
]

DISPLAY_NAMES = {
    "shared": "Shared queue",
    "work_stealing": "Work stealing",
    "lock_free": "Hybrid lock-free prototype",
}


def percentile(sorted_values, fraction):
    """Return a linearly interpolated percentile from sorted values."""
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


# (scheduler, worker_count, chunk_size) -> [time_ms, ...]
samples = defaultdict(list)

with open(INPUT_FILE, newline="") as file:
    for row in csv.DictReader(file):
        key = (
            row["scheduler"],
            int(row["thread_count"]),
            int(row["chunk_size"]),
        )

        samples[key].append(
            float(row["time_us"]) / 1000.0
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

chunk_sizes = sorted({
    key[2]
    for key in samples
})


# (scheduler, workers, chunk_size) -> (p10_ms, median_ms, p90_ms)
stats_by_config = {}

for key, values in samples.items():
    values.sort()

    stats_by_config[key] = (
        percentile(values, 0.10),
        statistics.median(values),
        percentile(values, 0.90),
    )


# Save the numeric summary separately for README/report use.
with open(OUTPUT_SUMMARY, "w", newline="") as file:
    writer = csv.writer(file)

    writer.writerow([
        "scheduler",
        "worker_count",
        "chunk_size",
        "sample_count",
        "p10_ms",
        "median_ms",
        "mean_ms",
        "p90_ms",
        "stdev_ms",
    ])

    for key in sorted(samples):
        scheduler, workers, chunk_size = key
        values = sorted(samples[key])

        writer.writerow([
            scheduler,
            workers,
            chunk_size,
            len(values),
            f"{percentile(values, 0.10):.6f}",
            f"{statistics.median(values):.6f}",
            f"{statistics.fmean(values):.6f}",
            f"{percentile(values, 0.90):.6f}",
            f"{statistics.stdev(values):.6f}"
            if len(values) > 1 else "0.000000",
        ])


all_medians = [
    median_value
    for _, median_value, _ in stats_by_config.values()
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

        for chunk_size in chunk_sizes:
            p10, median_value, p90 = stats_by_config[
                (scheduler, workers, chunk_size)
            ]

            p10_row.append(p10)
            median_row.append(median_value)
            p90_row.append(p90)

        p10_matrix.append(p10_row)
        median_matrix.append(median_row)
        p90_matrix.append(p90_row)

    # Lower time is better. viridis normally maps low to dark colors;
    # viridis_r reverses this, making low times bright and high times dark.
    image = axis.imshow(
        median_matrix,
        origin="lower",
        aspect="auto",
        cmap="viridis_r",
        norm=LogNorm(vmin=color_min, vmax=color_max),
    )

    axis.set_title(DISPLAY_NAMES.get(scheduler, scheduler))
    axis.set_xlabel("Chunk size")

    axis.set_xticks(range(len(chunk_sizes)))
    axis.set_xticklabels([
        f"2^{int(math.log2(size))}"
        if size > 0 and size & (size - 1) == 0
        else f"{size:,}"
        for size in chunk_sizes
    ])

    axis.set_yticks(range(len(worker_counts)))
    axis.set_yticklabels(worker_counts)

    # Cell labels:
    #
    # median
    # p10–p90
    #
    # Values are milliseconds.
    for row, workers in enumerate(worker_counts):
        for column, chunk_size in enumerate(chunk_sizes):
            median_value = median_matrix[row][column]
            p10 = p10_matrix[row][column]
            p90 = p90_matrix[row][column]

            # Use white on dark/high-time cells, black on bright/low-time cells.
            midpoint = math.sqrt(color_min * color_max)
            text_color = (
                "black"
                if median_value <= midpoint
                else "white"
            )

            axis.text(
                column,
                row,
                f"{median_value:.1f}\n"
                f"{p10:.1f}–{p90:.1f}",
                ha="center",
                va="center",
                fontsize=8,
                fontweight="bold",
                color=text_color,
            )

axes[0].set_ylabel("Configured worker count")

colorbar = fig.colorbar(
    image,
    ax=axes,
    shrink=0.82,
    pad=0.02,
)

colorbar.set_label(
    "Median completion time (milliseconds, logarithmic scale)"
)

fig.suptitle(
    "Matrix chunking benchmark\n"
    "16,384 x 16,384 uint16_t matrix; "
    "each cell: median ms, then p10–p90",
    fontsize=16,
)

fig.savefig(OUTPUT_IMAGE, dpi=180)

print(f"Wrote plot: {OUTPUT_IMAGE}")
print(f"Wrote summary: {OUTPUT_SUMMARY}")

plt.show()