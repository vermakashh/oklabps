# oklabps

An Oklab perceptual error metric for ASTC compression flows.

`oklabps` scores a compression round trip: give it the uncompressed source
image, the decompressed output, and the same flags you gave the encoder, and it
reports a perceptual error score in dB, where higher is better. One engine
covers LDR linear and sRGB, greyscale, HDR, alpha, 3D volumes and normal maps.

The flags are spelled as [astcenc][astcenc] spells them, so the scorer can be
dropped into an existing round trip without translating a command line.

[astcenc]: https://github.com/ARM-software/astc-encoder

## Features

- **Oklab error**, a perceptually uniform color space, so a unit of error means
  roughly the same amount of visible change wherever it lands.
- **Contrast masking** — error is divided by `(1 + k * activity) ^ exp`, where
  activity is the Gaussian pooled gradient magnitude of the reference luma.
- **p-norm pooling** — the 1-norm reports mean error, the 4-norm is dominated
  by the worst regions, which is where block artifacts live.
- **Multi-scale**, over a 4 level pyramid by default.
- **Split reporting** of the luma, chroma and alpha contributions, so a trade
  between them is visible instead of averaged away.
- **Coverage aware alpha**, including an alpha aware chroma low pass and
  pyramid downsample.
- **HDR** by tone mapped exposure sweep, scored per exposure and combined as a
  geometric mean.
- **Normal maps** by angular error in degrees.
- **No dependencies** in the metric core: it links against nothing, and only
  the loader sees `stb_image`.

## Building

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

CMake 3.17 and a C++17 compiler are the only requirements. The build produces
five targets:

| Target | What it is |
|---|---|
| `oklab_core` | The metric: masking, pooling, pyramid, HDR sweep, normal path. Links against nothing. |
| `oklab_io` | Image decoding and slice stack loading. The only target that sees `stb_image`. |
| `oklab-score` | The scorer. |
| `oklab-export` | Writes display referred images for the reference metrics used in validation. |
| `oklab-test` | Unit tests for `oklab_core`. Links `oklab_core` and nothing else. |

### Tests

```sh
./build/oklab-test                 # or, from the build directory, ctest
```

Sixty-odd tests, about ten milliseconds, no dependencies and no corpus: they
build the images they score in memory. `-DOKLABPS_BUILD_TESTS=OFF` leaves them
out. The separate regression gate that holds the scorer to the committed CSVs
in `results/` is [tools/README.md][tools].

[docs/architecture.md][arch] has the layout and the scoring and validation
pipelines. [docs/ci.md][ci] has what is tested automatically, and what each
tier of testing can and cannot catch.

[arch]: docs/architecture.md
[ci]: docs/ci.md

## Usage

```sh
oklab-score <source> <test> <profile> [options]
```

`<source>` is the image given to the encoder, `<test>` is what came back out.
astcenc's test mode produces the pair in one step:

```sh
astcenc -ts input.png roundtrip.png 6x6 -medium
oklab-score input.png roundtrip.png -ts
```

```
Oklab perceptual metrics
========================

    Image size:               256x256x1
    Color profile:            LDR sRGB
    Components scored:        4 (luma + chroma)
    Alpha:                    fully opaque, not scored

    OkScore:                    52.8109 dB
    Ok error (1-norm):         0.001522
    Ok error (4-norm):         0.003054
    Ok error (max):            0.040325
    Luma error (1-norm):       0.001284 ( 68.1%)
    Chroma error (1-norm):     0.000602 ( 31.9%)
    Alpha error (1-norm):      0.000000 (  0.0%)

    Per scale:
      0:   256x256    1-norm  0.003278  4-norm  0.006573  max  0.040325
      1:   128x128    1-norm  0.001669  4-norm  0.003467  max  0.019911
      2:    64x64     1-norm  0.000761  4-norm  0.001473  max  0.006856
      3:    32x32     1-norm  0.000382  4-norm  0.000701  max  0.002421
```

### Options

A profile is required. Each one is accepted in the compress, test and decompress
spellings, so the astcenc command line can be reused verbatim.

