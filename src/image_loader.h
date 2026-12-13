// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Image loading for the Oklab perceptual scorer.
//
// The loader mirrors the astcenc command line surface: the caller declares the
// color profile, the volume depth and any swizzle, exactly as they would when
// invoking astcenc itself. Nothing about the image is inferred from the pixel
// data, because nothing about it can be: a four channel file with an all-opaque
// alpha, a two channel file holding either XY or luminance-alpha, and a float
// file whose values all happen to fall below 1.0 are all ambiguous in principle.
//
// Every image is decoded to linear light RGBA, one buffer per depth slice,
// which is the single representation the metric needs. HDR images keep their
// unbounded linear values and are mapped into display range later, per
// exposure, by the scorer.
// ----------------------------------------------------------------------------

#ifndef IMAGE_LOADER_H_INCLUDED
#define IMAGE_LOADER_H_INCLUDED

#include <cstddef>
#include <string>
#include <vector>

#include "image_types.h"

/**
 * @brief A four component channel swizzle, matching astcenc -esw and -dsw.
 *
 * Each field holds one of 'r', 'g', 'b', 'a', '0', '1' or 'z', where 'z'
 * reconstructs the third component of a unit normal from the resolved r and g
 * channels. The default is the identity swizzle.
 */
struct astc_swizzle
{
	/** @brief The source for the output red channel. */
	char r { 'r' };

	/** @brief The source for the output green channel. */
	char g { 'g' };

	/** @brief The source for the output blue channel. */
	char b { 'b' };

	/** @brief The source for the output alpha channel. */
	char a { 'a' };
};

/**
 * @brief Parse a four character swizzle string.
 *
 * @param      text    The swizzle text, such as "rrrg" or "raz1".
 * @param[out] out     The parsed swizzle.
 * @param[out] error   The failure reason, if this returns @c false.
 *
 * @return @c true if the swizzle parsed.
 */
bool parse_swizzle(
	const std::string& text,
	astc_swizzle& out,
	std::string& error);

/**
 * @brief @c true if this swizzle leaves every channel in place.
 *
 * @param swz   The swizzle to test.
 *
 * @return @c true for the identity swizzle.
 */
bool swizzle_is_identity(
	const astc_swizzle& swz);

/**
 * @brief The declared properties of an image to load.
 */
struct load_params
{
	/** @brief The declared color profile. */
	color_profile profile { color_profile::ldr_srgb };

	/** @brief The declared volume depth; values above 1 load a slice stack. */
	int dim_z { 1 };

	/** @brief The swizzle to apply after decode. */
	astc_swizzle swizzle;
};

/**
 * @brief Load an image, or a stack of slices for a 3D volume.
 *
 * For a 3D load the path is decorated by inserting a slice index before the
 * extension, so "volume.png" loads "volume_0.png", "volume_1.png" and so on.
 * That is the convention astcenc reads input slices with. astcenc writes its
 * output slices zero padded to three digits instead, so a "volume_000.png"
 * stack is also accepted and each image resolves independently.
 *
 * PNG, JPEG, TGA, BMP and Radiance HDR inputs are supported. Container formats
 * are rejected rather than silently mishandled.
 *
 * @param      path     The file to load, undecorated.
 * @param      params   The declared image properties.
 * @param[out] out      The decoded image.
 * @param[out] error    The failure reason, if this returns @c false.
 *
 * @return @c true if every slice loaded.
 */
bool load_image(
	const std::string& path,
	const load_params& params,
	image& out,
	std::string& error);

#endif
