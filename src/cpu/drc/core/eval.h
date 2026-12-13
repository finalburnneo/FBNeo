// The meaning of each pure IR operation, in one place: constant folding in
// the builder and the IR interpreter both evaluate through these functions,
// so they can't disagree. Values are held zero-extended in their type.
#pragma once

#include "ir.h"

#include <math.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#define DRC_EVAL_SSE 1
#include <emmintrin.h>
#else
#define DRC_EVAL_SSE 0
#endif

namespace drc {

inline u64 eval_binary(Op op, Type t, u64 a, u64 b)
{
	const int w = type_bits(t);
	const u64 m = type_mask(t);
	const int s = int(b % u64(w));	// shift and rotate amounts: modulo the width
	switch (op) {
		case Op::Add: return (a + b) & m;
		case Op::Sub: return (a - b) & m;
		case Op::Mul: return (a * b) & m;
		case Op::And: return a & b;
		case Op::Or:  return a | b;
		case Op::Xor: return a ^ b;
		case Op::Shl: return (a << s) & m;
		case Op::Shr: return a >> s;
		case Op::Sar: return u64(sign_extend(t, a) >> s) & m;
		case Op::Rol: return s ? ((a << s) | (a >> (w - s))) & m : a;
		case Op::Ror: return s ? ((a >> s) | (a << (w - s))) & m : a;
		default:      return 0;
	}
}

inline u64 eval_unary(Op op, Type t, u64 a)
{
	switch (op) {
		case Op::Not: return ~a & type_mask(t);
		case Op::Neg: return (0 - a) & type_mask(t);
		default:      return 0;
	}
}

// from: the operand's type, to: the result's type
inline u64 eval_cast(Op op, Type from, Type to, u64 a)
{
	switch (op) {
		case Op::Zext:  return a;
		case Op::Sext:  return u64(sign_extend(from, a)) & type_mask(to);
		case Op::Trunc: return a & type_mask(to);
		default:        return 0;
	}
}

// t: the operands' type; the result is 0 or 1
inline u64 eval_compare(Op op, Type t, u64 a, u64 b)
{
	switch (op) {
		case Op::CmpEq:  return a == b;
		case Op::CmpNe:  return a != b;
		case Op::CmpUlt: return a < b;
		case Op::CmpUle: return a <= b;
		case Op::CmpSlt: return sign_extend(t, a) < sign_extend(t, b);
		case Op::CmpSle: return sign_extend(t, a) <= sign_extend(t, b);
		default:         return 0;
	}
}

// signed overflow of a + b or a - b in t (I32, I64): 0 or 1
inline u64 eval_overflow(Op op, Type t, u64 a, u64 b)
{
	const u64 r = op == Op::OvfAdd ? a + b : a - b;
	const u64 x = op == Op::OvfAdd ? ~(a ^ b) & (a ^ r) : (a ^ b) & (a ^ r);
	return (x >> (type_bits(t) - 1)) & 1;
}

// --- floating point (see ir.h): the host's SSE2 on x86-64, through the
// intrinsics so that folding and the IR interpreter get the very bits the
// native code does (NaNs, the integer indefinite); plain C elsewhere

inline float f32_of(u64 v) { float f; const u32 x = u32(v); memcpy(&f, &x, 4); return f; }
inline double f64_of(u64 v) { double d; memcpy(&d, &v, 8); return d; }
inline u64 bits_of(float f) { u32 x; memcpy(&x, &f, 4); return x; }
inline u64 bits_of(double d) { u64 x; memcpy(&x, &d, 8); return x; }

#if !DRC_EVAL_SSE
// C99's trunc and nearbyint (round to nearest even), which C++03 lacks
inline double trunc_of(double v) { return v < 0 ? ceil(v) : floor(v); }
inline double nearest_even(double v)
{
	const double f = floor(v), d = v - f;
	if (d > 0.5) return f + 1;
	if (d < 0.5) return f;
	return fmod(f, 2.0) == 0 ? f : f + 1;
}
#endif

inline u64 eval_fbinary(Op op, Type t, u64 a, u64 b)
{
#if DRC_EVAL_SSE
	if (t == Type::I32) {
		const __m128 x = _mm_set_ss(f32_of(a)), y = _mm_set_ss(f32_of(b));
		__m128 r;
		switch (op) {
			case Op::FAdd: r = _mm_add_ss(x, y); break;
			case Op::FSub: r = _mm_sub_ss(x, y); break;
			case Op::FMul: r = _mm_mul_ss(x, y); break;
			default:       r = _mm_div_ss(x, y); break;
		}
		return bits_of(_mm_cvtss_f32(r));
	}
	const __m128d x = _mm_set_sd(f64_of(a)), y = _mm_set_sd(f64_of(b));
	__m128d r;
	switch (op) {
		case Op::FAdd: r = _mm_add_sd(x, y); break;
		case Op::FSub: r = _mm_sub_sd(x, y); break;
		case Op::FMul: r = _mm_mul_sd(x, y); break;
		default:       r = _mm_div_sd(x, y); break;
	}
	return bits_of(_mm_cvtsd_f64(r));
#else
	if (t == Type::I32) {
		const float x = f32_of(a), y = f32_of(b);
		return bits_of(op == Op::FAdd ? x + y : op == Op::FSub ? x - y : op == Op::FMul ? x * y : x / y);
	}
	const double x = f64_of(a), y = f64_of(b);
	return bits_of(op == Op::FAdd ? x + y : op == Op::FSub ? x - y : op == Op::FMul ? x * y : x / y);
#endif
}

// t: the operands' type; 0 or 1
inline u64 eval_fcompare(Op op, Type t, u64 a, u64 b)
{
	const double x = t == Type::I32 ? double(f32_of(a)) : f64_of(a);
	const double y = t == Type::I32 ? double(f32_of(b)) : f64_of(b);
	switch (op) {
		case Op::FCmpEq: return x == y;
		case Op::FCmpLt: return x < y;
		case Op::FCmpLe: return x <= y;
		default:         return x != x || y != y;		// unordered
	}
}

// FSqrt, FExt, FRnd, SIToF, FToSI; from: the operand's type, to: the result's
inline u64 eval_fconvert(Op op, Type from, Type to, u64 a, u32 c)
{
#if DRC_EVAL_SSE
	switch (op) {
		case Op::FSqrt:
			if (to == Type::I32)
				return bits_of(_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(f32_of(a)))));
			return bits_of(_mm_cvtsd_f64(_mm_sqrt_sd(_mm_setzero_pd(), _mm_set_sd(f64_of(a)))));
		case Op::FExt:
			return bits_of(_mm_cvtsd_f64(_mm_cvtss_sd(_mm_setzero_pd(), _mm_set_ss(f32_of(a)))));
		case Op::FRnd:
			return bits_of(_mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(), _mm_set_sd(f64_of(a)))));
		case Op::SIToF:
			if (to == Type::I32)
				return bits_of(_mm_cvtss_f32(from == Type::I64 ? _mm_cvtsi64_ss(_mm_setzero_ps(), i64(a))
					: _mm_cvtsi32_ss(_mm_setzero_ps(), i32(u32(a)))));
			return bits_of(_mm_cvtsd_f64(from == Type::I64 ? _mm_cvtsi64_sd(_mm_setzero_pd(), i64(a))
				: _mm_cvtsi32_sd(_mm_setzero_pd(), i32(u32(a)))));
		default:		// FToSI
			if (from == Type::I32) {
				const __m128 x = _mm_set_ss(f32_of(a));
				if (to == Type::I64) return u64(c ? _mm_cvttss_si64(x) : _mm_cvtss_si64(x));
				return u32(c ? _mm_cvttss_si32(x) : _mm_cvtss_si32(x));
			} else {
				const __m128d x = _mm_set_sd(f64_of(a));
				if (to == Type::I64) return u64(c ? _mm_cvttsd_si64(x) : _mm_cvtsd_si64(x));
				return u32(c ? _mm_cvttsd_si32(x) : _mm_cvtsd_si32(x));
			}
	}
