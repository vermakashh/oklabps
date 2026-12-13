// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// The HDR display mapping shared by the metric and the loader.
// ----------------------------------------------------------------------------

#include "image_types.h"

#include <algorithm>
#include <cmath>

/* See header for documentation. */
float tone_map_hdr(
	float val,
	int fstop
) {
	float scale = std::exp2(static_cast<float>(fstop));
	float mapped = std::pow(std::max(val, 0.0f) * scale, 1.0f / 2.2f);
	return std::min(std::max(mapped * 255.0f, 0.0f), 255.0f);
}

/* See header for documentation. */
int compute_hdr_exposure(
	const image& img
) {
	// Average log luminance over the non-black texels, ignoring alpha
	double log_luminance_sum = 0.0;
	size_t luminance_count = 0;

	for (const std::vector<float>& slice : img.slices)
	{
		size_t texels = img.texels_per_slice();
		for (size_t i = 0; i < texels; i++)
		{
			float luminance = 0.2126f * slice[4 * i + 0] +
			                  0.7152f * slice[4 * i + 1] +
			                  0.0722f * slice[4 * i + 2];
			if (luminance > 0.0f)
			{
				log_luminance_sum += std::log2(static_cast<double>(luminance));
				luminance_count++;
			}
		}
	}

	// Keep a neutral exposure for black images
	if (luminance_count == 0)
	{
		return 0;
	}

	double fstop = std::round(std::log2(0.18) - log_luminance_sum / luminance_count);
	return static_cast<int>(std::min(std::max(fstop, -10.0), 10.0));
}
