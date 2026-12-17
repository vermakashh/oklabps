#!/usr/bin/env python3
# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
"""Compare the Oklab metric against SSIMULACRA2 and butteraugli.

For every image, block size and quality mode in the corpus this round trips the
image through astcenc and then scores the result four ways on identical data:

  * astcenc's own PSNR / SSIM / mPSNR, read back off its report;
  * the Oklab metric, via oklab-score;
  * SSIMULACRA2, via the libjxl reference binary;
  * butteraugli, via the libjxl reference binary.

The last two are display referred 2D color metrics and cannot read most of what
astcenc can. oklab-export is what closes that gap: it decodes an image with the same
loader oklab-score uses and writes out display referred sRGB slices, one per volume
slice and per mPSNR exposure, so the reference tools see the same light the
Oklab metric saw. For an HDR pair the exposure range is resolved once from the
reference image and then forced onto the distorted one, so both halves are tone
mapped identically.

A normal map is still marked not comparable. The reference metrics model a
human looking at a displayed color image, and nobody looks at a normal map; the
numbers are recorded, but they are not evidence either way and tools/correlate.py
leaves them out of the headline agreement.

Only the libjxl reference binaries are used, never a reimplementation, because
the whole point of the exercise is to check the Oklab metric against something
independent of it.
"""

import argparse
import csv
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import check_regression

# Corpus layout: directory name to the astcenc declarations it needs. The
# profiles mirror the astcenc test suite, where the LDR-RGB and LDR-RGBA sets
# exercise the linear path and the LDRS set exercises the sRGB path.
IMAGE_SETS = {
    "LDR-RGB":   {"profile": "-tl", "exts": (".png",), "normal": False},
    "LDR-RGBA":  {"profile": "-tl", "exts": (".png",), "normal": False},
    "LDRS-RGBA": {"profile": "-ts", "exts": (".png",), "normal": False},
    "LDR-L":     {"profile": "-tl", "exts": (".png",), "normal": False},
    "LDR-XY":    {"profile": "-tl", "exts": (".png",), "normal": True},
    "HDR-RGB":   {"profile": "-th", "exts": (".hdr",), "normal": False},
    "HDR-RGBA":  {"profile": "-tH", "exts": (".hdr",), "normal": False},
}

BLOCK_SIZES = ["4x4", "5x5", "6x6", "8x8", "10x10", "12x12"]

# astcenc report lines. The profile suffix varies, so it is matched loosely.
RE_PSNR = re.compile(r"^\s+PSNR \([^)]*\):\s+([0-9.]+) dB", re.M)
RE_RMSE = re.compile(r"^\s+RMSE \([^)]*\):\s+([0-9.]+)", re.M)
RE_SSIM = re.compile(r"^\s+SSIM \([^)]*\):\s+([0-9.]+)", re.M)
RE_MPSNR = re.compile(r"^\s+mPSNR \([^)]*\):\s+([0-9.]+) dB", re.M)
RE_ANG_MEAN = re.compile(r"^\s+Mean Angular Error:\s+([0-9.]+)", re.M)
RE_ANG_WORST = re.compile(r"^\s+Worst Angular Error:\s+([0-9.]+)", re.M)

# oklab-export manifest header.
RE_BRIDGE = re.compile(r"fstop_lo=(-?\d+) fstop_hi=(-?\d+)")

NAN = float("nan")

COLUMNS = [
    "set", "image", "profile", "block", "quality", "perceptual",
    "normal_map", "comparable",
    "width", "height", "depth", "components", "opaque",
    "fstop_lo", "fstop_hi", "bridge_pairs",
    "astcenc_psnr", "astcenc_rmse", "astcenc_ssim", "astcenc_mpsnr",
    "astcenc_angular_mean", "astcenc_angular_worst",
    "ok_score_db", "ok_norm1", "ok_norm4", "ok_score_db_rgb",
    "ok_angular_mean", "ok_angular_masked1",
    "s2_mean", "s2_worst", "ba_max_mean", "ba_max_worst", "ba_3norm_mean",
]