#else
	switch (op) {
		case Op::FSqrt:
			return to == Type::I32 ? bits_of(sqrtf(f32_of(a))) : bits_of(sqrt(f64_of(a)));
		case Op::FExt:
			return bits_of(double(f32_of(a)));
		case Op::FRnd:
			return bits_of(float(f64_of(a)));
		case Op::SIToF: {
			const i64 v = from == Type::I64 ? i64(a) : i64(i32(u32(a)));
			return to == Type::I32 ? bits_of(float(v)) : bits_of(double(v));
		}
		default: {		// FToSI
			double v = from == Type::I32 ? double(f32_of(a)) : f64_of(a);
			v = c ? trunc_of(v) : nearest_even(v);
			if (to == Type::I64) {
				if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0)) return u64(1) << 63;
				return u64(i64(v));
			}
			if (!(v >= -2147483648.0 && v < 2147483648.0)) return u64(1) << 31;
			return u32(i32(v));
		}
	}
#endif
}

// --- vectors: lane by lane, in plain C. This is what the vector operations
// mean; the float lanes go through the scalar functions above, so they get
// the native code's bits too.

inline u64 lane_mask(int w) { return w >= 64 ? ~u64(0) : (u64(1) << w) - 1; }
inline i64 lane_sext(int w, u64 x) { return w >= 64 ? i64(x) : i64(x << (64 - w)) >> (64 - w); }

