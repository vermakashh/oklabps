// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// Command line driver for the Oklab perceptual scorer.
//
// Takes the uncompressed source image and the astcenc round trip output, plus
// the same declarations the user gave astcenc, and reports an Oklab based
// perceptual error score.
//
// The declarations are not optional extras. astcenc does not infer the color
// profile, the volume depth or whether an image holds normals, because none of
// those are recoverable from the pixel data, and neither does this tool. The
// one property that is measured rather than declared is opacity, which astcenc
// also measures, so that an all-opaque image is not charged for alpha error
// that cannot exist.
// ----------------------------------------------------------------------------

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "image_loader.h"
#include "oklab_metrics.h"

#include "stb_image_write.h"

/** @brief The CSV column header, shared by the row writer. */
static const char* CSV_HEADER =
	"source,test,width,height,depth,profile,components,opaque,normal_map,"
	"fstop_lo,fstop_hi,ok_score_db,ok_norm1,ok_norm4,ok_norm_max,"
	"ok_luma_norm1,ok_chroma_norm1,ok_alpha_norm1,"
	"mean_angular_error,worst_angular_error,masked_angular_norm1,masked_angular_norm4";

/**
 * @brief Print the command line help.
 */
static void print_help()
{
	printf(
		"oklab-score - Oklab perceptual error metric for astcenc flows\n"
		"\n"
		"Usage:\n"
		"    oklab-score <source> <test> <profile> [options]\n"
		"\n"
		"    <source>  The uncompressed input image given to astcenc.\n"
		"    <test>    The astcenc round trip output to score against it.\n"
		"    <profile> The color profile, declared exactly as for astcenc.\n"
		"\n"
		"Color profile (required, one of):\n"
		"    -cl / -tl / -dl         LDR, linear encoded 8-bit inputs\n"
		"    -cs / -ts / -ds         LDR, sRGB encoded 8-bit inputs\n"
		"    -ch / -th / -dh         HDR RGB with an LDR alpha channel\n"
		"    -cH / -tH / -dH         HDR RGBA\n"
		"\n"
		"Image declarations (mirroring astcenc):\n"
		"    -zdim <int>             Volume depth; loads a _0, _1 slice stack, or\n"
		"                            the _000, _001 stack astcenc writes\n"
		"    -normal                 Score as a normal map, by angular error\n"
		"    -components <1-4>       Components to score; default is the file's\n"
		"    -esw <swizzle>          Swizzle applied to the source image\n"
		"    -dsw <swizzle>          Swizzle applied to the test image\n"
		"    -mpsnr <low> <high>     HDR exposure range; default is auto\n"
		"    -no-alpha               Exclude alpha even if the image has coverage\n"
		"    -no-coverage            Charge color error in transparent texels in\n"
		"                            full, instead of scaling it by coverage\n"
		"\n"
		"Metric tuning:\n"
		"    --scales <int>          Pyramid scales to pool over (default 4)\n"
		"    --sigma-luma <float>    Luma low pass sigma (default 0.0)\n"
		"    --sigma-chroma <float>  Chroma low pass sigma (default 1.5)\n"
		"    --sigma-mask <float>    Masking pool sigma (default 2.0)\n"
		"    --mask-k-luma <float>   Luma masking strength (default 96.0)\n"
		"    --mask-k-chroma <float> Chroma masking strength (default 32.0)\n"
		"    --mask-exp <float>      Masking exponent (default 0.75)\n"
		"    --w-luma <float>        Luma error weight (default 1.0)\n"
		"    --w-chroma <float>      Chroma error weight (default 1.0)\n"
		"    --w-alpha <float>       Alpha error weight (default 1.0)\n"
		"\n"
		"Output:\n"
		"    --csv                   Emit one CSV row instead of a report\n"
		"    --csv-header            Emit the CSV header row and exit\n"
		"    --error-map <path>      Write a PNG error map of slice 0\n"
		"    --help                  Print this help\n"
		"\n"
		"Notes:\n"
		"    A swizzle is four characters from r, g, b, a, 0, 1 and z, where z\n"
		"    reconstructs the third component of a unit normal. astcenc applies\n"
		"    -esw and -dsw inside the round trip, so its output file is already\n"
		"    swizzled; pass them here only to realign the two images yourself.\n");
}

