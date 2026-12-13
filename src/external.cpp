// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// The single translation unit that builds the vendored stb libraries.
//
// stb ships as header only code: the declarations come from the header, and
// one translation unit has to define STB_*_IMPLEMENTATION to emit the code.
// Doing that here rather than at each use site means stb is compiled once, and
// gives one quarantined place to configure it or to silence its warnings
// without loosening the warning level on our own sources.
//
// astcenc does the same thing in astcenccli_image_external.cpp, and ic-metrics
// in harness.cpp, so this is how stb is meant to be used rather than a local
// convention.
//
// Nothing else in the tree may define STB_IMAGE_IMPLEMENTATION or
// STB_IMAGE_WRITE_IMPLEMENTATION. Other files include the headers for their
// declarations only.
//
// Attribution. Both headers are by Sean Barrett, Copyright (c) 2017 Sean
// Barrett, and are available under MIT or as public domain; this project takes
// the MIT alternative. The full license text, and the CREDITS block naming the
// other contributors, sit at the end of each header and must stay there.
//
//   extern/stb_image.h        v2.34   https://github.com/nothings/stb
//   extern/stb_image_write.h  v1.19   https://github.com/nothings/stb
// ----------------------------------------------------------------------------

// Drop the decoders the loader rejects anyway. image_loader.cpp accepts PNG,
// JPEG, TGA, BMP and Radiance HDR; anything else is refused by extension
// before stb is reached, so compiling these in would only add code that can
// never run.
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_PSD

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
