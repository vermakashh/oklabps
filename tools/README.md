# Tooling

| Script | Purpose |
|---|---|
| `fetch_corpus.py` | Downloads the Kodak photographs and builds the greyscale and alpha sets derived from them. The pixels are not in this repository. |
| `compare.py` | Round trips a corpus through astcenc and scores every pair four ways: astcenc's own PSNR/SSIM/mPSNR, the Oklab metric, SSIMULACRA2 and butteraugli. Writes one CSV row per pair. |
| `correlate.py` | Turns that CSV into the agreement tables: Spearman rho per image and pooled, the `-perceptual` A/B, and the normal map check against astcenc. |
| `check_regression.py` | Holds a fresh `compare.py` CSV to a committed one and exits nonzero if the metric moved. This is the gate; the others only report. |

Both reference metrics are the libjxl reference binaries, never a
reimplementation — the point of the exercise is to check the Oklab metric
against something independent of it:

```sh
brew install jpeg-xl          # provides ssimulacra2 and butteraugli_main

python3 tools/fetch_corpus.py   # once; needs numpy and Pillow
python3 tools/compare.py --astcenc /path/to/astcenc-native --out results/compare.csv
python3 tools/correlate.py results/compare.csv --per-set
```

`compare.py` takes one corpus directory at a time, so a full sweep is one run
per set under `Test/Images`.

## The regression gate

The CSVs under `results/` are not only a record of what the metric did. They
are the baseline `check_regression.py` holds a new run to, which is what makes
a refactor of `src/oklab_metrics.cpp` checkable at all: the scoring pipeline
has no ground truth to be right against, so the only practical question is
whether it still produces what it produced before.

Run a corpus and gate it in one command:

```sh
python3 tools/compare.py --astcenc /path/to/astcenc-native \
    --corpus ./Test/Images/Small --out results/new_small.csv \
    --check results/compare_small.csv
```

`--out` must not be the baseline named by `--check`. It is opened for writing
before the check reads it, so the same path in both would truncate the baseline
and then hold the run to itself, which passes on any result. `compare.py`
refuses that pair before it runs the corpus.

... or judge a CSV that already exists, which needs none of the tools:

```sh
python3 tools/check_regression.py new.csv results/compare_small.csv
```

It exits 0 when nothing moved, 1 on a regression, and 2 when a CSV could not
be read. The columns fall into three groups and are treated differently:

| Group | Columns | Treatment |
|---|---|---|
| Exact | dimensions, components, opacity, fstop range, bridge pairs | must match exactly |
| Gated | `ok_score_db`, `ok_norm1`, `ok_norm4`, `ok_score_db_rgb`, the angular pair | per column tolerance |
| Context | every `astcenc_*`, `s2_*` and `ba_*` column | reported, never gated |

The context group is the one worth understanding. Those columns are produced
by astcenc and the libjxl binaries, not by anything here. If they have moved
then the round trips are not the same images any more, the Oklab columns beside
them are entitled to have moved too, and the baseline is stale rather than the
metric broken. The check says so before it says anything else, because that one
finding explains away every other failure in the run. Pass `--strict-context`
to fail on it as well, which is what you want on a machine whose toolchain is
supposed to be pinned.

Use `--subset` when the candidate is deliberately a partial run, such as a
single block size. Without it, a baseline row the candidate does not cover is a
failure — `compare.py` reports a comparison that threw and then writes its CSV
anyway, so a row that silently stopped being produced would otherwise look
exactly like a smaller run. A candidate that matches no baseline row at all
fails either way: a partial run that overlaps the baseline nowhere is a wrong
path rather than a smaller run, and it has compared nothing.

A baseline column the candidate does not have is a failure for the same reason.
A column missing from either CSV cannot be compared, so a renamed or dropped
one would otherwise take its own gate with it and the run would pass with
nothing holding that number down.

### Rebuilding a baseline

When a change is meant to move the metric, re-run `compare.py` without
`--check` over every set and commit the CSVs in the same change as the code.
The diff on `results/` is then the statement of what the change did to the
score, which is the part worth reviewing.


`compare.py` leans on `oklab-export` to make the astcenc flows readable by the
reference tools, which only understand a display referred 2D sRGB image pair.
See the comparison section of the top level README for what that bridge does
and why its output can be trusted.

## The corpus

`compare.py` reads one corpus directory at a time, picking up whichever of the
`LDR-RGB`, `LDR-RGBA`, `LDRS-RGBA`, `LDR-L`, `LDR-XY`, `HDR-RGB` and `HDR-RGBA`
subdirectories it finds. What each one contributes, at the default six block
sizes:

