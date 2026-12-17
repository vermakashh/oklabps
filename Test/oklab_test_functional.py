#!/usr/bin/env python3
# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
"""Exercise the oklab-score and oklab-export command line tools.

The unit tests under Test/UnitTest link oklab_core and nothing else, which is
deliberate: that target must stay dependency free, so its tests build the images
they score in memory. Everything between a file on disk and that library is
therefore untested by them - the loader, the profile and swizzle declarations,
the slice stack walk, the CSV contract, the exit codes a script depends on.
This covers that half, the way astcenc's Test/astc_test_functional.py covers the
astcenc CLI.

Three kinds of check live here, and they are not equally strong:

  * Contracts. What the tools promise to anything parsing them: the CSV header
    and its row agree on column count, a failure exits nonzero rather than
    writing a plausible looking score, --help exits zero. tools/compare.py reads
    these tools by pipe, so a silent change here breaks the harness.

  * Invariants. Properties the metric must hold whatever its tuning constants
    are. An image scored against itself is the important one: it must sit at the
    140 dB ceiling with every error exactly zero, and it must do so for each
    profile, for a normal map, for an HDR sweep, and after a swizzle. That one
    assertion runs the whole pipeline and has a right answer that no amount of
    refitting is allowed to move.

  * Ordering. More degradation scores worse. The images are synthesized here
    rather than round tripped, so this needs no astcenc and no corpus, and it
    catches a sign error or a broken pooling stage that identity cannot.

What is deliberately not here is any assertion about *how much* worse a given
degradation scores. Those numbers are the metric's tuning: they are what
tools/compare.py measures and what the CSVs under results/ record, and they are
expected to move whenever the tuning is refitted. Pinning them here would turn
every refit into a test failure while proving nothing about correctness. This
file only holds the tools to things that would be bugs at any tuning.

Assertions record and continue, matching Test/UnitTest/test_harness.h, so one
run reports every broken expectation rather than only the first.

No third party modules are used, so this runs anywhere python3 does - including
the Windows and macOS CI runners, which have no image libraries installed.
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(
    0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
)

import compare  # noqa: E402  pylint: disable=wrong-import-position

IMAGE_SETS = compare.IMAGE_SETS
SCORE_CEILING_DB = 140.0
ANGLE_EPSILON_DEG = 0.1

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class Results:
    """Collect pass and fail counts across the whole run.

    Checks record and continue rather than raising, because a broken loader
    would otherwise hide every assertion behind it and each run would reveal one
    problem at a time.
    """

    def __init__(self, verbose):
        self.verbose = verbose
        self.checks = 0
        self.failures = []
        self.skipped = []
        self.group = "?"

    def start(self, group):
        """Name the group that following checks belong to."""
        self.group = group
        if self.verbose:
            print("\n  " + group)

    def check(self, condition, detail):
        """Record one assertion."""
        self.checks += 1
        if not condition:
            self.failures.append((self.group, detail))
            print("    FAIL: {}: {}".format(self.group, detail))
        elif self.verbose:
            print("    ok: {}".format(detail))

    def equal(self, actual, expected, detail):
        """Record an equality assertion, reporting both values on failure."""
        self.check(
            actual == expected,
            "{}: expected {!r}, got {!r}".format(detail, expected, actual),
        )

    def close_to(self, actual, expected, tolerance, detail):
        """Record a tolerant float assertion."""
        self.check(
            abs(actual - expected) <= tolerance,
            "{}: expected {} within {}, got {}".format(
                detail, expected, tolerance, actual
            ),
        )

    def skip(self, detail):
        """Record that a check could not run, without failing the run."""
        self.skipped.append((self.group, detail))
        if self.verbose:
            print("    skip: {}".format(detail))


def png_chunk(tag, data):
    """Return one length-tag-data-CRC PNG chunk."""
    return (
        struct.pack(">I", len(data))
        + tag
        + data
        + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    )


def write_png(path, width, height, rows):
    """Write 8-bit RGBA rows as a PNG.

    Written by hand rather than with Pillow so that this file needs nothing
    installed: the CI runners that build the tools are not the ones carrying an
    imaging stack, and a test that only runs where Pillow does would stop
    covering exactly the platforms worth covering. The images exist only to be
    degraded against each other, so the simplest encoding - no interlacing, one
    IDAT, filter type zero - is enough.
    """
    raw = b"".join(b"\x00" + row for row in rows)
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    with open(path, "wb") as handle:
        handle.write(
            PNG_SIGNATURE
            + png_chunk(b"IHDR", header)
            + png_chunk(b"IDAT", zlib.compress(raw, 9))
            + png_chunk(b"IEND", b"")
        )


def gradient_rows(width, height):
    """Return RGBA rows holding a smooth two axis gradient.

    Smooth rather than random, because the masking stage suppresses error in
    busy regions: noise added to a noise image is partly masked away and the
    ordering check would be measuring the masking rather than the pooling.
    """
    rows = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            row += bytes(
                (
                    (x * 255) // max(width - 1, 1),
                    (y * 255) // max(height - 1, 1),
                    ((x + y) * 255) // max(width + height - 2, 1),
                    255,
                )
            )
        rows.append(bytes(row))
    return rows


def perturb_rows(rows, amplitude):
    """Return rows with a fixed, deterministic perturbation applied to RGB.

    The pattern is a function of the pixel index rather than a random draw, so
    two runs of this file compare exactly the same images and a failure is
    always reproducible. Alpha is left opaque: coverage weighting is a separate
    behaviour and would confound the ordering.
    """
    out = []
    for y, row in enumerate(rows):
        pixels = bytearray(row)
        for x in range(0, len(pixels), 4):
            sign = 1 if (((x // 4) // 4) + (y // 4)) % 2 == 0 else -1
            for channel in range(3):
                value = pixels[x + channel] + sign * amplitude
                pixels[x + channel] = max(0, min(255, value))
        out.append(bytes(pixels))
    return out


def run_tool(binary, arguments):
    """Run one tool and return its completed process."""
    return subprocess.run(
        [binary] + arguments,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        universal_newlines=True,
        check=False,
    )


def csv_header(score):
    """Return the scorer's CSV column names, as the scorer itself declares them."""
    result = run_tool(score, ["--csv-header"])
    if result.returncode != 0:
        return []
    return result.stdout.strip().split(",")


