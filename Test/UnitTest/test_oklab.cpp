// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Unit tests for src/oklab.h.
//
// This is the one file in the project that can be checked for correctness
// rather than merely for having not changed. Oklab is a published color space
// with published constants, and the sRGB transfer function is in IEC 61966-2-1,
// so these tests compare against the specifications instead of against a
// previous run. The regression gate in tools/check_regression.py covers the
// other direction.
// ----------------------------------------------------------------------------

#include "test_harness.h"

#include "oklab.h"

#include <cmath>

/**
 * @brief Convert linear sRGB to Oklab by an independent route.
 *
 * src/oklab.h carries Ottosson's fused linear-sRGB to LMS matrix, which is one
 * matrix product collapsed into nine constants. A typo in any of them is
 * invisible to a test that reuses those same constants, so this walks the two
 * steps separately: the IEC 61966-2-1 sRGB to XYZ matrix, then Ottosson's
 * XYZ to LMS matrix, neither of which appears anywhere in the source under
 * test. Agreement to a few parts in ten thousand is the most this can assert,
 * because the published sRGB matrix is quoted to seven places, but a mistyped
 * digit in the fused constants moves the result far further than that.
 *
 * Everything here is deliberately double precision: it is the reference, and
 * it should not inherit the rounding of the thing it checks.
 *
 * @param      r   The linear red value.
 * @param      g   The linear green value.
 * @param      b   The linear blue value.
 * @param[out] out The Oklab L, a and b.
 */
static void reference_oklab_via_xyz(
	double r,
	double g,
	double b,
	double out[3])
{
	static const double SRGB_TO_XYZ[3][3] =
		{
			{0.4124564, 0.3575761, 0.1804375},
			{0.2126729, 0.7151522, 0.0721750},
			{0.0193339, 0.1191920, 0.9503041}};

	static const double XYZ_TO_LMS[3][3] =
		{
			{0.8189330101, 0.3618667424, -0.1288597137},
			{0.0329845436, 0.9293118715, 0.0361456387},
			{0.0482003018, 0.2643662691, 0.6338517070}};

	static const double LMS_TO_LAB[3][3] =
		{
			{0.2104542553, 0.7936177850, -0.0040720468},
			{1.9779984951, -2.4285922050, 0.4505937099},
			{0.0259040371, 0.7827717662, -0.8086757660}};

	double rgb[3] = {r, g, b};

	double xyz[3];
	double lms[3];
	for (int i = 0; i < 3; i++)
	{
		xyz[i] = SRGB_TO_XYZ[i][0] * rgb[0] +
				 SRGB_TO_XYZ[i][1] * rgb[1] +
				 SRGB_TO_XYZ[i][2] * rgb[2];
	}

	for (int i = 0; i < 3; i++)
	{
		double v = XYZ_TO_LMS[i][0] * xyz[0] +
				   XYZ_TO_LMS[i][1] * xyz[1] +
				   XYZ_TO_LMS[i][2] * xyz[2];
		lms[i] = std::cbrt(v < 0.0 ? 0.0 : v);
	}

	for (int i = 0; i < 3; i++)
	{
		out[i] = LMS_TO_LAB[i][0] * lms[0] +
				 LMS_TO_LAB[i][1] * lms[1] +
				 LMS_TO_LAB[i][2] * lms[2];
	}
}

TEST(srgb_transfer, decode_endpoints)
{
	CHECK_NEAR(srgb_to_linear(0.0f), 0.0, 1e-7);
	CHECK_NEAR(srgb_to_linear(1.0f), 1.0, 1e-6);
	CHECK_NEAR(srgb_to_linear(0.5f), 0.2140411, 1e-6);
}

TEST(srgb_transfer, encode_endpoints)
{
	CHECK_NEAR(linear_to_srgb(0.0f), 0.0, 1e-7);
	CHECK_NEAR(linear_to_srgb(1.0f), 1.0, 1e-6);
	CHECK_NEAR(linear_to_srgb(0.2140411f), 0.5, 1e-5);
}

TEST(srgb_transfer, piecewise_join_is_continuous)
{
	float below = srgb_to_linear(0.04045f - 1e-6f);
	float above = srgb_to_linear(0.04045f + 1e-6f);
	CHECK_NEAR(below, above, 1e-6);

	float enc_below = linear_to_srgb(0.0031308f - 1e-8f);
	float enc_above = linear_to_srgb(0.0031308f + 1e-8f);
	CHECK_NEAR(enc_below, enc_above, 1e-5);
}

TEST(srgb_transfer, round_trips)
{
	for (int i = 0; i <= 1000; i++)
	{
		float encoded = static_cast<float>(i) / 1000.0f;
		float back = linear_to_srgb(srgb_to_linear(encoded));
		CHECK_NEAR(back, encoded, 1e-5);
	}
}

TEST(srgb_transfer, is_monotonic)
{
	float previous = -1.0f;
	for (int i = 0; i <= 1000; i++)
	{
		float linear = srgb_to_linear(static_cast<float>(i) / 1000.0f);
		CHECK_LE(previous, linear);
		previous = linear;
	}
}

