// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// The image representation the metric works on, and the HDR display mapping
// that goes with it.
//
// These types are shared by the metric core and the loader, and live here so
// that the core never has to include a header that declares file I/O. The
// metric reads an image; it does not know where one comes from.
// ----------------------------------------------------------------------------

#ifndef IMAGE_TYPES_H_INCLUDED
#define IMAGE_TYPES_H_INCLUDED

#include <cstddef>
#include <vector>

/**
 * @brief The astcenc color profile, which the user declares on the command line.
 *
 * These map one to one onto the astcenc -cl/-cs/-ch/-cH family, and they decide
 * both how 8-bit inputs are decoded and whether scoring runs an exposure sweep.
 */
enum class color_profile
{
	/** @brief LDR with linear encoded 8-bit inputs; astcenc -cl/-tl/-dl. */
	ldr,

	/** @brief LDR with sRGB encoded 8-bit inputs; astcenc -cs/-ts/-ds. */
	ldr_srgb,

	/** @brief HDR RGB with an LDR alpha channel; astcenc -ch/-th/-dh. */
	hdr_rgb_ldr_a,

	/** @brief HDR RGBA; astcenc -cH/-tH/-dH. */
	hdr
};

/**
 * @brief @c true if this profile carries high dynamic range color.
 *
 * @param profile   The color profile.
 *
 * @return @c true for the two HDR profiles.
 */
inline bool profile_is_hdr(
	color_profile profile
) {
	return (profile == color_profile::hdr_rgb_ldr_a) || (profile == color_profile::hdr);
}

/**
 * @brief A decoded image as linear light RGBA, one buffer per depth slice.
 */
struct image
{
	/** @brief The image width in texels. */
	int dim_x { 0 };

	/** @brief The image height in texels. */
	int dim_y { 0 };

	/** @brief The volume depth in slices; 1 for a 2D image. */
	int dim_z { 1 };

	/** @brief The component count reported by the source file, 1 to 4. */
	int channels { 0 };

	/** @brief @c true if the source files were floating point. */
	bool is_hdr { false };

	/** @brief Linear light RGBA, four floats per texel, one entry per slice. */
	std::vector<std::vector<float>> slices;

	/**
	 * @brief The number of texels in one slice.
	 *
	 * @return The texel count.
	 */
	size_t texels_per_slice() const
	{
		return static_cast<size_t>(dim_x) * static_cast<size_t>(dim_y);
	}
};

/**
 * @brief Tone map one linear light HDR value for display.
 *
 * This is the mPSNR tone map from astcenccli_error_metrics.cpp, reproduced so
 * that HDR scoring here lands on exactly the display values the existing CLI
 * metrics already use.
 *
 * @param val     The linear light value.
 * @param fstop   The exposure fstop.
 *
 * @return The display value, in range [0, 255].
 */
float tone_map_hdr(
	float val,
	int fstop);

/**
 * @brief Estimate a display exposure for an HDR image.
 *
 * Maps the geometric mean luminance of the non-black texels onto 18% gray,
 * matching compute_hdr_exposure() in astcenccli_error_metrics.cpp.
 *
 * @param img   The image to measure.
 *
 * @return The exposure fstop, in range [-10, 10].
 */
int compute_hdr_exposure(
	const image& img);

#endif
