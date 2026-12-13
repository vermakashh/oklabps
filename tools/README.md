# Tooling

| Script | Purpose |
|---|---|
| `compare.py` | Round trips a corpus through astcenc and scores every pair four ways: astcenc's own PSNR/SSIM/mPSNR, the Oklab metric, SSIMULACRA2 and butteraugli. Writes one CSV row per pair. |
| `correlate.py` | Turns that CSV into the agreement tables: Spearman rho per image and pooled, the `-perceptual` A/B, and the normal map check against astcenc. |

Both reference metrics are the libjxl reference binaries, never a
reimplementation — the point of the exercise is to check the Oklab metric
against something independent of it:

```sh
brew install jpeg-xl          # provides ssimulacra2 and butteraugli_main

python3 tools/compare.py --astcenc /path/to/astcenc-native --out results/compare.csv
python3 tools/correlate.py results/compare.csv --per-set
```

`compare.py` leans on `oklab-export` to make the astcenc flows readable by the
reference tools, which only understand a display referred 2D sRGB image pair.
See the comparison section of the top level README for what that bridge does
and why its output can be trusted.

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

The search itself is gone. Its scripts were written against a pre-rewrite
command line and had stopped running long before they were deleted, and
neither they nor their output were ever committed; `results/` holds the
comparison CSV and nothing else. Nothing here can re-run or audit the search,
so what justifies the defaults today is the agreement `compare.py` measures,
not the study that chose them.

Rebuilding the study on top of `compare.py` would retire every caveat above at
once. It is a separate job from the comparison itself.

[icm]: https://github.com/Ludicon/ic-metrics