def run(cmd):
    """Run a command, returning stdout, and raise with context on failure."""
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            "command failed: " + " ".join(cmd) + "\n" + result.stdout + result.stderr)

    return result.stdout


def search(pattern, text):
    """Return the first capture of a pattern as a float, or NaN."""
    match = pattern.search(text)
    return float(match.group(1)) if match else NAN


def round_trip(args, profile, normal, source, dest, block, perceptual):
    """Round trip one image through astcenc and return its own metrics."""
    cmd = [args.astcenc, profile, source, dest, block, args.quality, "-silent"]
    if normal:
        cmd.append("-normal")
    if perceptual:
        cmd.append("-perceptual")

    out = run(cmd)
    return {
        "astcenc_psnr": search(RE_PSNR, out),
        "astcenc_rmse": search(RE_RMSE, out),
        "astcenc_ssim": search(RE_SSIM, out),
        "astcenc_mpsnr": search(RE_MPSNR, out),
        "astcenc_angular_mean": search(RE_ANG_MEAN, out),
        "astcenc_angular_worst": search(RE_ANG_WORST, out),
    }


def bridge(args, path, prefix, profile, fstops=None):
    """Bridge one image to display referred slices.

    Returns the written file list and the exposure range that was used. Pass
    the reference image's range back in via fstops when bridging the distorted
    image, so that the pair is tone mapped at matching exposures.
    """
    cmd = [args.export, path, prefix, profile]
    if fstops is not None:
        cmd += ["-mpsnr", str(fstops[0]), str(fstops[1])]

    lines = run(cmd).strip().split("\n")
    header = RE_BRIDGE.search(lines[0])
    resolved = (int(header.group(1)), int(header.group(2))) if header else (0, 0)
    return [line for line in lines[1:] if line], resolved


def reference_scores(args, ref_files, dist_files):
    """Score every bridged slice pair with SSIMULACRA2 and butteraugli."""
    s2 = []
    ba_max = []
    ba_3norm = []

    for ref_file, dist_file in zip(ref_files, dist_files):
        s2.append(float(run([args.ssimulacra2, ref_file, dist_file]).strip()))

        lines = run([args.butteraugli, ref_file, dist_file]).strip().split("\n")
        ba_max.append(float(lines[0].strip()))
        ba_3norm.append(float(lines[1].split(":")[1]) if len(lines) > 1 else NAN)

    return {
        # SSIMULACRA2 is a score, so its worst case is the minimum; butteraugli
        # is a distance, so its worst case is the maximum. Averaging across the
        # exposure sweep mirrors how mPSNR pools the same slices.
        "s2_mean": sum(s2) / len(s2),
        "s2_worst": min(s2),
        "ba_max_mean": sum(ba_max) / len(ba_max),
        "ba_max_worst": max(ba_max),
        "ba_3norm_mean": sum(ba_3norm) / len(ba_3norm),
        "bridge_pairs": len(s2),
    }


def oklab_scores(args, source, dest, profile, normal, fields):
    """Score one pair with oklab-score, both as declared and with alpha excluded."""
    base = [args.score, source, dest, profile]
    if normal:
        base.append("-normal")

    row = dict(zip(fields, next(csv.reader([run(base + ["--csv"]).strip()]))))
    rgb_only = dict(zip(fields, next(csv.reader([run(base + ["--csv", "-no-alpha"]).strip()]))))

    return {
        "width": row["width"],
        "height": row["height"],
        "depth": row["depth"],
        "components": row["components"],
        "opaque": row["opaque"],
        "ok_score_db": float(row["ok_score_db"]),
        "ok_norm1": float(row["ok_norm1"]),
        "ok_norm4": float(row["ok_norm4"]),
        "ok_score_db_rgb": float(rgb_only["ok_score_db"]),
        "ok_angular_mean": float(row["mean_angular_error"]),
        "ok_angular_masked1": float(row["masked_angular_norm1"]),
    }


