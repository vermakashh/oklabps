// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Image loading for the Oklab perceptual scorer.
// ----------------------------------------------------------------------------

#include "image_loader.h"

#include "oklab.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <sstream>

#include "stb_image.h"

/**
 * @brief Test whether a path ends with the given extension, case insensitively.
 *
 * @param path   The file path to test.
 * @param ext    The lower case extension to look for, including the dot.
 *
 * @return @c true if the path has this extension.
 */
static bool has_extension(
	const std::string& path,
	const char* ext
) {
	size_t ext_len = std::strlen(ext);
	if (path.size() < ext_len)
	{
		return false;
	}

	std::string tail = path.substr(path.size() - ext_len);
	std::transform(tail.begin(), tail.end(), tail.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});

	return tail == ext;
}

/* See header for documentation. */
bool parse_swizzle(
	const std::string& text,
	astc_swizzle& out,
	std::string& error
) {
	if (text.size() != 4)
	{
		error = "swizzle must be exactly four characters";
		return false;
	}

	char parsed[4];
	for (size_t i = 0; i < 4; i++)
	{
		char c = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
		if (!std::strchr("rgba01z", c))
		{
			error = "swizzle characters must be one of r, g, b, a, 0, 1, z";
			return false;
		}

		parsed[i] = c;
	}

	out.r = parsed[0];
	out.g = parsed[1];
	out.b = parsed[2];
	out.a = parsed[3];
	return true;
}

/* See header for documentation. */
bool swizzle_is_identity(
	const astc_swizzle& swz
) {
	return (swz.r == 'r') && (swz.g == 'g') && (swz.b == 'b') && (swz.a == 'a');
}

/**
 * @brief Resolve one swizzle selector against a source texel.
 *
 * @param selector   The selector character.
 * @param texel      The four source channels.
 *
 * @return The selected value; 'z' is handled by the caller.
 */
static float select_channel(
	char selector,
	const float* texel
) {
	switch (selector)
	{
	case 'r':
		return texel[0];
	case 'g':
		return texel[1];
	case 'b':
		return texel[2];
	case 'a':
		return texel[3];
	case '0':
		return 0.0f;
	default:
		return 1.0f;
	}
}

/**
 * @brief Apply a swizzle to one slice of linear light RGBA data, in place.
 *
 * The 'z' selector reconstructs the third component of a unit normal from the
 * already resolved red and green channels, matching ASTCENC_SWZ_Z.
 *
 * @param[in,out] slice    The slice data.
 * @param         texels   The texel count.
 * @param         swz      The swizzle to apply.
 */
static void apply_swizzle(
	std::vector<float>& slice,
	size_t texels,
	const astc_swizzle& swz
) {
	const char selectors[4] { swz.r, swz.g, swz.b, swz.a };

	for (size_t i = 0; i < texels; i++)
	{
		float src[4] {
			slice[4 * i + 0], slice[4 * i + 1], slice[4 * i + 2], slice[4 * i + 3]
		};

		float dst[4];
		for (int c = 0; c < 4; c++)
		{
			dst[c] = (selectors[c] == 'z') ? 0.0f : select_channel(selectors[c], src);
		}

		// Resolve 'z' last, as it is defined in terms of the resolved r and g
		for (int c = 0; c < 4; c++)
		{
			if (selectors[c] == 'z')
			{
				float x = dst[0] * 2.0f - 1.0f;
				float y = dst[1] * 2.0f - 1.0f;
				float z_sq = 1.0f - x * x - y * y;
				float z = std::sqrt(std::max(z_sq, 0.0f));
				dst[c] = z * 0.5f + 0.5f;
			}
		}

		slice[4 * i + 0] = dst[0];
		slice[4 * i + 1] = dst[1];
		slice[4 * i + 2] = dst[2];
		slice[4 * i + 3] = dst[3];
	}
}

/**
 * @brief Build the file name for one slice of a 3D volume.
 *
 * Matches get_output_filename() in astcenccli_image_load_store.cpp, which
 * inserts a zero padded three digit index before the extension.
 *
 * @param path    The undecorated path.
 * @param index   The slice index.
 * @param width   The index field width; 3 matches astcenc, 1 is the fallback.
 *
 * @return The decorated path.
 */
static std::string slice_filename(
	const std::string& path,
	int index,
	int width
) {
	size_t dot = path.find_last_of('.');
	std::string stem = (dot == std::string::npos) ? path : path.substr(0, dot);
	std::string ext = (dot == std::string::npos) ? std::string() : path.substr(dot);

	std::stringstream ss;
	ss << stem << "_" << std::setw(width) << std::setfill('0') << index << ext;
	return ss.str();
}

/**
 * @brief Decode one file into a linear light RGBA slice.
 *
 * @param      path       The file to decode.
 * @param      params     The declared image properties.
 * @param[out] slice      The decoded linear light RGBA data.
 * @param[out] width      The decoded width.
 * @param[out] height     The decoded height.
 * @param[out] channels   The component count reported by the file.
 * @param[out] is_hdr     @c true if the file was floating point.
 * @param[out] error      The failure reason, if this returns @c false.
 *
 * @return @c true if the file decoded.
 */
