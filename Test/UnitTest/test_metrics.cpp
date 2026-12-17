// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Unit tests for src/oklab_metrics.cpp.
//
// A perceptual metric has no ground truth to be right against, so these do not
// assert that any score is correct. They assert the properties the score must
// have whatever the tuning says: that an image scored against itself is
// perfect, that the norms stay ordered, that more damage never scores better,
// that the declared context reaches the result it claims to describe, and that
// the degenerate shapes which never appear in a corpus run do not fall over.
//
// Those are the things a refactor breaks, and they are the things the CSV
// regression gate can only report as a number that moved.
// ----------------------------------------------------------------------------

#include "test_harness.h"
#include "test_images.h"

#include "oklab_metrics.h"

#include <string>
#include <vector>

/**
 * @brief Score two images, failing the test if the comparison refuses to run.
 *
 * @param ref    The reference image.
 * @param test   The image under test.
 * @param cfg    The declared context and tuning.
 *
 * @return The result, default constructed if the comparison failed.
 */
static oklab_metrics_result score(
	const image &ref,
	const image &test,
	const oklab_metrics_config &cfg)
{
	oklab_metrics_result result;
	std::string error;

	if (!compute_oklab_metrics(ref, test, cfg, result, error))
	{
		test_record_failure(__FILE__, __LINE__,
							"comparison refused to run: " + error);
	}

	return result;
}

/**
 * @brief Score two images with the default configuration.
 *
 * @param ref    The reference image.
 * @param test   The image under test.
 *
 * @return The result.
 */
static oklab_metrics_result score_default(
	const image &ref,
	const image &test)
{
	oklab_metrics_config cfg;
	return score(ref, test, cfg);
}

TEST(metrics_guards, rejects_mismatched_dimensions)
{
	image ref = make_grey_image(16, 16, 0.5f);
	image test = make_grey_image(16, 8, 0.5f);

	oklab_metrics_config cfg;
	oklab_metrics_result result;
	std::string error;

	CHECK_FALSE(compute_oklab_metrics(ref, test, cfg, result, error));
	CHECK_EQ_STR(error, "image dimensions do not match");
}

TEST(metrics_guards, rejects_mismatched_depth)
{
	image ref = make_flat_image(8, 8, 2, 4, 0.5f, 0.5f, 0.5f, 1.0f);
	image test = make_flat_image(8, 8, 3, 4, 0.5f, 0.5f, 0.5f, 1.0f);

	oklab_metrics_config cfg;
	oklab_metrics_result result;
	std::string error;

	CHECK_FALSE(compute_oklab_metrics(ref, test, cfg, result, error));
	CHECK_EQ_STR(error, "image depths do not match");
}

TEST(metrics_guards, rejects_an_empty_image)
{
	image ref = make_flat_image(0, 0, 1, 4, 0.0f, 0.0f, 0.0f, 1.0f);
	image test = ref;

	oklab_metrics_config cfg;
	oklab_metrics_result result;
	std::string error;

	CHECK_FALSE(compute_oklab_metrics(ref, test, cfg, result, error));
	CHECK_EQ_STR(error, "image is empty");
}

TEST(metrics_guards, clears_stale_results)
{
	image ref = make_textured_image(32, 32);
	image test = with_color_offset(ref, 0.02f);

	oklab_metrics_config cfg;
	oklab_metrics_result result;
	std::string error;

	CHECK_TRUE(compute_oklab_metrics(ref, test, cfg, result, error));
	size_t scales = result.per_scale.size();

	cfg.scales = 1;
	CHECK_TRUE(compute_oklab_metrics(ref, test, cfg, result, error));
	CHECK_EQ_INT(result.per_scale.size(), 1);
	CHECK_TRUE(scales > 1);
}

TEST(metrics_identity, an_image_against_itself_is_perfect)
{
	image ref = make_textured_image(32, 32);
	oklab_metrics_result result = score_default(ref, ref);

	CHECK_NEAR(result.norm1, 0.0, 1e-12);
	CHECK_NEAR(result.norm4, 0.0, 1e-12);
	CHECK_NEAR(result.norm_max, 0.0, 1e-12);
	CHECK_NEAR(result.luma_norm1, 0.0, 1e-12);
	CHECK_NEAR(result.chroma_norm1, 0.0, 1e-12);
	CHECK_NEAR(result.score_db, 140.0, 1e-9);
}

