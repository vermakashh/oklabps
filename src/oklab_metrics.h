// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// An Oklab error metric with contrast masking and p-norm pooling.
//
// The metric follows the shape of the JPEG XL family of metrics, but uses
// Oklab instead of XYB and keeps the stages separable so each one can be
// ablated:
//
//   1. Decode both images to linear light and convert to Oklab.
//   2. Low pass the chroma axes to model the lower spatial acuity of the
//      chroma channels, optionally low pass luma as well.
//   3. Build a contrast masking field from the reference luma, so error in
//      busy regions is discounted relative to error in flat regions.
//   4. Weight the masked luma and chroma differences into a per-texel error.
//   5. Pool with several p-norms, repeated over a multi-scale pyramid.
//
// The p-norms matter: a 1-norm reports the average error, where a 4-norm is
// dominated by the worst regions. Blocking artifacts are local, so the high
// order norms are what separate a block-compressed image from a uniformly
// noisy one with the same mean error.
//
// Around that core the scorer reuses the three paths the astcenc CLI already
// has, so every astcenc flow is covered:
//
//   - HDR is scored across the same exposure sweep that mPSNR and HDR SSIM
//     use, by tone mapping both images at each fstop and averaging.
//   - 3D volumes are scored per slice, as astcenc's SSIM is, with the texel
//     statistics accumulated across the whole volume before pooling.
//   - Normal maps are scored by angular error instead of color error, since
//     the stored values are a direction and not a color at all. The masking
//     and pooling stages are shared with the color path.
// ----------------------------------------------------------------------------

#ifndef OKLAB_METRICS_H_INCLUDED
#define OKLAB_METRICS_H_INCLUDED

#include <cstdint>
#include <string>
#include <vector>

#include "image_types.h"

/**
 * @brief Tuning and context for the Oklab metric.
 *
 * The tuning defaults come from a grid search against SSIMULACRA2 on
 * Test/Images/Small. They sit on a broad plateau rather than a sharp peak,
 * but they are fitted to that corpus and to a reference metric rather than to
 * human ratings. Treat them as a starting point.
 *
 * The context fields are not tuning. They are the facts the user declares on
 * the command line, exactly as they would declare them to astcenc, and they
 * decide which of the scoring paths run.
 */
struct oklab_metrics_config
{
	/* ------------------------------------------------------------------ */
	/* Declared context, mirroring the astcenc command line                */
	/* ------------------------------------------------------------------ */

	/** @brief The declared color profile; HDR profiles run an exposure sweep. */
	color_profile profile { color_profile::ldr_srgb };

	/** @brief @c true if the images hold normal vectors rather than color. */
	bool is_normal_map { false };

	/**
	 * @brief The component count to score, or 0 to use the reference file's.
	 *
	 * One component scores luma only, two scores luma and alpha, and three or
	 * four add chroma. This mirrors how astcenc builds its component mask.
	 */
	int input_components { 0 };

	/** @brief The low exposure fstop for HDR scoring. */
	int low_fstop { -2 };

	/** @brief The high exposure fstop for HDR scoring. */
	int high_fstop { 2 };

	/** @brief @c true to derive the fstop range from the reference exposure. */
	bool fstop_auto { true };

	/* ------------------------------------------------------------------ */
	/* Perceptual tuning                                                   */
	/* ------------------------------------------------------------------ */

	/** @brief Gaussian sigma applied to the luma axis, in texels. */
	float sigma_luma { 0.0f };

	/** @brief Gaussian sigma applied to the chroma axes, in texels. */
	float sigma_chroma { 1.5f };

	/** @brief Gaussian sigma used to pool the activity field, in texels. */
	float sigma_mask { 2.0f };

	/** @brief Masking strength for luma error. */
	float mask_k_luma { 96.0f };

	/** @brief Masking strength for chroma error, normally weaker than luma. */
	float mask_k_chroma { 32.0f };

	/** @brief Exponent applied to the masking denominator. */
	float mask_exp { 0.75f };

	/** @brief Relative weight of the luma error term. */
	float weight_luma { 1.0f };

	/** @brief Relative weight of the chroma error term. */
	float weight_chroma { 1.0f };

	/** @brief Relative weight of the alpha error term. */
	float weight_alpha { 1.0f };

	/** @brief The number of pyramid scales to pool over. */
	int scales { 4 };

	/** @brief @c false to exclude alpha even when the image has coverage. */
	bool score_alpha { true };

