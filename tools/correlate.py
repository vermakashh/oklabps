#!/usr/bin/env python3
# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
"""Report how well each metric agrees with SSIMULACRA2 and butteraugli.

Consumes the CSV written by tools/compare.py and answers two questions.

1. Agreement. Does the metric rank encodings the same way the reference does?
   Reported as Spearman rho on ranks, because a texture metric only has to
   order encodings correctly, not reproduce the reference's scale. Pearson r is
   printed alongside for reference.

   Two poolings are shown and they say different things:

     * per image, which ranks the block sizes and modes within one image and
       then averages the rhos. This is the number that matters, because it is
       the question an encoder actually asks: for this texture, which setting
       is best?
     * pooled, which ranks every row in one list. It is easier to score well on,
       because most of the variance is just which image is harder to compress,
       and a metric can pick that up without being able to rank settings at all.

   ok_score_db_rgb is the same Oklab score with alpha excluded. It is here
   because neither reference metric scores alpha, so on an image with coverage
   the plain ok_score_db is being asked to agree about something the reference
   cannot see. Comparing the two columns separates a real disagreement about
   color from the bookkeeping difference over alpha.

2. The -perceptual A/B. For every image and block size, does the metric agree
   with the reference about whether -perceptual improved the image? PSNR is
   expected to disagree, because -perceptual trades measured error for visible
   quality. That disagreement is the thing perceptual reporting is about.

Normal map rows are excluded from both, since the reference metrics model a
human looking at a displayed color image and a normal map is never displayed.
They are summarised separately at the end on their own terms.

No third party modules are used, so this runs anywhere python3 does.
"""

import argparse
import csv
import math
import sys
from collections import defaultdict

# Candidate metrics, and whether a higher value means a better image.
METRICS = [
    ("astcenc_psnr", True),
    ("astcenc_ssim", True),
    ("ok_score_db", True),
    ("ok_score_db_rgb", True),
    ("ok_norm1", False),
    ("ok_norm4", False),
]

# Reference metrics to agree with, and their direction.
REFERENCES = [
    ("s2_mean", True),
    ("ba_3norm_mean", False),
    ("ba_max_mean", False),
]

REFERENCE_LABEL = {
    "s2_mean": "SSIMULACRA2",
    "ba_3norm_mean": "butteraugli 3-norm",
    "ba_max_mean": "butteraugli max",
}


def finite(value):
    """Parse a CSV cell as a float, mapping anything unusable to None."""
    try:
        parsed = float(value)
    except (TypeError, ValueError):
        return None

    return parsed if math.isfinite(parsed) else None


def pearson(xs, ys):
    """Return the Pearson correlation coefficient of two equal length lists."""
    n = len(xs)
    if n < 2:
        return float("nan")

    mean_x = sum(xs) / n
    mean_y = sum(ys) / n
    cov = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys))
    var_x = sum((x - mean_x) ** 2 for x in xs)
    var_y = sum((y - mean_y) ** 2 for y in ys)
    if (var_x <= 0.0) or (var_y <= 0.0):
        return float("nan")

    return cov / math.sqrt(var_x * var_y)


def rank(values):
    """Return fractional ranks, averaging ties."""
    order = sorted(range(len(values)), key=lambda i: values[i])
    ranks = [0.0] * len(values)

    i = 0
    while i < len(order):
        j = i
        while (j + 1 < len(order)) and (values[order[j + 1]] == values[order[i]]):
            j += 1

        shared = (i + j) / 2.0 + 1.0
        for k in range(i, j + 1):
            ranks[order[k]] = shared

        i = j + 1

    return ranks


def spearman(xs, ys):
    """Return the Spearman rank correlation of two equal length lists."""
    if len(xs) < 2:
        return float("nan")

    return pearson(rank(xs), rank(ys))


def paired(rows, metric, reference):
    """Return the rows where both columns are usable, as two aligned lists."""
    xs = []
    ys = []
    for row in rows:
        x = finite(row.get(metric))
        y = finite(row.get(reference))
        if (x is not None) and (y is not None):
            xs.append(x)
            ys.append(y)

    return xs, ys


def oriented(value, metric_higher_better, reference_higher_better):
    """Flip a correlation so that +1 always means full agreement."""
    if math.isnan(value):
        return value

    return value if (metric_higher_better == reference_higher_better) else -value


def correlation_table(rows, reference, ref_higher):
    """Print the agreement table for one reference metric."""
    label = REFERENCE_LABEL[reference]
    print("Agreement with {}".format(label))
    print("=" * (len("Agreement with ") + len(label)))
    print()
    print("    {:<16} {:>10} {:>10} {:>12} {:>8}".format(
        "metric", "rho (img)", "rho (pool)", "pearson (pool)", "n"))
    print("    " + "-" * 60)

    by_image = defaultdict(list)
    for row in rows:
        by_image[(row["set"], row["image"])].append(row)

    for metric, higher in METRICS:
        xs, ys = paired(rows, metric, reference)
        if len(xs) < 2:
            print("    {:<16} {:>10} {:>10} {:>12} {:>8}".format(metric, "-", "-", "-", len(xs)))
            continue

        pooled_rho = oriented(spearman(xs, ys), higher, ref_higher)
        pooled_r = oriented(pearson(xs, ys), higher, ref_higher)

        per_image = []
        for image_rows in by_image.values():
            ixs, iys = paired(image_rows, metric, reference)
            rho = spearman(ixs, iys)
            if not math.isnan(rho):
                per_image.append(oriented(rho, higher, ref_higher))

        image_rho = sum(per_image) / len(per_image) if per_image else float("nan")

        print("    {:<16} {:>10.4f} {:>10.4f} {:>12.4f} {:>8}".format(
            metric, image_rho, pooled_rho, pooled_r, len(xs)))

    print()


