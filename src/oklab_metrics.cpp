// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// An Oklab error metric with contrast masking and p-norm pooling.
// ----------------------------------------------------------------------------

#include "oklab_metrics.h"
#include "oklab.h"

#include <algorithm>
#include <cmath>

/** @brief Radians to degrees. */
static constexpr double RAD_TO_DEG = 57.295779513082320876798154814105;

/**
 * @brief Reflect an out of range sample index back into the image.
 *
 * The edge texel is not repeated, which matches the mirror extension used by
 * the JPEG XL family of metrics.
 *
 * @param i   The sample index, which may be out of range.
 * @param n   The axis length in texels.
 *
 * @return The reflected index, in range [0, n).
 */
static inline int mirror_index(
	int i,
	int n
) {
	if (n == 1)
	{
		return 0;
	}

	while ((i < 0) || (i >= n))
	{
		if (i < 0)
		{
			i = -i;
		}

		if (i >= n)
		{
			i = 2 * (n - 1) - i;
		}
	}

	return i;
}

/**
 * @brief Build a normalized Gaussian kernel.
 *
 * @param sigma   The Gaussian sigma in texels; zero returns an identity kernel.
 *
 * @return The kernel, with the center tap in the middle.
 */
static std::vector<float> gaussian_kernel(
	float sigma
) {
	if (sigma <= 0.0f)
	{
		return { 1.0f };
	}

	int radius = static_cast<int>(std::ceil(3.0f * sigma));
	std::vector<float> kernel(2 * radius + 1);

	float sum = 0.0f;
	for (int k = -radius; k <= radius; k++)
	{
		float offset = static_cast<float>(k);
		float weight = std::exp(-(offset * offset) / (2.0f * sigma * sigma));
		kernel[k + radius] = weight;
		sum += weight;
	}

	for (float& weight : kernel)
	{
		weight /= sum;
	}

	return kernel;
}

/**
 * @brief Apply a separable Gaussian blur to one plane in place.
 *
 * @param[in,out] plane    The plane to blur.
 * @param         width    The plane width in texels.
 * @param         height   The plane height in texels.
 * @param         sigma    The Gaussian sigma in texels.
 */
static void blur_plane(
	std::vector<float>& plane,
	int width,
	int height,
	float sigma
) {
	std::vector<float> kernel = gaussian_kernel(sigma);
	if (kernel.size() == 1)
	{
		return;
	}

	int radius = static_cast<int>(kernel.size() / 2);
	std::vector<float> scratch(plane.size());

	// Horizontal pass
	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width; x++)
		{
			float sum = 0.0f;
			for (int k = -radius; k <= radius; k++)
			{
				int sx = mirror_index(x + k, width);
				sum += kernel[k + radius] * plane[y * width + sx];
			}

			scratch[y * width + x] = sum;
		}
	}

	// Vertical pass
	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width; x++)
		{
			float sum = 0.0f;
			for (int k = -radius; k <= radius; k++)
			{
				int sy = mirror_index(y + k, height);
				sum += kernel[k + radius] * scratch[sy * width + x];
			}

			plane[y * width + x] = sum;
		}
	}
}

/**
 * @brief Blur one plane, weighting each sample by how visible it is.
 *
 * This is premultiplied filtering: blur(plane * weight) / blur(weight). Without
 * it, color sitting under zero alpha bleeds into its covered neighbors during
 * the low pass, and a weighting applied afterwards cannot take it back out.
 *
 * Where a whole neighborhood is transparent the quotient is undefined. Those
 * texels are fully discounted by the coverage weighting later, so the plain
 * blur is used there and the value never reaches the score.
 *
 * With a weight of 1 everywhere this reduces exactly to blur_plane(), because
 * the kernel sums to one. That is what keeps opaque images bit identical.
 *
 * @param[in,out] plane    The plane to blur.
 * @param         weight   The per-texel weight, normally alpha.
 * @param         width    The width in texels.
 * @param         height   The height in texels.
 * @param         sigma    The Gaussian sigma in texels.
 */