def score_csv(score, header, arguments):
    """Score one pair and return its CSV row as a dict, or None if the run failed.

    Keyed by the scorer's own header rather than by column position, so adding a
    column to the CSV does not silently re-point every check in this file at the
    wrong value.
    """
    result = run_tool(score, arguments + ["--csv"])
    if result.returncode != 0:
        return None

    fields = result.stdout.strip().split(",")
    if len(fields) != len(header):
        return None

    return dict(zip(header, fields))


def check_command_line(results, score, export, image):
    """Check that the tools accept what they document and refuse what they do not.

    Exit codes are the contract here. tools/compare.py drives both binaries from
    Python and reads their output by pipe, so a failure that exits zero does not
    stop a sweep - it puts a wrong number in a CSV that is then committed as a
    baseline.
    """
    results.start("command line")

    for name, binary in (("oklab-score", score), ("oklab-export", export)):
        results.equal(
            run_tool(binary, ["--help"]).returncode, 0, "{} --help exits 0".format(name)
        )
        results.equal(
            run_tool(binary, []).returncode,
            1,
            "{} with no arguments exits 1".format(name),
        )

    rejected = [
        (["--csv-header", "--bogus-flag"], "unknown option"),
        ([image, image], "no color profile"),
        ([image, image, "-cs", "--scales", "not-a-number"], "non numeric option value"),
        ([image, image, "-cs", "-components", "7"], "component count out of range"),
        ([image, image, "-cs", "-mpsnr", "4", "-4"], "inverted exposure range"),
        ([image, "-cs"], "missing positional argument"),
        (["no-such-file.png", "no-such-file.png", "-cs"], "unreadable input"),
    ]

    for arguments, detail in rejected:
        results.equal(
            run_tool(score, arguments).returncode, 1, "rejects {}".format(detail)
        )

    for unsupported in (
        "Test/Images/Small/HDR-RGB/hdr-rgb-rgb16.ktx",
        "Test/Images/Small/LDR-L/ldr-l-00-3.dds",
    ):
        if os.path.exists(unsupported):
            outcome = run_tool(score, [unsupported, unsupported, "-ch"])
            results.equal(
                outcome.returncode,
                1,
                "refuses {}".format(os.path.basename(unsupported)),
            )
            results.check(
                "not supported" in outcome.stdout,
                "says why it refuses {}".format(os.path.basename(unsupported)),
            )


