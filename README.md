# oklabps

**An Oklab based perceptual scorer engine for LDR linear / sRGB, greyscale,
HDR, alpha, 3D volumes and normal maps.**

A standalone engine. It speaks [astcenc][astcenc]'s flows and declarations, and was
built against [issue #846][issue], *Support perceptual metric reporting*.

`oklabps` takes the uncompressed source image, the astcenc round trip output,
and the same declarations you gave astcenc, and reports an Oklab based
perceptual error score in dB, where higher is better. One engine covers every
astcenc flow, and which stages run is decided by what you declare rather than
guessed from the pixels:

| Flow | Declared as | What the engine does with it |
|---|---|---|
| LDR linear | `-cl` | values taken as linear light |
| LDR sRGB | `-cs` | sRGB decoded to linear first |
| Greyscale, luminance + alpha | `-components 1` / `2` | chroma term drops to exactly zero |
| HDR | `-ch` / `-cH` | tone mapped exposure sweep, geometric mean |
| Alpha | measured, not declared | coverage aware low pass, pyramid and weighting |
| 3D volumes | `-zdim <n>` | per slice, pooled across the volume |
| Normal maps | `-normal` | angular error in degrees, no pyramid |

[Supported flows](#supported-flows) has the full matrix, including which of
these is checked against an independent reference and which is not — the alpha
term and the 3D path are implemented but validated by nothing, and that
distinction is kept explicit throughout.

The engine ships as a library, `oklab_core`, plus two binaries over it:
`oklab-score`, the scorer itself, and `oklab-export`, which exists only to feed
the reference metrics during validation. The metric
core carries no dependencies at all, so it can be read, tested and reasoned
about without the loader, the CLI or anything vendored.

[astcenc]: https://github.com/ARM-software/astc-encoder
[issue]: https://github.com/ARM-software/astc-encoder/issues/846

## What it measures

PSNR measures how far the decoded texels moved. It does not know that moving
green is more visible than moving blue, that error hidden inside a busy region
is less visible than the same error on a flat wall, or that a few badly broken
blocks matter more than the same error spread evenly. Those three facts are
what this metric adds:

1. **Oklab** — a perceptually uniform color space, so a unit of error means
   roughly the same amount of visible change wherever it lands.
2. **Contrast masking** — error is divided by `(1 + k * activity) ^ exp`, where
   activity is the Gaussian pooled gradient magnitude of the *reference* luma.
   Error next to high contrast detail is discounted.
3. **p-norm pooling** — the 1-norm reports average error and the 4-norm is
   dominated by the worst regions. Block artifacts are local, so the high order
   norm is what separates a block compressed image from a uniformly noisy one
   with the same mean error.

All of it runs over a 4 level pyramid, since artifacts that survive
downsampling are the ones that remain visible at viewing distance.

The headline `OkScore` is in dB, where **higher is better**, so it reads the
same direction as PSNR.

## Architecture

Three pieces, and one boundary that matters more than the others. The metric
core owns no I/O, no CLI and no third party code — everything that touches the
outside world sits on the other side of the line, which is what keeps the
scoring logic testable on its own.

```
        oklab-score                            oklab-export
      (the metric CLI)                        (validation only)
              │                                       │
              ├────────────────────┐                  │
              ▼                    ▼                  ▼
    ┌────────────────────┐   ┌─────────────────────────────────┐
    │   oklab_core       │   │           oklab_io              │
    │   the metric       │◄──│  decode, slice stacks, swizzle, │
    │                    │   │  slice naming, file formats     │
    │   image + profile  │   └─────────────────────────────────┘
    │   tone map         │                    │
    │   masking, pooling │                    ▼
    │   pyramid, HDR     │                stb_image
    │   normal path      │
    └────────────────────┘
              ▲                               ▲
              │                               │
    links against nothing      the only target that
    at all                     sees stb_image
```

Note which way the arrow points. `oklab_io` depends on `oklab_core`, never the
reverse: the metric is the thing that defines what an image is, and the loader
is one way of producing one. Four declarations sit on the core side of that
line because both halves need them —

| In `src/image_types.h` | Used by the metric for |
|---|---|
| the `image` type | slices, dimensions, channel count |
| `color_profile` / `profile_is_hdr` | choosing the LDR, HDR and alpha paths |
| `tone_map_hdr()` | the exposure sweep |
| `compute_hdr_exposure()` | resolving an automatic fstop range |

— and that header is deliberately the whole of what they share. It declares no
file I/O, so the metric cannot reach for any. The build checks this rather than
trusting it: `oklab_core` is linked against nothing, and adding a dependency to
it fails loudly rather than quietly.

### Scoring pipeline

```mermaid
flowchart TD
    A["source + test images"] --> B["declared params<br/>profile, zdim, normal, components, swizzle"]
    B --> C["load_image<br/>per slice decode, swizzle"]
    C --> D["linear light RGBA, one buffer per slice"]
    D --> E{"-normal?"}

    E -->|yes| N1["decode to unit normals"]
    N1 --> N2["angular error in degrees<br/>full resolution only, no pyramid"]
    N2 --> N3["mean / worst, plus masked 1-norm and 4-norm"]

    E -->|no| F["for each exposure in the mPSNR range"]
    F --> G["to_display<br/>tone map at this fstop, LDR passes through"]
    G --> H["for each pyramid scale"]
    H --> I["for each volume slice"]
    I --> J["linear sRGB to Oklab planes"]
    J --> K["activity field from reference luma<br/>built before any low pass"]
    K --> L["alpha aware low pass<br/>chroma heavily, luma optionally"]
    L --> M["per texel error<br/>masked luma, masked chroma, raw alpha<br/>color scaled by coverage"]
    M --> O["accumulate 1-norm, 4-norm, max"]
    O --> P["pool scales, equal weight"]
    P --> Q["geometric mean across exposures"]
    Q --> R["OkScore in dB"]
```

Two loop orders in there are load bearing and are explained where they live in
`src/oklab_metrics.cpp`: the activity field is built **before** the low pass, so masking
sees the detail that actually does the masking; and exposures are combined as a
**geometric** mean of per-exposure scores rather than one pooled bucket of
texel errors, so no single exposure can dominate the sweep.

### Validation pipeline

`oklab-score` is the thing under test, so nothing in this path is allowed to share
code with its scoring. The reference metrics are the libjxl binaries, and the
only thing they share with the scorer is the image loader — deliberately, so
that they see the same light rather than a second decoder's opinion of it.

```mermaid
flowchart LR
    S["source image"] --> AE["astcenc round trip"]
    AE --> T["test image"]
    AE -.->|"PSNR, SSIM, mPSNR"| CSV

    S --> PS["oklab-score"]
    T --> PS
    PS -->|"OkScore"| CSV["compare.py<br/>one CSV row per pair"]

    S --> PB["oklab-export"]
    T --> PB
    PB --> DISP["display referred sRGB slices<br/>one per volume slice, one per fstop"]
    DISP --> S2["ssimulacra2"]
    DISP --> BA["butteraugli_main"]
    S2 --> CSV
    BA --> CSV

    CSV --> CORR["correlate.py"]
    CORR --> OUT["agreement tables<br/>rho per image, rho pooled, -perceptual A/B"]
```

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

This builds four targets: `oklab_core`, the metric, which links against
nothing at all; `oklab_io`, the decoder, the only target that sees `stb_image`;
and the two command line tools over them. Nothing below is needed to score an
image.

### Requirements for the validation harness

`tools/compare.py` is the only part of this repo that reaches outside it. It
shells out to three external binaries, none of which are vendored here or
built by the CMake project:

| Tool | Comes from | Install | Used for |
|---|---|---|---|
| `astcenc` | [ARM's encoder][astcenc] | built from that repo | the round trip, plus its own PSNR, SSIM and mPSNR |
| `ssimulacra2` | libjxl | `brew install jpeg-xl` | reference metric |
| `butteraugli_main` | libjxl | `brew install jpeg-xl` | reference metric, the load bearing one |

Both references are deliberately the **upstream libjxl binaries rather than
reimplementations**, for the reason given under
[Comparison](#comparison-against-ssimulacra2-and-butteraugli): a
reimplementation would make the agreement partly circular. The harness never
links them. It runs them as subprocesses and parses stdout, so the only
contract is the command line.

Both libjxl binaries are looked up on `PATH`, so wherever the install put them
— Homebrew on either architecture, a distro package, a local build — they are
found without flags. Pass a path to override one, or to pin a specific build:

```sh
python3 tools/compare.py --astcenc /path/to/astcenc-native \
    --ssimulacra2 /usr/local/bin/ssimulacra2 \
    --butteraugli /usr/local/bin/butteraugli_main
```

`compare.py` resolves all five tools before it starts and refuses to run if any
is missing, listing every one it could not find together with how to install
it — a corpus run is long enough that discovering a missing binary one tool per
attempt is its own small tax.

The numbers published below came from **libjxl 0.11.1_3** and **astcenc
v6.0.0**. Neither reference binary accepts `--version` — both just print usage
— so a run cannot record which build produced it; `brew list --versions
jpeg-xl` is the only check available.

## Use

```sh
oklab-score <source> <test> <profile> [options]
```

`<source>` is the image you gave astcenc. `<test>` is what came back out.
Produce the pair with astcenc's test mode, which compresses and decompresses in
one step:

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

The luma / chroma / alpha split is the point of reporting it this way. When
`-perceptual` trades blue precision for green precision, that shows up here as
a luma column that improved and a chroma column that got worse, rather than as
a single number that went the wrong way.

## Why you have to declare the profile

The scorer never guesses what kind of image it was handed, because none of it
is recoverable from the pixels:

- A four channel file with an all-opaque alpha could be RGBA that happens to be
  opaque, or RGB that the loader padded.
- A two channel file could be normal map XY or luminance-alpha. Identical
  bytes, completely different correct scoring.
- A float file whose values all fall below 1.0 could be dark HDR content, or
  LDR in a float container.
- Sixteen PNGs in a folder could be a 16 slice volume or sixteen unrelated
  textures.

astcenc does not guess either — it requires the same flags. So `oklab-score` takes
them in the same spelling, and refuses to run without a profile.

The one property that **is** measured rather than declared is opacity, exactly
as `astcenccli_error_metrics.cpp` measures it: if every texel of the test image
is fully opaque, alpha is dropped from the score, so an opaque RGBA image is
not charged for alpha error that cannot exist.

### Alpha and coverage

On an image that does have coverage, color error is scaled by how visible the
texel is — by `max(reference alpha, test alpha)`, the maximum rather than the
reference so that color *revealed* by compression turning a transparent texel
opaque still counts in full. The alpha term itself is never scaled, because an
error in coverage is visible wherever it happens.

This has to reach further than the final weighting. The chroma low pass and the
pyramid downsample both mix neighboring texels, so without care the color
stored in empty space bleeds into the covered texels next to it before the
error is ever computed, and no weighting afterwards can take it back out. Both
are therefore alpha aware: the low pass filters premultiplied, and the
downsample averages color weighted by coverage while averaging alpha plainly.

The test is a pair of images that are identical everywhere alpha is above zero
and differ arbitrarily everywhere it is zero. A complete weighting has to call
them identical:

| | OkScore |
|---|---|
| terminal weighting only | 60.13 dB |
| weighting + alpha aware low pass and pyramid | **140.00 dB** (identical) |
| `-no-coverage` | 35.83 dB |

Pass `-no-coverage` for workflows that care about the color stored under zero
alpha — premultiplied pipelines, or anything relying on the bleed from bilinear
filtering and mip generation. With alpha opaque everywhere, every path above is
the identity, so opaque images score exactly as they did before any of this.

## Supported flows

Every astcenc flow is covered, reusing the paths the CLI already has. Which
stages run is decided entirely by what you declare, plus the one measured
property — opacity.

| Input type | Declared as | Decode | Exposures | Luma | Chroma | Alpha | Coverage weighting | Pyramid |
|---|---|---|:-:|:-:|:-:|:-:|:-:|:-:|
| LDR linear RGB | `-cl` | values taken as linear | 1 | ✓ | ✓ | — | n/a | 4 |
| LDR sRGB RGB | `-cs` | sRGB → linear | 1 | ✓ | ✓ | — | n/a | 4 |
| LDR RGBA, opaque | `-cl` / `-cs` | as above | 1 | ✓ | ✓ | — *(measured opaque)* | n/a | 4 |
| LDR RGBA, has coverage | `-cl` / `-cs` | as above | 1 | ✓ | ✓ | ✓ | **✓** | 4 |
| Greyscale, 1 component | `-components 1` | per profile | 1 | ✓ | — | — | n/a | 4 |
| Luminance + alpha, 2 component | `-components 2` | per profile | 1 | ✓ | — | ✓ | **✓** | 4 |
| HDR RGB + LDR alpha | `-ch` | float, or 8-bit as linear | **sweep** | ✓ | ✓ | ✓ *(LDR)* | **✓** | 4 |
| HDR RGBA | `-cH` | float, or 8-bit as linear | **sweep** | ✓ | ✓ | — *(no display mapping)* | — | 4 |
| 3D volume | add `-zdim <n>` | per slice | as profile | ✓ | ✓ | as profile | as profile | 4, **within a slice** |
| Normal map | add `-normal` | linear, never sRGB | 1 | *angular error, in degrees* | *n/a* | *n/a* | n/a | **none** on the angular path |

Reading the table:

- **Alpha** is scored only when the declared component count includes it, the
  test image is measured not fully opaque, and the profile gives it a display
  meaning. `-cH` is the exception: there alpha is HDR data rather than
  coverage, so it is excluded and cannot weight anything either.
- **Coverage weighting** rides on the same gate as the alpha term, so
  `-no-alpha` disables both and means "ignore the alpha channel entirely".
  `-no-coverage` disables only the weighting.
- **Exposures** is 1 for every LDR profile and a sweep for both HDR profiles.
  The sweep keys off the declared profile, never off what the file turned out
  to hold, so an 8-bit image declared `-ch` is still swept.
- **Pyramid** is 4 scales by default, and stops early rather than descending
  below 8 texels on either axis. It never crosses a volume slice, and it does
  not run at all on the normal map angular path, because a downsampled normal
  map is not a normal map.

What each flow can be *checked* against differs, and that is a property of the
reference metrics rather than of the scorer:

| Input type | Checked against |
|---|---|
| LDR linear / sRGB, greyscale | SSIMULACRA2 + butteraugli, 234 and 108 pairs |
| HDR | SSIMULACRA2 + butteraugli, per tone mapped exposure, 60 pairs |
| Color on an image with coverage | SSIMULACRA2 + butteraugli |
| **The alpha term itself** | **nothing — neither reference scores alpha** |
| **3D volumes** | **nothing — no corpus, and neither reference reads volumes** |
| Normal maps | astcenc's own angular error, exact to 2e-4 degrees |

### HDR

HDR runs the same exposure sweep that mPSNR and HDR SSIM already use: both
images are tone mapped at each fstop with `tone_map_hdr()`, scored, and
averaged. The exposure range is derived from the reference image's geometric
mean luminance by default, matching `compute_hdr_exposure()`, or set explicitly
with `-mpsnr <low> <high>`.

This reproduces astcenc's own choice. On `hdr-rgb-00.hdr`, astcenc reports
`mPSNR (RGB): 28.1198 dB (fstops -1 to +3)` and `oklab-score -th` independently
selects the same `-1 to 3` range.

Alpha is handled by profile rather than dropped wholesale: under `-ch` the
alpha channel really is display referred, so it is scored; under `-cH` it is
HDR and has no display mapping, so it is excluded. astcenc's SSIM drops alpha
for both. This is a deliberate, documented deviation.

### 3D volumes

`-zdim <n>` loads a slice stack. Note that **astcenc is asymmetric about slice
naming**: it reads input slices unpadded (`volume_0.png`) and writes output
slices zero padded to three digits (`volume_000.png`). A round trip therefore
produces a differently named stack from the one it consumed. `oklab-score` probes
for the unpadded form first and falls back to the padded form, resolving each
image independently, so an unpadded source scores against a padded output with
no extra flags:

```sh
astcenc -ts volume.png out.png 4x4x4 -medium -zdim 4   # reads volume_0..3, writes out_000..003
oklab-score volume.png out.png -ts -zdim 4
```

Scoring is per slice, as astcenc's SSIM is, with the per-texel statistics
accumulated across the whole volume before pooling. That matters for the
4-norm: pooling the volume as a whole is not the same as averaging per-slice
4-norms. The pyramid downsamples within a slice and never across slices.

### Normal maps

`-normal` scores by angular error, because the stored values are a direction
and not a color. The mean and worst angular errors reproduce astcenc's exactly:

```
astcenc:   Mean Angular Error: 0.9661 degrees   Worst Angular Error: 33.9147 degrees
oklab-score: Mean angular error: 0.9661 degrees   Worst angular error: 33.9147 degrees
```

On top of those, the masking and pooling stages are reused, with activity
measured on the reference normal field, giving masked 1-norm and 4-norm angular
errors. The color scores are still printed for continuity but are explicitly
labelled as not meaningful for a normal map.

Angular error is computed at full resolution only. A downsampled normal map is
not a normal map, so there is no pyramid on that path.

Normal maps are not sRGB encoded. Passing `-normal` with `-cs` prints a warning
and tells you to use `-cl`, because an sRGB decode would bend every angle and
silently disagree with astcenc.

## Verification

Checks run against `Test/Images/Small` round trips:

| Check | Result |
|---|---|
| Normal map mean / worst angular error vs astcenc | exact match |
| HDR auto exposure range vs astcenc | exact match (−1 to +3) |
| Identical images | 0 error, 140 dB (the `1e-7` floor) |
| `-zdim 1` vs plain 2D | identical to 4 decimal places |
| `-no-alpha` on an opaque image | no change, as it must be |
| `-no-alpha` on an image with coverage | 32.81 → 50.75 dB |
| `-components 1` | chroma term drops to exactly 0 |
| Images differing only under zero alpha | 140 dB, read as identical |
| Opaque images, before vs after the coverage work | bit identical |
| LDR scores, before vs after the per-exposure change | bit identical |
| 1x1, 3x5 non power of two, all black, fully transparent | scored, no NaN |
| Repeated runs on the same pair | byte identical output |
| Size mismatch, missing slice, bad swizzle, missing profile | clean error, exit 1 |

Flow matrix on `ldr-rgb-00` / `ldrs-rgba-00` / `ldr-xy-00` / `hdr-rgb-00` at
6x6 `-medium`:

| Flow | OkScore | Components | Alpha |
|---|---|---|---|
| LDR sRGB RGB | 52.81 dB | luma + chroma | opaque, not scored |
| LDR sRGB RGBA | 32.81 dB | luma + chroma + alpha | has coverage, scored |
| LDR linear XY | 58.37 dB | luma + chroma | opaque, not scored |
| HDR RGB + LDR A | 46.71 dB | luma + chroma | opaque, not scored |
| 3D, 4 slices, 4x4x4 | 36.96 dB | luma + chroma | opaque, not scored |

## Comparison against SSIMULACRA2 and butteraugli

A metric that nothing checks is just an opinion. The comparison harness scores
every round trip four ways on identical data — astcenc's own PSNR and SSIM, the
Oklab metric, SSIMULACRA2 and butteraugli — and reports whether they agree.

Both references are the **libjxl reference binaries**, not reimplementations:

```sh
brew install jpeg-xl          # provides ssimulacra2 and butteraugli_main

python3 tools/compare.py --astcenc /path/to/astcenc-native --out results/compare.csv
python3 tools/correlate.py results/compare.csv            # add --per-set to break it down
```

### How the bridge works

SSIMULACRA2 and butteraugli read one display referred 2D sRGB image pair and
nothing else. They have no idea what a volume, an exposure sweep, a linear
profile or a normal map is, so most astcenc flows cannot be handed to them
directly. `oklab-export` closes that gap by decoding with the **same loader oklab-score
uses** and writing out what the reference tools can read:

| Flow | What the reference tools get |
|---|---|
| LDR sRGB | the image unchanged |
| LDR linear | sRGB encoded, so their built-in assumption becomes true |
| HDR | one tone mapped image per fstop over the mPSNR range |
| 3D volume | one image per slice |

The exposure range is resolved once from the reference image and then forced
onto the distorted one, so both halves of a pair are tone mapped identically.

That the bridge adds nothing of its own is checkable on the one flow where an
untouched comparison exists. On an LDR sRGB pair, bridged and unbridged inputs
give **bit-identical** reference scores:

```
S2  original 76.42666724   bridged 76.42666724
BA  original  5.0787782669 bridged  5.0787782669
```

On the linear path the bridge does change the answer, which is the point of it:
the same pair declared `-tl` scores 75.91 instead of 76.43, because the
reference tools are no longer reading linear data as though it were sRGB.

### Results

234 pairs: 21 images across 5 flows, 6 block sizes, with and without
`-perceptual`, at `-medium`. 216 comparable, 18 normal map.

**Ranking agreement**, as Spearman rho. `rho (img)` ranks settings within one
image and then averages, which is the question an encoder actually asks.
`rho (pool)` ranks every row together and is mostly measuring which image is
hard to compress, not which setting is best.

| Metric | rho (img) vs S2 | rho (img) vs butteraugli | rho (pool) vs S2 |
|---|---|---|---|
| astcenc PSNR | 0.9592 | 0.9580 | 0.9396 |
| astcenc SSIM | 0.9620 | 0.9616 | 0.9388 |
| **OkScore** | **0.9942** | **0.9883** | 0.7795 |
| **Ok 4-norm** | **0.9961** | **0.9918** | 0.7649 |
| OkScore, alpha excluded | 0.9880 | 0.9841 | **0.9706** |

The Oklab metric ranks block sizes within an image better than PSNR or SSIM
against *both* references, which is the useful direction.

The pooled column needs its explanation rather than burying: the plain OkScore
scores 0.78 there, well below PSNR. That gap is entirely the alpha term.
Neither reference metric scores alpha at all, so on an image with coverage the
OkScore is being asked to agree about something the reference cannot see. Drop
alpha and the same metric goes to 0.971, above both astcenc metrics. It is a
bookkeeping difference, not a disagreement about color — which is also why the
alpha term remains unvalidated.

**The `-perceptual` A/B** is what issue #846 is really about. For each image and
block size, did the metric say `-perceptual` made the image better?

| Metric | says better | agrees with S2 | agrees with butteraugli |
|---|---|---|---|
| astcenc PSNR | 5/108 | 18/108 (17%) | 24/108 (22%) |
| astcenc SSIM | 15/101 | 18/101 (18%) | 25/101 (25%) |
| **OkScore** | 86/108 | **97/108 (90%)** | **91/108 (84%)** |
| **Ok 4-norm** | 92/108 | **103/108 (95%)** | **95/108 (88%)** |
| SSIMULACRA2 *(ref)* | 95/108 | — | 96/108 (89%) |
| butteraugli *(ref)* | 89/108 | 96/108 (89%) | — |

Read the bottom two rows first. **The two references only agree with each other
89% of the time**, which is the ceiling any third metric can realistically hit.
The Oklab 4-norm hits 95% with SSIMULACRA2 and 88% with butteraugli — inside
the band the two references occupy relative to each other.

Meanwhile astcenc's own metrics say `-perceptual` helped in 5 cases out of 108,
and agree with SSIMULACRA2 17% of the time. That is the reporting gap the issue
describes, measured: a user turns on `-perceptual`, the encoder tells them the
image got worse, and both independent perceptual references say it got better.

### Normal maps

Normal map rows are excluded from the agreement tables and reported separately.
SSIMULACRA2 and butteraugli model a human looking at a displayed color image,
and a normal map is never displayed, so a number from them there is not evidence
either way. Angular error is checked against astcenc instead, across all 18
rows:

```
Worst disagreement with astcenc: 0.000193 degrees
```

### Out of sample

The tuning was fitted on `Test/Images/Small`, so agreement there is partly a
measure of the fit. Two corpora that played no part in it:

| Corpus | Images | PSNR vs S2 | PSNR vs BA | OkScore vs S2 | OkScore vs BA |
|---|:-:|:-:|:-:|:-:|:-:|
| Small — in sample, 256px photos | 18 | 0.9592 | 0.9580 | 0.9946 | 0.9890 |
| **Khronos** — PBR game textures, 1024–2048px | 8 | 0.9607 | 0.9371 | **0.9939** | **0.9825** |
| **HDRIHaven** — HDR environment maps | 5 | 0.6448 | 0.6490 | **0.9832** | **0.9730** |

*(All four columns are Spearman rho (img). S2 is SSIMULACRA2, BA is
butteraugli 3-norm.)*

Khronos is the same story as Small with none of the fit: different content
(normal, metal-rough, emissive and occlusion maps rather than photographs) and
eight times the resolution, and the agreement does not move. The fixed four
level pyramid was the obvious thing to worry about at that size, and it does
not show: rho is 0.9930 on the 1024px images and 0.9965 on the 2048px ones.

HDRIHaven is the sharper result. **PSNR collapses on HDR** — 0.64 against both
references — while the Oklab metric holds at 0.976. Scoring an HDR image by one
number is exactly where a tone mapped exposure sweep is worth having, and it is
also where astcenc currently has least to say.

HDR used to be the weak spot on the `-perceptual` A/B, and finding that is what
fixed it. The metric originally poured every exposure of the sweep into one
pool of texel errors, which lets whichever exposure carries the largest
absolute error speak loudest — at a high fstop most of the frame is clipped to
white and its errors are tiny, at a low one it is nearly black. Each exposure
is now scored on its own and the scores combined as a geometric mean, so every
exposure gets genuinely equal say. That is also how the reference comparison
aggregates the same slices.

| HDRIHaven A/B | vs SSIMULACRA2 | vs butteraugli |
|---|---|---|
| one pool for all exposures | 73% | 80% |
| **per exposure, geometric mean** | **83%** | **90%** |
| Ok 4-norm, same pooling | **87%** | **93%** |
| *the two references, against each other* | *93%* | *93%* |

It also lifted HDR ranking from 0.9762 to 0.9832. An LDR image has one
exposure, where the change is the identity, so every LDR score is untouched.

### What this does and does not establish

It establishes that the Oklab metric tracks two independent perceptual
references across LDR linear, LDR sRGB, alpha and HDR flows, better than PSNR
or SSIM do, and that it reproduces their verdict on `-perceptual` where astcenc
does not. Butteraugli is the load bearing half of that, since it played no part
in the tuning; SSIMULACRA2 did, so agreement with it is partly circular.

It does not establish that any of the three is right. All three are models of a
viewer, and no human looked at any of these images. It also says nothing about
the alpha term or the 3D path, because neither reference can read them.

There is a sharper version of that caveat, and the correlations above look more
impressive than they are without it. **Both references are calibrated on a
different distortion class than ASTC.** Their subjective training sets are
image codec artifacts — JPEG, WebP, AVIF, JXL — which are DCT and wavelet
ringing, blur and banding. ASTC produces fixed grid blocking, partition seams
and endpoint quantization error. All three metrics are therefore extrapolating
on this content, and agreement under extrapolation is weaker evidence than
agreement in domain. It is still the best evidence available without opinion
scores, but it is not the same thing.

## Known limits

- **The tuning defaults are fitted, not derived.** They come from a grid search
  against SSIMULACRA2 over 204 round trip pairs from `Test/Images/Small`. That
  search was in-sample, and SSIMULACRA2 is itself a proxy — its training sets
  contain JPEG, blur and noise, not block compression. The defaults sit on a
  broad plateau rather than a sharp peak, and the untuned first guess already
  scored within 0.02 Spearman of the tuned one, but no human opinion data is
  involved anywhere. The butteraugli agreement below is the first evidence that
  is not circular, since butteraugli played no part in the tuning.
- **The 3D path is implemented and checked for self-consistency, not validated
  against a reference.** No 3D corpus exists in `Test/Images/Small`, and the 3D
  numbers above come from a volume synthesized out of four unrelated
  photographs, which is a plumbing test, not a quality test. Neither reference
  metric reads volumes either, so the comparison below has nothing to say here.
- **Neither reference metric scores alpha**, so the alpha term is still
  unvalidated even though the images carrying it now are. That is why the
  comparison reports the Oklab score twice, with and without alpha.
- **The alpha term dominates the score on any image with coverage.** Measured
  across the corpus, it takes **75–89%** of the 1-norm error budget — one
  channel out of four. The cause is structural rather than a bad weight: color
  error is divided by the masking term `(1 + k * activity) ^ exp`, often a
  large divisor, while alpha error is raw and unmasked, so the two are fused
  on different scales. This is what puts the plain OkScore at 0.78 pooled
  while the same metric with alpha excluded reaches 0.971.

  It is not fixable from here. Neither reference metric scores alpha, so
  calibrating the alpha term against them would only drive its weight to zero.
  Doing it honestly needs an alpha aware reference or human data. Until then,
  **`-no-alpha` is the number to use when comparing across a library**, and the
  default score is the one to use when ranking settings for one texture.
- Container formats (`.ktx`, `.ktx2`, `.dds`, `.astc`) and `.exr` are rejected
  rather than silently mishandled. Most of `Test/Images/Small`'s HDR and
  greyscale corpus is in those formats, which is why only `hdr-rgb-00.hdr`
  appears above.
- The multi-scale pyramid weights every scale equally. Nothing yet justifies a
  trained weighting.
- **The headline dB is not comparable between images**, for the alpha reason
  above. It ranks settings within one texture well and that is what an encoder
  asks, but pooled across images the plain OkScore sits at 0.78–0.84, so
  "texture A scored 45 dB and texture B scored 40 dB" does not mean A looks
  better. With `-no-alpha` it does, at 0.971.
- 31 images across all three corpora, one quality preset and one encoder build.
  The greyscale flow rests on a single image and the 3D flow on none.
- **The reference build is not recorded.** Neither `ssimulacra2` nor
  `butteraugli_main` reports a version, so nothing in `results/*.csv` ties a
  row to the libjxl build that produced it. Everything quoted here used libjxl
  0.11.1_3; a different build could move these numbers without anything in the
  repo noticing.

## Files

| File | Purpose |
|---|---|
| `src/oklab.h` | Oklab conversions and the sRGB transfer function |
| `src/image_types.h/.cpp` | The `image` struct, `color_profile`, the HDR tone map |
| `src/oklab_metrics.h/.cpp` | The metric: masking, pooling, pyramid, HDR sweep, normal path |
| `src/image_loader.h/.cpp` | Declared-profile loading, slice stacks, swizzles |
| `src/main.cpp` | The `oklab-score` CLI |
| `src/ldr_export_main.cpp` | The `oklab-export` CLI, which feeds the reference metrics |
| `tests/invariants.sh` | The regression checks |
| `tools/compare.py` | Runs the four way comparison over a corpus |
| `tools/correlate.py` | Turns that CSV into the agreement tables |
| `tools/README.md` | The validation harness, and where the tuning study's record lives |
| `results/` | Comparison CSV and reports, plus the earlier study |