static void blur_plane_weighted(
	std::vector<float>& plane,
	const std::vector<float>& weight,
	int width,
	int height,
	float sigma
) {
	if (gaussian_kernel(sigma).size() == 1)
	{
		return;
	}

	size_t texels = plane.size();

	std::vector<float> premultiplied(texels);
	for (size_t i = 0; i < texels; i++)
	{
		premultiplied[i] = plane[i] * weight[i];
	}

	std::vector<float> blurred_weight = weight;
	std::vector<float> plain = plane;

	blur_plane(premultiplied, width, height, sigma);
	blur_plane(blurred_weight, width, height, sigma);
	blur_plane(plain, width, height, sigma);

	for (size_t i = 0; i < texels; i++)
	{
		plane[i] = (blurred_weight[i] > 1e-4f) ? (premultiplied[i] / blurred_weight[i])
		                                       : plain[i];
	}
}

/**
 * @brief Convert linear light RGBA to Oklab planes.
 *
 * @param      linear    The linear light RGBA data.
 * @param      texels    The number of texels.
 * @param[out] plane_l   The lightness plane.
 * @param[out] plane_a   The green-red chroma plane.
 * @param[out] plane_b   The blue-yellow chroma plane.
 * @param[out] plane_x   The alpha plane.
 */
static void to_oklab_planes(
	const std::vector<float>& linear,
	size_t texels,
	std::vector<float>& plane_l,
	std::vector<float>& plane_a,
	std::vector<float>& plane_b,
	std::vector<float>& plane_x
) {
	plane_l.resize(texels);
	plane_a.resize(texels);
	plane_b.resize(texels);
	plane_x.resize(texels);

	for (size_t i = 0; i < texels; i++)
	{
		oklab4 lab = linear_srgb_to_oklab(
			linear[4 * i + 0], linear[4 * i + 1], linear[4 * i + 2]);

		plane_l[i] = lab.L;
		plane_a[i] = lab.a;
		plane_b[i] = lab.b;
		plane_x[i] = linear[4 * i + 3];
	}
}

/**
 * @brief Build a contrast masking field from a reference plane.
 *
 * Activity is the local gradient magnitude, pooled with a Gaussian. Texels in
 * busy neighborhoods get a high activity value, and their error is discounted
 * because the eye is less sensitive to error near high contrast detail.
 *
 * @param plane    The reference plane, normally lightness.
 * @param width    The plane width in texels.
 * @param height   The plane height in texels.
 * @param sigma    The pooling sigma in texels.
 *
 * @return The activity field.
 */
static std::vector<float> activity_field(
	const std::vector<float>& plane,
	int width,
	int height,
	float sigma
) {
	std::vector<float> activity(plane.size());

	for (int y = 0; y < height; y++)
	{
		for (int x = 0; x < width; x++)
		{
			int xm = mirror_index(x - 1, width);
			int xp = mirror_index(x + 1, width);
			int ym = mirror_index(y - 1, height);
			int yp = mirror_index(y + 1, height);

			float gx = 0.5f * (plane[y * width + xp] - plane[y * width + xm]);
			float gy = 0.5f * (plane[yp * width + x] - plane[ym * width + x]);
			activity[y * width + x] = std::sqrt(gx * gx + gy * gy);
		}
	}

	blur_plane(activity, width, height, sigma);
	return activity;
}

/**
 * @brief Halve the resolution of one linear light RGBA slice.
 *
 * Averaging happens in linear light, which is the only place where averaging
 * texels is physically meaningful. For HDR this runs before tone mapping, so
 * the pyramid is built in scene light and only the scoring pass is exposed.
 *
 * Volumes are downsampled within each slice and never across slices, because
 * the scoring itself is per slice, as astcenc's SSIM is.
 *
 * @param      src          The source linear light RGBA data.
 * @param      width        The source width in texels.
 * @param      height       The source height in texels.
 * @param      coverage_aware   @c true to weight color by alpha while averaging.
 * @param[out] dst          The half resolution output.
 * @param[out] dst_width    The output width in texels.
 * @param[out] dst_height   The output height in texels.
 */