def check_csv_contract(results, score, header, image):
    """Check that the CSV header and a CSV row describe the same table.

    --csv-header exists so a harness can write the header once and append rows
    from many runs. If the two ever disagree on column count or order, every CSV
    built that way is silently mislabelled, including the committed baselines.
    """
    results.start("csv contract")

    results.check(bool(header), "--csv-header exits 0 and prints a header")
    results.check("ok_score_db" in header, "header declares ok_score_db")

    row = run_tool(score, [image, image, "-cs", "--csv"])
    results.equal(row.returncode, 0, "--csv exits 0")
    results.equal(
        len(row.stdout.strip().split(",")),
        len(header),
        "row column count matches the header",
    )
    results.equal(
        len(row.stdout.strip().splitlines()), 1, "--csv prints exactly one row"
    )

    for column in (
        "width",
        "height",
        "depth",
        "components",
        "opaque",
        "normal_map",
        "fstop_lo",
        "fstop_hi",
        "ok_norm1",
        "ok_norm4",
        "mean_angular_error",
    ):
        results.check(column in header, "header declares {}".format(column))


def corpus_images(corpus):
    """Yield (path, profile, is_normal) for every image the loader can read.

    The corpus carries .ktx, .dds and .exr files that this loader declines by
    design; IMAGE_SETS lists the extensions each set actually contributes, so
    walking by that rather than by directory listing skips them without
    hardcoding a second opinion about what is readable.
    """
    for name, spec in sorted(IMAGE_SETS.items()):
        directory = os.path.join(corpus, name)
        if not os.path.isdir(directory):
            continue

        for entry in sorted(os.listdir(directory)):
            if not entry.lower().endswith(spec["exts"]):
                continue
            yield os.path.join(directory, entry), spec["profile"], spec["normal"]


def check_identity(results, score, header, corpus, limit):
    """Check that every corpus image scores perfectly against itself.

    This is the strongest check in the file and the cheapest. A decoded image
    compared with itself has zero error at every texel, so every pooling stage,
    every masking weight and every exposure in the HDR sweep has to come back
    with zero whatever those stages are tuned to. It is also the widest: it runs
    the real loader over the real corpus, so a profile the loader mishandles, a
    slice stack it misassembles or an HDR sweep that picks different exposures
    for two identical inputs all land here.
    """
    results.start("identity")

    images = list(corpus_images(corpus))
    if not images:
        results.skip("no readable images under {}".format(corpus))
        return

    if limit:
        images = images[:limit]

    for path, profile, is_normal in images:
        label = os.path.relpath(path, corpus)

        arguments = [path, path, profile]
        if is_normal:
            arguments.append("-normal")

        row = score_csv(score, header, arguments)
        if row is None:
            results.check(False, "{}: scored cleanly".format(label))
            continue

        results.equal(
            float(row["ok_score_db"]),
            SCORE_CEILING_DB,
            "{}: at the dB ceiling".format(label),
        )

        for column in (
            "ok_norm1",
            "ok_norm4",
            "ok_norm_max",
            "ok_luma_norm1",
            "ok_chroma_norm1",
            "ok_alpha_norm1",
        ):
            results.equal(
                float(row[column]), 0.0, "{}: {} is zero".format(label, column)
            )

        if is_normal:
            for column in (
                "mean_angular_error",
                "worst_angular_error",
                "masked_angular_norm1",
                "masked_angular_norm4",
            ):
                results.close_to(
                    float(row[column]),
                    0.0,
                    ANGLE_EPSILON_DEG,
                    "{}: {} is zero".format(label, column),
                )

        results.check(
            int(row["width"]) > 0 and int(row["height"]) > 0,
            "{}: reports its dimensions".format(label),
        )