| Corpus | In the repo | Pairs | Role |
|---|:-:|--:|---|
| `Small` | yes | 234 | 256px photos, the original fit set |
| `Kodak` | fetched | 576 | 24 photographs at 768x512, plus the same images as greyscale |
| `KodakSim` | fetched | 48 | four images carrying real alpha coverage |
| `Khronos` | yes | 108 | **held out** — PBR game textures, 1024-2048px |
| `HDRIHaven` | yes | 60 | **held out** — HDR environment maps |

The two held out sets are the only out of sample evidence there is. Fitting
anything against them spends that, and nothing in the repository would then be
able to measure a generalization gap, so `fetch_corpus.py` deliberately grows
the fit side only.

### Why Kodak is downloaded rather than committed

The astcenc test suite treats the same corpus the same way, for the reason its
own download script gives: *"to download test images that are available online,
avoiding the need to duplicate them in the repository."* `fetch_corpus.py` is
adapted from that script so the file names match — `Test/Images/Kodak` and
`Test/Images/KodakSim` already hold `astc_reference-*.csv` files measured
against exactly these images, and those names only line up if the landscape
canonicalization and the non-correlated alpha pairings are upstream's. The
pixel directories are gitignored; the reference CSVs beside them are not.

Greyscale is the one deliberate deviation. Upstream produces it only as a
single 4608x2048 montage, which is one sample; `fetch_corpus.py` writes per
image greyscale as well, and leaves the montages behind `--montage`.

### What `Small` cannot contribute

Two of `Small`'s subdirectories look like coverage and are not:

* `LDR-L` is two `.dds` files, and they are 3D luminance volumes — 64x64x64 and
  41x41x41, `DDPF_LUMINANCE`. Neither reference metric reads a volume, so they
  cannot enter the agreement tables whatever the loader does. Slicing them into
  2D would yield many near identical 64px tiles, which is one sample's worth of
  signal wearing a larger sample's clothing.
* `HDR-RGBA` is two 16x16 `.ktx` fixtures, and Radiance `.hdr` has no alpha
  channel at all, so there is no lossless path into a format the loader
  accepts. This one is closed by the file format, not by effort.

Both exist upstream to exercise container decoding, which this loader declines
to do on purpose. That is why `Small` has no greyscale the scorer can read, and
why `Kodak/LDR-L` is where the greyscale flow actually gets fitted.

## The tuning study

The masking and pooling defaults in `src/oklab_metrics.h` were fitted, not
derived. A grid search walked the masking and pooling parameters over the 204
round trips of `Test/Images/Small`, scored every configuration against a
reference metric, and ranked them by within-block Spearman rho — within-block,
because the question an encoder asks is which setting is best for one texture,
not which texture is easier. A per-stage ablation then checked that each stage
of the metric was earning its place.

What it was fitted against matters more than how it was run:

* **SSIMULACRA2, never human ratings.** No opinion data is involved anywhere in
  this repository.
* **A different SSIMULACRA2 from the one validating the metric today.** The
  search scored against the [ic-metrics][icm] implementation at `57cf9b9`,
  vendored at the time and since removed; validation now uses the libjxl
  binaries. So the defaults and the numbers that currently justify them come
  from two implementations of the same metric.
* **One corpus, in-sample.** `Test/Images/Small` is both what the search fitted
  to and where the agreement tables score highest, which is not a coincidence.
* **Probably narrower than "Small" suggests.** `compare.py` enumerates 234
  pairs from `Test/Images/Small` today, not 204. 204 is exactly the LDR subset:
  the 17 images of `LDR-RGB`, `LDR-RGBA` and `LDRS-RGBA`, times two
  `-perceptual` modes, times six block sizes. That is arithmetic rather than
  evidence — the scripts are gone and cannot confirm it — but if it holds, the
  HDR and normal map paths were never in the fit at all.

The search itself is gone. Its scripts were written against a pre-rewrite
command line and had stopped running long before they were deleted, and
neither they nor their output were ever committed; `results/` holds the
comparison CSV and nothing else. Nothing here can re-run or audit the search,
so what justifies the defaults today is the agreement `compare.py` measures,
not the study that chose them.

Rebuilding the study on top of `compare.py` would retire every caveat above at
once. It is a separate job from the comparison itself, and `fetch_corpus.py` is
the groundwork for it: a rebuilt search has 858 in sample pairs to fit against
rather than 204, with greyscale and alpha coverage that did not previously
exist, and `Khronos` plus `HDRIHaven` still untouched to score the result.

[icm]: https://github.com/Ludicon/ic-metrics
