#!/usr/bin/env python3
# Copyright 2019-2026 Arm Limited
# Copyright 2026 Akash Verma
# SPDX-License-Identifier: Apache-2.0
"""Fetch the Kodak corpus and the sets derived from it.

The Kodak photographs are not in this repository. They are downloaded on
demand, which is what the astc-encoder project does with the same corpus:

    "This script is a utility to download test images that are available
     online, avoiding the need to duplicate them in the repository."
        -- Test/astc_test_image_dl.py, ARM-software/astc-encoder

This file is adapted from that script (Apache-2.0, Copyright 2019-2026 Arm
Limited) so that the file names here line up with the astcenc reference result
CSVs already sitting in Test/Images/Kodak*, which were produced against exactly
these images. The naming, the landscape canonicalization and the non-correlated
alpha derangement are all upstream's; keeping them identical is the whole point,
because a different crop or a different alpha pairing would quietly stop being
the corpus those CSVs describe.

One deliberate deviation: upstream produces greyscale only as a single large
montage. This also writes per image greyscale, because the montage is one
sample and a fit needs more than that. See --help for how to turn each set off.

Why this corpus is worth having: Test/Images/Small carries 21 scorable images
and no greyscale at all, because its LDR-L set is a pair of 3D .dds volumes and
its HDR-RGBA set is a pair of 16x16 .ktx fixtures, none of which the loader
reads. Kodak adds 24 photographs at 768x512, the same images again as
greyscale, and four images carrying real alpha coverage.
"""

import argparse
import sys
from pathlib import Path

try:
    import numpy
    from PIL import Image
except ImportError:  # pragma: no cover - dependency hint is the whole branch
    sys.exit("ERROR: this needs numpy and Pillow\n"
             "    python3 -m pip install numpy Pillow")

import urllib.request

TEST_IMAGE_DIR = Path("Test/Images")

KODAK_URL = "https://r0k.us/graphics/kodak/kodak/kodim{:02}.png"
KODAK_COUNT = 24

NORMAL_MAP_STRENGTH = 8.0

# Which RGB image lends its luminance to which other image's alpha channel.
# A stable derangement, so every source is used exactly once and never with its
# own RGB -- that is what makes the alpha genuinely non-correlated rather than
# a second copy of the luma the color channels already carry. Upstream's table,
# reproduced verbatim: changing it would renumber the +nca file names and break
# the match with the reference CSVs.
KODAK_NCA_MAP = {
    1: 2, 2: 23, 3: 17, 4: 10, 5: 19, 6: 5, 7: 15, 8: 3,
    9: 18, 10: 1, 11: 12, 12: 16, 13: 9, 14: 21, 15: 14, 16: 13,
    17: 6, 18: 8, 19: 7, 20: 11, 21: 22, 22: 24, 23: 20, 24: 4,
}

# The images upstream builds alpha composites from. Only two, and the file
# names in Test/Images/KodakSim/*.csv confirm it.
KODAK_SIM_IMAGES = (22, 23)

PROVENANCE = """\
The images in this directory are NOT part of this repository.

They are downloaded by tools/fetch_corpus.py from the Kodak Lossless True
Color Image Suite, and are released for unrestricted use:

* Source: https://r0k.us/graphics/kodak/

The layout, file names and derived sets follow the astc-encoder test suite
(Test/astc_test_image_dl.py, Apache-2.0, Copyright 2019-2026 Arm Limited), so
that the astc_reference-*.csv files committed alongside this directory describe
these exact images.

Delete this directory to reclaim the space; re-run the fetch to restore it.
"""


def is_intact(path):
    """Whether a file on disk is a complete, decodable image.

    r0k.us drops connections part way through often enough that this matters:
    a truncated PNG is still a file, and a fetch that only checked for presence
    would skip it on every later run, leaving the corpus quietly wrong. Pillow
    has to actually parse the file to tell, so this reads it.
    """
    if not path.is_file():
        return False

    try:
        with Image.open(path) as image:
            image.load()
    except Exception:  # noqa: BLE001 - any decode failure means refetch
        return False

    return True