def check_identity_declarations(results, score, header, image):
    """Check that identity survives every declaration that reshapes the input.

    A swizzle, a component count or a forced exposure range changes what is
    scored, but applying the same change to both halves of a pair cannot
    introduce error. Anything that breaks here is a declaration applied to one
    image and not the other, which is exactly the bug that would make a real
    comparison quietly wrong rather than obviously broken.
    """
    results.start("identity under declarations")

    declarations = [
        (["-cl"], "linear profile"),
        (["-cs"], "sRGB profile"),
        (["-ts"], "sRGB, -ts spelling"),
        (["-cs", "-components", "3"], "three components"),
        (["-cs", "-components", "1"], "one component"),
        (["-cs", "-esw", "bgra", "-dsw", "bgra"], "matched swizzle"),
        (["-cs", "-no-alpha"], "alpha excluded"),
        (["-cs", "-no-coverage"], "coverage weighting off"),
        (["-cs", "--scales", "1"], "single scale"),
        (["-cs", "--scales", "6"], "six scales"),
        (["-cs", "--w-chroma", "0"], "chroma weight zero"),
    ]

    for arguments, detail in declarations:
        row = score_csv(score, header, [image, image] + arguments)
        if row is None:
            results.check(False, "{}: scored cleanly".format(detail))
            continue

        results.equal(
            float(row["ok_score_db"]),
            SCORE_CEILING_DB,
            "{}: at the dB ceiling".format(detail),
        )
        results.equal(float(row["ok_norm1"]), 0.0, "{}: zero error".format(detail))


def check_ordering(results, score, header, work_dir):
    """Check that a larger perturbation scores worse than a smaller one.

    Identity pins one end of the scale and says nothing about the direction of
    the rest of it. A sign error in the pooling, a masking stage that divides
    where it should multiply, or a pyramid level that is never read would all
    still report 140 dB on identical inputs. This builds its own ladder of
    perturbations so it needs neither astcenc nor the corpus, and asks only that
    the ladder comes back in order - never for a particular value, which is
    tuning and belongs to tools/compare.py.
    """
    results.start("ordering")

    size = 64
    base = gradient_rows(size, size)
    reference = os.path.join(work_dir, "ordering-ref.png")
    write_png(reference, size, size, base)

    amplitudes = (1, 2, 4, 8, 16, 32)
    scores = []

    for amplitude in amplitudes:
        candidate = os.path.join(work_dir, "ordering-{:02d}.png".format(amplitude))
        write_png(candidate, size, size, perturb_rows(base, amplitude))

        row = score_csv(score, header, [reference, candidate, "-cs"])
        if row is None:
            results.check(False, "amplitude {}: scored cleanly".format(amplitude))
            return

        scores.append((amplitude, float(row["ok_score_db"]), float(row["ok_norm1"])))

    for (low_amp, low_db, low_err), (high_amp, high_db, high_err) in zip(
        scores, scores[1:]
    ):
        results.check(
            high_db < low_db,
            "amplitude {} scores worse than {} ({:.4f} < {:.4f} dB)".format(
                high_amp, low_amp, high_db, low_db
            ),
        )
        results.check(
            high_err > low_err,
            "amplitude {} errs more than {} ({:.6f} > {:.6f})".format(
                high_amp, low_amp, high_err, low_err
            ),
        )

    results.check(
        all(db < SCORE_CEILING_DB for _, db, _ in scores),
        "a perturbed image never reaches the ceiling",
    )