| Profile | Meaning |
|---|---|
| `-cl` / `-tl` / `-dl` | LDR, linear encoded |
| `-cs` / `-ts` / `-ds` | LDR, sRGB encoded |
| `-ch` / `-th` / `-dh` | HDR RGB with an LDR alpha channel |
| `-cH` / `-tH` / `-dH` | HDR RGBA |

| Image declaration | Meaning |
|---|---|
| `-zdim <int>` | Volume depth; loads a slice stack |
| `-normal` | Score as a normal map, by angular error |
| `-components <1-4>` | Components to score; defaults to the file's |
| `-esw` / `-dsw <swizzle>` | Swizzle applied to the source / test image |
| `-mpsnr <low> <high>` | HDR exposure range; default is auto |
| `-no-alpha` | Exclude alpha even if the image has coverage |
| `-no-coverage` | Charge color error under zero alpha in full |

| Tuning | Default |
|---|---|
| `--scales <int>` | 4 |
| `--sigma-luma` / `--sigma-chroma` / `--sigma-mask` | 0.0 / 1.5 / 2.0 |
| `--mask-k-luma` / `--mask-k-chroma` / `--mask-exp` | 96.0 / 32.0 / 0.75 |
| `--w-luma` / `--w-chroma` / `--w-alpha` | 1.0 / 1.0 / 1.0 |

| Output | Meaning |
|---|---|
| `--csv` | One CSV row instead of a report |
| `--csv-header` | The CSV header row, then exit |
| `--error-map <path>` | Write a PNG error map of slice 0 |
| `--help` | Print usage |

A swizzle is four characters from `r`, `g`, `b`, `a`, `0`, `1` and `z`, where
`z` reconstructs the third component of a unit normal.

### Input formats

Whatever `stb_image` reads — PNG, JPEG, TGA, BMP — plus Radiance `.hdr`,
which is taken as linear light. Container formats
(`.ktx`, `.ktx2`, `.dds`, `.astc`) and `.exr` are rejected rather than silently
mishandled.

## Supported flows

Which stages run is decided by what is declared, plus one measured property:
if every texel of the test image is fully opaque, alpha is dropped from the
score.

| Input type | Declared as | Decode | Exposures | Luma | Chroma | Alpha | Coverage | Pyramid |
|---|---|---|:-:|:-:|:-:|:-:|:-:|:-:|
| LDR linear RGB | `-cl` | values taken as linear | 1 | ✓ | ✓ | — | n/a | 4 |
| LDR sRGB RGB | `-cs` | sRGB → linear | 1 | ✓ | ✓ | — | n/a | 4 |
| LDR RGBA, opaque | `-cl` / `-cs` | as above | 1 | ✓ | ✓ | — | n/a | 4 |
| LDR RGBA, has coverage | `-cl` / `-cs` | as above | 1 | ✓ | ✓ | ✓ | ✓ | 4 |
| Greyscale | `-components 1` | per profile | 1 | ✓ | — | — | n/a | 4 |
| Luminance + alpha | `-components 2` | per profile | 1 | ✓ | — | ✓ | ✓ | 4 |
| HDR RGB + LDR alpha | `-ch` | float, or 8-bit as linear | sweep | ✓ | ✓ | ✓ | ✓ | 4 |
| HDR RGBA | `-cH` | float, or 8-bit as linear | sweep | ✓ | ✓ | — | — | 4 |
| 3D volume | add `-zdim <n>` | per slice | as profile | ✓ | ✓ | as profile | as profile | 4, within a slice |
| Normal map | add `-normal` | linear, never sRGB | 1 | angular error | n/a | n/a | n/a | none |

The pyramid stops early rather than descending below 8 texels on either axis,
never crosses a volume slice, and does not run on the normal map angular path.

Nothing is inferred from the pixels. A four channel file with an opaque alpha
could be RGBA or padded RGB; a two channel file could be normal map XY or
luminance-alpha; a float file below 1.0 could be dark HDR or LDR in a float
container; sixteen PNGs could be a volume or sixteen textures. The scorer
refuses to run without a profile.

### Alpha and coverage

Color error is scaled by `max(reference alpha, test alpha)`, so color revealed
by compression turning a transparent texel opaque still counts in full. The
alpha term itself is never scaled.

