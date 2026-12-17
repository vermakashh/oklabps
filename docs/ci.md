# oklabps CI

What is checked automatically, what each check is actually capable of catching,
and what is deliberately left out. For what the metric measures and how well it
agrees with anything, see the [README](../README.md); for how the code is split,
[architecture.md](architecture.md). This document is only about the harness that
holds it still.

Two workflows, split the way astcenc splits its own:

| Workflow | Runs on | Why it is separate |
|---|---|---|
| `.github/workflows/build_test.yaml` | Any change that is not documentation | The expensive one: nine job runs across four platforms |
| `.github/workflows/test_python.yaml` | `**/*.py`, `requirements.txt` | The Python changes on its own schedule; five platform builds to lint a script is waste |

## The tiers

Three tiers run, and they are ordered by what they can see rather than by how
long they take. Each one covers ground the tier above it structurally cannot.

```mermaid
flowchart TD
    subgraph T1["ctest - the unit tier"]
        U["oklab-test<br/>links oklab_core and nothing else<br/>builds its images in memory"]
    end

    subgraph T2["functional - the CLI tier"]
        F["Test/oklab_test_functional.py<br/>drives oklab-score and oklab-export<br/>over the committed corpora"]
    end

    subgraph T3["sanitizers - both tiers again"]
        S["ASAN and UBSAN<br/>clang, RelWithDebInfo"]
    end

    U --> CORE["masking, pooling, pyramid,<br/>HDR sweep, normal path"]
    F --> IO["decode, slice stacks, swizzles,<br/>declared profiles"]
    F --> CLI["CSV contract, exit codes,<br/>export manifest"]
    F --> CORE

    S -.->|"re-runs"| U
    S -.->|"re-runs"| F

    CORE -.- NOTE["the unit tier never sees a file;<br/>the functional tier never sees<br/>anything but files"]
```

The split is forced by the boundary the build enforces. `oklab_core` links
against nothing, so its tests cannot read an image — they construct one. That
is the right trade, but it means every line between a file on disk and that
library is invisible to `ctest`: the loader, the declared-profile resolution,
the slice stack walk, the swizzles, and the two CLIs on top. The functional
tier exists for exactly that gap, and it is the tier that runs the real corpus.

## The matrix

```mermaid
flowchart LR
    subgraph P["build-test"]
        A["Ubuntu x64 Clang"]
        B["Ubuntu x64 GCC"]
        C["Ubuntu arm64 Clang"]
        D["macOS arm64 Clang"]
    end
    subgraph W["build-test-windows"]
        E["Windows x64 MSVC"]
    end
    subgraph X["warnings-are-errors"]
        G["Clang -Werror"]
        H["GCC -Werror"]
    end
    subgraph Y["sanitizers"]
        I["ASAN"]
        J["UBSAN"]
    end

    P --> R1["Release + Debug<br/>ctest on both<br/>functional: Release over Small,<br/>Khronos, HDRIHaven; Debug over Small"]
    W --> R2["Release + Debug<br/>ctest on both<br/>functional over Small"]
    X --> R3["build only"]
    Y --> R4["ctest + functional<br/>on Small and Khronos"]
```

astcenc fans its matrix out over ISA variants because it ships four hand
written SIMD backends that have to agree with each other. There is none of that
here, so the fan out is over compilers and word sizes instead. That is not a
weaker choice for this codebase, it is the matching one: what this project has
instead of SIMD is several thousand lines of float arithmetic, and the
differences that actually bite it are a compiler contracting a multiply-add,
reassociating a sum, or keeping an intermediate at extended precision. Clang
against GCC, x64 against arm64, and `-O0` against `-O3` are where those show up.

Debug is built and tested everywhere for the same reason. In most projects a
Debug run is a formality; here `-O0` and `-O3` are permitted to evaluate the
same expression differently, and the identity invariant below is sharp enough
to notice.

## What the functional tier asserts

`Test/oklab_test_functional.py` needs no third party modules — it writes the
PNGs it scores by hand — so it runs on the Windows and macOS runners, which
carry no imaging stack. It makes three kinds of claim, and they are not equally
strong.

### Identity

Every image in a corpus, scored against itself, must report the 140 dB ceiling
with every error exactly zero. It must do so for each declared profile, through
a matched swizzle, at each component count, as a normal map, and across the HDR
exposure sweep.

This is the strongest assertion in the repository and it costs almost nothing.
The score is `-20·log₁₀(max(error, 1e-7))`, so a zero error image can report
nothing else — the ceiling is arithmetic, not tuning, and no refit is permitted
to move it. Because the input is a real file, one assertion exercises the whole
chain: a profile the loader mishandles, a slice stack it assembles in the wrong
order, a swizzle applied to one side of the pair and not the other, or an HDR
sweep that picks different exposures for two identical inputs all surface here
as a score that is not 140.

The one exception is the angular path, which is allowed 0.1 degrees. `acos` is
ill conditioned at a dot product of one — its derivative is unbounded there, so
a dot product that rounds to `1 − d` returns roughly `√(2d)` radians instead of
zero. At float32 that is a few hundredths of a degree; the worst texel in the
corpus today sits at 0.044. The allowance is two orders of magnitude below the
degree-scale errors a real normal map comparison reports, so nothing a round
trip could do hides underneath it.

### Ordering

A larger perturbation must score worse than a smaller one, over a ladder of six
amplitudes.

Identity pins one end of the scale and says nothing about the rest of it: a
metric that returned a constant would pass identity perfectly. A sign error in
the pooling, a masking stage that divides where it should multiply, or a pyramid
level that is never read would all still report 140 dB on identical inputs. The
images are synthesized inside the test — a smooth gradient, perturbed on a
coarse checkerboard so the perturbation survives the pyramid rather than
averaging itself away — so this tier needs neither astcenc nor the corpus.