def check_tuning_is_wired(results, score, header, work_dir):
    """Check that each tuning flag reaches the stage it names.

    The flags exist so the metric can be refitted without a rebuild, and
    tools/compare.py sweeps them. A flag parsed into a variable nothing reads
    would leave every sweep reporting the default and look like a stage that
    does not matter. Asking only that the score moves keeps this independent of
    what the defaults happen to be.
    """
    results.start("tuning flags")

    size = 64
    base = gradient_rows(size, size)
    reference = os.path.join(work_dir, "tuning-ref.png")
    candidate = os.path.join(work_dir, "tuning-test.png")
    write_png(reference, size, size, base)
    write_png(candidate, size, size, perturb_rows(base, 12))

    default = score_csv(score, header, [reference, candidate, "-cs"])
    if default is None:
        results.check(False, "default configuration scored cleanly")
        return

    baseline_db = float(default["ok_score_db"])
    results.check(
        baseline_db < SCORE_CEILING_DB, "the perturbed pair is below the ceiling"
    )

    for flag, value in (
        ("--scales", "1"),
        ("--sigma-chroma", "0.0"),
        ("--sigma-mask", "0.5"),
        ("--mask-k-luma", "0.0"),
        ("--mask-k-chroma", "0.0"),
        ("--mask-exp", "0.25"),
        ("--w-luma", "0.0"),
        ("--w-chroma", "0.0"),
    ):
        row = score_csv(score, header, [reference, candidate, "-cs", flag, value])
        if row is None:
            results.check(False, "{} {} scored cleanly".format(flag, value))
            continue

        results.check(
            float(row["ok_score_db"]) != baseline_db,
            "{} {} changes the score".format(flag, value),
        )


def check_error_map(results, score, work_dir):
    """Check that --error-map writes a PNG rather than reporting that it did."""
    results.start("error map")

    size = 32
    base = gradient_rows(size, size)
    reference = os.path.join(work_dir, "map-ref.png")
    candidate = os.path.join(work_dir, "map-test.png")
    write_png(reference, size, size, base)
    write_png(candidate, size, size, perturb_rows(base, 16))

    out_path = os.path.join(work_dir, "error-map.png")
    outcome = run_tool(score, [reference, candidate, "-cs", "--error-map", out_path])

    results.equal(outcome.returncode, 0, "--error-map exits 0")
    results.check(os.path.exists(out_path), "--error-map writes the file")

    if os.path.exists(out_path):
        with open(out_path, "rb") as handle:
            results.equal(handle.read(8), PNG_SIGNATURE, "the error map is a PNG")


def check_export(results, export, corpus, work_dir):
    """Check the bridge oklab-export provides to the reference metrics.

    compare.py cannot hand an HDR image or a volume to SSIMULACRA2 directly, so
    it goes through this tool and then trusts two things: that every file named
    on stdout exists, and that the exposure range in the manifest header is the
    one it can feed back with -mpsnr to tone map the other half of a pair
    identically. Both are checked here, because a manifest that disagrees with
    the files on disk fails inside compare.py as a missing file three steps
    later.
    """
    results.start("export bridge")

    ldr = os.path.join(corpus, "LDR-RGB")
    hdr = os.path.join(corpus, "HDR-RGB")

    ldr_images = (
        sorted(f for f in os.listdir(ldr) if f.endswith(".png"))
        if os.path.isdir(ldr)
        else []
    )
    hdr_images = (
        sorted(f for f in os.listdir(hdr) if f.endswith(".hdr"))
        if os.path.isdir(hdr)
        else []
    )

    if not ldr_images:
        results.skip("no LDR-RGB images under {}".format(corpus))
    else:
        outcome = run_tool(
            export,
            [os.path.join(ldr, ldr_images[0]), os.path.join(work_dir, "ldr"), "-cs"],
        )
        results.equal(outcome.returncode, 0, "exports an LDR image")

        header, files = parse_manifest(outcome.stdout)
        results.check(header is not None, "writes a manifest header")
        results.equal(len(files), 1, "names one file for a 2D image")

        for path in files:
            results.check(
                os.path.exists(path),
                "manifest names a file that exists: {}".format(path),
            )
            if os.path.exists(path):
                with open(path, "rb") as handle:
                    results.equal(
                        handle.read(8),
                        PNG_SIGNATURE,
                        "{} is a PNG".format(os.path.basename(path)),
                    )

    if not hdr_images:
        results.skip("no HDR-RGB images under {}".format(corpus))
        return

    source = os.path.join(hdr, hdr_images[0])
    first = run_tool(export, [source, os.path.join(work_dir, "hdr-a"), "-ch"])
    results.equal(first.returncode, 0, "exports an HDR image")

    header, files = parse_manifest(first.stdout)
    if header is None:
        results.check(False, "HDR export writes a manifest header")
        return

    results.check(
        all(os.path.exists(path) for path in files),
        "HDR manifest names files that exist",
    )

    low, high = header.get("fstop_lo"), header.get("fstop_hi")
    results.check(
        low is not None and high is not None, "HDR manifest reports an exposure range"
    )

    if low is None or high is None:
        return

    second = run_tool(
        export, [source, os.path.join(work_dir, "hdr-b"), "-ch", "-mpsnr", low, high]
    )
    results.equal(second.returncode, 0, "accepts the range it just reported")

    repeat, _ = parse_manifest(second.stdout)
    if repeat is not None:
        results.equal(repeat.get("fstop_lo"), low, "re-declared exposure low holds")
        results.equal(repeat.get("fstop_hi"), high, "re-declared exposure high holds")


