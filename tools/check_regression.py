#!/usr/bin/env python3
# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
"""Fail when the Oklab metric's output has moved against a committed baseline.

tools/compare.py measures; this decides whether the measurements are allowed.
It takes two of its CSVs, matches their rows, and exits nonzero if anything the
scorer produced has changed. That turns results/compare_*.csv from a record of
what the metric did into a statement of what it is required to keep doing.

astcenc does the same thing with PSNR in Source/ImageTest, and for the same
reason: the scoring pipeline is a few thousand lines of float arithmetic with no
ground truth to be right against, so the only practical question a refactor can
be asked is whether it still produces what it produced before.

The columns are not all the same kind of thing, and are treated differently:

  * Exact columns are what the scorer reports about an image rather than
    measures from it - the decoded dimensions, the resolved component count and
    opacity, the exposure range the sweep settled on, how many slice pairs the
    bridge wrote. These are integers. Nothing rounds them, so any change at all
    is a change in behaviour and they are required to match exactly.

  * Gated columns are the measurements themselves, and they carry per column
    tolerances because they are not on one scale: a dB score, an error magnitude
    three orders of magnitude smaller, and an angle in degrees.

  * Context columns come from astcenc and the libjxl reference binaries, and are
    deliberately not gated. If they have moved then the round trips are not the
    same images, the Oklab scores beside them are entitled to differ, and the
    baseline is stale rather than the metric broken. That is reported first and
    separately, because it is the one finding that explains away every other
    failure in the run.

Exit codes are 0 for a pass, 1 for a regression, and 2 for a usage or IO error.

No third party modules are used, so this runs anywhere python3 does.
"""

import argparse
import csv
import math
import sys

KEY_COLUMNS = ["set", "image", "profile", "block", "quality", "perceptual"]

EXACT_COLUMNS = [
    "normal_map",
    "comparable",
    "width",
    "height",
    "depth",
    "components",
    "opaque",
    "fstop_lo",
    "fstop_hi",
    "bridge_pairs",
]

GATED_COLUMNS = {
    "ok_score_db": (0.01, 0.0),
    "ok_score_db_rgb": (0.01, 0.0),
    "ok_norm1": (1e-7, 2e-3),
    "ok_norm4": (1e-7, 2e-3),
    "ok_angular_mean": (1e-3, 0.0),
    "ok_angular_masked1": (1e-3, 0.0),
}

CONTEXT_COLUMNS = [
    "astcenc_psnr",
    "astcenc_rmse",
    "astcenc_ssim",
    "astcenc_mpsnr",
    "astcenc_angular_mean",
    "astcenc_angular_worst",
    "s2_mean",
    "s2_worst",
    "ba_max_mean",
    "ba_max_worst",
    "ba_3norm_mean",
]

CONTEXT_TOLERANCE = (1e-6, 1e-4)


def fail(message):
    """Report a usage or IO problem and exit.

    Kept distinct from a regression so a caller can tell the two apart. argparse
    already exits 2 for a malformed command line, and a CSV that cannot be read
    is the same class of problem, not a metric that moved.
    """
    print("ERROR: " + message, file=sys.stderr)
    sys.exit(2)


def row_key(row):
    """Return the identifying tuple for one CSV row."""
    return tuple(row.get(column, "") for column in KEY_COLUMNS)


def format_key(key):
    """Render a row key as a short human readable label.

    The profile and quality preset are left out: both are fixed for a whole run,
    so printing them on every line would cost width without telling one row from
    another.
    """
    fields = dict(zip(KEY_COLUMNS, key))
    mode = "perceptual" if fields["perceptual"] == "1" else "rmse"
    return "{}/{} {} {}".format(fields["set"], fields["image"], fields["block"], mode)


def as_float(text):
    """Parse a CSV cell as a float, or return None if it is not numeric."""
    try:
        return float(text)
    except (TypeError, ValueError):
        return None


def values_differ(old_text, new_text, abs_tol, rel_tol):
    """Return the signed delta if two cells differ, or None if they match.

    Cells that are not numeric are compared as text, which is what lets the
    exact columns share this code path. Two NaNs count as equal: the CSV uses
    NaN for a metric that does not apply to a row, such as mPSNR on an LDR
    image, and "still does not apply" is not a regression.
    """
    old = as_float(old_text)
    new = as_float(new_text)

    if (old is None) or (new is None):
        return None if (old_text == new_text) else 0.0

    old_nan = math.isnan(old)
    new_nan = math.isnan(new)
    if old_nan or new_nan:
        return None if (old_nan and new_nan) else 0.0

    delta = new - old
    if abs(delta) <= abs_tol:
        return None

    if rel_tol > 0.0:
        scale = max(abs(old), abs(new))
        if abs(delta) <= rel_tol * scale:
            return None

    return delta


