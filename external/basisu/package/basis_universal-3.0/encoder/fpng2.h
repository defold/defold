// fpng2.h - unlicense (see end of fpng2.cpp). Based on fpng 1.2.8; the C++ API is in namespace fpng2, the C API is fpng2_write_png*().
// fpng2 is a fast PNG writer only. To read PNG files (including the ones fpng2 writes), use a general purpose PNG reader such as Wuffs, libpng, lodepng or stb_image.
// The simple API (fpng2_write_png() etc., at the end of this file) can also be called from C; the rest of the API is C++.
#pragma once

#include <stdlib.h>
#include <stdint.h>
#ifdef __cplusplus
#include <vector>
#endif

#ifndef FPNG_TRAIN_HUFFMAN_TABLES
	// Set to 1 when retraining the single pass encoders' static Huffman tables: the opaque/alpha tables were made with the original fpng's fpng_test -t,
	// the 16-bit and 8-bit Gray/GrayAlpha tables with its fpng_tests -train (those tools aren't part of fpng2).
	#define FPNG_TRAIN_HUFFMAN_TABLES (0)
#endif

#ifdef __cplusplus
namespace fpng2
{
	// ---- Library initialization (REQUIRED for the C++ API) - MUST be called once before using the C++ API (not optional) to detect CPU SIMD/CRC32
	// support (x86: SSE 4.1, PCLMUL, AVX2, VPCLMULQDQ, AVX-512; AArch64: NEON, CRC32) and initialize the CRC-32 lookup tables. NOT thread safe: call
	// it once, before any thread encodes (or calls the functions below). Calling the C++ API functions below (except fpng_set_job_pool()/
	// fpng_get_job_pool() and fpng_adler32_combine()) before fpng_init() asserts in debug builds (in release builds they fall back to scalar paths).
	// Afterwards, any number of threads can encode different images at the same time.
	// (Some encoder lookup tables are built on first use in function-local statics, so fpng2 relies on C++11's thread-safe static initialization:
	// don't build it with -fno-threadsafe-statics or /Zc:threadSafeInit-.)
	void fpng_init();

	// ---- Useful Utilities

	// CPU queries. Each returns true only if fpng2 will actually use that code: the code is compiled in, the CPU (and, where needed, the OS) supports
	// it, and fpng_set_simd_level() allows it. They return false on other CPUs (e.g. an x86 query on AArch64 or WASM). fpng_init() must be called
	// first: before it, they assert in debug builds and return false.

	// x86/x64: true if the CPU supports SSE, SSE2, SSE3, SSSE3 and SSE 4.1 (CPUID), SSE isn't compiled out (FPNG_NO_SSE=1), and the SIMD level is
	// at least 1. fpng2 uses it for PNG filtering and Adler-32.
	bool fpng_cpu_supports_sse41();

	// x86/x64: true if fpng_cpu_supports_sse41() is true and the CPU supports PCLMULQDQ (CPUID). fpng2 uses it for CRC-32; SSE 4.1 CPUs without it
	// (e.g. Penryn, Nehalem) use the portable CRC-32.
	bool fpng_cpu_supports_pclmul();

	// x86/x64: true if fpng_cpu_supports_sse41() is true, the CPU supports AVX and AVX2 (CPUID), the OS saves the YMM registers (OSXSAVE, and XCR0
	// bits 1 and 2), AVX2 isn't compiled out (FPNG_NO_AVX2=1 or FPNG_NO_SSE=1; it's also never compiled for ARM64EC), and the SIMD level is at least 2.
	// On its own (without VPCLMULQDQ or AVX-512 VBMI), fpng2 only uses AVX2 for Adler-32.
	bool fpng_cpu_supports_avx2();

	// x86/x64: true if fpng_cpu_supports_avx2() and fpng_cpu_supports_pclmul() are true and the CPU supports VPCLMULQDQ (CPUID). fpng2 uses it for
	// CRC-32 (inputs of 256 bytes or more).
	bool fpng_cpu_supports_vpclmulqdq();