TEST(metrics_identity, holds_for_every_scale)
{
	image ref = make_textured_image(64, 64);
	oklab_metrics_result result = score_default(ref, ref);

	CHECK_EQ_INT(result.per_scale.size(), 4);
	for (const oklab_metrics_scale_result &scale : result.per_scale)
	{
		CHECK_NEAR(scale.norm1, 0.0, 1e-12);
		CHECK_NEAR(scale.norm4, 0.0, 1e-12);
		CHECK_NEAR(scale.norm_max, 0.0, 1e-12);
	}
}

TEST(metrics_identity, holds_for_an_hdr_sweep)
{
	image ref = make_grey_image(32, 32, 4.0f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr;

	oklab_metrics_result result = score(ref, ref, cfg);
	CHECK_NEAR(result.norm1, 0.0, 1e-12);
	CHECK_NEAR(result.score_db, 140.0, 1e-9);
}

TEST(metrics_norms, a_flat_field_pools_to_one_value)
{
	image ref = make_grey_image(32, 32, 0.5f);
	image test = make_grey_image(32, 32, 0.52f);

	oklab_metrics_result result = score_default(ref, test);

	CHECK_LT(0.0, result.norm1);
	CHECK_NEAR(result.norm4, result.norm1, 1e-6);
	CHECK_NEAR(result.norm_max, result.norm1, 1e-6);
}

TEST(metrics_norms, a_low_pass_leaves_a_constant_alone)
{
	image ref = make_flat_image(32, 32, 1, 4, 0.40f, 0.20f, 0.60f, 1.0f);
	image test = make_flat_image(32, 32, 1, 4, 0.45f, 0.25f, 0.55f, 1.0f);

	oklab_metrics_config sharp;
	sharp.sigma_luma = 0.0f;
	sharp.sigma_chroma = 0.0f;
	sharp.sigma_mask = 0.0f;

	oklab_metrics_config blurred;
	blurred.sigma_luma = 1.5f;
	blurred.sigma_chroma = 1.5f;
	blurred.sigma_mask = 2.0f;

	oklab_metrics_result a = score(ref, test, sharp);
	oklab_metrics_result b = score(ref, test, blurred);

	CHECK_LT(0.0, a.norm1);
	CHECK_NEAR(b.norm1, a.norm1, 1e-5 * a.norm1);
	CHECK_NEAR(b.score_db, a.score_db, 1e-3);
}

TEST(metrics_norms, stay_ordered)
{
	image ref = make_textured_image(64, 64);
	image test = with_color_offset(ref, 0.03f);

	oklab_metrics_result result = score_default(ref, test);

	CHECK_LT(0.0, result.norm1);
	CHECK_LE(result.norm1, result.norm4);
	CHECK_LE(result.norm4, result.norm_max);

	for (const oklab_metrics_scale_result &scale : result.per_scale)
	{
		CHECK_LE(scale.norm1, scale.norm4);
		CHECK_LE(scale.norm4, scale.norm_max);
	}
}

TEST(metrics_norms, attribution_is_bounded_by_the_total)
{
	image ref = make_textured_image(32, 32);
	image test = with_color_offset(ref, 0.03f);

	oklab_metrics_result result = score_default(ref, test);

	CHECK_LE(result.luma_norm1, result.norm1);
	CHECK_LE(result.chroma_norm1, result.norm1);
	CHECK_LE(result.alpha_norm1, result.norm1);
}

TEST(metrics_monotonic, more_damage_never_scores_better)
{
	image ref = make_textured_image(32, 32);

	double previous_db = 1e9;
	double previous_norm = -1.0;

	for (int i = 1; i <= 6; i++)
	{
		image test = with_color_offset(ref, 0.01f * static_cast<float>(i));
		oklab_metrics_result result = score_default(ref, test);

		CHECK_LT(result.score_db, previous_db);
		CHECK_LT(previous_norm, result.norm1);

		previous_db = result.score_db;
		previous_norm = result.norm1;
	}
}

TEST(metrics_monotonic, the_db_score_tracks_the_norms)
{
	image ref = make_textured_image(32, 32);

	image small = with_color_offset(ref, 0.01f);
	image large = with_color_offset(ref, 0.05f);

	oklab_metrics_result a = score_default(ref, small);
	oklab_metrics_result b = score_default(ref, large);

	CHECK_LT(a.norm1, b.norm1);
	CHECK_LT(b.score_db, a.score_db);
	CHECK_LT(b.score_db, 140.0);
}

TEST(metrics_pyramid, stops_before_a_scale_too_small_to_blur)
{
	image small = make_textured_image(4, 4);
	CHECK_EQ_INT(score_default(small, small).per_scale.size(), 1);

	image medium = make_textured_image(16, 16);
	CHECK_EQ_INT(score_default(medium, medium).per_scale.size(), 2);

	image large = make_textured_image(64, 64);
	CHECK_EQ_INT(score_default(large, large).per_scale.size(), 4);
}

TEST(metrics_pyramid, honours_a_lower_scale_count)
{
	image ref = make_textured_image(64, 64);
	image test = with_color_offset(ref, 0.02f);

	for (int scales = 1; scales <= 4; scales++)
	{
		oklab_metrics_config cfg;
		cfg.scales = scales;

		oklab_metrics_result result = score(ref, test, cfg);
		CHECK_EQ_INT(result.per_scale.size(), scales);
	}
}

TEST(metrics_pyramid, a_zero_scale_count_still_runs_once)
{
	image ref = make_textured_image(32, 32);
	image test = with_color_offset(ref, 0.02f);

	oklab_metrics_config cfg;
	cfg.scales = 0;

	oklab_metrics_result result = score(ref, test, cfg);
	CHECK_EQ_INT(result.per_scale.size(), 1);
	CHECK_FINITE(result.score_db);
}

TEST(metrics_degenerate, a_single_texel_image)
{
	image ref = make_flat_image(1, 1, 1, 4, 0.4f, 0.5f, 0.6f, 1.0f);
	image test = make_flat_image(1, 1, 1, 4, 0.5f, 0.5f, 0.6f, 1.0f);

	oklab_metrics_result result = score_default(ref, test);
	CHECK_EQ_INT(result.per_scale.size(), 1);
	CHECK_FINITE(result.score_db);
	CHECK_LT(0.0, result.norm1);
}

TEST(metrics_degenerate, a_single_row_and_a_single_column)
{
	image row_ref = make_flat_image(32, 1, 1, 4, 0.4f, 0.5f, 0.6f, 1.0f);
	image row_test = with_color_offset(row_ref, 0.05f);
	CHECK_FINITE(score_default(row_ref, row_test).score_db);

	image col_ref = make_flat_image(1, 32, 1, 4, 0.4f, 0.5f, 0.6f, 1.0f);
	image col_test = with_color_offset(col_ref, 0.05f);
	CHECK_FINITE(score_default(col_ref, col_test).score_db);
}

TEST(metrics_degenerate, an_all_black_pair)
{
	image black = make_flat_image(16, 16, 1, 4, 0.0f, 0.0f, 0.0f, 1.0f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr;

	oklab_metrics_result result = score(black, black, cfg);
	CHECK_FINITE(result.score_db);
	CHECK_NEAR(result.norm1, 0.0, 1e-12);
	CHECK_EQ_INT(result.fstop_lo, -2);
	CHECK_EQ_INT(result.fstop_hi, 2);
}

TEST(metrics_degenerate, a_fully_transparent_pair)
{
	image ref = make_flat_image(16, 16, 1, 4, 0.4f, 0.5f, 0.6f, 0.0f);
	image test = make_flat_image(16, 16, 1, 4, 0.9f, 0.1f, 0.2f, 0.0f);

	oklab_metrics_result result = score_default(ref, test);
	CHECK_FINITE(result.score_db);
	CHECK_FINITE(result.norm1);
	CHECK_TRUE(result.coverage_weighted);
}

TEST(metrics_context, opacity_is_measured_not_declared)
{
	image opaque_ref = make_flat_image(16, 16, 1, 4, 0.4f, 0.5f, 0.6f, 1.0f);
	image opaque_test = make_flat_image(16, 16, 1, 4, 0.5f, 0.5f, 0.6f, 1.0f);

	oklab_metrics_result opaque = score_default(opaque_ref, opaque_test);
	CHECK_TRUE(opaque.is_opaque);
	CHECK_FALSE(opaque.scored_alpha);
	CHECK_FALSE(opaque.coverage_weighted);

	image cutout = make_flat_image(16, 16, 1, 4, 0.5f, 0.5f, 0.6f, 0.5f);
	oklab_metrics_result partial = score_default(opaque_ref, cutout);
	CHECK_FALSE(partial.is_opaque);
	CHECK_TRUE(partial.scored_alpha);
	CHECK_TRUE(partial.coverage_weighted);
}

TEST(metrics_context, the_component_count_selects_the_channels)
{
	image ref = make_textured_image(16, 16);
	image test = with_color_offset(ref, 0.02f);

	oklab_metrics_config cfg;

	cfg.input_components = 1;
	oklab_metrics_result luma_only = score(ref, test, cfg);
	CHECK_EQ_INT(luma_only.input_components, 1);
	CHECK_TRUE(luma_only.scored_luma);
	CHECK_FALSE(luma_only.scored_chroma);

	cfg.input_components = 3;
	oklab_metrics_result color = score(ref, test, cfg);
	CHECK_EQ_INT(color.input_components, 3);
	CHECK_TRUE(color.scored_chroma);

	cfg.input_components = 9;
	CHECK_EQ_INT(score(ref, test, cfg).input_components, 4);
}

TEST(metrics_context, an_undeclared_component_count_reads_the_file)
{
	image ref = make_flat_image(16, 16, 1, 3, 0.4f, 0.5f, 0.6f, 1.0f);
	image test = with_color_offset(ref, 0.02f);

	oklab_metrics_config cfg;
	cfg.input_components = 0;

	CHECK_EQ_INT(score(ref, test, cfg).input_components, 3);
}

TEST(metrics_context, no_alpha_disables_coverage_weighting_too)
{
	image ref = make_flat_image(16, 16, 1, 4, 0.4f, 0.5f, 0.6f, 0.5f);
	image test = make_flat_image(16, 16, 1, 4, 0.5f, 0.5f, 0.6f, 0.5f);

	oklab_metrics_config cfg;
	cfg.score_alpha = false;

	oklab_metrics_result result = score(ref, test, cfg);
	CHECK_FALSE(result.scored_alpha);
	CHECK_FALSE(result.coverage_weighted);
}

TEST(metrics_context, the_full_hdr_profile_has_no_alpha_coverage)
{
	image ref = make_flat_image(16, 16, 1, 4, 0.4f, 0.5f, 0.6f, 0.5f);
	image test = make_flat_image(16, 16, 1, 4, 0.5f, 0.5f, 0.6f, 0.5f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr;

	oklab_metrics_result result = score(ref, test, cfg);
	CHECK_TRUE(result.is_hdr);
	CHECK_FALSE(result.scored_alpha);
	CHECK_FALSE(result.coverage_weighted);
}

TEST(metrics_hdr, ldr_profiles_do_not_sweep)
{
	image ref = make_textured_image(16, 16);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::ldr_srgb;

	oklab_metrics_result result = score(ref, ref, cfg);
	CHECK_FALSE(result.is_hdr);
	CHECK_EQ_INT(result.fstop_lo, 0);
	CHECK_EQ_INT(result.fstop_hi, 0);
}

TEST(metrics_hdr, a_declared_fstop_range_is_used_verbatim)
{
	image ref = make_grey_image(16, 16, 4.0f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr_rgb_ldr_a;
	cfg.fstop_auto = false;
	cfg.low_fstop = -3;
	cfg.high_fstop = 1;

	oklab_metrics_result result = score(ref, ref, cfg);
	CHECK_TRUE(result.is_hdr);
	CHECK_EQ_INT(result.fstop_lo, -3);
	CHECK_EQ_INT(result.fstop_hi, 1);
}

TEST(metrics_hdr, an_auto_range_brackets_the_measured_exposure)
{
	image ref = make_grey_image(16, 16, 0.18f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr;
	cfg.fstop_auto = true;

	oklab_metrics_result result = score(ref, ref, cfg);
	CHECK_EQ_INT(result.fstop_lo, -2);
	CHECK_EQ_INT(result.fstop_hi, 2);

	image dark = make_grey_image(16, 16, 0.18f / 8.0f);
	oklab_metrics_result shifted = score(dark, dark, cfg);
	CHECK_EQ_INT(shifted.fstop_lo, 1);
	CHECK_EQ_INT(shifted.fstop_hi, 5);
}

TEST(metrics_hdr, the_sweep_reads_the_reference_not_the_test)
{
	image ref = make_grey_image(16, 16, 0.18f);
	image test = make_grey_image(16, 16, 0.18f / 8.0f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::hdr;

	oklab_metrics_result result = score(ref, test, cfg);
	CHECK_EQ_INT(result.fstop_lo, -2);
	CHECK_EQ_INT(result.fstop_hi, 2);
}

TEST(metrics_normal, an_identical_map_has_no_angular_error)
{
	image ref = make_normal_image(16, 16, 0.0f, 0.0f, 1.0f);

	oklab_metrics_config cfg;
	cfg.profile = color_profile::ldr;
	cfg.is_normal_map = true;

	oklab_metrics_result result = score(ref, ref, cfg);
	CHECK_TRUE(result.is_normal_map);
	CHECK_NEAR(result.mean_angular_error, 0.0, 1e-4);
	CHECK_NEAR(result.worst_angular_error, 0.0, 1e-4);
	CHECK_NEAR(result.masked_angular_norm1, 0.0, 1e-4);
}

TEST(metrics_normal, known_angles_come_back_exactly)
{
	oklab_metrics_config cfg;
	cfg.profile = color_profile::ldr;
	cfg.is_normal_map = true;

	image up = make_normal_image(16, 16, 0.0f, 0.0f, 1.0f);

	image sideways = make_normal_image(16, 16, 1.0f, 0.0f, 0.0f);
	oklab_metrics_result quarter = score(up, sideways, cfg);
	CHECK_NEAR(quarter.mean_angular_error, 90.0, 1e-3);
	CHECK_NEAR(quarter.worst_angular_error, 90.0, 1e-3);

	image inverted = make_normal_image(16, 16, 0.0f, 0.0f, -1.0f);
	oklab_metrics_result half = score(up, inverted, cfg);
	CHECK_NEAR(half.mean_angular_error, 180.0, 1e-3);
	CHECK_NEAR(half.worst_angular_error, 180.0, 1e-3);
}

TEST(metrics_normal, a_zero_length_texel_reads_as_the_surface_normal)
{
	oklab_metrics_config cfg;
	cfg.profile = color_profile::ldr;
	cfg.is_normal_map = true;

	image up = make_normal_image(16, 16, 0.0f, 0.0f, 1.0f);
	image degenerate = make_normal_image(16, 16, 0.0f, 0.0f, 0.0f);

	oklab_metrics_result result = score(up, degenerate, cfg);
	CHECK_NEAR(result.mean_angular_error, 0.0, 1e-4);
	CHECK_FINITE(result.masked_angular_norm1);
}

TEST(metrics_normal, angular_error_grows_with_the_tilt)
{
	oklab_metrics_config cfg;
	cfg.profile = color_profile::ldr;
	cfg.is_normal_map = true;

	image up = make_normal_image(16, 16, 0.0f, 0.0f, 1.0f);

	double previous = -1.0;
	for (int i = 1; i <= 8; i++)
	{
		float tilt = 0.1f * static_cast<float>(i);
		image tilted = make_normal_image(16, 16, tilt, 0.0f, 1.0f);

		oklab_metrics_result result = score(up, tilted, cfg);
		CHECK_LT(previous, result.mean_angular_error);
		previous = result.mean_angular_error;
	}
}

TEST(metrics_volume, every_slice_is_scored)
{
	image ref = make_flat_image(16, 16, 4, 4, 0.4f, 0.5f, 0.6f, 1.0f);

	image test = ref;
	size_t texels = test.texels_per_slice();
	for (size_t i = 0; i < texels; i++)
	{
		test.slices[2][4 * i + 0] = 0.9f;
	}

	oklab_metrics_result result = score_default(ref, test);
	CHECK_LT(0.0, result.norm1);
	CHECK_LT(result.score_db, 140.0);

	image flat_ref = make_flat_image(16, 16, 1, 4, 0.4f, 0.5f, 0.6f, 1.0f);
	image flat_test = make_flat_image(16, 16, 1, 4, 0.9f, 0.5f, 0.6f, 1.0f);
	CHECK_LT(score_default(flat_ref, flat_test).score_db, result.score_db);
}

TEST(metrics_error_map, is_written_at_full_scale)
{
	image ref = make_textured_image(16, 16);
	image test = with_color_offset(ref, 0.05f);

	oklab_metrics_config cfg;
	oklab_metrics_result result;
	std::string error;
	std::vector<uint8_t> map;

	CHECK_TRUE(compute_oklab_metrics(ref, test, cfg, result, error, &map));
	CHECK_EQ_INT(map.size(), 16 * 16 * 4);

	for (size_t i = 0; i < 16 * 16; i++)
	{
		CHECK_EQ_INT(map[4 * i + 3], 255);
		CHECK_EQ_INT(map[4 * i + 0], map[4 * i + 1]);
		CHECK_EQ_INT(map[4 * i + 1], map[4 * i + 2]);
	}
}

TEST(metrics_error_map, is_optional)
{
	image ref = make_textured_image(16, 16);
	image test = with_color_offset(ref, 0.05f);

	oklab_metrics_config cfg;
	oklab_metrics_result with_map;
	oklab_metrics_result without_map;
	std::string error;
	std::vector<uint8_t> map;

	CHECK_TRUE(compute_oklab_metrics(ref, test, cfg, with_map, error, &map));
	CHECK_TRUE(compute_oklab_metrics(ref, test, cfg, without_map, error, nullptr));

	CHECK_NEAR(with_map.score_db, without_map.score_db, 1e-12);
}