static bool load_slice(
	const std::string& path,
	const load_params& params,
	std::vector<float>& slice,
	int& width,
	int& height,
	int& channels,
	bool& is_hdr,
	std::string& error
) {
	if (has_extension(path, ".ktx") || has_extension(path, ".ktx2") ||
	    has_extension(path, ".dds") || has_extension(path, ".astc") ||
	    has_extension(path, ".exr"))
	{
		error = "container and EXR formats are not supported; "
		        "decompress to PNG or Radiance HDR first";
		return false;
	}

	width = 0;
	height = 0;
	channels = 0;

	if (has_extension(path, ".hdr"))
	{
		float* data = stbi_loadf(path.c_str(), &width, &height, &channels, 4);
		if (!data)
		{
			error = stbi_failure_reason() ? stbi_failure_reason() : "unknown decode failure";
			return false;
		}

		size_t texels = static_cast<size_t>(width) * static_cast<size_t>(height);

		// Radiance data is already linear light; clamp to the astcenc ceiling
		slice.resize(texels * 4);
		for (size_t i = 0; i < texels * 4; i++)
		{
			slice[i] = std::min(std::max(data[i], 0.0f), 65504.0f);
		}

		stbi_image_free(data);
		is_hdr = true;
		return true;
	}

	uint8_t* data = stbi_load(path.c_str(), &width, &height, &channels, 4);
	if (!data)
	{
		error = stbi_failure_reason() ? stbi_failure_reason() : "unknown decode failure";
		return false;
	}

	// Decode to linear light via a 256 entry table, as the inputs are 8-bit.
	// An HDR profile with an 8-bit file is legal in astcenc and means the same
	// thing here: the values are already linear, just low precision.
	bool srgb = (params.profile == color_profile::ldr_srgb);
	float decode[256];
	for (int i = 0; i < 256; i++)
	{
		float v = static_cast<float>(i) / 255.0f;
		decode[i] = srgb ? srgb_to_linear(v) : v;
	}

	size_t texels = static_cast<size_t>(width) * static_cast<size_t>(height);
	slice.resize(texels * 4);
	for (size_t i = 0; i < texels; i++)
	{
		slice[4 * i + 0] = decode[data[4 * i + 0]];
		slice[4 * i + 1] = decode[data[4 * i + 1]];
		slice[4 * i + 2] = decode[data[4 * i + 2]];

		// Alpha is coverage, never transfer function encoded
		slice[4 * i + 3] = static_cast<float>(data[4 * i + 3]) / 255.0f;
	}

	stbi_image_free(data);
	is_hdr = false;
	return true;
}

/**
 * @brief Test whether a file exists and is readable.
 *
 * @param path   The path to test.
 *
 * @return @c true if the file can be opened.
 */
static bool file_exists(
	const std::string& path
) {
	FILE* handle = std::fopen(path.c_str(), "rb");
	if (!handle)
	{
		return false;
	}

	std::fclose(handle);
	return true;
}

/* See header for documentation. */
bool load_image(
	const std::string& path,
	const load_params& params,
	image& out,
	std::string& error
) {
	if (params.dim_z < 1)
	{
		error = "depth must be at least 1";
		return false;
	}

	out = image();
	out.dim_z = params.dim_z;

	// A 2D load reads the path as given; a 3D load reads a decorated stack.
	//
	// astcenc is asymmetric here: get_slice_filename() reads input slices with
	// an unpadded index ("volume_0.png"), while get_output_filename() writes
	// them with a three digit zero padded one ("volume_000.png"). A round trip
	// therefore produces a differently named stack from the one it consumed,
	// so probe for the unpadded form first and fall back to the padded form.
	// Each image resolves independently, which is what lets an unpadded source
	// stack be scored against a padded astcenc output stack.
	int index_width = 1;
	if (params.dim_z > 1)
	{
		if (!file_exists(slice_filename(path, 0, 1)) && file_exists(slice_filename(path, 0, 3)))
		{
			index_width = 3;
		}
	}

	for (int z = 0; z < params.dim_z; z++)
	{
		std::string slice_path = (params.dim_z == 1) ? path : slice_filename(path, z, index_width);

		std::vector<float> slice;
		int width = 0;
		int height = 0;
		int channels = 0;
		bool is_hdr = false;

		if (!load_slice(slice_path, params, slice, width, height, channels, is_hdr, error))
		{
			error = "'" + slice_path + "': " + error;
			return false;
		}

		if (z == 0)
		{
			out.dim_x = width;
			out.dim_y = height;
			out.channels = channels;
			out.is_hdr = is_hdr;
		}
		else if ((width != out.dim_x) || (height != out.dim_y))
		{
			error = "'" + slice_path + "': slice size does not match slice 0";
			return false;
		}
		else if (is_hdr != out.is_hdr)
		{
			error = "'" + slice_path + "': slice data type does not match slice 0";
			return false;
		}

		if (!swizzle_is_identity(params.swizzle))
		{
			apply_swizzle(slice, static_cast<size_t>(width) * height, params.swizzle);
		}

		out.slices.push_back(std::move(slice));
	}

	return true;
}