static void downsample2(
	const std::vector<float>& src,
	int width,
	int height,
	bool coverage_aware,
	std::vector<float>& dst,
	int& dst_width,
	int& dst_height
) {
	dst_width = std::max(width / 2, 1);
	dst_height = std::max(height / 2, 1);
	dst.assign(static_cast<size_t>(dst_width) * dst_height * 4, 0.0f);

	for (int y = 0; y < dst_height; y++)
	{
		for (int x = 0; x < dst_width; x++)
		{
			int x0 = std::min(2 * x, width - 1);
			int x1 = std::min(2 * x + 1, width - 1);
			int y0 = std::min(2 * y, height - 1);
			int y1 = std::min(2 * y + 1, height - 1);

			const int offsets[4] {
				4 * (y0 * width + x0), 4 * (y0 * width + x1),
				4 * (y1 * width + x0), 4 * (y1 * width + x1)
			};

			// Alpha is averaged plainly: coverage really is the mean of the
			// four. Color is averaged weighted by that coverage, so a covered
			// texel next to a transparent one does not inherit whatever color
			// happens to be stored in the empty space.
			float alpha_sum = 0.0f;
			for (int q = 0; q < 4; q++)
			{
				alpha_sum += src[offsets[q] + 3];
			}

			bool weighted = coverage_aware && (alpha_sum > 1e-4f);

			for (int c = 0; c < 3; c++)
			{
				float sum = 0.0f;
				for (int q = 0; q < 4; q++)
				{
					float w = weighted ? src[offsets[q] + 3] : 1.0f;
					sum += w * src[offsets[q] + c];
				}

				dst[4 * (y * dst_width + x) + c] = sum / (weighted ? alpha_sum : 4.0f);
			}

			dst[4 * (y * dst_width + x) + 3] = alpha_sum * 0.25f;
		}
	}
}

/**
 * @brief Map one linear light slice into display range for a given exposure.
 *
 * For LDR the slice is already display referred and is passed through. For HDR
 * this applies the astcenc mPSNR tone map and then undoes its 2.2 gamma, since
 * Oklab needs linear light. The two steps compose to a clamped exposure scale,
 * but they are written out so the tie to tone_map_hdr() stays explicit.
 *
 * Alpha is never tone mapped: it is coverage, and under the HDR RGB with LDR
 * alpha profile it is already display referred.
 *
 * @param      src      The linear light RGBA data.
 * @param      texels   The texel count.
 * @param      is_hdr   @c true to apply the exposure and tone map.
 * @param      fstop    The exposure fstop.
 * @param[out] dst      The display referred linear light output.
 */
static void to_display(
	const std::vector<float>& src,
	size_t texels,
	bool is_hdr,
	int fstop,
	std::vector<float>& dst
) {
	if (!is_hdr)
	{
		dst = src;
		return;
	}

	dst.resize(texels * 4);
	for (size_t i = 0; i < texels; i++)
	{
		for (int c = 0; c < 3; c++)
		{
			float encoded = tone_map_hdr(src[4 * i + c], fstop) / 255.0f;
			dst[4 * i + c] = std::pow(encoded, 2.2f);
		}

		dst[4 * i + 3] = src[4 * i + 3];
	}
}

/**
 * @brief Take the log of an error term, with a floor for exact zeros.
 *
 * Exposures are combined as a geometric mean, which is a mean of logs. A
 * perfectly scored exposure would otherwise take the whole result to zero.
 *
 * @param value   The error term.
 *
 * @return The floored natural log.
 */
static inline double log_error(
	double value
) {
	return std::log(std::max(value, 1e-12));
}

/**
 * @brief Undo log_error(), mapping the floor back to zero.
 *
 * @param value   The accumulated mean of logs.
 *
 * @return The error term.
 */
static inline double exp_error(
	double value
) {
	double result = std::exp(value);
	return (result <= 1e-11) ? 0.0 : result;
}

/**
 * @brief Which error terms participate in the combined score.
 */
struct channel_mask
{
	/** @brief @c true to include the masked luma difference. */
	bool luma { true };

	/** @brief @c true to include the masked chroma difference. */
	bool chroma { true };

	/** @brief @c true to include the alpha difference. */
	bool alpha { false };