inline u64 vlane(const V128& v, int w, int i)
{
	const int off = i * w;
	const u64 word = off < 64 ? v.lo : v.hi;
	return w == 64 ? word : (word >> (off & 63)) & lane_mask(w);
}

inline void vset_lane(V128& v, int w, int i, u64 x)
{
	const int off = i * w;
	u64& word = off < 64 ? v.lo : v.hi;
	if (w == 64) {
		word = x;
		return;
	}
	const u64 m = lane_mask(w) << (off & 63);
	word = (word & ~m) | ((x << (off & 63)) & m);
}

inline V128 eval_vsplat(Lanes l, u64 x)
{
	V128 r;
	const int w = lane_bits(l);
	for (int i = 0; i < lane_count(l); i++)
		vset_lane(r, w, i, x);
	return r;
}

inline u64 eval_vextract(Lanes l, const V128& a, u32 lane) { return vlane(a, lane_bits(l), int(lane)); }

inline V128 eval_vinsert(Lanes l, V128 a, u64 x, u32 lane)
{
	vset_lane(a, lane_bits(l), int(lane), x);
	return a;
}

inline V128 eval_vselect(const V128& m, const V128& t, const V128& f)
{
	V128 r;
	r.lo = (m.lo & t.lo) | (~m.lo & f.lo);
	r.hi = (m.hi & t.hi) | (~m.hi & f.hi);
	return r;
}

// the shifts; amount: an immediate or a scalar's value, unsigned
inline V128 eval_vshift(Op op, Lanes l, const V128& a, u64 amount)
{
	V128 r;
	const int w = lane_bits(l);
	for (int i = 0; i < lane_count(l); i++) {
		const u64 x = vlane(a, w, i);
		u64 v;
		if (op == Op::VShlI || op == Op::VShl)
			v = amount >= u64(w) ? 0 : x << amount;
		else if (op == Op::VShrI || op == Op::VShr)
			v = amount >= u64(w) ? 0 : x >> amount;
		else
			v = u64(lane_sext(w, x) >> (amount >= u64(w) ? w - 1 : int(amount)));
		vset_lane(r, w, i, v & lane_mask(w));
	}
	return r;
}

