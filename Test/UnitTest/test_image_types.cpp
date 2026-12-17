// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Unit tests for src/image_types.cpp.
//
// The tone map and the exposure estimate are reproductions of astcenc's
// astcenccli_error_metrics.cpp, and their whole value is landing on the same
// display values astcenc already uses. Both have closed forms, so these check
// the arithmetic rather than a stored result.
// ----------------------------------------------------------------------------

#include "test_harness.h"
#include "test_images.h"

#include "image_types.h"

#include <cmath>

TEST(profile, hdr_classification)
{
	CHECK_FALSE(profile_is_hdr(color_profile::ldr));
	CHECK_FALSE(profile_is_hdr(color_profile::ldr_srgb));
	CHECK_TRUE(profile_is_hdr(color_profile::hdr_rgb_ldr_a));
	CHECK_TRUE(profile_is_hdr(color_profile::hdr));
}

TEST(tone_map, endpoints)
{
	CHECK_NEAR(tone_map_hdr(0.0f, 0), 0.0, 1e-6);

	CHECK_NEAR(tone_map_hdr(1.0f, 0), 255.0, 1e-3);
}

TEST(tone_map, applies_a_2_2_gamma)
{
	CHECK_NEAR(tone_map_hdr(0.5f, 0), 255.0 * std::pow(0.5, 1.0 / 2.2), 1e-3);
	CHECK_NEAR(tone_map_hdr(0.25f, 0), 255.0 * std::pow(0.25, 1.0 / 2.2), 1e-3);
}

TEST(tone_map, clamps_both_ends)
{
	CHECK_NEAR(tone_map_hdr(-1.0f, 0), 0.0, 1e-6);
	CHECK_NEAR(tone_map_hdr(-1000.0f, 4), 0.0, 1e-6);

	CHECK_NEAR(tone_map_hdr(1000.0f, 0), 255.0, 1e-6);
	CHECK_NEAR(tone_map_hdr(1.0f, 8), 255.0, 1e-6);
}

TEST(tone_map, one_fstop_is_one_doubling)
{
	for (int fstop = -4; fstop <= 2; fstop++)
	{
		for (int i = 1; i <= 8; i++)
		{
			float value = static_cast<float>(i) / 64.0f;
			CHECK_NEAR(tone_map_hdr(value, fstop + 1),
					   tone_map_hdr(value * 2.0f, fstop), 1e-3);
		}
	}
}

TEST(tone_map, is_monotonic)
{
	float previous = -1.0f;
	for (int i = 0; i <= 200; i++)
	{
		float mapped = tone_map_hdr(static_cast<float>(i) / 200.0f, 0);
		CHECK_LE(previous, mapped);
		previous = mapped;
	}

	previous = -1.0f;
	for (int fstop = -10; fstop <= 10; fstop++)
	{
		float mapped = tone_map_hdr(0.01f, fstop);
		CHECK_LE(previous, mapped);
		previous = mapped;
	}
}

TEST(hdr_exposure, black_image_is_neutral)
{
	image black = make_flat_image(8, 8, 1, 4, 0.0f, 0.0f, 0.0f, 1.0f);
	CHECK_EQ_INT(compute_hdr_exposure(black), 0);
}

TEST(hdr_exposure, maps_mid_grey_onto_18_percent)
{
	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(8, 8, 0.18f)), 0);

	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(8, 8, 0.18f / 8.0f)), 3);
	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(8, 8, 0.18f * 8.0f)), -3);
}

TEST(hdr_exposure, clamps_to_ten_stops)
{
	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(4, 4, 1e-12f)), 10);
	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(4, 4, 1e12f)), -10);
}

TEST(hdr_exposure, ignores_black_texels)
{
	image img = make_grey_image(8, 8, 0.18f);
	size_t texels = img.texels_per_slice();
	for (size_t i = 0; i < texels / 2; i++)
	{
		img.slices[0][4 * i + 0] = 0.0f;
		img.slices[0][4 * i + 1] = 0.0f;
		img.slices[0][4 * i + 2] = 0.0f;
	}

	CHECK_EQ_INT(compute_hdr_exposure(img), 0);
}

TEST(hdr_exposure, averages_over_every_slice)
{
	image volume = make_flat_image(4, 4, 3, 4, 0.18f, 0.18f, 0.18f, 1.0f);

	size_t texels = volume.texels_per_slice();
	for (size_t i = 0; i < texels; i++)
	{
		for (size_t c = 0; c < 3; c++)
		{
			volume.slices[0][4 * i + c] = 0.18f / 4.0f;
			volume.slices[2][4 * i + c] = 0.18f * 4.0f;
		}
	}

	CHECK_EQ_INT(compute_hdr_exposure(volume), 0);
	CHECK_EQ_INT(compute_hdr_exposure(make_grey_image(4, 4, 0.18f / 4.0f)), 2);
}

TEST(image_struct, texel_count)
{
	image img = make_flat_image(7, 5, 3, 4, 0.0f, 0.0f, 0.0f, 1.0f);
	CHECK_EQ_INT(img.texels_per_slice(), 35);
	CHECK_EQ_INT(img.slices.size(), 3);
	CHECK_EQ_INT(img.slices[0].size(), 140);
}
