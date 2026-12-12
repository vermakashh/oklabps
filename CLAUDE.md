# CLAUDE.md

Working notes for this repository. The README is the user facing document; this
file is the operational one.

## What this is

A standalone Oklab based perceptual error metric engine for ASTC compression
flows. It takes an uncompressed source, an astcenc round trip output and the
declarations given to astcenc, and reports a perceptual error score in dB.

It speaks astcenc's vocabulary deliberately — the same profile flags, the same
declared component counts, the same exposure sweep, the same normal map
convention — because the round trips it scores come out of astcenc and the
numbers have to be comparable against what astcenc already reports.

[ARM-software/astc-encoder#846](https://github.com/ARM-software/astc-encoder/issues/846),
*Support perceptual metric reporting*, is the use case it was built against.
Whether any of it is ever proposed upstream is a later question, to be looked
at if the approach is accepted. **It is not a design constraint today** — build
the engine on its own terms.

## Build and run

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Four targets. The two libraries are the layering, and the build enforces it:

| Target | Kind | Job |
|---|---|---|
| `oklab_core` | static lib | The metric. Links against nothing — no I/O, no stb |
| `oklab_io` | static lib | Decoding, declared as astcenc declares it. The only target that sees stb |
| `oklab-score` | binary | `oklab-score <source> <test> <profile> [options]` |
| `oklab-export` | binary | Writes display referred LDR images so SSIMULACRA2 and butteraugli can read astcenc flows |

**If a change makes `oklab_core` need a link library, the change is wrong.**

The build must stay warning free under `-Wall -Wextra`. Check it after changes:

```sh
rm -rf build && cmake -S . -B build -DCMAKE_BUILD_TYPE=Release >/dev/null \
  && cmake --build build 2>&1 | grep -iE "warn|error"
```

The astcenc binary used for round trips lives at
`/Users/akashverma/Documents/astc-encoder/build/Source/astcenc-neon`.

## Layout

```
src/
  oklab.h                   Oklab conversions, sRGB transfer function     | oklab_core
  image_types.h/.cpp        the image struct, color_profile, HDR tone map |
  oklab_metrics.h/.cpp      masking, pooling, pyramid, HDR sweep, normal  |
                            ..............................................+
  image_loader.h/.cpp       declared profile loading, slice stacks        | oklab_io
                            ..............................................+
  main.cpp                  oklab-score                                   | binaries
  ldr_export_main.cpp       oklab-export                                  |
tests/invariants.sh         the regression checks, runnable
tools/                      the validation harness, Python
extern/                     the two stb headers, nothing else
```

`src/` is flat; the layering lives in `CMakeLists.txt`, not in directories.
The right hand column is which target each file belongs to, and the build is
what enforces it: `oklab_core` links against nothing, so a dependency added to
the metric fails the build rather than passing review.

`image_types.h` exists so that the core never includes a header declaring file
I/O. It holds exactly what both sides need — `image`, `color_profile`,
`profile_is_hdr`, `tone_map_hdr`, `compute_hdr_exposure` — and nothing else.
Before it existed the metric included `image_loader.h` and so compiled against
`load_image()`, which contradicted the rule below.

**Never add a dependency to `oklab_metrics.*` or `oklab.h`.** Not stb, not the
reference metrics, nothing. The metric core stays testable on its own and free
of anything that drags in I/O; everything external belongs in the loader, the
CLI or the Python tooling. `extern/` holds only the two stb headers the
loader and the bridge need.

## Code style

Match astcenc exactly, not the style of anything vendored under `extern/`.

- **Tabs** for indentation.
- Doxygen `@brief` / `@param` / `@return` on every function in headers.
- `/* See header for documentation. */` above the definition in the `.cpp`.
- Braces on their own line; one parameter per line on multi-line signatures.
- `snake_case` for functions and variables, `snake_case` for structs too.
- Comments explain *why*, not what. The codebase has a habit of recording the
  reasoning behind a non-obvious choice inline — keep it.

## astcenc facts that cost real time

These are not documented upstream and are easy to rediscover the hard way.

1. **3D slice naming is asymmetric.** astcenc *reads* input slices unpadded
   (`vol_0.png`, `get_slice_filename()`) but *writes* output slices zero padded
   to three digits (`out_000.png`, `get_output_filename()`). A round trip
   renames the stack. The loader probes unpadded first, then padded, per image.
2. **The HDR tone map is pure gamma 2.2 plus a clamp**, so
   `pow(tone_map_hdr(v, f) / 255, 2.2)` is *exactly* `clamp(v * 2^f, 0, 1)`.
   Both the scorer and the bridge rely on this identity.
3. **`-perceptual` is silently ignored when `-normal` is set.** Running both
   modes produces bit identical output. `tools/compare.py` skips the duplicate.
4. **Opacity is measured, everything else is declared.** astcenc infers nothing
   about profile, depth or normal-ness from pixel data, and neither does this
   tool. `oklab-score` refuses to run without a profile for that reason. Do not add
   inference "for convenience".
5. `-normal` internally sets `swz_encode = rrrg` and `swz_decode = raz1`, so
   astcenc's output file is already swizzled. The metric compares the raw
   source against the post-decode-swizzle output.
6. **HDR-ness comes from the declared profile, never from the file.** An 8-bit
   image under `-ch` is legal and is still scored across the exposure sweep.
   `oklab-export` originally gated its sweep on `profile_is_hdr && img.is_hdr` and so
   wrote one image where `oklab-score` scored five — the two sides of the comparison
   answering different questions. Costs nothing on a `.hdr` input, which is why
   it survived a full corpus run unnoticed. Keep both gates keyed on the
   profile alone.

## Two design decisions not to undo

Both look like complications and both are load bearing. Each is guarded by an
invariant in the next section.

1. **Coverage awareness reaches into the filters, not just the final weight.**
   Scaling color error by alpha at the end is not enough: the chroma low pass
   and the pyramid downsample mix neighbors first, so color stored in empty
   space bleeds into covered texels before the error is computed. The low pass
   filters premultiplied (`blur_plane_weighted`) and the downsample averages
   color weighted by coverage. Terminal weighting alone scored an
   invisible-only difference at 60.13 dB; with the filters fixed it is 140.00.

2. **Exposures are scored separately and combined as a geometric mean.** One
   pool for the whole sweep lets whichever exposure carries the largest
   absolute error dominate — at a high fstop the frame is clipped to white and
   its errors are tiny, at a low one it is nearly black. Per exposure plus a
   geometric mean gives each exposure equal say, and matches how the reference
   comparison aggregates the same slices. It moved the HDR `-perceptual` A/B
   from 73%/80% to 83%/90% against a 93% reference-to-reference ceiling, and
   HDR ranking from 0.976 to 0.983. An arithmetic mean recovers only half of
   that, which is why `log_error`/`exp_error` exist.

## Regression checks

**Run this after any change to `oklab_core`:**

```sh
tests/invariants.sh
```

It checks seven things: the mean and worst angular error against astcenc's own
report, the HDR auto exposure range against astcenc's mPSNR line, identical
images scoring the `1e-7` floor at 140.0000 dB, an opaque image being untouched
by coverage weighting, `-zdim 1` matching a plain 2D run, and `-components 1`
zeroing chroma exactly. The astcenc cases skip with a notice rather than fail
if no encoder is found; pass `--astcenc <path>` to point it elsewhere.

Not yet in the harness and still worth checking by hand after metric changes:
1x1, non power of two and all-black inputs scoring without NaN, and the
invisible-difference case below.

**Note on the opaque row.** CLAUDE.md has long recorded `ldr-rgb-00` at 6x6 as
`52.8112, 0.00152763, 0.00304819, 0.04032056`. The local `astcenc-neon` v6.0.0
gives `52.8109, 0.001522, 0.003054, 0.040325` — deterministic across runs, so
this is an encoder build difference, not drift. The corpus result files are
named `astc_reference-6.0-avx2_*`, and NEON and AVX2 astcenc do not emit bit
identical compressed output. The harness therefore compares the score against
itself under `-no-alpha` rather than against a hard coded number, which holds
on either build.

Two invariants guard the alpha and HDR work, and both must stay exact:

- **Opaque images are untouched by coverage weighting.** With alpha 1
  everywhere the weighted blur, the coverage aware downsample and the terminal
  weight are all the identity. `ldr-rgb-00` at 6x6 must stay
  `52.8112, 0.00152763, 0.00304819, 0.04032056`.
- **LDR is untouched by the exposure change.** One exposure makes the
  geometric mean the identity, so the same row must hold after any change to
  the sweep pooling.
- **Invisible differences read as identical.** Two images equal wherever alpha
  is above zero and arbitrary where it is zero must score 140.0000 dB.

## Validation system

```sh
brew install jpeg-xl          # provides ssimulacra2 and butteraugli_main

python3 tools/compare.py --astcenc <astcenc> --corpus Test/Images/Small \
    --out results/compare.csv --work-dir <scratch>
python3 tools/correlate.py results/compare.csv --per-set
```

Rules for this part:

- **Reference metrics are always the libjxl binaries**
  (`/opt/homebrew/bin/ssimulacra2`, `/opt/homebrew/bin/butteraugli_main`),
  never a reimplementation. The point is independence from our own code.
- **Butteraugli is the load bearing reference.** It played no part in the
  tuning. SSIMULACRA2 was the tuning target, so agreement with it is partly
  circular — say so whenever quoting it.
- Pass `--work-dir` into the session scratchpad, never into the repo. Round
  trips and bridged slices are large and disposable.
- `results/*.csv` and `results/*_report*.txt` are committed artefacts of a run;
  `results/roundtrip/` and `build/` are gitignored.

Corpora, and which are in sample:

| Corpus | Content | In sample? |
|---|---|---|
| `Test/Images/Small` | 256px photos, 5 flows | **yes, tuning was fitted here** |
| `Test/Images/Khronos` | PBR game textures, 1024–2048px | no |
| `Test/Images/HDRIHaven` | HDR environment maps | no |
| `Test/Images/Kodak*` | empty, images never downloaded | — |

Quote out of sample numbers in preference to in sample ones.

## What is validated, and what is not

Be precise about this. The work only survives review if the claims are honest.

**Validated** — per-image Spearman rho vs both references: 0.9946 / 0.9890 in
sample, 0.9939 / 0.9825 on Khronos, 0.9832 / 0.9730 on HDRIHaven, against PSNR
at 0.96 / 0.96 / **0.64**. No resolution sensitivity (0.9930 at 1024px, 0.9965
at 2048px). Angular error and HDR auto exposure match astcenc exactly.

**Not validated:**

- The **alpha term**. Neither reference scores alpha at all.
- The **3D path**. No 3D corpus exists, and neither reference reads volumes.
  The only 3D numbers come from a volume synthesized out of unrelated photos,
  which is a plumbing test.
- The **tuning defaults** in `src/oklab_metrics.h`. Fitted in sample against SSIMULACRA2,
  no human opinion data anywhere.
- Anything about **absolute quality**. The dB is not comparable between images
  (pooled rho 0.78–0.83); it ranks settings within one texture.

**The caveat that undercuts all of the above**, and that must not be dropped
when quoting the numbers: both references are calibrated on a different
distortion class than ASTC. Their subjective training sets are image codec
artifacts — JPEG, WebP, AVIF, JXL — which are DCT and wavelet ringing, blur and
banding, not fixed grid blocking, partition seams and endpoint quantization.
All three metrics are extrapolating on this content. Agreement under
extrapolation is real evidence but weaker than it looks, and it is the reason
"validated" is the wrong word for any of this.

## Known defects and open work

1. **The alpha term takes 75–89% of the error budget** on any image with
   coverage. Structural, not a bad constant: color error is divided by the
   masking term while alpha error is raw, so the two are fused on different
   scales. It is why pooled rho is 0.78 with alpha and 0.971 without.
   **Not fixable from here** — calibrating the alpha weight against references
   that ignore alpha would only drive it to zero. Needs an alpha aware
   reference or human data. Until then `-no-alpha` is the cross-image number.
2. **The activity field is not coverage aware.** The low pass and the pyramid
   now are, but the masking field is still built from the raw reference luma,
   so a transparent neighbor can still mis-scale the masking at a covered
   texel. Second order — it mis-weights real error rather than inventing it,
   and the invisible-difference test still reads exactly identical — but it is
   the remaining asymmetry in the coverage work.
3. Container formats (`.ktx`, `.ktx2`, `.dds`, `.astc`) and `.exr` are rejected
   rather than mishandled, which is why most of the HDR and greyscale corpus
   cannot be scored.
4. The pyramid weights every scale equally. Nothing yet justifies otherwise.
5. The tuning study's scripts (`run_corpus.py`, `ablate.py`, `sweep.py`) were
   removed on 2026-12-13; they had targeted the pre-rewrite CLI and no longer
   ran. Their output survives in `results/small.csv`, `results/sweep.csv` and
   the two logs, which is the actual record. The SSIMULACRA2 they fitted
   against was [ic-metrics][icm] at `57cf9b9`, vendored at the time and since
   removed; validation today uses the libjxl binaries, so the defaults in
   `src/oklab_metrics.h` and the numbers that justify them come from two
   different implementations of the same metric.

[icm]: https://github.com/Ludicon/ic-metrics

## Claim discipline

This matters more than usual here, because every number in the repo is an
agreement number rather than a correctness number, and the difference is easy
to blur by accident. The readiness position, in one line each:

- **Solid** engineering-wise: deterministic, warning free, guarded by
  invariants, degenerate inputs handled, two defects found and fixed by probing.
- **Not verified**: agreement with two extrapolating models over 31 images, no
  human has looked at any of it.
- **Worth proposing as reporting**, which is what issue #846 asks for. Nothing
  downstream acts on the number, so being somewhat wrong is cheap, and the
  incumbent bar is low — astcenc's existing SSIM was never validated against
  ASTC artifacts or opinion scores either.

The two strongest results, and the ones to lead with, are not the 0.99
correlations. They are the places astcenc's current reporting actively
misleads: PSNR collapsing to 0.64 on HDR where this holds at 0.983, and
astcenc reporting that `-perceptual` made the image worse in 103 of 108 cases
while both references say it got better.

If you write a patch, an issue comment or a PR, do not claim any of these:

| Do not claim | Because |
|---|---|
| "validated", "perceptually accurate" | no opinion scores anywhere |
| the dB means something absolute | not comparable across images |
| alpha is handled correctly | the alpha term is validated by nothing |
| 3D volumes are covered | implemented, no corpus, no reference reads them |
| ready to drive encoder decisions | far higher bar than reporting |
| the tuning is justified | fitted, in sample, against one reference |

Maintainers respond better to "here is what this does and here is exactly where
it is unproven" than to a confident pitch they have to find the holes in. The
limitations are a feature of the writeup, not something to bury at the bottom.

## Standing rules

- **Never run `git commit` or `git push` here.** All git writes are the user's.
- Do not weaken a documented limitation to make a result look better. If a
  number is in sample, circular, or from a synthesized input, say so next to
  the number.