// a lane narrowed to half its width w: c 0 keeps the low half, 1 saturates
// signed, 2 saturates (signed) to unsigned
inline u64 narrow_lane(int w, u64 x, u32 c)
{
	const int nw = w / 2;
	if (c == 0)
		return x & lane_mask(nw);
	const i64 v = lane_sext(w, x);
	const i64 lo = c == 1 ? -(i64(1) << (nw - 1)) : 0;
	const i64 hi = c == 1 ? (i64(1) << (nw - 1)) - 1 : i64(lane_mask(nw));
	return u64(v < lo ? lo : v > hi ? hi : v) & lane_mask(nw);
}

// the operations on two vectors (and an immediate c)
inline V128 eval_vbinary(Op op, Lanes l, const V128& a, const V128& b, u32 c)
{
	V128 r;
	switch (op) {
		case Op::VAnd:    r.lo = a.lo & b.lo;  r.hi = a.hi & b.hi;  return r;
		case Op::VOr:     r.lo = a.lo | b.lo;  r.hi = a.hi | b.hi;  return r;
		case Op::VXor:    r.lo = a.lo ^ b.lo;  r.hi = a.hi ^ b.hi;  return r;
		case Op::VAndNot: r.lo = a.lo & ~b.lo; r.hi = a.hi & ~b.hi; return r;
		default: break;
	}
	const int w = lane_bits(l), n = lane_count(l);
	const Type ft = w == 32 ? Type::I32 : Type::I64;		// a float lane's scalar type
	switch (op) {
		case Op::VZipLo: case Op::VZipHi: {
			const int base = op == Op::VZipLo ? 0 : n / 2;
			for (int k = 0; k < n / 2; k++) {
				vset_lane(r, w, 2 * k, vlane(a, w, base + k));
				vset_lane(r, w, 2 * k + 1, vlane(b, w, base + k));
			}
			return r;
		}
		case Op::VUnzipLo: case Op::VUnzipHi: {
			const int odd = op == Op::VUnzipHi;
			for (int k = 0; k < n / 2; k++) {
				vset_lane(r, w, k, vlane(a, w, 2 * k + odd));
				vset_lane(r, w, n / 2 + k, vlane(b, w, 2 * k + odd));
			}
			return r;
		}
		case Op::VNarrow:
			for (int k = 0; k < n; k++) {
				vset_lane(r, w / 2, k, narrow_lane(w, vlane(a, w, k), c));
				vset_lane(r, w / 2, n + k, narrow_lane(w, vlane(b, w, k), c));
			}
			return r;
		default:
			break;
	}
	for (int i = 0; i < n; i++) {
		const u64 x = vlane(a, w, i), y = vlane(b, w, i);
		u64 v = 0;
		switch (op) {
			case Op::VAdd: v = x + y; break;
			case Op::VSub: v = x - y; break;
			case Op::VMul: v = x * y; break;
			case Op::VMulHi:
				v = c ? u64((lane_sext(w, x) * lane_sext(w, y)) >> w) : (x * y) >> w;
				break;
			case Op::VCmpEq: v = x == y ? ~u64(0) : 0; break;
			case Op::VCmpGt: v = lane_sext(w, x) > lane_sext(w, y) ? ~u64(0) : 0; break;
			case Op::VFAdd: v = eval_fbinary(Op::FAdd, ft, x, y); break;
			case Op::VFSub: v = eval_fbinary(Op::FSub, ft, x, y); break;
			case Op::VFMul: v = eval_fbinary(Op::FMul, ft, x, y); break;
			case Op::VFDiv: v = eval_fbinary(Op::FDiv, ft, x, y); break;
			case Op::VFCmpEq:  v = eval_fcompare(Op::FCmpEq, ft, x, y) ? ~u64(0) : 0; break;
			case Op::VFCmpLt:  v = eval_fcompare(Op::FCmpLt, ft, x, y) ? ~u64(0) : 0; break;
			case Op::VFCmpLe:  v = eval_fcompare(Op::FCmpLe, ft, x, y) ? ~u64(0) : 0; break;
			case Op::VFCmpUno: v = eval_fcompare(Op::FCmpUno, ft, x, y) ? ~u64(0) : 0; break;
			default: break;
		}
		vset_lane(r, w, i, v & lane_mask(w));
	}
	return r;
}

