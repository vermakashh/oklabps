# oklabps architecture

How the engine is put together, and why it is split the way it is. Two static
libraries, two binaries, and one boundary that the build enforces rather than
trusts. For what the metric measures and how well it agrees with anything, see
the [README](../README.md); this document is only about the shape of the code.

## The boundary

The metric core owns no I/O, no CLI and no third party code. Everything that
touches the outside world sits on the other side of the line, which is what
keeps the scoring logic readable and testable on its own.

```mermaid
flowchart TD
    SCORE["oklab-score<br/>src/main.cpp"]
    EXPORT["oklab-export<br/>src/ldr_export_main.cpp"]
    IO["oklab_io<br/>decode, slice stacks, swizzle,<br/>slice naming, file formats"]
    CORE["oklab_core<br/>image + profile, tone map,<br/>masking, pooling, pyramid,<br/>HDR sweep, normal path"]
    STB["extern/<br/>stb_image, stb_image_write"]

    SCORE --> IO
    EXPORT --> IO
    IO --> CORE
    IO --> STB

    CORE -.- NOTE["links against nothing at all"]
```

Arrows read *depends on*. The one to watch is `oklab_io --> oklab_core`, never
the reverse: the metric is the thing that defines what an image is, and the
loader is one way of producing one. `oklab_core` has no outgoing edge, and that
absence is the whole design — it is the invariant the `CMakeLists.txt` comment
states and the link line checks. **If a change makes `oklab_core` need a link
library, the change is wrong.**

| File | Target | Job |
|---|---|---|
| `src/oklab.h` | `oklab_core` | Oklab conversions, sRGB transfer function; header only |
| `src/image_types.h/.cpp` | `oklab_core` | The `image` struct, `color_profile`, the HDR tone map |
| `src/oklab_metrics.h/.cpp` | `oklab_core` | Masking, pooling, pyramid, HDR sweep, normal path |
| `src/image_loader.h/.cpp` | `oklab_io` | Declared-profile loading, slice stacks, swizzles |
| `src/external.cpp` | `oklab_io` | The single translation unit that compiles stb |
| `src/main.cpp` | `oklab-score` | The scorer CLI |
| `src/ldr_export_main.cpp` | `oklab-export` | Display referred export, for the reference metrics |

`src/` is deliberately flat. The layering lives in `CMakeLists.txt`, not in
directories, so the compiler is what rejects a violation.

### Where stb actually sits

`src/external.cpp` is the only place that defines `STB_IMAGE_IMPLEMENTATION`
and `STB_IMAGE_WRITE_IMPLEMENTATION`, so the vendored code is compiled exactly
once, in one quarantined file that can be configured or have its warnings
silenced without loosening `-Wall -Wextra` on our own sources. astcenc does the
same thing in `astcenccli_image_external.cpp`.

The vendored headers are stb_image v2.34 and stb_image_write v1.19, by Sean
Barrett, taken under the MIT alternative of their dual license. `external.cpp`
carries the attribution, and the license block at the end of each header
travels with the file.

Owning the implementation is not the same as being the only file that includes
the headers, and it is worth being exact about which. Both binaries also carry
`extern/` on their include path and call `stbi_write_png` directly —
`oklab-score` for its optional error map, `oklab-export` for the slices it
hands the reference metrics — taking declarations from the header and symbols
from `oklab_io`. So the rule the build enforces is narrower, and more useful,
than "only `oklab_io` sees stb": **`oklab_core` sees nothing at all.**

## What the core and the loader share

Five declarations sit on the core side of the line because both halves need
them. They live in `src/image_types.h`, which exists for exactly this reason:

| In `src/image_types.h` | Used by the metric for |
|---|---|
| the `image` type | slices, dimensions, channel count |
| `color_profile` | choosing the LDR, HDR and alpha paths |
| `profile_is_hdr()` | the same, as a predicate |
| `tone_map_hdr()` | the exposure sweep |
| `compute_hdr_exposure()` | resolving an automatic fstop range |

That header is deliberately the whole of what they share, and it declares no
file I/O, so the metric cannot reach for any. Before it existed the metric
included `image_loader.h` and so compiled against `load_image()`, which is the
contradiction it was added to remove.

## Scoring pipeline