	// x64 only: true if fpng_cpu_supports_avx2() is true, the CPU supports AVX-512 F, BW and VBMI, BMI1 and BMI2 (CPUID), the OS saves the opmask and
	// ZMM registers (XCR0 bits 5-7 too), AVX-512 isn't compiled out (FPNG_NO_AVX512=1, FPNG_NO_AVX2=1 or FPNG_NO_SSE=1), and the SIMD level is at least 3.
	// fpng2 uses it to encode 8-bit Gray, Gray+Alpha, RGB and RGBA images (except with FPNG_ENCODE_SLOWER).
	bool fpng_cpu_supports_avx512vbmi();

	// AArch64 (little endian) only: true if NEON isn't compiled out (FPNG_NO_NEON=1) and the SIMD level is at least 1. NEON is part of AArch64, so
	// there's no CPU check. fpng2 uses it for PNG filtering (8-bit Up filter; 16-bit filtering and byte swapping) and Adler-32.
	bool fpng_cpu_supports_neon();

	// AArch64 (little endian) only: true if the ARMv8 CRC32 instructions are compiled in and supported, and the SIMD level is at least 1. fpng2 uses
	// them for CRC-32.
	// - Compiled in unless FPNG_NO_ARM_CRC32=1 or FPNG_NO_NEON=1, and only if the compiler targets them (__ARM_FEATURE_CRC32, e.g. -march=armv8-a+crc,
	//   or Apple's default on macOS) or, on Linux, Android and Windows, the compiler is gcc 8 or later, MSVC, or clang 16 or later.
	// - Supported: on Linux and Android if getauxval(AT_HWCAP) has HWCAP_CRC32; on Windows if IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE);
	//   elsewhere (e.g. Apple), fpng2 doesn't ask the OS, and relies on the compiler targeting them.
	bool fpng_cpu_supports_arm_crc32();

	// For testing and benchmarking: limits the SIMD code fpng2 uses to level 0 (portable code only), 1 (SSE 4.1/pclmul; on AArch64, NEON and the
	// CRC32 instructions), 2 (also AVX2/VPCLMULQDQ) or 3 (also AVX-512 VBMI, the default), within what the CPU supports. The output is identical at
	// every level. Levels above 3 are treated as 3. Call after fpng_init(), and not while encoding. It has no effect in builds without SIMD code.
	void fpng_set_simd_level(uint32_t level);

	// Returns the limit set by fpng_set_simd_level() (clamped to 0-3): 3 (the default) after fpng_init(), or 0 in builds without SIMD code (FPNG_NO_SSE=1
	// on x86/x64, FPNG_NO_NEON=1 or big endian on AArch64, or other CPUs, e.g. WASM). It's a limit: what's used is also limited by the CPU (see the fpng_cpu_supports_*() functions).
	// fpng_init() must have been called first.
	uint32_t fpng_get_simd_level();

	// Fast CRC-32: AVX2+VPCLMULQDQ or SSE4.1+pclmul, the ARMv8 CRC32 instructions on AArch64, or a scalar fallback (slice by 16)
	const uint32_t FPNG_CRC32_INIT = 0;
	uint32_t fpng_crc32(const void* pData, size_t size, uint32_t prev_crc32 = FPNG_CRC32_INIT);

	// Fast Adler-32: AVX2 or SSE4.1, NEON on AArch64, or a scalar fallback (16 bytes at a time, using 64-bit multiplies).
	const uint32_t FPNG_ADLER32_INIT = 1;
	// pData NULL returns FPNG_ADLER32_INIT (1), like zlib's adler32(), at every SIMD level.
	uint32_t fpng_adler32(const void* pData, size_t size, uint32_t adler = FPNG_ADLER32_INIT);

