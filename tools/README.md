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

The masking and pooling defaults in `src/oklab_metrics.h` came from a grid
search run by three scripts — `run_corpus.py`, `ablate.py` and `sweep.py` —
which no longer exist. They targeted a pre-rewrite command line that took
`<reference> <test>` with a `--srgb` / `--linear` flag, so they had stopped
running long before they were removed.

Their output is the part that mattered and it is still here:

| Artefact | What it holds |
|---|---|
| `results/small.csv` | The corpus the search scored against |
| `results/sweep.csv` | Every configuration tried, ranked by within-block rho |
| `results/sweep.log` | The search as it ran |
| `results/ablate.log` | The per-stage ablation |

Two things to carry whenever those defaults are cited. The search fitted to
SSIMULACRA2, never to human ratings. And the SSIMULACRA2 it fitted against was
the [ic-metrics][icm] implementation at `57cf9b9`, vendored at the time and
since removed, where validation today uses the libjxl binaries — so the
defaults and the numbers that currently justify them come from two different
implementations of the same metric.

Rebuilding the study on top of `compare.py` is a separate job from the
comparison itself.

[icm]: https://github.com/Ludicon/ic-metrics
