// 128-bit integer SIMD helpers: SSE2 (x86/x64) or NEON (ARM).
// BURN_SIMD is defined when one of them is available; define BURN_NO_SIMD to disable it.
// Every caller needs a plain C path for when BURN_SIMD is not defined.

#ifndef BURN_SIMD_H
#define BURN_SIMD_H

#if !defined(BURN_NO_SIMD) && (defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))

#define BURN_SIMD
#define BURN_SIMD_SSE2
#include <emmintrin.h>

typedef __m128i v128;

static inline v128 v128_load(const void *p)				{ return _mm_loadu_si128((const __m128i*)p); }
static inline void v128_store(void *p, v128 v)			{ _mm_storeu_si128((__m128i*)p, v); }
static inline v128 v128_set32(UINT32 x)					{ return _mm_set1_epi32((int)x); }
static inline v128 v128_set16(UINT16 x)					{ return _mm_set1_epi16((short)x); }
static inline v128 v128_and(v128 a, v128 b)				{ return _mm_and_si128(a, b); }
static inline v128 v128_or(v128 a, v128 b)				{ return _mm_or_si128(a, b); }
static inline v128 v128_xor(v128 a, v128 b)				{ return _mm_xor_si128(a, b); }
// m ? a : b, bitwise
static inline v128 v128_sel(v128 m, v128 a, v128 b)		{ return _mm_or_si128(_mm_and_si128(m, a), _mm_andnot_si128(m, b)); }
// all ones in the 32-bit lanes where a == b
static inline v128 v128_cmpeq32(v128 a, v128 b)			{ return _mm_cmpeq_epi32(a, b); }
static inline v128 v128_add16(v128 a, v128 b)			{ return _mm_add_epi16(a, b); }
// 16-bit unsigned min, for lanes below 0x8000
static inline v128 v128_min16(v128 a, v128 b)			{ return _mm_min_epi16(a, b); }
// low 16 bits of each 16-bit product
static inline v128 v128_mullo16(v128 a, v128 b)			{ return _mm_mullo_epi16(a, b); }
// high 16 bits of each unsigned 16-bit product
static inline v128 v128_mulhi16u(v128 a, v128 b)		{ return _mm_mulhi_epu16(a, b); }
// 32-bit lanes in reverse order
static inline v128 v128_rev32(v128 a)					{ return _mm_shuffle_epi32(a, 0x1b); }

#define V128_SRL32(v, n)	_mm_srli_epi32(v, n)
#define V128_SLL32(v, n)	_mm_slli_epi32(v, n)

#elif !defined(BURN_NO_SIMD) && (defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64))

#define BURN_SIMD
#define BURN_SIMD_NEON
#include <arm_neon.h>

typedef uint32x4_t v128;

static inline v128 v128_load(const void *p)				{ return vld1q_u32((const uint32_t*)p); }
static inline void v128_store(void *p, v128 v)			{ vst1q_u32((uint32_t*)p, v); }
static inline v128 v128_set32(UINT32 x)					{ return vdupq_n_u32(x); }
static inline v128 v128_set16(UINT16 x)					{ return vreinterpretq_u32_u16(vdupq_n_u16(x)); }
static inline v128 v128_and(v128 a, v128 b)				{ return vandq_u32(a, b); }
static inline v128 v128_or(v128 a, v128 b)				{ return vorrq_u32(a, b); }
static inline v128 v128_xor(v128 a, v128 b)				{ return veorq_u32(a, b); }
static inline v128 v128_sel(v128 m, v128 a, v128 b)		{ return vbslq_u32(m, a, b); }
static inline v128 v128_cmpeq32(v128 a, v128 b)			{ return vceqq_u32(a, b); }
static inline v128 v128_add16(v128 a, v128 b)			{ return vreinterpretq_u32_u16(vaddq_u16(vreinterpretq_u16_u32(a), vreinterpretq_u16_u32(b))); }
static inline v128 v128_min16(v128 a, v128 b)			{ return vreinterpretq_u32_u16(vminq_u16(vreinterpretq_u16_u32(a), vreinterpretq_u16_u32(b))); }
static inline v128 v128_mullo16(v128 a, v128 b)			{ return vreinterpretq_u32_u16(vmulq_u16(vreinterpretq_u16_u32(a), vreinterpretq_u16_u32(b))); }
static inline v128 v128_mulhi16u(v128 a, v128 b)
{
	const uint16x8_t a16 = vreinterpretq_u16_u32(a), b16 = vreinterpretq_u16_u32(b);
	const uint32x4_t lo = vmull_u16(vget_low_u16(a16), vget_low_u16(b16));
	const uint32x4_t hi = vmull_u16(vget_high_u16(a16), vget_high_u16(b16));
	return vreinterpretq_u32_u16(vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16)));
}
static inline v128 v128_rev32(v128 a)					{ const uint32x4_t r = vrev64q_u32(a); return vcombine_u32(vget_high_u32(r), vget_low_u32(r)); }

#define V128_SRL32(v, n)	vshrq_n_u32(v, n)
#define V128_SLL32(v, n)	vshlq_n_u32(v, n)

#endif

#endif