TEST(oklab, white_is_unit_lightness)
{
	oklab4 white = linear_srgb_to_oklab(1.0f, 1.0f, 1.0f);
	CHECK_NEAR(white.L, 1.0, 1e-5);
	CHECK_NEAR(white.a, 0.0, 1e-5);
	CHECK_NEAR(white.b, 0.0, 1e-5);
}

TEST(oklab, black_is_origin)
{
	oklab4 black = linear_srgb_to_oklab(0.0f, 0.0f, 0.0f);
	CHECK_NEAR(black.L, 0.0, 1e-7);
	CHECK_NEAR(black.a, 0.0, 1e-7);
	CHECK_NEAR(black.b, 0.0, 1e-7);
}

TEST(oklab, primaries_match_published_values)
{
	oklab4 red = linear_srgb_to_oklab(1.0f, 0.0f, 0.0f);
	CHECK_NEAR(red.L, 0.6279554, 1e-5);
	CHECK_NEAR(red.a, 0.2248631, 1e-5);
	CHECK_NEAR(red.b, 0.1258463, 1e-5);

	oklab4 green = linear_srgb_to_oklab(0.0f, 1.0f, 0.0f);
	CHECK_NEAR(green.L, 0.8664396, 1e-5);
	CHECK_NEAR(green.a, -0.2338876, 1e-5);
	CHECK_NEAR(green.b, 0.1794985, 1e-5);

	oklab4 blue = linear_srgb_to_oklab(0.0f, 0.0f, 1.0f);
	CHECK_NEAR(blue.L, 0.4520137, 1e-5);
	CHECK_NEAR(blue.a, -0.0324570, 1e-5);
	CHECK_NEAR(blue.b, -0.3115281, 1e-5);
}

TEST(oklab, grey_stays_achromatic)
{
	for (int i = 0; i <= 20; i++)
	{
		float v = static_cast<float>(i) / 20.0f;
		oklab4 grey = linear_srgb_to_oklab(v, v, v);
		CHECK_NEAR(grey.a, 0.0, 1e-6);
		CHECK_NEAR(grey.b, 0.0, 1e-6);

		CHECK_NEAR(grey.L, std::cbrt(static_cast<double>(v)), 1e-5);
	}
}

TEST(oklab, lightness_is_monotonic)
{
	double previous = -1.0;
	for (int i = 0; i <= 100; i++)
	{
		float v = static_cast<float>(i) / 100.0f;
		oklab4 grey = linear_srgb_to_oklab(v, v, v);
		CHECK_LE(previous, grey.L);
		previous = grey.L;
	}
}

TEST(oklab, matches_the_two_step_route)
{
	for (int ri = 0; ri <= 4; ri++)
	{
		for (int gi = 0; gi <= 4; gi++)
		{
			for (int bi = 0; bi <= 4; bi++)
			{
				double r = ri / 4.0;
				double g = gi / 4.0;
				double b = bi / 4.0;

				double expected[3];
				reference_oklab_via_xyz(r, g, b, expected);

				oklab4 actual = linear_srgb_to_oklab(
					static_cast<float>(r),
					static_cast<float>(g),
					static_cast<float>(b));

				CHECK_NEAR(actual.L, expected[0], 2e-4);
				CHECK_NEAR(actual.a, expected[1], 2e-4);
				CHECK_NEAR(actual.b, expected[2], 2e-4);
			}
		}
	}
}

TEST(oklab, negative_input_stays_finite)
{
	oklab4 negative = linear_srgb_to_oklab(-0.5f, -0.25f, -1.0f);
	CHECK_FINITE(negative.L);
	CHECK_FINITE(negative.a);
	CHECK_FINITE(negative.b);
}

TEST(oklab, negative_input_clamps_to_black)
{
	oklab4 black = linear_srgb_to_oklab(0.0f, 0.0f, 0.0f);
	oklab4 negative = linear_srgb_to_oklab(-1.0f, -1.0f, -1.0f);

	CHECK_NEAR(negative.L, black.L, 1e-7);
	CHECK_NEAR(negative.a, black.a, 1e-7);
	CHECK_NEAR(negative.b, black.b, 1e-7);
}

TEST(oklab, the_clamp_is_per_cone_response)
{
	for (int ri = -2; ri <= 2; ri++)
	{
		for (int gi = -2; gi <= 2; gi++)
		{
			for (int bi = -2; bi <= 2; bi++)
			{
				double r = ri / 2.0;
				double g = gi / 2.0;
				double b = bi / 2.0;

				double expected[3];
				reference_oklab_via_xyz(r, g, b, expected);

				oklab4 actual = linear_srgb_to_oklab(
					static_cast<float>(r),
					static_cast<float>(g),
					static_cast<float>(b));

				CHECK_NEAR(actual.L, expected[0], 5e-3);
				CHECK_NEAR(actual.a, expected[1], 5e-3);
				CHECK_NEAR(actual.b, expected[2], 5e-3);
			}
		}
	}
}

TEST(oklab, alpha_is_left_alone)
{
	oklab4 color = linear_srgb_to_oklab(0.3f, 0.6f, 0.9f);
	CHECK_NEAR(color.alpha, 0.0, 1e-9);
}