def download(index, dst_path, force, attempts=3):
    """Download one Kodak image, skipping one already present and intact.

    The download lands on a temporary path and is only moved into place once it
    has been decoded end to end, so an interrupted transfer can never be
    mistaken for a finished one.
    """
    if not force and is_intact(dst_path):
        return False

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    part_path = dst_path.with_suffix(dst_path.suffix + ".part")
    url = KODAK_URL.format(index)

    for attempt in range(1, attempts + 1):
        suffix = "" if attempt == 1 else " (attempt {})".format(attempt)
        print("kodak {:02}: downloading{}".format(index, suffix), file=sys.stderr)

        try:
            urllib.request.urlretrieve(url, part_path)
            if not is_intact(part_path):
                raise OSError("downloaded file did not decode")
        except Exception as error:  # noqa: BLE001 - retried, then reported
            part_path.unlink(missing_ok=True)
            if attempt == attempts:
                raise OSError("{} after {} attempts: {}".format(url, attempts, error)) from error
            continue

        part_path.replace(dst_path)
        return True

    return False


def make_landscape(file_path):
    """Rotate a portrait image in place so the whole set tiles uniformly.

    Upstream does this to make the montages line up. It is kept here even when
    the montages are not being built, because the rotation changes the pixels
    and the reference CSVs were measured after it.
    """
    image = Image.open(file_path)
    if image.size[0] < image.size[1]:
        image.rotate(90, expand=True).save(file_path)


def make_mixed_image(srca_path, srcb_path, dst_path):
    """Write an RGBA image taking color from A and alpha from B's luminance."""
    dst_path.parent.mkdir(parents=True, exist_ok=True)

    image_rgb = Image.open(srca_path).convert("RGB")
    image_rgb.putalpha(Image.open(srcb_path).convert("L"))
    image_rgb.save(dst_path)


def make_greyscale(src_path, dst_path):
    """Write the luminance of one image as a single channel PNG.

    Not an upstream set. Test/Images/Small has no greyscale the loader can
    read, so without this the LDR-L flow has nothing in sample to fit against.
    """
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    Image.open(src_path).convert("L").save(dst_path)


def make_normal_map(image):
    """Convert an image to an XYZ unit vector normal map, upstream's way."""
    height = numpy.asarray(image.convert("L"), dtype=numpy.float32) / 255.0
    gradient_y, gradient_x = numpy.gradient(height)

    normal_x = -gradient_x * NORMAL_MAP_STRENGTH
    normal_y = -gradient_y * NORMAL_MAP_STRENGTH
    normal_z = numpy.ones_like(height)

    length = numpy.sqrt(normal_x * normal_x + normal_y * normal_y + normal_z * normal_z)
    normal = numpy.stack((normal_x, normal_y, normal_z), axis=2) / length[:, :, numpy.newaxis]

    return Image.fromarray(numpy.rint((normal * 0.5 + 0.5) * 255.0).astype(numpy.uint8))