	// Returns the CRC-32 (or Adler-32) of A followed by B, given the checksums of A and B, and the length of B.
	// (fpng_adler32_combine() is stateless and does not require fpng_init().)
	uint32_t fpng_crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2);
	uint32_t fpng_adler32_combine(uint32_t adler1, uint32_t adler2, uint64_t len2);

	// ---- Threading
	//
	// fpng2 never creates threads. To encode large images on multiple threads, implement this interface on top of your job system or thread pool,
	// set it with fpng_set_job_pool(), and pass FPNG_ENCODE_ALLOW_JOB_POOL to the encoders.
	//
	// Contract (the same as Basis Universal's basist::transcoder_job_pool):
	// - get_total_threads() returns the number of threads that run tasks, including the calling thread (>= 1). If it's 1, nothing is queued.
	// - Each encode uses its own groups (a striped encode to memory uses two, one after the other; to a file, one): begin_group(), then queue_task() for each task,
	//   then exactly one wait_group() per group. The handle is opaque (any value, including nullptr, is fine), and wait_group() on an empty
	//   group must return immediately.
	// - queue_task() can't fail. Each task must run exactly once, in any order, serially or in parallel, on any thread: on workers, inline in
	//   queue_task(), or on the thread calling wait_group(). When wait_group(h) returns, every task queued in group h must have completed.
	// - Tasks never wait on each other, never throw, and never allocate memory. pData stays valid until the task completes.
	// - The pool's methods may be called concurrently from different threads, for different groups (concurrent encodes).
	// - Never encode with FPNG_ENCODE_ALLOW_JOB_POOL from inside a task running on the same pool.
	class fpng_job_pool
	{
	public:
		typedef void* job_group_handle;
		typedef void (*job_task_func_ptr)(void* pData, uint32_t task_index);

		virtual ~fpng_job_pool() { }

		virtual uint32_t get_total_threads() const = 0;
		virtual job_group_handle begin_group() = 0;
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) = 0;
		virtual void wait_group(job_group_handle h) = 0;
	};

	// Sets the job pool used by encodes passing FPNG_ENCODE_ALLOW_JOB_POOL. nullptr (the default) clears it. NOT thread safe: set it before
	// encoding, and don't change it or destroy the pool while any such encode is in flight on any thread.
	void fpng_set_job_pool(fpng_job_pool* pPool);
	fpng_job_pool* fpng_get_job_pool();

	// ---- Compression
	enum
	{
		// Enables computing custom Huffman tables for each file, instead of using the custom global tables. 
		// Per-image Huffman tables (2 passes). On photos (8-bit RGB), files are about 11% smaller, but single threaded compression is 1.8-1.9x slower.
		// It also needs more memory: 8-bit RGB and RGBA images allocate a temporary buffer of 4 (RGB) or 8 (RGBA) bytes
		// per pixel, about 1.33x or 2x the image's size.
		FPNG_ENCODE_SLOWER = 1, 
		
		// Only use raw Deflate blocks (no compression at all). Intended for testing.
		FPNG_FORCE_UNCOMPRESSED = 2,

		// Allows threaded encoding. Images larger than about 256 KB (of 8-bit or 16-bit pixel data) are split into horizontal stripes, each compressed as
		// a separate Deflate block, on the job pool set with fpng_set_job_pool() (or serially on the calling thread if there isn't one). The output
		// only depends on the image and the other flags, never on the job pool or the number of threads. It's a standard PNG file (any PNG reader
		// can read it), and slightly larger (about 100 bytes per stripe).
		// It needs more memory while encoding: a striped encode temporarily holds about the image's filtered size (h * (1 + w * bytes per pixel)) in
		// scratch buffers, on top of what every encode to memory needs (out_buf is sized to about the filtered size, whatever the compressed size, and
		// keeps that capacity). 8-bit RGB and RGBA images with FPNG_ENCODE_SLOWER also need their 4 or 8 bytes per pixel buffer (see FPNG_ENCODE_SLOWER).
		// Ignored in FPNG_TRAIN_HUFFMAN_TABLES builds.
		FPNG_ENCODE_ALLOW_JOB_POOL = 4,

		// With FPNG_ENCODE_ALLOW_JOB_POOL, when the image is split into stripes: also make each stripe independently decodable, so a reader could
		// decode the stripes in parallel. The stripes are always separate byte-aligned Deflate blocks (compressed non-final stripes end with an
		// empty stored block, the bytes 00 00 FF FF) with no matches into earlier stripes; this flag also makes each stripe's first row use PNG filter 0 (instead of 2, Up),
		// so unfiltering it doesn't need the previous stripe. Files are very slightly larger (one row per stripe isn't Up filtered), so it's off by
		// default. It has no effect on images encoded as a single stripe (smaller than about 256 KB, or without FPNG_ENCODE_ALLOW_JOB_POOL).
		FPNG_ENCODE_INDEPENDENT_STRIPES = 8,
	};

	// Fast PNG encoding. The resulting file can be read by any standard PNG decoder.
	// pImage: pointer to 8-bit image pixels, interleaved: Gray, GrayAlpha, RGB or RGBA (R first in memory, B/A last).
	// w/h - image dimensions. Image's row pitch in bytes must be w*num_chans.
	// num_chans: 1=Gray (PNG color type 0), 2=GrayAlpha (4), 3=RGB (2), 4=RGBA (6).
	bool fpng_encode_image_to_memory(const void* pImage, uint32_t w, uint32_t h, uint32_t num_chans, std::vector<uint8_t>& out_buf, uint32_t flags = 0);