	/** @brief @c true to scale the color terms by per-texel coverage. */
	bool coverage { false };
};

/**
 * @brief Running error statistics across slices, exposures and texels.
 */
struct error_accumulator
{
	/** @brief The sum of per-texel errors. */
	double sum1 { 0.0 };

	/** @brief The sum of per-texel errors raised to the fourth power. */
	double sum4 { 0.0 };

	/** @brief The largest per-texel error seen. */
	double max_error { 0.0 };

	/** @brief The sum of masked luma errors. */
	double sum_luma { 0.0 };

	/** @brief The sum of masked chroma errors. */
	double sum_chroma { 0.0 };

	/** @brief The sum of alpha errors. */
	double sum_alpha { 0.0 };

	/** @brief The number of samples accumulated. */
	double count { 0.0 };
};

/**
 * @brief Accumulate the Oklab error for one slice at one exposure.
 *
 * @param         ref_linear    The display referred reference data.
 * @param         test_linear   The display referred test data.
 * @param         width         The width in texels.
 * @param         height        The height in texels.
 * @param         cfg           The metric tuning.
 * @param         mask          The participating error terms.
 * @param[in,out] acc           The accumulator to add into.
 * @param[out]    error_plane   Optional per-texel error output.
 */
static void score_pass(
	const std::vector<float>& ref_linear,
	const std::vector<float>& test_linear,
	int width,
	int height,
	const oklab_metrics_config& cfg,
	const channel_mask& mask,
	error_accumulator& acc,
	std::vector<float>* error_plane
) {
	size_t texels = static_cast<size_t>(width) * static_cast<size_t>(height);

	std::vector<float> ref_l, ref_a, ref_b, ref_x;
	std::vector<float> test_l, test_a, test_b, test_x;
	to_oklab_planes(ref_linear, texels, ref_l, ref_a, ref_b, ref_x);
	to_oklab_planes(test_linear, texels, test_l, test_a, test_b, test_x);

	// Build the masking field before any low pass, so masking sees the detail
	// that actually does the masking
	std::vector<float> activity = activity_field(ref_l, width, height, cfg.sigma_mask);

	// Contrast sensitivity low pass; chroma acuity is much lower than luma.
	// With coverage weighting the low pass has to be alpha aware, or color
	// stored under zero alpha bleeds into its covered neighbors here and no
	// amount of weighting afterwards can remove it again.
	if (mask.coverage)
	{
		blur_plane_weighted(ref_l, ref_x, width, height, cfg.sigma_luma);
		blur_plane_weighted(test_l, test_x, width, height, cfg.sigma_luma);
		blur_plane_weighted(ref_a, ref_x, width, height, cfg.sigma_chroma);
		blur_plane_weighted(test_a, test_x, width, height, cfg.sigma_chroma);
		blur_plane_weighted(ref_b, ref_x, width, height, cfg.sigma_chroma);
		blur_plane_weighted(test_b, test_x, width, height, cfg.sigma_chroma);
	}
	else
	{
		blur_plane(ref_l, width, height, cfg.sigma_luma);
		blur_plane(test_l, width, height, cfg.sigma_luma);
		blur_plane(ref_a, width, height, cfg.sigma_chroma);
		blur_plane(test_a, width, height, cfg.sigma_chroma);
		blur_plane(ref_b, width, height, cfg.sigma_chroma);
		blur_plane(test_b, width, height, cfg.sigma_chroma);
	}

	if (error_plane)
	{
		error_plane->assign(texels, 0.0f);
	}

	for (size_t i = 0; i < texels; i++)
	{
		float act = activity[i];
		float mask_l = 1.0f / std::pow(1.0f + cfg.mask_k_luma * act, cfg.mask_exp);
		float mask_c = 1.0f / std::pow(1.0f + cfg.mask_k_chroma * act, cfg.mask_exp);

		float err_l = 0.0f;
		if (mask.luma)
		{
			err_l = cfg.weight_luma * std::fabs(ref_l[i] - test_l[i]) * mask_l;
		}

		float err_c = 0.0f;
		if (mask.chroma)
		{
			float da = ref_a[i] - test_a[i];
			float db = ref_b[i] - test_b[i];
			err_c = cfg.weight_chroma * std::sqrt(da * da + db * db) * mask_c;
		}

		// Color error is only as visible as the texel it sits in. Scale by the
		// larger of the two alphas, so that color revealed by compression
		// turning a transparent texel opaque is still charged in full, while
		// color buried under zero coverage in both images is not charged at
		// all. The alpha term below is deliberately left unscaled: an error in
		// coverage is visible wherever it happens.
		if (mask.coverage)
		{
			float cov = std::max(ref_x[i], test_x[i]);
			err_l *= cov;
			err_c *= cov;
		}

		float err_a = 0.0f;
		if (mask.alpha)
		{
			err_a = cfg.weight_alpha * std::fabs(ref_x[i] - test_x[i]);
		}

		float err = std::sqrt(err_l * err_l + err_c * err_c + err_a * err_a);

		acc.sum1 += err;
		acc.sum4 += static_cast<double>(err) * err * err * err;
		acc.max_error = std::max(acc.max_error, static_cast<double>(err));
		acc.sum_luma += err_l;
		acc.sum_chroma += err_c;
		acc.sum_alpha += err_a;
		acc.count += 1.0;

		if (error_plane)
		{
			(*error_plane)[i] = err;
		}
	}
}