The chroma low pass and the pyramid downsample are alpha aware as well: the low
pass filters premultiplied, and the downsample averages color weighted by
coverage while averaging alpha plainly. On a pair of images that are identical
wherever alpha is above zero and differ arbitrarily where it is zero:

| | OkScore |
|---|---|
| terminal weighting only | 60.13 dB |
| weighting plus alpha aware low pass and pyramid | **140.00 dB** (identical) |
| `-no-coverage` | 35.83 dB |

`-no-coverage` is for workflows that care about the color stored under zero
alpha — premultiplied pipelines, or anything relying on bilinear and mip
bleed. With alpha opaque everywhere, every path above is the identity.

### HDR

Both images are tone mapped at each fstop, scored, and the per-exposure scores
combined as a geometric mean. The range is derived from the reference image's
geometric mean luminance by default, or set with `-mpsnr <low> <high>`. On
`hdr-rgb-00.hdr` the auto range matches astcenc's mPSNR range, `-1 to +3`.

Alpha is handled by profile: under `-ch` it is display referred and scored,
under `-cH` it is HDR data with no display mapping and is excluded.

### 3D volumes

`-zdim <n>` loads a slice stack. astcenc reads input slices unpadded
(`volume_0.png`) and writes output slices zero padded (`volume_000.png`), so
the scorer probes for the unpadded form first and falls back to the padded
form, resolving each image independently:

```sh
astcenc -ts volume.png out.png 4x4x4 -medium -zdim 4
oklab-score volume.png out.png -ts -zdim 4
```

Scoring is per slice, with per-texel statistics accumulated across the whole
volume before pooling, which is not the same as averaging per-slice 4-norms.

### Normal maps

`-normal` scores by angular error, since the stored values are a direction and
not a color. The masking and pooling stages still run, giving masked 1-norm and
4-norm angular errors, with activity measured on the reference normal field.
Color scores are printed but labelled as not meaningful.

Angular error is computed at full resolution only. Normal maps are not sRGB
encoded, so `-normal` with `-cs` warns and points at `-cl`.

## Results

Validation scores every round trip four ways on identical data — astcenc's own
PSNR and SSIM, the Oklab metric, SSIMULACRA2 and butteraugli — and reports
whether they agree. The corpus is 88 images in five sets, 996 comparable pairs
plus 30 normal map pairs, at `-medium` across six block sizes with and without
`-perceptual`. CSVs are in [`results/`](results).

`Test/Images/Small` is the set the defaults were fitted on. Everything else is
out of sample.

### Ranking agreement

Spearman rho on `Test/Images/Small`, 216 comparable pairs. `rho (img)` ranks
settings within one image and then averages, which is the question an encoder
asks; `rho (pool)` ranks every row together.

| Metric | rho (img) vs S2 | rho (img) vs butteraugli | rho (pool) vs S2 |
|---|---|---|---|
| astcenc PSNR | 0.9592 | 0.9580 | 0.9396 |
| astcenc SSIM | 0.9620 | 0.9616 | 0.9388 |
| **OkScore** | **0.9942** | **0.9883** | 0.7795 |
| **Ok 4-norm** | **0.9961** | **0.9918** | 0.7649 |
| OkScore, alpha excluded | 0.9880 | 0.9841 | **0.9706** |

### Out of sample

| Corpus | Images | Pairs | PSNR vs S2 | PSNR vs BA | OkScore vs S2 | OkScore vs BA |
|---|:-:|:-:|:-:|:-:|:-:|:-:|
| Small — in sample, 256px photos | 18 | 216 | 0.9592 | 0.9580 | 0.9946 | 0.9887 |
| Kodak — 768×512 photographs | 24 | 288 | 0.9580 | 0.9627 | **0.9980** | **0.9950** |
| Kodak — the same images as greyscale | 24 | 288 | 0.9913 | 0.9988 | 0.9913 | 0.9983 |
| KodakSim — photographs carrying alpha | 4 | 48 | 0.9580 | 0.9580 | **1.0000** | **1.0000** |
| Khronos — PBR game textures, 1024–2048px | 8 | 96 | 0.9607 | 0.9371 | **0.9939** | **0.9825** |
| HDRIHaven — HDR environment maps | 5 | 60 | 0.6448 | 0.6490 | **0.9832** | **0.9748** |