### Contracts

`--csv-header` and `--csv` must agree on their columns; a failure must exit
nonzero rather than print a plausible score; every file `oklab-export` names in
its manifest must exist; and an exposure range the exporter resolves must
reproduce when fed back through `-mpsnr`.

These are not cosmetic. `tools/compare.py` drives both binaries by pipe and
trusts all four, so a break here does not raise — it writes a wrong number into
a CSV that then gets committed as a baseline.

### What it refuses to assert

Nothing about *how much* worse a given degradation scores. Those numbers are the
tuning: they are what `tools/compare.py` measures and what the CSVs under
`results/` record, and they are expected to move whenever the tuning is refitted.
Pinning them in a test would make every refit a failure while proving nothing
about correctness. The tier holds the tools to things that would be bugs at any
tuning, and leaves the numbers to the gate that is designed for them.

## Sanitizers

ASAN and UBSAN run clang at `RelWithDebInfo` over both tiers. The flags are
passed from the workflow rather than added to `CMakeLists.txt`, so the build
file stays the plain description of the project it currently is.

The choice of these two is not generic diligence. The metric indexes a mip
pyramid, walks slice stacks and sweeps exposures, all with extents taken from
file headers — an out of bounds read is precisely the failure mode that can
satisfy every assertion in this repository while being wrong, because it returns
a number rather than crashing. UBSAN is there for the float paths for the same
reason: a NaN reaching the logarithm in the dB conversion, or a signed overflow
in an index, reads downstream as a plausible score.

The functional tier is included in the sanitizer runs, and Khronos with it,
because only the CLIs reach the loader and only Khronos has images large enough
to build a pyramid deep enough to index past a small allocation. `oklab-score`
is run under LeakSanitizer too; both stb buffers are freed on every path, so a
leak reported there is a real one.

## Warnings

`CMakeLists.txt` carries a comment saying the build must stay clean, and
`-Wall -Wextra` on every target of the project's own. Nothing enforced it, so it
was advice. The `warnings-are-errors` job makes it a gate, on Clang and GCC
separately because they do not warn about the same things.

`-Werror` is passed from the workflow and deliberately not set in
`CMakeLists.txt`. A warning that only one CI compiler produces should fail a
pull request; it should not be able to stop someone building the tool.

## The Python workflow

`tools/` is not auxiliary. `compare.py` is what produces the evidence behind the
README's agreement tables, and `check_regression.py` is what turns the CSVs in
`results/` from a record into a gate. A `NameError` on a path nobody exercised
locally fails a sweep an hour in, or — worse — lets one finish having silently
skipped a set.

What is gated is deliberately not everything the linters report:

| Check | Gated | Why |
|---|:-:|---|
| `compileall` | yes | A file that does not parse cannot be anything else |
| `pycodestyle` | yes | Configured in `setup.cfg`; mechanical and unambiguous |
| `pylint --errors-only` | yes | Undefined names, bad signatures, methods that do not exist |
| `pylint`, full report | no | Printed for reading. Convention and refactor findings are opinions, and a job that fails on an opinion stops being read |
| Baselines parse | yes | Each `results/compare_*.csv` held to itself |

That split is the same one `check_regression.py` draws between its gated columns
and its context columns, for the same reason.

The last row is worth its own sentence. The committed CSVs are inputs to the
gate, not just records of a past run: one carrying a column the gate does not
know, or a header that drifted when `compare.py`'s `COLUMNS` changed, makes the
gate pass *vacuously* — it matches nothing and reports that nothing moved.
Holding each baseline to itself is the cheapest proof that it still parses.

`PYTHONPATH` carries `tools/` for the pylint steps, because the functional test
imports the corpus layout from `compare.py` at runtime rather than keeping a
second copy of it that can drift.

## What CI does not run

`tools/compare.py` does not run in CI, and this is a decision rather than an
omission.

It needs an astcenc binary and the two libjxl reference binaries, and the
committed CSVs were measured against specific versions of all three — the
README names them. A hosted runner installing whatever its package index holds
that week would move the `astcenc_*`, `s2_*` and `ba_*` columns, and the gate
would then correctly report a stale baseline rather than a metric regression.
It would be right every time and useful none of them.

That check belongs on a machine with a pinned toolchain, which is what
[tools/README.md](../tools/README.md) describes. CI covers what is reproducible
from a clean checkout; the comparison harness covers what is reproducible from a
pinned environment, and conflating the two would cost the second its meaning.

## Running the tiers locally

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build

ctest --test-dir build --output-on-failure        # unit tier
python3 Test/oklab_test_functional.py             # functional tier, Small
```

The functional tier defaults to the binaries in `./build` and to
`Test/Images/Small`; `--score`, `--export` and `--corpus` point it elsewhere,
and `-v` lists the passing checks as well as the failures. Assertions record and
continue rather than abort, matching `Test/UnitTest/test_harness.h`, so one run
reports every broken expectation instead of only the first.

The sanitizer and warning jobs are two flags each:

```sh
cmake -S . -B build_san -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"

cmake -S . -B build_werror -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-Werror"
```

And the Python checks:

```sh
python3 -m pycodestyle tools Test
PYTHONPATH=tools python3 -m pylint --recursive=y --errors-only tools Test
```

## Supply chain

Actions are pinned to exact tags — `actions/checkout@v6.1.0` and
`actions/setup-python@v6.3.0` — and those two are the only ones used. The
Windows job builds with the default Visual Studio generator rather than NMake
specifically so that no third party action is needed to put a compiler on
`PATH`. Both workflows declare `permissions: contents: read` and check out with
`persist-credentials: false`, so a compromised step has nothing to push with.