def score_one(args, fields, job):
    """Run the full four way comparison for one corpus entry."""
    set_name, source, block, perceptual = job
    spec = IMAGE_SETS[set_name]
    profile = spec["profile"]
    normal = spec["normal"]

    stem = os.path.basename(source)
    tag = "{}_{}_{}_{}".format(set_name, stem, block, "perceptual" if perceptual else "rmse")
    ext = os.path.splitext(source)[1]
    dest = os.path.join(args.work_dir, tag + ext)

    row = {
        "set": set_name,
        "image": stem,
        "profile": profile,
        "block": block,
        "quality": args.quality,
        "perceptual": int(perceptual),
        "normal_map": int(normal),
        # A normal map is never looked at, so a metric that models looking at
        # it has nothing to say. The row is kept, but flagged.
        "comparable": int(not normal),
    }

    row.update(round_trip(args, profile, normal, source, dest, block, perceptual))
    row.update(oklab_scores(args, source, dest, profile, normal, fields))

    ref_files, fstops = bridge(args, source, os.path.join(args.work_dir, tag + "_ref"), profile)
    dist_files, _ = bridge(args, dest, os.path.join(args.work_dir, tag + "_dst"), profile, fstops)

    if len(ref_files) != len(dist_files):
        raise RuntimeError("bridge produced mismatched slice counts for " + tag)

    row["fstop_lo"], row["fstop_hi"] = fstops
    row.update(reference_scores(args, ref_files, dist_files))

    if not args.keep_bridge:
        for path in ref_files + dist_files:
            os.remove(path)

    return row


def collect_jobs(args):
    """Enumerate every (set, image, block, mode) the corpus asks for."""
    jobs = []
    for set_name, spec in IMAGE_SETS.items():
        set_dir = os.path.join(args.corpus, set_name)
        if not os.path.isdir(set_dir):
            continue

        for name in sorted(os.listdir(set_dir)):
            if not name.lower().endswith(spec["exts"]):
                continue

            source = os.path.join(set_dir, name)

            # astcenc ignores -perceptual when -normal is set, so running both
            # would only duplicate every normal map row and inflate the sample
            # counts the correlation is computed over.
            modes = (False,) if spec["normal"] else (False, True)

            for block in args.blocks:
                for perceptual in modes:
                    jobs.append((set_name, source, block, perceptual))

    return jobs


# What to tell the user when a tool is missing. The flag name doubles as the
# argparse attribute, so this table drives both the lookup and the message.
TOOL_HINTS = [
    ("--astcenc", "build it from https://github.com/ARM-software/astc-encoder"),
    ("--score", "cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build"),
    ("--export", "cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build"),
    ("--ssimulacra2", "brew install jpeg-xl"),
    ("--butteraugli", "brew install jpeg-xl"),
]