All columns are Spearman rho (img); S2 is SSIMULACRA2, BA is butteraugli
3-norm. Out of sample evidence is 61 images and 780 pairs against 18 and 216 in
sample, with no refitting.

Two rows are worth reading closely. On HDR, PSNR falls to 0.64 against both
references while the Oklab metric holds at 0.98. On greyscale the two are level
against SSIMULACRA2 and PSNR is very slightly ahead against butteraugli — strip
chroma and most of what this metric models is gone, so **on greyscale there is
no measured reason to prefer it over PSNR**.

Resolution does not move the result: on Khronos, rho is 0.9930 on the 1024px
images and 0.9965 on the 2048px ones, with the same fixed four level pyramid.

### The `-perceptual` A/B

For each image and block size, did the metric say `-perceptual` made the image
better? On `Test/Images/Small`:

| Metric | says better | agrees with S2 | agrees with butteraugli |
|---|---|---|---|
| astcenc PSNR | 5/108 | 18/108 (17%) | 24/108 (22%) |
| astcenc SSIM | 15/101 | 18/101 (18%) | 25/101 (25%) |
| **OkScore** | 86/108 | **97/108 (90%)** | **91/108 (84%)** |
| **Ok 4-norm** | 92/108 | **103/108 (95%)** | **95/108 (88%)** |
| SSIMULACRA2 *(ref)* | 95/108 | — | 96/108 (89%) |
| butteraugli *(ref)* | 89/108 | 96/108 (89%) | — |

The two references agree with each other 89% of the time, which is the
practical ceiling. The same question out of sample, with that ceiling in the
middle column:

| Corpus | refs agree with each other | OkScore vs S2 | OkScore vs BA |
|---|:-:|:-:|:-:|
| Small — in sample | 89% | 90% | 84% |
| Kodak | 83% | **87%** | **92%** |
| KodakSim | 100% | **100%** | **100%** |
| Khronos | 77% | **88%** | **90%** |

astcenc's own metrics say `-perceptual` helped in 0 of 288 Kodak cases and 0 of
48 Khronos cases.

### Alpha

Every corpus carrying alpha reproduces the same inversion, which is why the
score is reported twice:

| Corpus | `ok_score_db` img / pool | `-no-alpha` img / pool |
|---|:-:|:-:|
| Small | **0.9946** / 0.7791 | 0.9883 / **0.9706** |
| KodakSim | **1.0000** / 0.9915 | 0.9860 / **0.9933** |
| Khronos | **0.9939** / 0.8353 | 0.9869 / **0.9205** |

The default score ranks settings within one texture better; `-no-alpha` ranks
across a library better.

### Normal maps

Normal map rows are reported separately, since SSIMULACRA2 and butteraugli
model a human looking at a displayed color image. Angular error is checked
against astcenc instead, across all 18 rows:

```
astcenc:     Mean Angular Error: 0.9661 degrees   Worst Angular Error: 33.9147 degrees
oklab-score: Mean angular error: 0.9661 degrees   Worst angular error: 33.9147 degrees

Worst disagreement with astcenc: 0.000193 degrees
```

### Self-consistency

| Check | Result |
|---|---|
| Identical images | 0 error, 140 dB (the `1e-7` floor) |
| `-zdim 1` vs plain 2D | identical to 4 decimal places |
| `-no-alpha` on an opaque image | no change |
| `-no-alpha` on an image with coverage | 32.81 → 50.75 dB |
| `-components 1` | chroma term drops to exactly 0 |
| Images differing only under zero alpha | 140 dB, read as identical |
| 1x1, 3x5, all black, fully transparent | scored, no NaN |
| Repeated runs on the same pair | byte identical output |
| Size mismatch, missing slice, bad swizzle, missing profile | clean error, exit 1 |

## Validation harness

`tools/compare.py` is the only part of the repository that reaches outside it.
It shells out to three external binaries, none vendored here or built by the
CMake project:

| Tool | Comes from | Install |
|---|---|---|
| `astcenc` | [ARM's encoder][astcenc] | built from that repository |
| `ssimulacra2` | libjxl | `brew install jpeg-xl` |
| `butteraugli_main` | libjxl | `brew install jpeg-xl` |

Both references are the upstream libjxl binaries rather than
reimplementations, run as subprocesses with their stdout parsed, so the only
contract is the command line. They are looked up on `PATH`, and `compare.py`
resolves every tool before it starts and lists any it cannot find.

```sh
python3 tools/fetch_corpus.py                             # needs numpy and Pillow
python3 tools/compare.py --astcenc /path/to/astcenc-native --out results/compare.csv
python3 tools/correlate.py results/compare.csv --per-set
```

SSIMULACRA2 and butteraugli read one display referred 2D sRGB image pair and
nothing else, so `oklab-export` decodes with the same loader `oklab-score` uses
and writes what they can read: sRGB images unchanged, linear images sRGB
encoded, HDR images one tone mapped image per fstop, volumes one image per
slice. On an LDR sRGB pair, bridged and unbridged inputs give bit-identical
reference scores:

```
S2  original 76.42666724   bridged 76.42666724
BA  original  5.0787782669 bridged  5.0787782669
```

The published numbers came from libjxl 0.11.1_3 and astcenc v6.0.0.
`Test/Images/Kodak` and `Test/Images/KodakSim` are downloaded by
`tools/fetch_corpus.py`; the other corpora are in the repository.
[tools/README.md][tools] has the details.

[tools]: tools/README.md

## Limitations

- **The tuning defaults are fitted, not derived.** They come from a grid search
  against SSIMULACRA2 over round trip pairs from `Test/Images/Small`, in
  sample, with no human opinion data anywhere. SSIMULACRA2's own training sets
  contain JPEG, blur and noise rather than block compression. The defaults sit
  on a broad plateau, and the untuned first guess scored within 0.02 Spearman
  of the tuned one. The search scripts and output do not survive in this
  repository.
- **Neither reference metric scores alpha**, so the alpha term is unvalidated,
  which is why the score is reported both with and without it.
- **The alpha term dominates the score on any image with coverage**, taking
  75–89% of the 1-norm error budget. Color error is divided by the masking
  term while alpha error is raw and unmasked, so the two are fused on different
  scales. Use `-no-alpha` when comparing across a library, and the default
  score when ranking settings for one texture.
- **The headline dB is not comparable between images**, for the same reason:
  pooled across images the plain OkScore sits at 0.78–0.84, and 0.971 with
  `-no-alpha`.
- **The 3D path is checked for self-consistency only.** No 3D corpus exists,
  and neither reference metric reads volumes.
- **The multi-scale pyramid weights every scale equally.** Nothing yet
  justifies a trained weighting.
- Results cover one quality preset (`-medium`) and one encoder build
  (astcenc v6.0.0).

## Repository layout

| Path | Purpose |
|---|---|
| `src/oklab.h` | Oklab conversions and the sRGB transfer function |
| `src/image_types.h/.cpp` | The `image` struct, `color_profile`, the HDR tone map |
| `src/oklab_metrics.h/.cpp` | The metric: masking, pooling, pyramid, HDR sweep, normal path |
| `src/image_loader.h/.cpp` | Declared-profile loading, slice stacks, swizzles |
| `src/main.cpp` | The `oklab-score` CLI |
| `src/ldr_export_main.cpp` | The `oklab-export` CLI |
| `Test/UnitTest/` | Unit tests for `oklab_core` |
| `Test/oklab_test_functional.py` | Functional tests for the two CLIs |
| `tools/` | Corpus download, the comparison harness and the regression gate |
| `docs/architecture.md` | Layout, and the scoring and validation pipelines |
| `docs/ci.md` | The test tiers, the build matrix, and what CI leaves out |
| `results/` | Comparison CSVs |
| `.github/workflows/` | Build, test and lint CI |

## License

Copyright 2026 Akash Verma.

Apache License, Version 2.0. See [LICENSE](LICENSE).

Third-party material keeps its own terms, listed in [NOTICE](NOTICE): the
vendored stb headers (MIT or public domain), `tools/fetch_corpus.py` (adapted
from Arm's astcenc script, Apache-2.0), and the test corpora (CC0 for HDRI
Haven, MIT for Khronos). The Kodak photographs are downloaded rather than
committed.
