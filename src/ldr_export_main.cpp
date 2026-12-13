// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Write display referred LDR images from an astcenc image.
//
// SSIMULACRA2 and butteraugli are both display referred 2D color metrics. They
// read one sRGB encoded 8-bit image pair and nothing else: no volume depth, no
// exposure sweep, no linear profile, no normal map convention. Most of the
// astcenc flows this scorer covers therefore cannot be handed to them directly.
//
// This tool decodes an image with exactly the same loader the
// scorer uses, then writes out the display referred slices the reference tools
// can actually consume:
//
//   - LDR sRGB inputs round trip unchanged, give or take 8-bit rounding.
//   - LDR linear inputs are sRGB encoded, so that the reference tools' built in
//     assumption about their input becomes true instead of silently wrong.
//   - HDR inputs are tone mapped once per fstop across the mPSNR exposure
//     range, which is the same bridge the scorer uses internally.
//   - Volumes are written one file per slice.
//
// The point of sharing the loader is that the reference tools then see the same
// light the scorer saw. Any disagreement is a disagreement between the metrics,
// which is what we are trying to measure, rather than a disagreement between
// two different decoders.
// ----------------------------------------------------------------------------

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "image_loader.h"
#include "oklab.h"

#include "stb_image_write.h"

/**
 * @brief Print the command line help.
 */
static void print_help()
{
	printf(
		"oklab-export - write display referred LDR images from an astcenc image\n"
		"\n"
		"Usage:\n"
		"    oklab-export <image> <out-prefix> <profile> [options]\n"
		"\n"
		"    <image>       The image to bridge, declared as for astcenc.\n"
		"    <out-prefix>  Output path prefix; '_z000.png' and friends are\n"
		"                  appended, so 'work/src' writes 'work/src_z000.png'.\n"
		"    <profile>     The color profile, declared exactly as for astcenc.\n"
		"\n"
		"Color profile (required, one of):\n"
		"    -cl / -tl / -dl         LDR, linear encoded 8-bit inputs\n"
		"    -cs / -ts / -ds         LDR, sRGB encoded 8-bit inputs\n"
		"    -ch / -th / -dh         HDR RGB with an LDR alpha channel\n"
		"    -cH / -tH / -dH         HDR RGBA\n"
		"\n"
		"Options:\n"
		"    -zdim <int>             Volume depth; writes one file per slice\n"
		"    -esw <swizzle>          Swizzle applied after decode\n"
		"    -mpsnr <low> <high>     HDR exposure range; default is auto\n"
		"    --help                  Print this help\n"
		"\n"
		"Output:\n"
		"    A manifest on stdout. The first line is a '#' prefixed summary\n"
		"    carrying the resolved exposure range, and every following line is\n"
		"    one written file. Bridge the reference image first and feed its\n"
		"    resolved range back in with -mpsnr, so that both halves of a pair\n"
		"    are tone mapped at identical exposures.\n");
}

/**
 * @brief Parse an integer argument, exiting on failure.
 *
 * @param flag    The flag name, for error reporting.
 * @param value   The argument text.
 *
 * @return The parsed value.
 */
static int parse_int(
	const char* flag,
	const char* value
) {
	char* end = nullptr;
	long parsed = std::strtol(value, &end, 10);
	if (!end || (*end != '\0'))
	{
		printf("ERROR: %s expects an integer, got '%s'\n", flag, value);
		exit(1);
	}

	return static_cast<int>(parsed);
}

/**
 * @brief Match an argument against the astcenc color profile flags.
 *
 * @param      arg       The argument to test.
 * @param[out] profile   The matched profile.
 *
 * @return @c true if this argument named a profile.
 */
static bool parse_profile(
	const std::string& arg,
	color_profile& profile
) {
	if ((arg == "-cl") || (arg == "-tl") || (arg == "-dl"))
	{
		profile = color_profile::ldr;
		return true;
	}

	if ((arg == "-cs") || (arg == "-ts") || (arg == "-ds"))
	{
		profile = color_profile::ldr_srgb;
		return true;
	}

	if ((arg == "-ch") || (arg == "-th") || (arg == "-dh"))
	{
		profile = color_profile::hdr_rgb_ldr_a;
		return true;
	}

	if ((arg == "-cH") || (arg == "-tH") || (arg == "-dH"))
	{
		profile = color_profile::hdr;
		return true;
	}

	return false;
}

/**
 * @brief Quantize a unit float to 8 bits, rounding to nearest.
 *
 * Rounding rather than truncating is what makes an sRGB encoded 8-bit input
 * survive a decode and re-encode unchanged, which is the property that lets a
 * bridged LDR sRGB pair be compared against the original files.
 *
 * @param v   The value, nominally in range [0, 1].
 *
 * @return The quantized byte.
 */
static uint8_t quantize(
	float v
) {
	float scaled = std::min(std::max(v, 0.0f), 1.0f) * 255.0f + 0.5f;
	return static_cast<uint8_t>(scaled);
}

/**
 * @brief Encode one linear light slice as display referred sRGB RGBA8.
 *
 * For an HDR image the linear light values are first mapped into display range
 * at the given exposure. The mPSNR tone map is a gamma 2.2 encode followed by a
 * clamp, so decoding it back through pow(x, 2.2) recovers exactly
 * clamp(value * 2^fstop, 0, 1); that display linear value is then sRGB encoded
 * here, which is the transfer function the reference tools expect.
 *
 * Alpha is coverage and is never transfer function encoded, in either path.
 *
 * @param      slice    The linear light RGBA slice.
 * @param      texels   The texel count.
 * @param      is_hdr   @c true to run the exposure tone map first.
 * @param      fstop    The exposure, used only when @c is_hdr.
 * @param[out] out      The display referred RGBA8 data.
 */