def resolve_tool(path):
    """Resolve a tool to a real path, or None.

    A value carrying a separator is taken as a path and used as given. A bare
    name is looked up on PATH, so the libjxl binaries work wherever they were
    installed rather than only at the Homebrew prefix this was developed on.
    """
    if os.path.basename(path) != path:
        return path if os.path.isfile(path) else None

    return shutil.which(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--astcenc", required=True, help="path to the astcenc binary")
    parser.add_argument("--score", default="./build/oklab-score", help="path to oklab-score")
    parser.add_argument("--export", default="./build/oklab-export", help="path to oklab-export")
    parser.add_argument("--ssimulacra2", default="ssimulacra2",
                        help="libjxl ssimulacra2 binary; a bare name is looked up on PATH")
    parser.add_argument("--butteraugli", default="butteraugli_main",
                        help="libjxl butteraugli_main binary; a bare name is looked up on PATH")
    parser.add_argument("--corpus", default="./Test/Images/Small", help="corpus directory")
    parser.add_argument("--out", default="./results/compare.csv", help="output CSV path")
    parser.add_argument("--work-dir", default="./results/compare_work",
                        help="scratch directory for round trips and bridged slices")
    parser.add_argument("--quality", default="-medium", help="astcenc quality preset")
    parser.add_argument("--blocks", nargs="*", default=BLOCK_SIZES, help="block sizes to test")
    parser.add_argument("--jobs", type=int, default=os.cpu_count(),
                        help="parallel comparisons; the work is all subprocesses")
    parser.add_argument("--keep-bridge", action="store_true",
                        help="keep the bridged slices instead of deleting them")
    parser.add_argument("--check", metavar="REFERENCE_CSV",
                        help="hold the result to a committed baseline and fail if the "
                             "metric moved; see tools/check_regression.py")
    args = parser.parse_args()

    # --out is opened for writing before --check reads it, so the same path in
    # both truncates the baseline and then holds the run to itself: the gate
    # passes whatever the metric did, and the thing it was measured against is
    # gone. Refuse the pair before the corpus run rather than after it.
    if args.check and os.path.abspath(args.out) == os.path.abspath(args.check):
        sys.exit("ERROR: --out and --check are the same file:\n"
                 "    {}\n"
                 "The run would overwrite the baseline and then compare it to "
                 "itself.\nWrite the new CSV somewhere else."
                 .format(os.path.abspath(args.out)))

    # Every one of these is a subprocess the harness cannot do without, so a
    # missing tool is a hard stop rather than a skipped column. Report all of
    # them at once with how to get each: the usual failure is a fresh clone on
    # a machine that never installed libjxl, and finding that out one tool per
    # run is needless.
    missing = []
    for flag, hint in TOOL_HINTS:
        name = flag.lstrip("-")
        resolved = resolve_tool(getattr(args, name))
        if resolved:
            setattr(args, name, resolved)
        else:
            missing.append((flag, getattr(args, name), hint))

    if missing:
        report = ["ERROR: {} of {} required tools not found:"
                  .format(len(missing), len(TOOL_HINTS)), ""]
        for flag, path, hint in missing:
            report.append("    {}".format(path))
            report.append("        {}".format(hint))
            report.append("        or point {} at an existing binary".format(flag))
            report.append("")
        sys.exit("\n".join(report))

    os.makedirs(args.work_dir, exist_ok=True)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)

    fields = next(csv.reader([run([args.score, "--csv-header"]).strip()]))

    jobs = collect_jobs(args)
    if not jobs:
        sys.exit("ERROR: no scorable images found under " + args.corpus)

    print("Comparing {} pairs with {} jobs".format(len(jobs), args.jobs), file=sys.stderr)

    rows = []
    failures = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for job, result in zip(jobs, pool.map(
                lambda job: _safe(args, fields, job), jobs)):
            if isinstance(result, Exception):
                failures.append((job, result))
                print("FAILED {}: {}".format(job[1], result), file=sys.stderr)
            else:
                rows.append(result)
                print(".", end="", flush=True, file=sys.stderr)

    print(file=sys.stderr)

    with open(args.out, "w", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=COLUMNS)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)

    print("Wrote {} rows to {}".format(len(rows), args.out), file=sys.stderr)
    if failures:
        print("{} comparisons failed".format(len(failures)), file=sys.stderr)
        return 1

    # Measuring and judging are kept apart, so --check is only a shortcut for
    # the command the caller would otherwise run next. A run with a failed
    # comparison returns above and never reaches here, because checking a CSV
    # with rows missing would report the absence as a regression.
    if args.check:
        return check_regression.check(args.out, args.check)

    return 0


def _safe(args, fields, job):
    """Run one comparison, returning the exception instead of raising it."""
    try:
        return score_one(args, fields, job)
    except Exception as error:  # noqa: BLE001 - one bad image must not stop the run
        return error


if __name__ == "__main__":
    sys.exit(main())
