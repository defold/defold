// fpng.h - unlicense (see end of fpng.cpp)
#pragma once

#include <stdlib.h>
#include <stdint.h>

// DEFOLD
// Extensions can link their own copy of fpng without conflicting with the engine.
namespace dmScreenshotFpng
{
// END DEFOLD
	// ---- Library initialization - call once to identify if the processor supports SSE.
	// Otherwise you'll only get scalar fallbacks.
	void fpng_init();

	// ---- Useful Utilities

	// Returns true if the CPU supports SSE 4.1, and SSE support wasn't disabled by setting FPNG_NO_SSE=1.
	// fpng_init() must have been called first, or it'll assert and return false.
	bool fpng_cpu_supports_sse41();

	// Fast CRC-32 SSE4.1+pclmul or a scalar fallback (slice by 4)
	const uint32_t FPNG_CRC32_INIT = 0;
	uint32_t fpng_crc32(const void* pData, size_t size, uint32_t prev_crc32 = FPNG_CRC32_INIT);

	// Fast Adler32 SSE4.1 Adler-32 with a scalar fallback.
	const uint32_t FPNG_ADLER32_INIT = 1;
	uint32_t fpng_adler32(const void* pData, size_t size, uint32_t adler = FPNG_ADLER32_INIT);

	// DEFOLD
	// The engine builds without C++ exceptions. A caller-owned buffer lets the
	// screenshot worker report allocation failure before encoding starts.

	// Worst-case PNG size including scratch space for one filtered RGBA8 row. Zero on overflow.
	uint32_t fpng_get_buffer_size(uint32_t w, uint32_t h);

	// Encode tightly packed RGBA8 pixels into a buffer sized by fpng_get_buffer_size().
	// The encoder selects the uncompressed fallback automatically, so no flags are needed.
	// Return the PNG length in bytes, excluding scratch space, or zero on failure.
	uint32_t fpng_encode_image_to_memory(const uint8_t* pixels, uint32_t w, uint32_t h, uint8_t* out_buf, uint32_t capacity);
	// END DEFOLD

} // namespace dmScreenshotFpng