def parse_manifest(text):
    """Split an oklab-export manifest into its header fields and its file list.

    The format is the tool's own: one '#' prefixed line of key=value pairs,
    then one path per line.
    """
    header = None
    files = []

    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue

        if line.startswith("#"):
            header = {}
            for field in line.lstrip("#").split():
                if "=" in field:
                    key, _, value = field.partition("=")
                    header[key] = value
        else:
            files.append(line)

    return header, files


def main():
    """Run every check and report the outcome.

    Return:
        0 when everything passed, 1 when anything failed, 2 on a usage problem.
    """
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--score", default="./build/oklab-score", help="path to oklab-score"
    )
    parser.add_argument(
        "--export", default="./build/oklab-export", help="path to oklab-export"
    )
    parser.add_argument(
        "--corpus", default="./Test/Images/Small", help="corpus directory"
    )
    parser.add_argument(
        "--limit",
        type=int,
        default=0,
        help="score only the first N corpus images in the identity check",
    )
    parser.add_argument(
        "-v", "--verbose", action="store_true", help="list passing checks too"
    )
    args = parser.parse_args()

    for name, path in (("oklab-score", args.score), ("oklab-export", args.export)):
        if not os.path.isfile(path):
            print("ERROR: {} not found at {}".format(name, path), file=sys.stderr)
            print("Build it first, or pass --score and --export.", file=sys.stderr)
            return 2

    print("oklab functional tests")
    print("======================")
    print()
    print("    score     {}".format(args.score))
    print("    export    {}".format(args.export))
    print("    corpus    {}".format(args.corpus))

    results = Results(args.verbose)
    header = csv_header(args.score)

    sample = next((path for path, _, _ in corpus_images(args.corpus)), None)

    with tempfile.TemporaryDirectory(prefix="oklab-functional-") as work_dir:
        if sample is None:
            results.start("corpus")
            results.skip(
                "no readable images under {}; corpus checks skipped".format(args.corpus)
            )
            sample = os.path.join(work_dir, "sample.png")
            write_png(sample, 32, 32, gradient_rows(32, 32))

        check_command_line(results, args.score, args.export, sample)
        check_csv_contract(results, args.score, header, sample)
        check_identity(results, args.score, header, args.corpus, args.limit)
        check_identity_declarations(results, args.score, header, sample)
        check_ordering(results, args.score, header, work_dir)
        check_tuning_is_wired(results, args.score, header, work_dir)
        check_error_map(results, args.score, work_dir)
        check_export(results, args.export, args.corpus, work_dir)

    print()
    if results.skipped:
        print("    {} check(s) skipped:".format(len(results.skipped)))
        for group, detail in results.skipped:
            print("      {}: {}".format(group, detail))
        print()

    if results.failures:
        print(
            "    FAIL: {} of {} checks failed".format(
                len(results.failures), results.checks
            )
        )
        return 1

    print("    PASS: {} checks".format(results.checks))
    return 0


if __name__ == "__main__":
    sys.exit(main())