/**
 * @brief Decode one stored texel into a unit normal.
 *
 * Matches the astcenc decode: the stored value is an unsigned normalized
 * encoding of a signed direction, so it is rescaled and then normalized.
 *
 * @param      texel   The four stored channels.
 * @param[out] out     The unit normal.
 */
static void decode_normal(
	const float* texel,
	float out[3]
) {
	float x = texel[0] * 2.0f - 1.0f;
	float y = texel[1] * 2.0f - 1.0f;
	float z = texel[2] * 2.0f - 1.0f;

	float length = std::sqrt(x * x + y * y + z * z);
	if (length < 1e-8f)
	{
		// A zero length vector has no direction; pick the surface normal so
		// that two degenerate texels compare as equal rather than as opposite
		out[0] = 0.0f;
		out[1] = 0.0f;
		out[2] = 1.0f;
		return;
	}

	out[0] = x / length;
	out[1] = y / length;
	out[2] = z / length;
}

/**
 * @brief Score a normal map by angular error.
 *
 * The plain mean and worst angular errors match what astcenc already reports.
 * The masked norms reuse the masking and pooling stages from the color path,
 * with activity measured on the reference normal field: error where the
 * surface direction is already changing fast is less visible once the normal
 * is used for shading.
 *
 * This runs at full resolution only. A downsampled normal map is not a normal
 * map, so there is no pyramid here.
 *
 * @param      ref      The reference image.
 * @param      test     The image under test.
 * @param      cfg      The metric tuning.
 * @param[out] result   The result to populate.
 */
static void score_normal_map(
	const image& ref,
	const image& test,
	const oklab_metrics_config& cfg,
	oklab_metrics_result& result
) {
	size_t texels = ref.texels_per_slice();
	double total = static_cast<double>(texels) * static_cast<double>(ref.dim_z);

	double sum_angle = 0.0;
	double worst_angle = 0.0;
	double masked_sum1 = 0.0;
	double masked_sum4 = 0.0;

	std::vector<float> angles(texels);
	std::vector<float> ref_z(texels);

	for (int z = 0; z < ref.dim_z; z++)
	{
		const std::vector<float>& ref_slice = ref.slices[z];
		const std::vector<float>& test_slice = test.slices[z];

		for (size_t i = 0; i < texels; i++)
		{
			float n1[3];
			float n2[3];
			decode_normal(&ref_slice[4 * i], n1);
			decode_normal(&test_slice[4 * i], n2);

			// Float error can push the dot product outside the acos domain
			float cos_angle = n1[0] * n2[0] + n1[1] * n2[1] + n1[2] * n2[2];
			cos_angle = std::min(std::max(cos_angle, -1.0f), 1.0f);

			double degrees = std::acos(static_cast<double>(cos_angle)) * RAD_TO_DEG;
			angles[i] = static_cast<float>(degrees);

			sum_angle += degrees;
			worst_angle = std::max(worst_angle, degrees);

			// Activity for normal maps is the swing of the reference direction,
			// summarized here by its z component, which is what varies as the
			// surface tilts away from the viewer
			ref_z[i] = n1[2];
		}

		std::vector<float> activity = activity_field(ref_z, ref.dim_x, ref.dim_y, cfg.sigma_mask);

		for (size_t i = 0; i < texels; i++)
		{
			float mask = 1.0f / std::pow(1.0f + cfg.mask_k_luma * activity[i], cfg.mask_exp);
			double masked = static_cast<double>(angles[i]) * mask;

			masked_sum1 += masked;
			masked_sum4 += masked * masked * masked * masked;
		}
	}

	result.is_normal_map = true;
	result.mean_angular_error = sum_angle / total;
	result.worst_angular_error = worst_angle;
	result.masked_angular_norm1 = masked_sum1 / total;
	result.masked_angular_norm4 = std::pow(masked_sum4 / total, 0.25);
}