def perceptual_table(rows):
    """Print the -perceptual A/B agreement table."""
    print("The -perceptual A/B")
    print("===================")
    print()
    print("    For each image and block size, did the metric say -perceptual")
    print("    improved the image, and did it agree with the reference?")
    print()

    pairs = defaultdict(dict)
    for row in rows:
        key = (row["set"], row["image"], row["block"])
        pairs[key][row["perceptual"]] = row

    complete = [p for p in pairs.values() if ("0" in p) and ("1" in p)]
    if not complete:
        print("    No matched -perceptual pairs in this CSV.")
        print()
        return

    columns = METRICS + REFERENCES
    verdicts = defaultdict(list)

    for pair in complete:
        for name, higher in columns:
            off = finite(pair["0"].get(name))
            on = finite(pair["1"].get(name))
            if (off is None) or (on is None) or (off == on):
                verdicts[name].append(None)
                continue

            better = (on > off) if higher else (on < off)
            verdicts[name].append(better)

    print("    {:<18} {:>12} {:>24} {:>22}".format(
        "metric", "says better", "agrees with S2", "agrees with butteraugli"))
    print("    " + "-" * 80)

    for name, _ in columns:
        calls = verdicts[name]
        usable = [v for v in calls if v is not None]
        better = sum(1 for v in usable if v)

        agree_s2 = compare_verdicts(calls, verdicts["s2_mean"])
        agree_ba = compare_verdicts(calls, verdicts["ba_3norm_mean"])

        label = name + (" (ref)" if name in dict(REFERENCES) else "")
        print("    {:<18} {:>12} {:>24} {:>22}".format(
            label,
            "{}/{}".format(better, len(usable)),
            agree_s2,
            agree_ba))

    print()
    print("    {} matched pairs.".format(len(complete)))
    print()


def compare_verdicts(calls, reference_calls):
    """Return an 'agree/total' string for two aligned verdict lists."""
    total = 0
    agree = 0
    for call, ref in zip(calls, reference_calls):
        if (call is None) or (ref is None):
            continue

        total += 1
        agree += int(call == ref)

    if total == 0:
        return "-"

    return "{}/{} ({:.0f}%)".format(agree, total, 100.0 * agree / total)


def normal_map_summary(rows):
    """Report the normal map rows on their own terms."""
    if not rows:
        return

    print("Normal maps")
    print("===========")
    print()
    print("    Excluded from the agreement above: SSIMULACRA2 and butteraugli")
    print("    model a human looking at a displayed color image, and a normal")
    print("    map is never displayed. Angular error is the number that means")
    print("    something here, and it is checked against astcenc instead.")
    print()
    print("    {:<20} {:>8} {:>14} {:>14} {:>10}".format(
        "image", "block", "astcenc ang", "pscore ang", "delta"))
    print("    " + "-" * 70)

    worst = 0.0
    for row in sorted(rows, key=lambda r: (r["image"], r["block"])):
        astc = finite(row.get("astcenc_angular_mean"))
        ours = finite(row.get("ok_angular_mean"))
        if (astc is None) or (ours is None):
            continue

        delta = abs(astc - ours)
        worst = max(worst, delta)
        print("    {:<20} {:>8} {:>14.4f} {:>14.4f} {:>10.6f}".format(
            row["image"], row["block"], astc, ours, delta))

    print()
    print("    Worst disagreement with astcenc: {:.6f} degrees.".format(worst))
    print()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("csv", nargs="?", default="./results/compare.csv",
                        help="CSV written by tools/compare.py")
    parser.add_argument("--per-set", action="store_true",
                        help="also break the agreement down by image set")
    args = parser.parse_args()

    with open(args.csv, newline="") as handle:
        rows = list(csv.DictReader(handle))

    if not rows:
        sys.exit("ERROR: no rows in " + args.csv)

    comparable = [r for r in rows if r.get("comparable") == "1"]
    normals = [r for r in rows if r.get("normal_map") == "1"]

    print()
    print("{} rows, {} comparable, {} normal map".format(
        len(rows), len(comparable), len(normals)))
    print()
    print("rho (img) ranks settings within one image, then averages: the")
    print("question an encoder asks. rho (pool) ranks every row together and")
    print("is dominated by which image is hard, not by which setting is best.")
    print()

    for reference, higher in REFERENCES:
        correlation_table(comparable, reference, higher)

    if args.per_set:
        by_set = defaultdict(list)
        for row in comparable:
            by_set[row["set"]].append(row)

        for set_name in sorted(by_set):
            print("### {} ({} rows)".format(set_name, len(by_set[set_name])))
            print()
            for reference, higher in REFERENCES:
                correlation_table(by_set[set_name], reference, higher)

    perceptual_table(comparable)
    normal_map_summary(normals)

    return 0


if __name__ == "__main__":
    sys.exit(main())