static void encode_slice(
	const std::vector<float>& slice,
	size_t texels,
	bool is_hdr,
	int fstop,
	std::vector<uint8_t>& out
) {
	out.resize(texels * 4);

	for (size_t i = 0; i < texels; i++)
	{
		for (int c = 0; c < 3; c++)
		{
			float linear = slice[4 * i + c];
			if (is_hdr)
			{
				float encoded = tone_map_hdr(linear, fstop) / 255.0f;
				linear = std::pow(encoded, 2.2f);
			}

			out[4 * i + c] = quantize(linear_to_srgb(linear));
		}

		out[4 * i + 3] = quantize(slice[4 * i + 3]);
	}
}

/**
 * @brief Build the output path for one bridged slice.
 *
 * @param prefix   The output prefix.
 * @param z        The slice index.
 * @param is_hdr   @c true to include the exposure in the name.
 * @param fstop    The exposure, used only when @c is_hdr.
 *
 * @return The output path.
 */
static std::string output_path(
	const std::string& prefix,
	int z,
	bool is_hdr,
	int fstop
) {
	char buffer[64];
	if (is_hdr)
	{
		std::snprintf(buffer, sizeof(buffer), "_z%03d_f%+03d.png", z, fstop);
	}
	else
	{
		std::snprintf(buffer, sizeof(buffer), "_z%03d.png", z);
	}

	return prefix + buffer;
}

/**
 * @brief Application entry point.
 *
 * @param argc   The number of arguments.
 * @param argv   The argument values.
 *
 * @return The process return code.
 */
int main(
	int argc,
	char** argv
) {
	if ((argc >= 2) && (!std::strcmp(argv[1], "--help")))
	{
		print_help();
		return 0;
	}

	if (argc < 4)
	{
		print_help();
		return 1;
	}

	std::string image_path = argv[1];
	std::string out_prefix = argv[2];

	load_params params;
	bool have_profile = false;
	int low_fstop = -2;
	int high_fstop = 2;
	bool fstop_auto = true;

	for (int i = 3; i < argc; i++)
	{
		std::string arg = argv[i];

		color_profile parsed_profile;
		if (parse_profile(arg, parsed_profile))
		{
			params.profile = parsed_profile;
			have_profile = true;
			continue;
		}

		if (arg == "-zdim")
		{
			if (i + 1 >= argc)
			{
				printf("ERROR: -zdim expects a value\n");
				return 1;
			}

			params.dim_z = parse_int("-zdim", argv[++i]);
			continue;
		}

		if (arg == "-esw")
		{
			if (i + 1 >= argc)
			{
				printf("ERROR: -esw expects a value\n");
				return 1;
			}

			std::string error;
			if (!parse_swizzle(argv[++i], params.swizzle, error))
			{
				printf("ERROR: -esw: %s\n", error.c_str());
				return 1;
			}

			continue;
		}

		if (arg == "-mpsnr")
		{
			if (i + 2 >= argc)
			{
				printf("ERROR: -mpsnr expects two values\n");
				return 1;
			}

			low_fstop = parse_int("-mpsnr", argv[++i]);
			high_fstop = parse_int("-mpsnr", argv[++i]);
			fstop_auto = false;
			continue;
		}

		printf("ERROR: unknown option '%s'\n", arg.c_str());
		return 1;
	}

	if (!have_profile)
	{
		printf("ERROR: no color profile given; pass one of -cl, -cs, -ch or -cH\n");
		return 1;
	}

	if (!fstop_auto && (low_fstop > high_fstop))
	{
		printf("ERROR: -mpsnr low fstop is above the high fstop\n");
		return 1;
	}

	image img;
	std::string error;
	if (!load_image(image_path, params, img, error))
	{
		printf("ERROR: %s\n", error.c_str());
		return 1;
	}

	// The sweep keys off the declared profile alone, never off what the file
	// turned out to contain. An 8-bit file under an HDR profile is legal in
	// astcenc and is still scored across the sweep, so bridging it as a single
	// image would hand the reference metrics a different question from the one
	// the scorer answered. Deciding this from img.is_hdr instead is an easy
	// mistake: it costs nothing on a .hdr input and silently breaks the
	// comparison on an 8-bit one.
	bool sweep = profile_is_hdr(params.profile);
	if (sweep && fstop_auto)
	{
		int fstop = compute_hdr_exposure(img);
		low_fstop = fstop - 2;
		high_fstop = fstop + 2;
	}

	if (!sweep)
	{
		low_fstop = 0;
		high_fstop = 0;
	}

	std::vector<std::string> written;
	std::vector<uint8_t> encoded;

	for (int z = 0; z < img.dim_z; z++)
	{
		for (int fstop = low_fstop; fstop <= high_fstop; fstop++)
		{
			encode_slice(img.slices[z], img.texels_per_slice(), sweep, fstop, encoded);

			std::string path = output_path(out_prefix, z, sweep, fstop);
			if (!stbi_write_png(path.c_str(), img.dim_x, img.dim_y, 4,
			                    encoded.data(), img.dim_x * 4))
			{
				printf("ERROR: could not write '%s'\n", path.c_str());
				return 1;
			}

			written.push_back(path);
		}
	}

	printf("# dim=%dx%dx%d channels=%d hdr=%d sweep=%d fstop_lo=%d fstop_hi=%d files=%zu\n",
	       img.dim_x, img.dim_y, img.dim_z, img.channels,
	       img.is_hdr ? 1 : 0, sweep ? 1 : 0,
	       low_fstop, high_fstop, written.size());

	for (const std::string& path : written)
	{
		printf("%s\n", path.c_str());
	}

	return 0;
}