#ifndef FPNG_NO_STDIO
	// Fast PNG encoding to the specified file.
	bool fpng_encode_image_to_file(const char* pFilename, const void* pImage, uint32_t w, uint32_t h, uint32_t num_chans, uint32_t flags = 0);
#endif

	// Fast 16-bit per channel PNG encoding.
	// pImage: pointer to host-endian uint16_t samples, interleaved (Gray, GrayAlpha, RGB or RGBA). Row pitch in bytes is w*num_chans*2.
	// num_chans: 1=Gray (PNG color type 0), 2=GrayAlpha (4), 3=RGB (2), 4=RGBA (6). The file is written with a bit depth of 16.
	// flags: same as above. By default a single pass encoder using static Huffman tables trained on 16-bit data is used.
	// FPNG_ENCODE_SLOWER computes custom Huffman tables for each image (2 passes), which is slower but compresses better.
	bool fpng_encode_image_to_memory16(const uint16_t* pImage, uint32_t w, uint32_t h, uint32_t num_chans, std::vector<uint8_t>& out_buf, uint32_t flags = 0);

#ifndef FPNG_NO_STDIO
	bool fpng_encode_image_to_file16(const char* pFilename, const uint16_t* pImage, uint32_t w, uint32_t h, uint32_t num_chans, uint32_t flags = 0);