/**
 * @brief Parse a float argument, exiting on failure.
 *
 * @param flag    The flag name, for error reporting.
 * @param value   The argument text.
 *
 * @return The parsed value.
 */
static float parse_float(
	const char* flag,
	const char* value
) {
	char* end = nullptr;
	float parsed = std::strtof(value, &end);
	if (!end || (*end != '\0'))
	{
		printf("ERROR: %s expects a number, got '%s'\n", flag, value);
		exit(1);
	}

	return parsed;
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
 * The compress, decompress and test spellings are all accepted, so a user can
 * paste the profile flag straight out of their astcenc command line.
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
 * @brief The human readable name of a color profile.
 *
 * @param profile   The profile to name.
 *
 * @return The name.
 */
static const char* profile_name(
	color_profile profile
) {
	switch (profile)
	{
	case color_profile::ldr:
		return "LDR linear";
	case color_profile::ldr_srgb:
		return "LDR sRGB";
	case color_profile::hdr_rgb_ldr_a:
		return "HDR RGB + LDR A";
	default:
		return "HDR RGBA";
	}
}

/**
 * @brief Print the full scoring report.
 *
 * @param result     The comparison result.
 * @param cfg        The configuration that produced it.
 * @param ref        The reference image.
 */
static void print_report(
	const oklab_metrics_result& result,
	const oklab_metrics_config& cfg,
	const image& ref
) {
	printf("Oklab perceptual metrics\n");
	printf("========================\n\n");

	printf("    Image size:               %dx%dx%d\n", ref.dim_x, ref.dim_y, ref.dim_z);
	printf("    Color profile:            %s\n", profile_name(cfg.profile));
	printf("    Components scored:        %d (%s%s%s)\n",
	       result.input_components,
	       result.scored_luma ? "luma" : "",
	       result.scored_chroma ? " + chroma" : "",
	       result.scored_alpha ? " + alpha" : "");
	printf("    Alpha:                    %s\n",
	       result.is_opaque ? "fully opaque, not scored"
	                        : (result.scored_alpha ? "has coverage, scored"
	                                               : "has coverage, excluded"));
	if (!result.is_opaque)
	{
		printf("    Color error weighting:    %s\n",
		       result.coverage_weighted
		           ? "scaled by per-texel coverage"
		           : "unweighted, transparent texels charged in full");
	}

	if (result.is_hdr)
	{
		printf("    Exposure sweep:           %d to %d fstops (%d exposures)\n",
		       result.fstop_lo, result.fstop_hi, result.fstop_hi - result.fstop_lo + 1);
	}

	if (result.is_normal_map)
	{
		printf("\n    Normal map (angular error)\n");
		printf("      Mean angular error:     %9.4f degrees\n", result.mean_angular_error);
		printf("      Worst angular error:    %9.4f degrees\n", result.worst_angular_error);
		printf("      Masked error (1-norm):  %9.4f degrees\n", result.masked_angular_norm1);
		printf("      Masked error (4-norm):  %9.4f degrees\n", result.masked_angular_norm4);
		printf("\n    The color scores below treat the normal vector as if it were a\n");
		printf("    color. They are reported for continuity only; the angular error\n");
		printf("    above is the number that means something for a normal map.\n");
	}

	double attribution = result.luma_norm1 + result.chroma_norm1 + result.alpha_norm1;
	if (attribution <= 0.0)
	{
		attribution = 1.0;
	}

	printf("\n    OkScore:                  %9.4f dB\n", result.score_db);
	printf("    Ok error (1-norm):        %9.6f\n", result.norm1);
	printf("    Ok error (4-norm):        %9.6f\n", result.norm4);
	printf("    Ok error (max):           %9.6f\n", result.norm_max);
	printf("    Luma error (1-norm):      %9.6f (%5.1f%%)\n",
	       result.luma_norm1, 100.0 * result.luma_norm1 / attribution);
	printf("    Chroma error (1-norm):    %9.6f (%5.1f%%)\n",
	       result.chroma_norm1, 100.0 * result.chroma_norm1 / attribution);
	printf("    Alpha error (1-norm):     %9.6f (%5.1f%%)\n",
	       result.alpha_norm1, 100.0 * result.alpha_norm1 / attribution);

	printf("\n    Per scale:\n");
	for (size_t i = 0; i < result.per_scale.size(); i++)
	{
		const oklab_metrics_scale_result& scale = result.per_scale[i];
		printf("      %zu: %5dx%-5d  1-norm %9.6f  4-norm %9.6f  max %9.6f\n",
		       i, scale.width, scale.height, scale.norm1, scale.norm4, scale.norm_max);
	}

	printf("\n");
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
	if ((argc == 2) && (!std::strcmp(argv[1], "--csv-header")))
	{
		printf("%s\n", CSV_HEADER);
		return 0;
	}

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

	std::string ref_path = argv[1];
	std::string test_path = argv[2];

	oklab_metrics_config cfg;
	astc_swizzle swizzle_ref;
	astc_swizzle swizzle_test;
	int dim_z = 1;
	bool have_profile = false;
	bool want_csv = false;
	std::string error_map_path;
	std::string error;

	for (int i = 3; i < argc; i++)
	{
		std::string arg = argv[i];

		color_profile parsed_profile;
		if (parse_profile(arg, parsed_profile))
		{
			cfg.profile = parsed_profile;
			have_profile = true;
			continue;
		}

		int values_needed = 0;
		if ((arg == "-zdim") || (arg == "-components") || (arg == "-esw") ||
		    (arg == "-dsw") || (arg == "--scales") || (arg == "--sigma-luma") ||
		    (arg == "--sigma-chroma") || (arg == "--sigma-mask") ||
		    (arg == "--mask-k-luma") || (arg == "--mask-k-chroma") ||
		    (arg == "--mask-exp") || (arg == "--w-luma") || (arg == "--w-chroma") ||
		    (arg == "--w-alpha") || (arg == "--error-map"))
		{
			values_needed = 1;
		}
		else if (arg == "-mpsnr")
		{
			values_needed = 2;
		}

		if (i + values_needed >= argc)
		{
			printf("ERROR: %s expects %d value(s)\n", arg.c_str(), values_needed);
			return 1;
		}

		if (arg == "-zdim")
		{
			dim_z = parse_int("-zdim", argv[++i]);
			if (dim_z < 1)
			{
				printf("ERROR: -zdim value must be at least 1\n");
				return 1;
			}
		}
		else if (arg == "-normal")
		{
			cfg.is_normal_map = true;
		}
		else if (arg == "-components")
		{
			cfg.input_components = parse_int("-components", argv[++i]);
			if ((cfg.input_components < 1) || (cfg.input_components > 4))
			{
				printf("ERROR: -components value must be 1 to 4\n");
				return 1;
			}
		}
		else if (arg == "-esw")
		{
			if (!parse_swizzle(argv[++i], swizzle_ref, error))
			{
				printf("ERROR: -esw %s\n", error.c_str());
				return 1;
			}
		}
		else if (arg == "-dsw")
		{
			if (!parse_swizzle(argv[++i], swizzle_test, error))
			{
				printf("ERROR: -dsw %s\n", error.c_str());
				return 1;
			}
		}
		else if (arg == "-mpsnr")
		{
			cfg.low_fstop = parse_int("-mpsnr", argv[++i]);
			cfg.high_fstop = parse_int("-mpsnr", argv[++i]);
			cfg.fstop_auto = false;

			if (cfg.high_fstop < cfg.low_fstop)
			{
				printf("ERROR: -mpsnr low exposure is greater than the high exposure\n");
				return 1;
			}

			if ((cfg.low_fstop < -12) || (cfg.high_fstop > 12))
			{
				printf("ERROR: -mpsnr exposure range must be within -12 to 12\n");
				return 1;
			}
		}
		else if (arg == "-no-coverage")
		{
			cfg.coverage_weighting = false;
			continue;
		}
		else if (arg == "-no-alpha")
		{
			cfg.score_alpha = false;
		}
		else if (arg == "--scales")
		{
			cfg.scales = parse_int("--scales", argv[++i]);
		}
		else if (arg == "--sigma-luma")
		{
			cfg.sigma_luma = parse_float("--sigma-luma", argv[++i]);
		}
		else if (arg == "--sigma-chroma")
		{
			cfg.sigma_chroma = parse_float("--sigma-chroma", argv[++i]);
		}
		else if (arg == "--sigma-mask")
		{
			cfg.sigma_mask = parse_float("--sigma-mask", argv[++i]);
		}
		else if (arg == "--mask-k-luma")
		{
			cfg.mask_k_luma = parse_float("--mask-k-luma", argv[++i]);
		}
		else if (arg == "--mask-k-chroma")
		{
			cfg.mask_k_chroma = parse_float("--mask-k-chroma", argv[++i]);
		}
		else if (arg == "--mask-exp")
		{
			cfg.mask_exp = parse_float("--mask-exp", argv[++i]);
		}
		else if (arg == "--w-luma")
		{
			cfg.weight_luma = parse_float("--w-luma", argv[++i]);
		}
		else if (arg == "--w-chroma")
		{
			cfg.weight_chroma = parse_float("--w-chroma", argv[++i]);
		}
		else if (arg == "--w-alpha")
		{
			cfg.weight_alpha = parse_float("--w-alpha", argv[++i]);
		}
		else if (arg == "--csv")
		{
			want_csv = true;
		}
		else if (arg == "--error-map")
		{
			error_map_path = argv[++i];
		}
		else
		{
			printf("ERROR: unknown option '%s'\n", arg.c_str());
			return 1;
		}
	}

	if (!have_profile)
	{
		printf("ERROR: no color profile given; pass one of -cl, -cs, -ch or -cH\n");
		printf("       The profile cannot be inferred from the file, which is why\n");
		printf("       astcenc requires it too.\n");
		return 1;
	}

	// A normal map holds a direction encoded as unsigned normalized values. An
	// sRGB decode would bend those values and silently shift every angle, so
	// say so rather than quietly reporting a different number from astcenc.
	if (cfg.is_normal_map && (cfg.profile == color_profile::ldr_srgb))
	{
		printf("WARNING: -normal with an sRGB profile; normal maps are not sRGB\n");
		printf("         encoded, and astcenc scores them under a linear profile.\n");
		printf("         Angular errors here will not match astcenc's. Use -cl.\n\n");
	}

	load_params ref_params;
	ref_params.profile = cfg.profile;
	ref_params.dim_z = dim_z;
	ref_params.swizzle = swizzle_ref;

	load_params test_params = ref_params;
	test_params.swizzle = swizzle_test;

	image ref;
	image test;

	if (!load_image(ref_path, ref_params, ref, error))
	{
		printf("ERROR: cannot load source %s\n", error.c_str());
		return 1;
	}

	if (!load_image(test_path, test_params, test, error))
	{
		printf("ERROR: cannot load test %s\n", error.c_str());
		return 1;
	}

	oklab_metrics_result result;
	std::vector<uint8_t> error_map;
	bool want_map = !error_map_path.empty();

	if (!compute_oklab_metrics(ref, test, cfg, result, error, want_map ? &error_map : nullptr))
	{
		printf("ERROR: cannot compare images: %s\n", error.c_str());
		return 1;
	}

	if (want_map && !error_map.empty())
	{
		stbi_write_png(error_map_path.c_str(), ref.dim_x, ref.dim_y, 4,
		               error_map.data(), ref.dim_x * 4);
	}

	if (want_csv)
	{
		printf("%s,%s,%d,%d,%d,%s,%d,%d,%d,%d,%d,"
		       "%.4f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.6f,%.6f,%.6f,%.6f\n",
		       ref_path.c_str(), test_path.c_str(),
		       ref.dim_x, ref.dim_y, ref.dim_z, profile_name(cfg.profile),
		       result.input_components, result.is_opaque ? 1 : 0,
		       result.is_normal_map ? 1 : 0, result.fstop_lo, result.fstop_hi,
		       result.score_db, result.norm1, result.norm4, result.norm_max,
		       result.luma_norm1, result.chroma_norm1, result.alpha_norm1,
		       result.mean_angular_error, result.worst_angular_error,
		       result.masked_angular_norm1, result.masked_angular_norm4);
		return 0;
	}

	print_report(result, cfg, ref);
	return 0;
}