	/**
	 * @brief @c true to scale color error by how visible the texel is.
	 *
	 * Color error in a fully transparent texel cannot be seen, so charging it
	 * at full price overstates the damage on cutout foliage and decal atlases,
	 * where most of the sheet is empty. With this set the luma and chroma
	 * terms are scaled by max(reference alpha, test alpha): the maximum,
	 * rather than the reference alpha, so that color revealed by compression
	 * turning a transparent texel opaque still counts.
	 *
	 * The alpha term itself is never scaled, because an error in coverage is
	 * visible wherever it happens.
	 *
	 * Turn this off for workflows that care about the color stored under zero
	 * alpha, such as premultiplied pipelines or anything that relies on the
	 * bleed from bilinear filtering and mip generation.
	 */
	bool coverage_weighting { true };
};

/**
 * @brief Pooled error statistics for one pyramid scale.
 */
struct oklab_metrics_scale_result
{
	/** @brief The scale width in texels. */
	int width { 0 };

	/** @brief The scale height in texels. */
	int height { 0 };

	/** @brief The 1-norm of the combined error. */
	double norm1 { 0.0 };

	/** @brief The 4-norm of the combined error. */
	double norm4 { 0.0 };

	/** @brief The maximum combined error. */
	double norm_max { 0.0 };

	/** @brief The 1-norm of the masked luma error alone. */
	double luma_norm1 { 0.0 };

	/** @brief The 1-norm of the masked chroma error alone. */
	double chroma_norm1 { 0.0 };

	/** @brief The 1-norm of the alpha error alone. */
	double alpha_norm1 { 0.0 };
};

/**
 * @brief The result of an Oklab metric comparison.
 */
struct oklab_metrics_result
{
	/* ------------------------------------------------------------------ */
	/* Color scores                                                        */
	/* ------------------------------------------------------------------ */

	/** @brief The scale-pooled 1-norm, in Oklab units. */
	double norm1 { 0.0 };

	/** @brief The scale-pooled 4-norm, in Oklab units. */
	double norm4 { 0.0 };

	/** @brief The worst per-texel error at any scale, in Oklab units. */
	double norm_max { 0.0 };

	/** @brief The scale-pooled luma 1-norm, for error attribution. */
	double luma_norm1 { 0.0 };

	/** @brief The scale-pooled chroma 1-norm, for error attribution. */
	double chroma_norm1 { 0.0 };

	/** @brief The scale-pooled alpha 1-norm, for error attribution. */
	double alpha_norm1 { 0.0 };

	/** @brief The headline score in dB, where higher is better. */
	double score_db { 0.0 };

	/** @brief Per-scale statistics, finest scale first. */
	std::vector<oklab_metrics_scale_result> per_scale;

	/* ------------------------------------------------------------------ */
	/* Normal map scores, populated only when is_normal_map is set         */
	/* ------------------------------------------------------------------ */

	/** @brief @c true if the angular error fields below are populated. */
	bool is_normal_map { false };

	/** @brief Mean angular error in degrees, matching astcenc. */
	double mean_angular_error { 0.0 };

	/** @brief Worst angular error in degrees, matching astcenc. */
	double worst_angular_error { 0.0 };

	/** @brief Masking weighted mean angular error, in degrees. */
	double masked_angular_norm1 { 0.0 };

	/** @brief Masking weighted 4-norm angular error, in degrees. */
	double masked_angular_norm4 { 0.0 };

	/* ------------------------------------------------------------------ */
	/* The context that was actually used, for reporting                   */
	/* ------------------------------------------------------------------ */

	/** @brief @c true if every texel of the test image was fully opaque. */
	bool is_opaque { true };

	/** @brief @c true if luma participated in the combined error. */
	bool scored_luma { true };

	/** @brief @c true if chroma participated in the combined error. */
	bool scored_chroma { false };

	/** @brief @c true if alpha participated in the combined error. */
	bool scored_alpha { false };

	/** @brief @c true if color error was scaled by per-texel coverage. */
	bool coverage_weighted { false };

	/** @brief @c true if the score ran over an HDR exposure sweep. */
	bool is_hdr { false };

	/** @brief The low exposure fstop that was used. */
	int fstop_lo { 0 };

	/** @brief The high exposure fstop that was used. */
	int fstop_hi { 0 };

	/** @brief The component count that drove the channel selection. */
	int input_components { 0 };
};

/**
 * @brief Compare two images with the Oklab metric.
 *
 * Both images must have the same dimensions and depth.
 *
 * @param      ref         The reference image, normally the uncompressed source.
 * @param      test        The image under test, normally the astcenc round trip.
 * @param      cfg         The declared context and metric tuning.
 * @param[out] result      The comparison result.
 * @param[out] error       The failure reason, if this returns @c false.
 * @param[out] error_map   Optional RGBA8 error map of slice 0 at full scale.
 *
 * @return @c true if the comparison ran.
 */
bool compute_oklab_metrics(
	const image& ref,
	const image& test,
	const oklab_metrics_config& cfg,
	oklab_metrics_result& result,
	std::string& error,
	std::vector<uint8_t>* error_map = nullptr);

#endif