#endif

	// ---- Extended encoding: palettized images, and extra PNG chunks (color space metadata, text, private chunks, etc.)

	// Where an extra chunk is written
	enum
	{
		// Right after IHDR, before PLTE and IDAT: where the PNG specification requires color space chunks (cICP, iCCP, sRGB, gAMA, cHRM, mDCV, cLLI)
		// and sBIT to be.
		FPNG_CHUNK_AFTER_IHDR = 0,

		// After PLTE and tRNS, just before IDAT (e.g. bKGD, pHYs, eXIf).
		FPNG_CHUNK_BEFORE_IDAT = 1,

		// After IDAT, just before IEND, at the end of the file (e.g. tEXt, zTXt, iTXt, tIME).
		FPNG_CHUNK_AFTER_IDAT = 2,
	};

	// An extra PNG chunk. fpng2 writes its length and CRC-32, and doesn't interpret its data.
	struct fpng_png_chunk
	{
		char m_type[4];			// 4 ASCII letters, the third uppercase (the PNG spec's reserved bit), not NUL terminated, e.g. "iCCP", or a private chunk
								// type such as "prVt". Can't be IHDR, PLTE, IDAT or IEND (which fpng2 writes itself), or fdEC (see below). tRNS is only allowed in Gray, RGB and RGB
								// palette images, before IDAT (in palettized images, after PLTE: FPNG_CHUNK_BEFORE_IDAT).
		const void* m_pData;	// m_size bytes (may be nullptr if m_size is 0)
		uint32_t m_size;		// at most 2^31-1
		uint32_t m_location;	// FPNG_CHUNK_AFTER_IHDR, FPNG_CHUNK_BEFORE_IDAT or FPNG_CHUNK_AFTER_IDAT
	};

	// (In C++11 this struct can't be brace initialized, because of its default member initializers: declare it, then set its members.)
	struct fpng_encode_params
	{
		uint32_t m_flags = 0;						// FPNG_ENCODE_SLOWER etc.

		// Extra chunks, written in this order (within each location). fpng2 checks their types, locations and sizes (see fpng_png_chunk) but not their
		// contents, or whether they're allowed together.
		const fpng_png_chunk* m_pChunks = nullptr;
		uint32_t m_num_chunks = 0;

		// Palettized (indexed color, PNG color type 3) images: num_chans must be 1 and bit_depth 8, and each pixel is an index into the palette.
		// m_pPalette points to m_palette_size (1-256) entries of m_palette_chans bytes: 3 (RGB) or 4 (RGBA, written as PLTE and tRNS).
		// Every index must be less than m_palette_size. Palettized images always use per-image Huffman tables (as if FPNG_ENCODE_SLOWER was set), and PNG filter 0.
		const uint8_t* m_pPalette = nullptr;
		uint32_t m_palette_size = 0;
		uint32_t m_palette_chans = 3;
	};

	// Encodes an 8-bit (pImage: uint8_t samples, num_chans 1-4, or palette indices) or 16-bit (pImage: host-endian uint16_t samples, num_chans 1-4) image,
	// with the options in params. fpng_encode_image_to_memory() and fpng_encode_image_to_memory16() are the same as calling this with only params.m_flags set.
	// fpng2 doesn't write fpng's private fdEC chunk, which told fpng 1.1.0 and earlier's reader (removed in 1.2.0) that a file followed its fast
	// decoder's constraints. Callers can't add an fdEC chunk either, so no file claims to follow them.
	//
	// All the encoding functions return false if any of the following is true. Before they return, they read no pixels, except a palettized
	// image's indices: those are scanned for the range check below before the extra chunks are checked.
	// - pImage is nullptr (or, for the file functions, pFilename is nullptr), w or h is 0 or more than 2^24, num_chans isn't 1-4, or bit_depth isn't 8 or 16,
	// - the image's filtered size (h * (1 + w * bytes per pixel)) is more than about 2 GB,
	// - a palette is given with num_chans != 1, bit_depth != 8, m_pPalette nullptr, m_palette_size not 1-256, or m_palette_chans not 3 or 4,
	// - an extra chunk has an invalid type (see fpng_png_chunk), a bad m_location, m_size >= 2^31, or m_pData nullptr with m_size > 0, or m_pChunks is
	//   nullptr with m_num_chunks > 0, or a tRNS chunk isn't allowed (in images with alpha, with RGBA palettes, after IDAT, or before PLTE),
	// - the file's signature and chunks, excluding the IDAT data, total more than 2^31-1 bytes (very large extra chunks),
	// and false if a palette index is out of range (palette_size < 256), or opening or writing the file fails.
	// On failure, out_buf is left unchanged if the arguments were rejected (the cases above); otherwise its contents are unspecified. If writing a
	// file fails partway, the partially written file is left on disk.
	// If memory allocation fails, they throw std::bad_alloc (they allocate with std::vector and new; on 32-bit targets a size a std::vector can't
	// hold can throw std::length_error instead). The simple API below catches both.
	bool fpng_encode_image_to_memory_ex(const void* pImage, uint32_t w, uint32_t h, uint32_t num_chans, uint32_t bit_depth, std::vector<uint8_t>& out_buf, const fpng_encode_params& params);

#ifndef FPNG_NO_STDIO
	bool fpng_encode_image_to_file_ex(const char* pFilename, const void* pImage, uint32_t w, uint32_t h, uint32_t num_chans, uint32_t bit_depth, const fpng_encode_params& params);
#endif

	// ---- Internal API used for Huffman table training purposes