```mermaid
flowchart TD
    A["source + test images"] --> B["declared params<br/>profile, zdim, components, normal"]
    B --> C["load_image<br/>per slice decode, declared swizzle"]
    C --> D["linear light RGBA, one buffer per slice"]

    D --> NM["-normal: additionally<br/>decode_normal at full resolution<br/>angular error in degrees, no pyramid<br/>mean, worst, masked 1-norm and 4-norm"]

    D --> F["for each exposure in the fstop range<br/>LDR has exactly one"]
    F --> G["for each pyramid scale, up to 4"]
    G --> H["for each volume slice"]
    H --> I["to_display<br/>tone map at this fstop; LDR passes through"]
    I --> J["to_oklab_planes<br/>linear sRGB to L, a, b, alpha"]
    J --> K["activity_field from the reference luma<br/>built before any low pass"]
    K --> L["contrast sensitivity low pass<br/>chroma heavily, luma optionally<br/>alpha weighted when coverage is on"]
    L --> M["per texel error<br/>masked luma, masked chroma, raw alpha<br/>color scaled by max coverage"]
    M --> N["accumulate 1-norm, 4-norm, max"]
    N --> X["downsample2, coverage aware<br/>next scale"]
    X --> G
    N --> P["pool scales, equal weight"]
    P --> Q["geometric mean across exposures"]
    Q --> R["OkScore in dB<br/>-20 log10 of the mean of the 1-norm and 4-norm"]
```

Four things in there are load bearing, and each is explained where it lives in
`src/oklab_metrics.cpp`:

- **The activity field is built before the low pass**, so masking sees the
  detail that actually does the masking rather than a blurred version of it.
- **Exposures are combined as a geometric mean** of per-exposure scores rather
  than one pooled bucket of texel errors, so no single exposure can dominate
  the sweep. With one exposure it is the identity, which is why every LDR
  score is untouched by it.
- **The pyramid downsamples linear light.** `to_display` runs inside the scale
  loop, not before it, so tone mapping is applied to each scale after the
  downsample rather than once at full resolution.
- **`-normal` adds a path, it does not replace one.** The angular error is
  measured at full resolution with no pyramid, and the whole color pipeline
  still runs underneath it. `oklab-score` prints both, and says in its own
  output that the color scores are there for continuity and the angular error
  is the number that means something for a normal map.

Two details the diagram rounds off: the pyramid is up to four scales but stops
early once a level would fall below 8 texels on either axis, and the dB
conversion floors the error at `1e-7`, which is the 140.0000 dB an identical
pair scores.

## Unit tests

`Test/UnitTest/` holds the tests for `oklab_core`, built by default and run
with `ctest` or by running `build/oklab-test` directly. They take about ten
milliseconds, so there is no reason not to run them on every build.

There is no test framework. `Test/UnitTest/test_harness.h` is a hundred lines
of `TEST()` and `CHECK_*`, shaped like the gtest macros astcenc uses so that
swapping to gtest later is mechanical, and written here rather than fetched
because `oklab_core` links against nothing. A framework pulled in at configure
time would make the one target that must stay dependency free the only one
that cannot be built offline.

That invariant is also what the test binary checks by existing. Its link line
is `oklab_core` and nothing else, so the tests reach the metric without a
decoder, a CLI or a framework in the way, and the day the core grows a
dependency is the day this stops linking.

### What belongs here and what belongs in the regression gate

A perceptual metric has no ground truth, so almost nothing here asserts that a
score is correct. The split is:

| Tier | Answers | Breaks when |
|---|---|---|
| `Test/UnitTest/` | Does the code still hold its properties? | A refactor changes behaviour |
| `tools/check_regression.py` | Does it still produce the same numbers? | Any change at all, tuning included |

`src/oklab.h` is the exception and gets real conformance tests, because Oklab
and the sRGB transfer function are both published. The primaries are checked
against Ottosson's values, and the whole conversion is checked a second time
against an independent two step route — the IEC sRGB-to-XYZ matrix followed by
Ottosson's XYZ-to-LMS matrix — so that a typo in the fused nine constants in
`oklab.h` cannot hide behind the same typo in the test.

Everything else is a property that has to hold whatever the tuning says:

- An image scored against itself is exactly 140 dB, at every scale and across
  an HDR sweep.
- The norms stay ordered, `1-norm <= 4-norm <= max`, pooled and per scale.
- More damage never scores better.
- A low pass leaves a constant alone, which is what a kernel summing to one
  means and the only way the normalization is observable from outside.
- A flat field pools to a single number, because its mean, its 4-norm and its
  worst texel are the same texel.
- The declared context — components, profile, fstop range, coverage gating —
  arrives in the result it claims to describe, and opacity is measured from
  the test image rather than believed from the channel count.
- The shapes a corpus run never produces still work: one texel, one row, one
  column, all black, fully transparent, a scale count of zero.

The boundary between the two tiers is sharper than it looks. Truncating the
Gaussian at two sigma instead of three changes every score in `results/`, and
no property here notices, because a shorter kernel renormalized still sums to
one and still leaves a constant alone. That is a tuning change, and tuning
changes are exactly what the CSV baselines are for.

## Validation pipeline

`oklab-score` is the thing under test, so nothing in this path is allowed to
share code with its scoring. The reference metrics are the libjxl binaries,
never a reimplementation, and the only thing they share with the scorer is the
image loader — deliberately, so that they see the same light rather than a
second decoder's opinion of it.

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

`oklab-export` exists only for this path. It has to sweep exposures on the same
gate `oklab-score` uses — the declared profile alone, never the file's bit
depth — or the two sides of the comparison end up answering different
questions.