// the operations on one vector: the conversions, the widenings (flags: the
// operand's lanes)
inline V128 eval_vunary(Op op, Lanes l, const V128& a, u32 c)
{
	V128 r;
	const int w = lane_bits(l), n = lane_count(l);
	switch (op) {
		case Op::VI32ToF32:
			for (int i = 0; i < 4; i++)
				vset_lane(r, 32, i, eval_fconvert(Op::SIToF, Type::I32, Type::I32, vlane(a, 32, i), 0));
			return r;
		case Op::VF32ToI32:
			for (int i = 0; i < 4; i++)
				vset_lane(r, 32, i, eval_fconvert(Op::FToSI, Type::I32, Type::I32, vlane(a, 32, i), c));
			return r;
		case Op::VF64ToF32:
			for (int i = 0; i < 2; i++)
				vset_lane(r, 32, i, eval_fconvert(Op::FRnd, Type::I64, Type::I32, vlane(a, 64, i), 0));
			return r;
		case Op::VF32ToF64:
			for (int i = 0; i < 2; i++)
				vset_lane(r, 64, i, eval_fconvert(Op::FExt, Type::I32, Type::I64, vlane(a, 32, i), 0));
			return r;
		case Op::VWidenLo: case Op::VWidenHi: {
			const int base = op == Op::VWidenLo ? 0 : n / 2;
			for (int k = 0; k < n / 2; k++) {
				const u64 x = vlane(a, w, base + k);
				vset_lane(r, 2 * w, k, (c ? u64(lane_sext(w, x)) : x) & lane_mask(2 * w));
			}
			return r;
		}
		default:
			return r;
	}
}

inline u64 eval_vmaskbits(Lanes l, const V128& a)
{
	const int w = lane_bits(l);
	u64 bits = 0;
	for (int i = 0; i < lane_count(l); i++)
		bits |= ((vlane(a, w, i) >> (w - 1)) & 1) << i;
	return bits;
}

inline u64 eval_vanytrue(const V128& a) { return (a.lo | a.hi) != 0; }

inline bool is_vbinary(Op op)
{
	return (op >= Op::VAdd && op <= Op::VAndNot) || op == Op::VCmpEq || op == Op::VCmpGt
		|| (op >= Op::VFAdd && op <= Op::VFCmpUno) || (op >= Op::VZipLo && op <= Op::VNarrow);
}
inline bool is_vshift_imm(Op op)  { return op >= Op::VShlI && op <= Op::VSarI; }
inline bool is_vshift(Op op)      { return op >= Op::VShl && op <= Op::VSar; }
inline bool is_vunary(Op op)      { return (op >= Op::VI32ToF32 && op <= Op::VF32ToF64) || op == Op::VWidenLo || op == Op::VWidenHi; }
inline bool is_vbitwise(Op op)    { return op >= Op::VAnd && op <= Op::VAndNot; }

inline bool is_fbinary(Op op)  { return op >= Op::FAdd && op <= Op::FDiv; }
inline bool is_fcompare(Op op) { return op >= Op::FCmpEq && op <= Op::FCmpUno; }
inline bool is_fconvert(Op op) { return op == Op::FSqrt || (op >= Op::FExt && op <= Op::FToSI); }

inline bool is_binary(Op op)  { return op >= Op::Add && op <= Op::Ror; }
inline bool is_unary(Op op)   { return op == Op::Not || op == Op::Neg; }
inline bool is_cast(Op op)    { return op >= Op::Zext && op <= Op::Trunc; }
inline bool is_compare(Op op) { return op >= Op::CmpEq && op <= Op::CmpSle; }
inline bool is_overflow(Op op) { return op == Op::OvfAdd || op == Op::OvfSub; }
inline bool is_commutative(Op op)
{
	return op == Op::Add || op == Op::Mul || op == Op::And || op == Op::Or || op == Op::Xor
		|| op == Op::CmpEq || op == Op::CmpNe || op == Op::OvfAdd;
}

} // namespace drc