def make_montage(sources, dst_path, alpha_sources=None, image_format="RGB"):
    """Tile the whole Kodak set into one 6x4 mosaic."""
    cols, rows = 6, 4
    width, height = 768, 512

    if image_format not in ("L", "RGB", "XY"):
        raise ValueError("unsupported montage image format: " + image_format)

    if alpha_sources is not None and image_format != "RGB":
        raise ValueError("alpha images require RGB image format")

    mode = "RGBA" if alpha_sources is not None else ("RGB" if image_format == "XY" else image_format)
    montage = Image.new(mode, (width * cols, height * rows))

    for i, src_path in enumerate(sources):
        image = Image.open(src_path).convert("RGB")
        if image_format == "L":
            image = image.convert("L")
        elif image_format == "XY":
            image = make_normal_map(image)

        if alpha_sources is not None:
            image.putalpha(Image.open(alpha_sources[i]).convert("L"))

        montage.paste(image, (width * (i % cols), height * (i // cols)))

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    montage.save(dst_path)


def rgb_path(root, index):
    """The canonical location of one downloaded Kodak photograph."""
    return root / "Kodak" / "LDR-RGB" / "ldr-rgb-kodak{:02}.png".format(index)


def fetch_rgb(root, force):
    """Download the 24 photographs and canonicalize their aspect."""
    written = 0
    for i in range(1, KODAK_COUNT + 1):
        dst_path = rgb_path(root, i)
        if download(i, dst_path, force):
            make_landscape(dst_path)
            written += 1

    (root / "Kodak" / "PROVENANCE.txt").write_text(PROVENANCE)
    return written


def build_greyscale(root):
    """Write per image greyscale alongside the color set."""
    for i in range(1, KODAK_COUNT + 1):
        make_greyscale(rgb_path(root, i),
                       root / "Kodak" / "LDR-L" / "ldr-l-kodak{:02}.png".format(i))

    return KODAK_COUNT


def build_alpha(root):
    """Write the four KodakSim alpha composites, upstream's pairings."""
    dst_dir = root / "KodakSim" / "LDR-RGBA"

    for i in KODAK_SIM_IMAGES:
        # Correlated: the alpha is the image's own luminance, so coverage and
        # color carry the same structure and the encoder can exploit it.
        make_mixed_image(rgb_path(root, i), rgb_path(root, i),
                         dst_dir / "ldr-rgba-kodak{:02}+ca.png".format(i))

        # Non-correlated: alpha comes from an unrelated photograph, which is
        # the harder case and the one the alpha term is weakest on.
        j = KODAK_NCA_MAP[i]
        make_mixed_image(rgb_path(root, i), rgb_path(root, j),
                         dst_dir / "ldr-rgba-kodak{:02}+{:02}+nca.png".format(i, j))

    return 2 * len(KODAK_SIM_IMAGES)


def build_montage(root):
    """Write the five KodakMnt mosaics.

    These are 4608x2048, so a full comparison run over them costs far more than
    the rest of the corpus put together. Off by default for that reason.
    """
    sources = [rgb_path(root, i) for i in range(1, KODAK_COUNT + 1)]
    alpha_sources = [rgb_path(root, KODAK_NCA_MAP[i]) for i in range(1, KODAK_COUNT + 1)]
    mnt = root / "KodakMnt"

    make_montage(sources, mnt / "LDR-RGB" / "ldr-rgb-montage.png")
    make_montage(sources, mnt / "LDR-RGBA" / "ldr-rgba-montage+ca.png", sources)
    make_montage(sources, mnt / "LDR-RGBA" / "ldr-rgba-montage+nca.png", alpha_sources)
    make_montage(sources, mnt / "LDR-L" / "ldr-l-montage.png", image_format="L")
    make_montage(sources, mnt / "LDR-XY" / "ldr-xy-montage.png", image_format="XY")

    return 5


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=Path, default=TEST_IMAGE_DIR,
                        help="corpus root to populate")
    parser.add_argument("--no-greyscale", action="store_true",
                        help="skip Kodak/LDR-L, the per image greyscale set")
    parser.add_argument("--no-alpha", action="store_true",
                        help="skip KodakSim/LDR-RGBA, the alpha composites")
    parser.add_argument("--montage", action="store_true",
                        help="also build the five 4608x2048 KodakMnt mosaics")
    parser.add_argument("--force", action="store_true",
                        help="re-download images that are already present")
    args = parser.parse_args()

    try:
        downloaded = fetch_rgb(args.root, args.force)
    except OSError as error:
        sys.exit("ERROR: download failed: {}\n"
                 "    the Kodak set is fetched from {}".format(error, KODAK_URL.format(1)))

    print("Kodak/LDR-RGB: {} downloaded, {} present".format(downloaded, KODAK_COUNT),
          file=sys.stderr)

    # Every derived set reads the photographs back off disk, so they are only
    # built once the download above has actually put all 24 there.
    missing = [i for i in range(1, KODAK_COUNT + 1) if not rgb_path(args.root, i).is_file()]
    if missing:
        sys.exit("ERROR: {} source images missing after fetch: {}"
                 .format(len(missing), ", ".join("{:02}".format(i) for i in missing)))

    if not args.no_greyscale:
        print("Kodak/LDR-L: {} written".format(build_greyscale(args.root)), file=sys.stderr)

    if not args.no_alpha:
        print("KodakSim/LDR-RGBA: {} written".format(build_alpha(args.root)), file=sys.stderr)

    if args.montage:
        print("KodakMnt: {} written".format(build_montage(args.root)), file=sys.stderr)

    return 0


if __name__ == "__main__":
    sys.exit(main())