class Finding:
    """One column of one row that failed its comparison."""

    def __init__(self, key, column, old_text, new_text, delta):
        self.key = key
        self.column = column
        self.old = old_text
        self.new = new_text
        self.delta = delta

    def magnitude(self):
        """Return a sort key that puts the most interesting finding first.

        Columns with a scale sort by the size of the move. Text columns have no
        scale, so they sort last within their own column group, but they are
        never hidden: an exact column changing at all is categorical.
        """
        return abs(self.delta) if self.delta else 0.0

    def describe(self):
        """Render the finding as one report line."""
        label = format_key(self.key)
        if self.delta:
            return "{:<46} {:>14} -> {:<14} ({:+g})".format(
                label, self.old, self.new, self.delta
            )

        return "{:<46} {:>14} -> {:<14}".format(label, self.old, self.new)


def compare_column(pairs, column, abs_tol, rel_tol):
    """Return the findings for one column across every matched row pair."""
    findings = []
    for key, old_row, new_row in pairs:
        if (column not in old_row) or (column not in new_row):
            continue

        delta = values_differ(old_row[column], new_row[column], abs_tol, rel_tol)
        if delta is not None:
            findings.append(
                Finding(key, column, old_row[column], new_row[column], delta)
            )

    findings.sort(key=Finding.magnitude, reverse=True)
    return findings


def load_rows(path):
    """Read one compare.py CSV, keyed by row identity.

    A duplicate key is a hard error rather than a silent overwrite. compare.py
    enumerates each combination once, so a duplicate means the CSV was
    concatenated from several runs, and comparing it would quietly drop rows.

    A file that cannot be opened, decoded or parsed is all the same answer to
    the caller - there is no CSV here to judge - so all three leave by fail()
    rather than as a traceback that an exit code would read as a regression.
    """
    try:
        with open(path, newline="") as handle:
            rows = list(csv.DictReader(handle))
    except (OSError, csv.Error, UnicodeDecodeError) as error:
        fail("cannot read {}: {}".format(path, error))

    if not rows:
        fail("no rows in " + path)

    keyed = {}
    for row in rows:
        key = row_key(row)
        if key in keyed:
            fail("{} has duplicate rows for {}".format(path, format_key(key)))

        keyed[key] = row

    return keyed


def columns_in(keyed):
    """Return the set of column names one loaded CSV has.

    DictReader gives every row the same keys, so any row is the header, and
    load_rows has already refused a CSV with no rows in it.
    """
    return set(next(iter(keyed.values())))


def report_findings(title, groups, limit):
    """Print one group of findings, worst first, and return the total count."""
    total = sum(len(findings) for findings in groups.values())
    if not total:
        return 0

    print("    {}".format(title))
    print("    " + "-" * 92)

    for column in sorted(groups, key=lambda c: -len(groups[c])):
        findings = groups[column]
        print(
            "    {:<22} {} row{} changed".format(
                column, len(findings), "" if len(findings) == 1 else "s"
            )
        )

        for finding in findings[:limit]:
            print("      {}".format(finding.describe()))

        if len(findings) > limit:
            print("      ... and {} more".format(len(findings) - limit))

        print()

    return total


def report_names(label, names, limit):
    """Print a capped list of names under a one line heading."""
    print("    {} {}".format(len(names), label))
    for name in names[:limit]:
        print("      {}".format(name))

    if len(names) > limit:
        print("      ... and {} more".format(len(names) - limit))

    print()


def report_keys(label, keys, limit):
    """Print a capped list of row keys under a one line heading."""
    report_names(
        "row{} {}".format("" if len(keys) == 1 else "s", label),
        [format_key(key) for key in keys],
        limit,
    )


def report_columns(old_columns, new_columns, limit):
    """Report columns the comparison could not run, and return True if it fails.

    compare_column can only skip a column that is not in both CSVs, so without
    this a column that was renamed or dropped would take its own gate with it:
    the run would report nothing and pass. A baseline column the candidate does
    not have is therefore a failure, on the same reasoning as a missing row.

    A column in neither CSV is not a failure - holding a run to a baseline
    older than one of its columns is a normal thing to do - but it is printed,
    because the gate is then narrower than the constants above make it look.

    A candidate column the baseline lacks is ignored, like an added row: there
    is nothing to hold it to yet.
    """
    gated = EXACT_COLUMNS + sorted(GATED_COLUMNS) + CONTEXT_COLUMNS

    dropped = [c for c in gated if (c in old_columns) and (c not in new_columns)]
    absent = [c for c in gated if (c not in old_columns) and (c not in new_columns)]

    if absent:
        report_names(
            "column{} in neither CSV, not gated".format(
                "" if len(absent) == 1 else "s"
            ),
            absent,
            limit,
        )

    if not dropped:
        return False

    report_names(
        "column{} in the baseline the candidate does not have".format(
            "" if len(dropped) == 1 else "s"
        ),
        dropped,
        limit,
    )
    print("    A column that is not in both CSVs cannot be compared, so this is")
    print("    not an ungated column but an unrun gate. Rename it in this")
    print("    script's constants as well, or rebuild the baseline, so that")
    print("    dropping it is a decision rather than a silent pass.")
    print()
    return True


