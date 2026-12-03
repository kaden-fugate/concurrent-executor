import csv
import math
import random
import statistics
from collections import defaultdict

import matplotlib.pyplot as plt


INPUT_FILE = "recursive_work_stealing_results.csv"
OUTPUT_IMAGE = "recursive_work_stealing_benchmark.png"
OUTPUT_SUMMARY = "recursive_work_stealing_summary.csv"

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


# scheduler -> [time_ms, ...]
samples = defaultdict(list)
checksums = set()
configurations = set()

with open(INPUT_FILE, newline="") as file:
    for row in csv.DictReader(file):
        scheduler = row["scheduler"]
        time_ms = float(row["time_ns"]) / 1_000_000.0

        samples[scheduler].append(time_ms)
        checksums.add(row["checksum"])

        configurations.add((
            row["worker_count"],
            row["branch_factor"],
            row["tree_depth"],
            row["task_count"],
        ))

if not samples:
    raise RuntimeError(f"No samples found in {INPUT_FILE}")

if len(checksums) != 1:
    raise RuntimeError(
        "Benchmark data contains inconsistent checksums; "
        "do not compare these timing results."
    )

if len(configurations) != 1:
    raise RuntimeError(
        "This plotting script expects one benchmark configuration per CSV."
    )

worker_count, branch_factor, tree_depth, task_count = configurations.pop()

present_schedulers = [
    scheduler
    for scheduler in SCHEDULER_ORDER
    if scheduler in samples
]

if not present_schedulers:
    raise RuntimeError("No recognized scheduler names found in CSV")


# Sort timings once so percentile and CDF operations are easy.
for timings in samples.values():
    timings.sort()


# Write a durable summary suitable for a README or benchmark report.
with open(OUTPUT_SUMMARY, "w", newline="") as file:
    writer = csv.writer(file)

    writer.writerow([
        "scheduler",
        "sample_count",
        "min_ms",
        "p10_ms",
        "median_ms",
        "mean_ms",
        "p90_ms",
        "max_ms",
        "stdev_ms",
    ])

    for scheduler in present_schedulers:
        timings = samples[scheduler]

        writer.writerow([
            scheduler,
            len(timings),
            f"{min(timings):.6f}",
            f"{percentile(timings, 0.10):.6f}",
            f"{statistics.median(timings):.6f}",
            f"{statistics.fmean(timings):.6f}",
            f"{percentile(timings, 0.90):.6f}",
            f"{max(timings):.6f}",
            f"{statistics.stdev(timings):.6f}"
            if len(timings) > 1 else "0.000000",
        ])


fig, (box_axis, cdf_axis) = plt.subplots(
    nrows=2,
    ncols=1,
    figsize=(10, 10),
    constrained_layout=True,
)

labels = [
    DISPLAY_NAMES.get(scheduler, scheduler)
    for scheduler in present_schedulers
]

groups = [
    samples[scheduler]
    for scheduler in present_schedulers
]

box = box_axis.boxplot(
    groups,
    tick_labels=labels,
    showmeans=True,
    meanline=False,
    patch_artist=True,
)

colors = ["#4C78A8", "#F58518", "#54A24B"]

for patch, color in zip(box["boxes"], colors):
    patch.set_facecolor(color)
    patch.set_alpha(0.45)

# Show every run with deterministic horizontal jitter.
rng = random.Random(0)

for position, (scheduler, color) in enumerate(
    zip(present_schedulers, colors),
    start=1,
):
    timings = samples[scheduler]

    x_positions = [
        position + rng.uniform(-0.10, 0.10)
        for _ in timings
    ]

    box_axis.scatter(
        x_positions,
        timings,
        color=color,
        alpha=0.45,
        s=18,
        zorder=3,
    )

box_axis.set_title(
    "Recursive fan-out scheduler benchmark\n"
    f"{worker_count} workers, branching factor {branch_factor}, "
    f"depth {tree_depth}, {task_count} tasks"
)
box_axis.set_ylabel("Completion time (ms)")
box_axis.grid(axis="y", linestyle="--", alpha=0.35)

# Uncomment if timings differ by an order of magnitude or more.
# box_axis.set_yscale("log")


for scheduler, color in zip(present_schedulers, colors):
    timings = samples[scheduler]
    sample_count = len(timings)

    cumulative_probability = [
        (index + 1) / sample_count
        for index in range(sample_count)
    ]

    median_ms = statistics.median(timings)

    cdf_axis.step(
        timings,
        cumulative_probability,
        where="post",
        color=color,
        linewidth=2,
        label=(
            f"{DISPLAY_NAMES.get(scheduler, scheduler)} "
            f"(median {median_ms:.3f} ms)"
        ),
    )

cdf_axis.set_title("Completion-time cumulative distribution")
cdf_axis.set_xlabel("Completion time (ms)")
cdf_axis.set_ylabel("Fraction of runs completed")
cdf_axis.set_ylim(0.0, 1.02)
cdf_axis.grid(True, linestyle="--", alpha=0.35)
cdf_axis.legend()

fig.savefig(OUTPUT_IMAGE, dpi=180)

print(f"Wrote image: {OUTPUT_IMAGE}")
print(f"Wrote summary: {OUTPUT_SUMMARY}")
print()

for scheduler in present_schedulers:
    timings = samples[scheduler]

    print(
        f"{DISPLAY_NAMES.get(scheduler, scheduler)}: "
        f"median={statistics.median(timings):.3f} ms, "
        f"p10={percentile(timings, 0.10):.3f} ms, "
        f"p90={percentile(timings, 0.90):.3f} ms"
    )

plt.show()