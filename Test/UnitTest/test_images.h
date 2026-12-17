// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Synthetic images for the unit tests.
//
// The metric takes an image struct, not a file, which is the whole point of
// keeping image_types.h on the oklab_core side of the line: these tests build
// their inputs in memory and never touch a decoder, a format or the disk.
// ----------------------------------------------------------------------------

#ifndef TEST_IMAGES_H_INCLUDED
#define TEST_IMAGES_H_INCLUDED

#include "image_types.h"

#include <algorithm>
#include <cmath>

/**
 * @brief Build an image with every texel set to one linear light color.
 *
 * @param dim_x      The width in texels.
 * @param dim_y      The height in texels.
 * @param dim_z      The depth in slices.
 * @param channels   The component count to report, 1 to 4.
 * @param r          The linear red value.
 * @param g          The linear green value.
 * @param b          The linear blue value.
 * @param a          The straight alpha value.
 *
 * @return The image.
 */
inline image make_flat_image(
	int dim_x,
	int dim_y,
	int dim_z,
	int channels,
	float r,
	float g,
	float b,
	float a)
{
	image img;
	img.dim_x = dim_x;
	img.dim_y = dim_y;
	img.dim_z = dim_z;
	img.channels = channels;
	img.is_hdr = false;

	size_t texels = img.texels_per_slice();
	for (int z = 0; z < dim_z; z++)
	{
		std::vector<float> slice(texels * 4);
		for (size_t i = 0; i < texels; i++)
		{
			slice[4 * i + 0] = r;
			slice[4 * i + 1] = g;
			slice[4 * i + 2] = b;
			slice[4 * i + 3] = a;
		}

		img.slices.push_back(slice);
	}

	return img;
}

/**
 * @brief Build an opaque mid grey image.
 *
 * @param dim_x   The width in texels.
 * @param dim_y   The height in texels.
 * @param value   The linear light value for all three color channels.
 *
 * @return The image.
 */
inline image make_grey_image(
	int dim_x,
	int dim_y,
	float value)
{
	return make_flat_image(dim_x, dim_y, 1, 4, value, value, value, 1.0f);
}

/**
 * @brief Build an opaque image with structure in it.
 *
 * A diagonal ramp crossed with a high frequency checker, so that the activity
 * field is neither uniform nor zero and the masking stage has something to do.
 *
 * @param dim_x   The width in texels.
 * @param dim_y   The height in texels.
 *
 * @return The image.
 */
inline image make_textured_image(
	int dim_x,
	int dim_y)
{
	image img = make_flat_image(dim_x, dim_y, 1, 4, 0.0f, 0.0f, 0.0f, 1.0f);

	for (int y = 0; y < dim_y; y++)
	{
		for (int x = 0; x < dim_x; x++)
		{
			float ramp = static_cast<float>(x + y) /
						 static_cast<float>(dim_x + dim_y);
			float checker = ((x ^ y) & 4) ? 0.15f : 0.0f;

			size_t i = static_cast<size_t>(y) * static_cast<size_t>(dim_x) +
					   static_cast<size_t>(x);
			img.slices[0][4 * i + 0] = ramp + checker;
			img.slices[0][4 * i + 1] = ramp * 0.5f + checker;
			img.slices[0][4 * i + 2] = 1.0f - ramp;
		}
	}

	return img;
}

/**
 * @brief Add a fixed offset to the color channels of every texel.
 *
 * Used to build a test image a known distance from its reference, so that a
 * score can be asked whether it moves in the right direction.
 *
 * @param img      The image to perturb.
 * @param amount   The offset to add to red, green and blue.
 *
 * @return The perturbed image.
 */
inline image with_color_offset(
	const image &img,
	float amount)
{
	image out = img;
	size_t texels = out.texels_per_slice();

	for (std::vector<float> &slice : out.slices)
	{
		for (size_t i = 0; i < texels; i++)
		{
			for (int c = 0; c < 3; c++)
			{
				slice[4 * i + c] = std::max(slice[4 * i + c] + amount, 0.0f);
			}
		}
	}

	return out;
}

/**
 * @brief Build a normal map where every texel holds the same direction.
 *
 * Values are stored the way a normal map stores them, as a direction mapped
 * from [-1, 1] onto [0, 1], so (0, 0, 1) becomes (0.5, 0.5, 1.0).
 *
 * @param dim_x   The width in texels.
 * @param dim_y   The height in texels.
 * @param x       The x component of the direction.
 * @param y       The y component of the direction.
 * @param z       The z component of the direction.
 *
 * @return The image.
 */
inline image make_normal_image(
	int dim_x,
	int dim_y,
	float x,
	float y,
	float z)
{
	return make_flat_image(dim_x, dim_y, 1, 3,
						   x * 0.5f + 0.5f,
						   y * 0.5f + 0.5f,
						   z * 0.5f + 0.5f,
						   1.0f);
}

#endif