/**
 * @brief Measure whether every texel of an image is fully opaque.
 *
 * astcenc measures this rather than taking the user's word for it, because a
 * four channel file with an all-opaque alpha should not be penalized for
 * alpha error that cannot exist.
 *
 * @param img   The image to measure.
 *
 * @return @c true if no texel has an alpha below 1.0.
 */
static bool measure_is_opaque(
	const image& img
) {
	size_t texels = img.texels_per_slice();
	for (const std::vector<float>& slice : img.slices)
	{
		for (size_t i = 0; i < texels; i++)
		{
			if (slice[4 * i + 3] != 1.0f)
			{
				return false;
			}
		}
	}

	return true;
}

/* See header for documentation. */
bool compute_oklab_metrics(
	const image& ref,
	const image& test,
	const oklab_metrics_config& cfg,
	oklab_metrics_result& result,
	std::string& error,
	std::vector<uint8_t>* error_map
) {
	if ((ref.dim_x != test.dim_x) || (ref.dim_y != test.dim_y))
	{
		error = "image dimensions do not match";
		return false;
	}

	if (ref.dim_z != test.dim_z)
	{
		error = "image depths do not match";
		return false;
	}

	if ((ref.dim_x <= 0) || (ref.dim_y <= 0) || (ref.dim_z <= 0))
	{
		error = "image is empty";
		return false;
	}

	result = oklab_metrics_result();

	// The component count is declared, or read from the reference file. Which
	// channels actually carry signal is not inferable from the pixels.
	int components = (cfg.input_components > 0) ? cfg.input_components : ref.channels;
	components = std::min(std::max(components, 1), 4);
	result.input_components = components;

	// Opacity is the one property that is measured rather than declared
	result.is_opaque = measure_is_opaque(test);

	bool is_hdr = profile_is_hdr(cfg.profile);
	result.is_hdr = is_hdr;

	if (cfg.is_normal_map)
	{
		score_normal_map(ref, test, cfg, result);
	}

	// Build the channel mask the same way astcenc builds its component mask:
	// alpha only counts when the image actually has coverage, a two component
	// input is luminance plus alpha, and a one component input has no chroma.
	channel_mask mask;
	mask.luma = true;
	mask.chroma = (components >= 3);
	mask.alpha = cfg.score_alpha && !result.is_opaque && (components != 1);

	// astcenc scores alpha for LDR only. Under the HDR RGB with LDR alpha
	// profile the alpha channel really is display referred, so it is kept
	// here; under the full HDR profile there is no display mapping for it.
	if (cfg.profile == color_profile::hdr)
	{
		mask.alpha = false;
	}

	// Coverage weighting rides on the same gate as the alpha term, so that
	// -no-alpha means "ignore the alpha channel entirely" rather than leaving
	// a half disabled state behind. That gate already accounts for measured
	// opacity, the declared component count and the full HDR profile, where
	// alpha is data rather than coverage and must not attenuate anything.
	mask.coverage = cfg.coverage_weighting && mask.alpha;

	result.scored_luma = mask.luma;
	result.scored_chroma = mask.chroma;
	result.scored_alpha = mask.alpha;
	result.coverage_weighted = mask.coverage;

	// HDR scores across an exposure sweep, exactly as mPSNR and HDR SSIM do
	int fstop_lo = 0;
	int fstop_hi = 0;
	if (is_hdr)
	{
		if (cfg.fstop_auto)
		{
			int fstop = compute_hdr_exposure(ref);
			fstop_lo = fstop - 2;
			fstop_hi = fstop + 2;
		}
		else
		{
			fstop_lo = cfg.low_fstop;
			fstop_hi = cfg.high_fstop;
		}
	}

	result.fstop_lo = fstop_lo;
	result.fstop_hi = fstop_hi;

	// Each exposure is scored on its own and the scores are then averaged,
	// rather than pouring every exposure into one pool of texel errors.
	//
	// It matters because the exposures are not commensurate. At a high fstop
	// most of the image is clipped to white and its errors are tiny; at a low
	// one it is nearly black. A single pool is dominated by whichever exposure
	// happens to carry the largest absolute errors, so the 4-norm ends up
	// reporting one exposure instead of the sweep. Averaging per exposure
	// gives each one equal say, which is both what mPSNR does and how the
	// SSIMULACRA2 and butteraugli comparison aggregates the same slices.
	int exposures = fstop_hi - fstop_lo + 1;
	double exposure_weight = 1.0 / static_cast<double>(exposures);

	for (int fstop = fstop_lo; fstop <= fstop_hi; fstop++)
	{
		// Working copies of the pyramid, one buffer per slice
		std::vector<std::vector<float>> ref_level = ref.slices;
		std::vector<std::vector<float>> test_level = test.slices;
		int width = ref.dim_x;
		int height = ref.dim_y;

		std::vector<oklab_metrics_scale_result> scales;

		for (int scale = 0; scale < std::max(cfg.scales, 1); scale++)
		{
			// Stop before any scale too small to carry a meaningful neighborhood
			if ((scale > 0) && ((width < 8) || (height < 8)))
			{
				break;
			}

			size_t texels = static_cast<size_t>(width) * static_cast<size_t>(height);
			error_accumulator acc;

			std::vector<float> ref_display;
			std::vector<float> test_display;
			std::vector<float> error_plane;

			for (size_t z = 0; z < ref_level.size(); z++)
			{
				to_display(ref_level[z], texels, is_hdr, fstop, ref_display);
				to_display(test_level[z], texels, is_hdr, fstop, test_display);

				// The map shows the finest scale of the first slice at the
				// first exposure, which is the view a reader expects
				bool want_map = error_map && (scale == 0) && (z == 0) && (fstop == fstop_lo);

				score_pass(ref_display, test_display, width, height, cfg, mask, acc,
				           want_map ? &error_plane : nullptr);
			}

			double count = std::max(acc.count, 1.0);

			oklab_metrics_scale_result scale_result;
			scale_result.width = width;
			scale_result.height = height;
			scale_result.norm1 = acc.sum1 / count;
			scale_result.norm4 = std::pow(acc.sum4 / count, 0.25);
			scale_result.norm_max = acc.max_error;
			scale_result.luma_norm1 = acc.sum_luma / count;
			scale_result.chroma_norm1 = acc.sum_chroma / count;
			scale_result.alpha_norm1 = acc.sum_alpha / count;
			scales.push_back(scale_result);

			if (error_map && (scale == 0) && !error_plane.empty())
			{
				// Normalize against a fixed reference so maps are comparable
				constexpr float map_scale = 1.0f / 0.05f;
				error_map->resize(texels * 4);
				for (size_t i = 0; i < texels; i++)
				{
					float v = std::min(error_plane[i] * map_scale, 1.0f);
					uint8_t byte = static_cast<uint8_t>(std::lround(v * 255.0f));
					(*error_map)[4 * i + 0] = byte;
					(*error_map)[4 * i + 1] = byte;
					(*error_map)[4 * i + 2] = byte;
					(*error_map)[4 * i + 3] = 255;
				}
			}

			if (scale + 1 < std::max(cfg.scales, 1))
			{
				int next_width = 0;
				int next_height = 0;
				for (size_t z = 0; z < ref_level.size(); z++)
				{
					std::vector<float> next_ref;
					std::vector<float> next_test;
					downsample2(ref_level[z], width, height, mask.coverage,
					            next_ref, next_width, next_height);
					downsample2(test_level[z], width, height, mask.coverage,
					            next_test, next_width, next_height);
					ref_level[z].swap(next_ref);
					test_level[z].swap(next_test);
				}

				width = next_width;
				height = next_height;
			}
		}

		if (result.per_scale.size() < scales.size())
		{
			result.per_scale.resize(scales.size());
		}

		// Pool the scales with equal weight; finer and coarser scales both
		// carry real artifacts, and nothing yet justifies a trained weighting
		double weight = 1.0 / static_cast<double>(scales.size());

		double exposure_norm1 = 0.0;
		double exposure_norm4 = 0.0;
		double exposure_luma = 0.0;
		double exposure_chroma = 0.0;
		double exposure_alpha = 0.0;

		for (size_t i = 0; i < scales.size(); i++)
		{
			const oklab_metrics_scale_result& scale_result = scales[i];

			exposure_norm1 += weight * scale_result.norm1;
			exposure_norm4 += weight * scale_result.norm4;
			exposure_luma += weight * scale_result.luma_norm1;
			exposure_chroma += weight * scale_result.chroma_norm1;
			exposure_alpha += weight * scale_result.alpha_norm1;

			// The per scale table is a diagnostic, and is pooled the same way
			// as the headline so the two describe the same thing
			oklab_metrics_scale_result& reported = result.per_scale[i];
			reported.width = scale_result.width;
			reported.height = scale_result.height;
			reported.norm1 += exposure_weight * log_error(scale_result.norm1);
			reported.norm4 += exposure_weight * log_error(scale_result.norm4);
			reported.norm_max = std::max(reported.norm_max, scale_result.norm_max);
			reported.luma_norm1 += exposure_weight * log_error(scale_result.luma_norm1);
			reported.chroma_norm1 += exposure_weight * log_error(scale_result.chroma_norm1);
			reported.alpha_norm1 += exposure_weight * log_error(scale_result.alpha_norm1);

			result.norm_max = std::max(result.norm_max, scale_result.norm_max);
		}

		// Exposures are combined in the log domain, which is a geometric mean
		// of the errors. An arithmetic mean would still let whichever exposure
		// carries the largest absolute error speak loudest, which is the thing
		// the per exposure split exists to stop; a geometric mean gives each
		// exposure genuinely equal say. With one exposure both are the
		// identity, so every LDR score is untouched by this.
		result.norm1 += exposure_weight * log_error(exposure_norm1);
		result.norm4 += exposure_weight * log_error(exposure_norm4);
		result.luma_norm1 += exposure_weight * log_error(exposure_luma);
		result.chroma_norm1 += exposure_weight * log_error(exposure_chroma);
		result.alpha_norm1 += exposure_weight * log_error(exposure_alpha);
	}

	// Undo the log domain accumulation above
	result.norm1 = exp_error(result.norm1);
	result.norm4 = exp_error(result.norm4);
	result.luma_norm1 = exp_error(result.luma_norm1);
	result.chroma_norm1 = exp_error(result.chroma_norm1);
	result.alpha_norm1 = exp_error(result.alpha_norm1);

	for (oklab_metrics_scale_result& reported : result.per_scale)
	{
		reported.norm1 = exp_error(reported.norm1);
		reported.norm4 = exp_error(reported.norm4);
		reported.luma_norm1 = exp_error(reported.luma_norm1);
		reported.chroma_norm1 = exp_error(reported.chroma_norm1);
		reported.alpha_norm1 = exp_error(reported.alpha_norm1);
	}

	// Report a dB style headline so the scale matches PSNR intuitions, using
	// the mean of the 1-norm and 4-norm so both average and worst case count
	double combined = 0.5 * (result.norm1 + result.norm4);
	result.score_db = -20.0 * std::log10(std::max(combined, 1e-7));
	return true;
}