#if FPNG_TRAIN_HUFFMAN_TABLES
	const uint32_t HUFF_COUNTS_SIZE = 288;
	extern uint64_t g_huff_counts[HUFF_COUNTS_SIZE];
	bool create_dynamic_block_prefix(uint64_t* pFreq, uint32_t num_chans, std::vector<uint8_t>& prefix, uint64_t& bit_buf, int& bit_buf_size, uint32_t *pCodes, uint8_t *pCodesizes);

	// 16-bit and 8-bit grayscale/grayscale+alpha encoder training: literal/length symbol counts gathered by the FPNG_ENCODE_SLOWER encoder, indexed by
	// format: 0-3 16-bit Gray/GrayAlpha/RGB/RGBA (num_chans-1), 4 8-bit Gray, 5 8-bit GrayAlpha.
	extern uint64_t g_huff_counts16[6][HUFF_COUNTS_SIZE];
	// bpp: bytes per pixel (1, 2, 4, 6 or 8)
	bool create_dynamic_block_prefix16(uint64_t* pFreq, uint32_t bpp, std::vector<uint8_t>& prefix, uint64_t& bit_buf, int& bit_buf_size, uint32_t* pCodes, uint8_t* pCodesizes);
#endif

} // namespace fpng2
#endif // __cplusplus

// ---- Simple API, in the style of stb_image_write's stbi_write_png(): callable from C or C++, no setup needed (fpng_init() is called on first use).
//
// w, h: image dimensions. num_chans: channels per pixel, interleaved: 1=Gray, 2=Gray+Alpha, 3=RGB, 4=RGBA (R first in memory).
// pImage: 8-bit samples (fpng2_write_png*), or host-endian uint16_t samples (fpng2_write_png16*: the file has a bit depth of 16).
// row_stride_in_bytes: bytes from the start of one row to the next; 0 means tightly packed (w * num_chans bytes, or w * num_chans * 2 for 16-bit).
// Rows that aren't tightly packed are copied first.
// They use fpng2's default encoder (single threaded, static Huffman tables); for its other options (FPNG_ENCODE_SLOWER, threading, palettes,
// extra chunks), use the C++ API above. They fail (returning 0 or NULL) on invalid arguments (pImage, pFilename or pFunc NULL, w or h < 1,
// num_chans not 1-4, a negative row stride or one smaller than a row), on the limits the C++ API has (see fpng_encode_image_to_memory_ex()),
// if memory allocation fails, or if writing the file fails.
#ifdef __cplusplus
extern "C" {
#endif

#ifndef FPNG_NO_STDIO
// Writes a PNG file. Returns 1 on success, 0 on failure.
int fpng2_write_png(const char* pFilename, int w, int h, int num_chans, const void* pImage, int row_stride_in_bytes);
int fpng2_write_png16(const char* pFilename, int w, int h, int num_chans, const uint16_t* pImage, int row_stride_in_bytes);
#endif

// Returns a PNG file in memory, allocated with malloc() (free it with free()), and its size in *pOut_len (if pOut_len isn't NULL). Returns NULL on
// failure (and sets *pOut_len to 0).
unsigned char* fpng2_write_png_to_mem(const void* pImage, int row_stride_in_bytes, int w, int h, int num_chans, size_t* pOut_len);
unsigned char* fpng2_write_png16_to_mem(const uint16_t* pImage, int row_stride_in_bytes, int w, int h, int num_chans, size_t* pOut_len);

// Encodes a PNG file and passes it to pFunc in one call: pFunc(pContext, pData, size). Returns 1 on success, 0 on failure (if encoding fails,
// pFunc isn't called). pFunc must not throw a C++ exception: if it does, the exception is caught (it can't propagate to C callers) and 0 is
// returned, even though pFunc was called.
typedef void fpng2_write_func(void* pContext, const void* pData, size_t size);
int fpng2_write_png_to_func(fpng2_write_func* pFunc, void* pContext, int w, int h, int num_chans, const void* pImage, int row_stride_in_bytes);
int fpng2_write_png16_to_func(fpng2_write_func* pFunc, void* pContext, int w, int h, int num_chans, const uint16_t* pImage, int row_stride_in_bytes);

#ifdef __cplusplus
}
#endif
