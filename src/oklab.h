// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Oklab color space conversions for the perceptual scorer prototype.
//
// Oklab is a perceptually uniform color space by Bjorn Ottosson:
//     https://bottosson.github.io/posts/oklab/
//
// L is a lightness axis with roughly uniform spacing, a is green-red, and b is
// blue-yellow.
// ----------------------------------------------------------------------------

#ifndef OKLAB_H_INCLUDED
#define OKLAB_H_INCLUDED

#include <cmath>

/**
 * @brief A color in the Oklab space, with a straight alpha passenger.
 */
struct oklab4
{
	/** @brief Lightness, nominally in range [0, 1] for LDR inputs. */
	float L;

	/** @brief Green-red chroma axis. */
	float a;

	/** @brief Blue-yellow chroma axis. */
	float b;

	/** @brief Straight alpha, in range [0, 1]. */
	float alpha;
};

/**
 * @brief Decode one sRGB electro-optical transfer function encoded value.
 *
 * @param v   The encoded value, in range [0, 1].
 *
 * @return The linear light value, in range [0, 1].
 */
static inline float srgb_to_linear(
	float v)
{
	if (v <= 0.04045f)
	{
		return v / 12.92f;
	}

	return std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/**
 * @brief Encode one linear light value with the sRGB transfer function.
 *
 * @param v   The linear light value, in range [0, 1].
 *
 * @return The encoded value, in range [0, 1].
 */
static inline float linear_to_srgb(
	float v)
{
	if (v <= 0.0031308f)
	{
		return v * 12.92f;
	}

	return 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

/**
 * @brief Convert linear light sRGB primaries to Oklab.
 *
 * @param r   The linear red value.
 * @param g   The linear green value.
 * @param b   The linear blue value.
 *
 * @return The Oklab color, with alpha left at zero.
 */
static inline oklab4 linear_srgb_to_oklab(
	float r,
	float g,
	float b)
{
	float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
	float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
	float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;

	l = std::cbrt(l < 0.0f ? 0.0f : l);
	m = std::cbrt(m < 0.0f ? 0.0f : m);
	s = std::cbrt(s < 0.0f ? 0.0f : s);

	oklab4 result;
	result.L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
	result.a = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
	result.b = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
	result.alpha = 0.0f;
	return result;
}

#endif