def report_coverage(missing, added, subset, limit):
    """Report rows the two CSVs do not share, and return True if that fails.

    A baseline row the candidate does not cover fails by default. compare.py
    reports a comparison that threw and then writes its CSV anyway, so a row
    that silently stopped being produced looks exactly like a deliberately
    smaller run, and only the caller knows which it was.

    A row the candidate added never fails. Widening the corpus is a normal thing
    to do, and there is nothing to hold the new row to yet.
    """
    failed = False

    if missing:
        report_keys("not covered by the candidate", missing, limit)
        if not subset:
            print(
                "    A missing row means the comparison did not run, which"
                " compare.py reports"
            )
            print(
                "    but does not refuse to write a CSV over. Pass --subset if"
                " the candidate"
            )
            print("    was deliberately a partial run.")
            print()
            failed = True

    if added:
        report_keys("not in the baseline, ignored", added, limit)

    return failed


def check(
    candidate,
    reference,
    tolerance_scale=1.0,
    subset=False,
    strict_context=False,
    max_report=5,
):
    """Hold one CSV to another and return the process return code.

    This is the whole of the gate, kept apart from the command line so that
    tools/compare.py can run it directly after writing its CSV rather than
    shelling back out to this script.
    """
    if tolerance_scale <= 0.0:
        fail("--tolerance-scale must be greater than zero")

    new_rows = load_rows(candidate)
    old_rows = load_rows(reference)

    missing = sorted(set(old_rows) - set(new_rows))
    added = sorted(set(new_rows) - set(old_rows))
    matched = sorted(set(old_rows) & set(new_rows))

    pairs = [(key, old_rows[key], new_rows[key]) for key in matched]

    print()
    print("Oklab metric regression check")
    print("=============================")
    print()
    print("    candidate   {} ({} rows)".format(candidate, len(new_rows)))
    print("    reference   {} ({} rows)".format(reference, len(old_rows)))
    print("    matched     {} rows".format(len(matched)))
    if tolerance_scale != 1.0:
        print("    tolerance   scaled by {:g}".format(tolerance_scale))
    print()

    exact_findings = {}
    for column in EXACT_COLUMNS:
        findings = compare_column(pairs, column, 0.0, 0.0)
        if findings:
            exact_findings[column] = findings

    gated_findings = {}
    for column, (abs_tol, rel_tol) in GATED_COLUMNS.items():
        findings = compare_column(
            pairs, column, abs_tol * tolerance_scale, rel_tol * tolerance_scale
        )
        if findings:
            gated_findings[column] = findings

    context_abs, context_rel = CONTEXT_TOLERANCE
    context_findings = {}
    for column in CONTEXT_COLUMNS:
        findings = compare_column(
            pairs,
            column,
            context_abs * tolerance_scale,
            context_rel * tolerance_scale,
        )
        if findings:
            context_findings[column] = findings

    context_count = report_findings(
        "Context: astcenc and the reference binaries", context_findings, max_report
    )

    if context_count:
        print("    These columns are not produced by this repository. If they have")
        print("    moved, astcenc or the libjxl binaries are not the ones the")
        print("    baseline was measured with, the round trips are different")
        print("    images, and the Oklab columns are entitled to differ with them.")
        print("    Rebuild the baseline rather than reading the rest as a regression.")
        print()

    exact_count = report_findings(
        "Exact: image properties that must not change", exact_findings, max_report
    )
    gated_count = report_findings(
        "Gated: what the metric measured", gated_findings, max_report
    )

    failed = report_columns(columns_in(old_rows), columns_in(new_rows), max_report)

    if report_coverage(missing, added, subset, max_report):
        failed = True

    if not matched:
        print("    No candidate row matches the baseline, so no column was")
        print("    compared and this run proves nothing. Check --corpus and the")
        print("    CSV paths.")
        print()
        failed = True

    if exact_count or gated_count:
        failed = True

    if context_count and strict_context:
        failed = True

    if failed:
        print(
            "    FAIL: {} exact, {} gated, {} context".format(
                exact_count, gated_count, context_count
            )
        )
        print()
        return 1

    if context_count:
        print(
            "    PASS with context drift: the metric is unchanged on {} rows,"
            " but the".format(len(matched))
        )
        print("    baseline was measured with different tool versions.")
        print()
        return 0

    print("    PASS: {} rows unchanged".format(len(matched)))
    print()
    return 0


def main():
    """Parse the command line and run the gate."""
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("candidate", help="CSV from the run under test")
    parser.add_argument("reference", help="committed baseline CSV to hold it to")
    parser.add_argument(
        "--tolerance-scale",
        type=float,
        default=1.0,
        help="multiply every tolerance, to loosen or tighten the gate",
    )
    parser.add_argument(
        "--subset",
        action="store_true",
        help="allow the candidate to cover only part of the baseline",
    )
    parser.add_argument(
        "--strict-context",
        action="store_true",
        help="also fail when astcenc or the reference metrics moved",
    )
    parser.add_argument(
        "--max-report",
        type=int,
        default=5,
        help="worst rows to list per column (default: %(default)s)",
    )
    args = parser.parse_args()

    return check(
        args.candidate,
        args.reference,
        args.tolerance_scale,
        args.subset,
        args.strict_context,
        args.max_report,
    )


if __name__ == "__main__":
    sys.exit(main())
