// The DSL for writing CPU frontends.
//
// It is staged in two levels. Everything known while translating (opcode
// fields, the instruction's address, constants) is plain C++. Everything only
// known when the guest runs (registers, memory, flags) is a typed IR value:
// V8, V16, V32, V64 and Bool. Their operators don't compute, they emit IR,
// already folded by the Builder:
//
//     R[n] += R[m];               // getreg, getreg, add, setreg
//     T = R[n] == 0;              // cmp.eq, then the T bit of SR is updated
//     u32 target = pc + d * 2;    // plain C++: a constant in the IR
//
// Unsigned is the default (< <= > >= >> on values); signed operations are
// spelled out: slt, sle, sgt, sge, sar, sext32...
//
// C++03: what the operators accept is chosen by enable_if on their result
// type; what depends on an operand being a DSL value or a C++ integer, by a
// partial specialization on traits<X>::dsl.
#pragma once

#include <cassert>
#include <cstdio>

#include "../core/builder.h"
#include "../core/helper.h"

#include <deque>
#include <string>

namespace drc {
namespace dsl {

class Frontend;

// ---------------------------------------------------------------------------
// Values

template <Type::E T>
class Val {
public:
	static const Type::E type = T;

	Val() : b_(NULL), v_(kNoValue) {}
	Val(Builder* b, Value v) : b_(b), v_(v) {}

	Builder* builder() const { return b_; }
	Value value() const { return v_; }

private:
	Builder* b_;
	Value v_;
};

typedef Val<Type::I1> Bool;
typedef Val<Type::I8> V8;
typedef Val<Type::I16> V16;
typedef Val<Type::I32> V32;
typedef Val<Type::I64> V64;

// ---------------------------------------------------------------------------
// Guest state: a register, a file of registers, a bit of a register

template <Type::E T>
class Reg {
public:
	static const Type::E type = T;

	Reg(Builder** builder, u32 slot) : b_(builder), slot_(slot) {}
	// a copy names the same register (assigning one emits IR: see below)
	Reg(const Reg& other) : b_(other.b_), slot_(other.slot_) {}

	DRC_NODISCARD Val<T> read() const { return Val<T>(*b_, (*b_)->get_reg(slot_)); }
	operator Val<T>() const { return read(); }
	Builder* builder() const { return *b_; }
	u32 slot() const { return slot_; }

	const Reg& operator=(const Val<T>& v) const
	{
		(*b_)->set_reg(slot_, v.value());
		return *this;
	}
	const Reg& operator=(const Reg& other) const { return *this = other.read(); }
	const Reg& operator=(u64 k) const { return *this = Val<T>(*b_, (*b_)->constant(T, k)); }

	template <typename X> const Reg& operator+=(const X& x) const;
	template <typename X> const Reg& operator-=(const X& x) const;
	template <typename X> const Reg& operator&=(const X& x) const;
	template <typename X> const Reg& operator|=(const X& x) const;
	template <typename X> const Reg& operator^=(const X& x) const;
	template <typename X> const Reg& operator<<=(const X& x) const;
	template <typename X> const Reg& operator>>=(const X& x) const;

private:
	Builder** b_;		// the frontend's current builder
	u32 slot_;
};

template <Type::E T, int N>
class RegFile {
public:
	RegFile(Builder** builder, u32 first_slot) : b_(builder), first_(first_slot) {}
	Reg<T> operator[](int i) const
	{
		assert(i >= 0 && i < N);		// a field decoded wrong
		return Reg<T>(b_, first_ + u32(i));
	}

private:
	Builder** b_;
	u32 first_;
};

// A bit of a 32-bit register, read and written as a Bool.
class Flag {
public:
	Flag(const Reg<Type::I32>& reg, int bit) : reg_(reg), bit_(bit) {}
	Flag(const Flag& other) : reg_(other.reg_), bit_(other.bit_) {}

	DRC_NODISCARD Bool read() const;
	operator Bool() const { return read(); }
	Builder* builder() const { return reg_.builder(); }

	const Flag& operator=(const Bool& v) const;
	const Flag& operator=(bool k) const;
	const Flag& operator=(const Flag& other) const { return *this = other.read(); }

private:
	Reg<Type::I32> reg_;
	int bit_;
};

// ---------------------------------------------------------------------------
// Operands: any DSL value, register or flag, mixed with C++ integers

// dsl: a DSL operand, of IR type `type` (I1 for the others, never looked at)
template <typename X> struct traits { enum { dsl = 0 }; static const Type::E type = Type::I1; };
template <Type::E T> struct traits<Val<T> > { enum { dsl = 1 }; static const Type::E type = T; };
template <Type::E T> struct traits<Reg<T> > { enum { dsl = 1 }; static const Type::E type = T; };
template <> struct traits<Flag> { enum { dsl = 1 }; static const Type::E type = Type::I1; };

// operands of a binary operation: a DSL one, the other DSL or an integer
template <typename A, typename B>
struct operands {
	enum { value = (traits<A>::dsl || traits<B>::dsl)
		&& (traits<A>::dsl || meta::is_integral<A>::value) && (traits<B>::dsl || meta::is_integral<B>::value) };
};

// the operation's type: the DSL operand's
template <typename A, typename B>
struct operand_type {
	static const Type::E value = traits<A>::dsl ? traits<A>::type : traits<B>::type;
};

// a DSL operand's value; an integer's: none (only where the other is DSL)
inline Bool value_of(const Bool& v) { return v; }
template <Type::E T> Val<T> value_of(const Val<T>& v) { return v; }
template <Type::E T> Val<T> value_of(const Reg<T>& r) { return r.read(); }
inline Bool value_of(const Flag& f) { return f.read(); }

template <typename X, bool D = traits<X>::dsl> struct access;
template <typename X> struct access<X, true> {
	static Builder* builder(const X& x) { return x.builder(); }
};
template <typename X> struct access<X, false> {
	static Builder* builder(const X&) { return NULL; }
};

template <typename A, typename B>
Builder* builder_of(const A& a, const B& b)
{
	return traits<A>::dsl ? access<A>::builder(a) : access<B>::builder(b);
}

// an operand as a value of type T: a DSL one as it is (of that type), an
// integer as a constant
template <Type::E T, typename X, bool D = traits<X>::dsl> struct as_val_of;
template <Type::E T, typename X> struct as_val_of<T, X, true> {
	static Val<T> get(Builder*, const X& x)
	{
		DRC_STATIC_ASSERT(traits<X>::type == T, "operands of different widths: use zext/sext/trunc");
		return value_of(x);
	}
};
template <Type::E T, typename X> struct as_val_of<T, X, false> {
	static Val<T> get(Builder* b, const X& x) { return Val<T>(b, b->constant(T, u64(x))); }
};

template <Type::E T, typename X>
Val<T> as_val(Builder* b, const X& x)
{
	return as_val_of<T, X>::get(b, x);
}

template <Op::E OP, typename A, typename B>
Val<operand_type<A, B>::value> binary(const A& a, const B& b)
{
	const Type::E T = operand_type<A, B>::value;
	Builder* bl = builder_of(a, b);
	const Val<T> x = as_val<T>(bl, a), y = as_val<T>(bl, b);
	return Val<T>(bl, bl->binary(OP, x.value(), y.value()));
}

template <Op::E OP, typename A, typename B>
Bool compare(const A& a, const B& b)
{
	const Type::E T = operand_type<A, B>::value;
	Builder* bl = builder_of(a, b);
	const Val<T> x = as_val<T>(bl, a), y = as_val<T>(bl, b);
	return Bool(bl, bl->compare(OP, x.value(), y.value()));
}

// the result type of a binary operation on A and B, when they are operands
#define DRC_DSL_RESULT(A, B, R) typename meta::enable_if<operands<A, B>::value, R>::type
#define DRC_DSL_VAL(A, B) DRC_DSL_RESULT(A, B, Val<operand_type<A DRC_DSL_COMMA B>::value>)
#define DRC_DSL_COMMA ,

#define DRC_DSL_BINARY(sym, op) \
	template <typename A, typename B> \
	DRC_NODISCARD DRC_DSL_VAL(A, B) operator sym(const A& a, const B& b) { return binary<Op::op>(a, b); }
DRC_DSL_BINARY(+, Add)
DRC_DSL_BINARY(-, Sub)
DRC_DSL_BINARY(*, Mul)
DRC_DSL_BINARY(&, And)
DRC_DSL_BINARY(|, Or)
DRC_DSL_BINARY(^, Xor)
DRC_DSL_BINARY(<<, Shl)
DRC_DSL_BINARY(>>, Shr)
#undef DRC_DSL_BINARY

// x, y: the operands in the order the IR compare takes them
#define DRC_DSL_COMPARE(sym, op, x, y) \
	template <typename A, typename B> \
	DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) operator sym(const A& a, const B& b) { return compare<Op::op>(x, y); }
DRC_DSL_COMPARE(==, CmpEq, a, b)
DRC_DSL_COMPARE(!=, CmpNe, a, b)
DRC_DSL_COMPARE(<, CmpUlt, a, b)
DRC_DSL_COMPARE(<=, CmpUle, a, b)
DRC_DSL_COMPARE(>, CmpUlt, b, a)
DRC_DSL_COMPARE(>=, CmpUle, b, a)
#undef DRC_DSL_COMPARE

template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) slt(const A& a, const B& b) { return compare<Op::CmpSlt>(a, b); }
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) sle(const A& a, const B& b) { return compare<Op::CmpSle>(a, b); }
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) sgt(const A& a, const B& b) { return compare<Op::CmpSlt>(b, a); }
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) sge(const A& a, const B& b) { return compare<Op::CmpSle>(b, a); }

// signed overflow of a + b, a - b
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) add_overflows(const A& a, const B& b)
{
	const Type::E T = operand_type<A, B>::value;
	Builder* bl = builder_of(a, b);
	return Bool(bl, bl->overflow(Op::OvfAdd, as_val<T>(bl, a).value(), as_val<T>(bl, b).value()));
}
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_RESULT(A, B, Bool) sub_overflows(const A& a, const B& b)
{
	const Type::E T = operand_type<A, B>::value;
	Builder* bl = builder_of(a, b);
	return Bool(bl, bl->overflow(Op::OvfSub, as_val<T>(bl, a).value(), as_val<T>(bl, b).value()));
}

template <typename A, typename B>
DRC_NODISCARD DRC_DSL_VAL(A, B) sar(const A& a, const B& b) { return binary<Op::Sar>(a, b); }
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_VAL(A, B) rol(const A& a, const B& b) { return binary<Op::Rol>(a, b); }
template <typename A, typename B>
DRC_NODISCARD DRC_DSL_VAL(A, B) ror(const A& a, const B& b) { return binary<Op::Ror>(a, b); }

template <typename A>
DRC_NODISCARD typename meta::enable_if<traits<A>::dsl, Val<traits<A>::type> >::type operator~(const A& a)
{
	const Type::E T = traits<A>::type;
	const Val<T> x = as_val<T>(a.builder(), a);
	return Val<T>(x.builder(), x.builder()->unary(Op::Not, x.value()));
}

template <typename A>
DRC_NODISCARD typename meta::enable_if<traits<A>::dsl, Val<traits<A>::type> >::type operator-(const A& a)
{
	const Type::E T = traits<A>::type;
	const Val<T> x = as_val<T>(a.builder(), a);
	return Val<T>(x.builder(), x.builder()->unary(Op::Neg, x.value()));
}

template <typename A>
DRC_NODISCARD typename meta::enable_if<traits<A>::dsl && traits<A>::type == Type::I1, Bool>::type operator!(const A& a) { return ~a; }

// width changes
template <Type::E TO, Op::E OP, typename A>
Val<TO> resize(const A& a)
{
	const Type::E FROM = traits<A>::type;
	const Val<FROM> x = as_val<FROM>(a.builder(), a);
	return Val<TO>(x.builder(), x.builder()->cast(OP, TO, x.value()));
}

template <typename A> DRC_NODISCARD V32 zext32(const A& a) { return resize<Type::I32, Op::Zext>(a); }
template <typename A> DRC_NODISCARD V32 sext32(const A& a) { return resize<Type::I32, Op::Sext>(a); }
template <typename A> DRC_NODISCARD V64 zext64(const A& a) { return resize<Type::I64, Op::Zext>(a); }
template <typename A> DRC_NODISCARD V64 sext64(const A& a) { return resize<Type::I64, Op::Sext>(a); }
template <typename A> DRC_NODISCARD V8  trunc8(const A& a)  { return resize<Type::I8, Op::Trunc>(a); }
template <typename A> DRC_NODISCARD V16 trunc16(const A& a) { return resize<Type::I16, Op::Trunc>(a); }
template <typename A> DRC_NODISCARD V32 trunc32(const A& a) { return resize<Type::I32, Op::Trunc>(a); }

template <typename C, typename A, typename B>
DRC_NODISCARD Val<operand_type<A, B>::value> select(const C& cond, const A& a, const B& b)
{
	const Type::E T = operand_type<A, B>::value;
	Builder* bl = access<C>::builder(cond);
	const Bool c = as_val<Type::I1>(bl, cond);
	const Val<T> x = as_val<T>(bl, a), y = as_val<T>(bl, b);
	return Val<T>(bl, bl->select(c.value(), x.value(), y.value()));
}

// ---------------------------------------------------------------------------
// Floating point. A single (F32) or a double (F64) is its IEEE-754 bits in an
// I32 / I64 value (see ir.h); these types keep them apart from integers in
// the frontend. as_f32/as_f64 and bits() go between them at no cost.

struct F32 {
	typedef V32 Bits;
	V32 v;
	F32() {}
	explicit F32(const V32& b) : v(b) {}
};
struct F64 {
	typedef V64 Bits;
	V64 v;
	F64() {}
	explicit F64(const V64& b) : v(b) {}
};

inline F32 as_f32(const V32& b) { return F32(b); }
inline F64 as_f64(const V64& b) { return F64(b); }
inline V32 bits(const F32& f) { return f.v; }
inline V64 bits(const F64& f) { return f.v; }

template <typename F>
F f_binary(Op op, const F& a, const F& b)
{
	Builder* bl = a.v.builder();
	return F(typename F::Bits(bl, bl->fbinary(op, a.v.value(), b.v.value())));
}

DRC_NODISCARD inline F32 operator+(const F32& a, const F32& b) { return f_binary(Op::FAdd, a, b); }
DRC_NODISCARD inline F32 operator-(const F32& a, const F32& b) { return f_binary(Op::FSub, a, b); }
DRC_NODISCARD inline F32 operator*(const F32& a, const F32& b) { return f_binary(Op::FMul, a, b); }
DRC_NODISCARD inline F32 operator/(const F32& a, const F32& b) { return f_binary(Op::FDiv, a, b); }
DRC_NODISCARD inline F64 operator+(const F64& a, const F64& b) { return f_binary(Op::FAdd, a, b); }
DRC_NODISCARD inline F64 operator-(const F64& a, const F64& b) { return f_binary(Op::FSub, a, b); }
DRC_NODISCARD inline F64 operator*(const F64& a, const F64& b) { return f_binary(Op::FMul, a, b); }
DRC_NODISCARD inline F64 operator/(const F64& a, const F64& b) { return f_binary(Op::FDiv, a, b); }

// ordered compares (false when either is a NaN), and unordered
template <typename F>
Bool f_compare(Op op, const F& a, const F& b)
{
	Builder* bl = a.v.builder();
	return Bool(bl, bl->fcompare(op, a.v.value(), b.v.value()));
}
template <typename F> DRC_NODISCARD Bool feq(const F& a, const F& b) { return f_compare(Op::FCmpEq, a, b); }
template <typename F> DRC_NODISCARD Bool flt(const F& a, const F& b) { return f_compare(Op::FCmpLt, a, b); }
template <typename F> DRC_NODISCARD Bool fle(const F& a, const F& b) { return f_compare(Op::FCmpLe, a, b); }
template <typename F> DRC_NODISCARD Bool funord(const F& a, const F& b) { return f_compare(Op::FCmpUno, a, b); }

DRC_NODISCARD inline F32 fsqrt(const F32& a) { Builder* bl = a.v.builder(); return F32(V32(bl, bl->fconvert(Op::FSqrt, Type::I32, a.v.value()))); }
DRC_NODISCARD inline F64 fsqrt(const F64& a) { Builder* bl = a.v.builder(); return F64(V64(bl, bl->fconvert(Op::FSqrt, Type::I64, a.v.value()))); }
DRC_NODISCARD inline F64 fext(const F32& a) { Builder* bl = a.v.builder(); return F64(V64(bl, bl->fconvert(Op::FExt, Type::I64, a.v.value()))); }
DRC_NODISCARD inline F32 frnd(const F64& a) { Builder* bl = a.v.builder(); return F32(V32(bl, bl->fconvert(Op::FRnd, Type::I32, a.v.value()))); }

// a signed integer (V32, V64) as a float
template <typename I> DRC_NODISCARD F32 sitof32(const I& x) { Builder* bl = x.builder(); return F32(V32(bl, bl->fconvert(Op::SIToF, Type::I32, x.value()))); }
template <typename I> DRC_NODISCARD F64 sitof64(const I& x) { Builder* bl = x.builder(); return F64(V64(bl, bl->fconvert(Op::SIToF, Type::I64, x.value()))); }

// a float as a signed integer: truncated, or rounded to nearest even;
// NaN or out of range give the sign bit alone
template <typename F> DRC_NODISCARD V32 ftosi32(const F& f, bool truncate) { Builder* bl = f.v.builder(); return V32(bl, bl->fconvert(Op::FToSI, Type::I32, f.v.value(), truncate ? 1 : 0)); }
template <typename F> DRC_NODISCARD V64 ftosi64(const F& f, bool truncate) { Builder* bl = f.v.builder(); return V64(bl, bl->fconvert(Op::FToSI, Type::I64, f.v.value(), truncate ? 1 : 0)); }

// translation-time helpers
inline i32 sext8(int v) { return i32(i8(v)); }
inline i32 sext12(int v) { return i32(u32(v) << 20) >> 20; }

// ---------------------------------------------------------------------------
// Compound assignment

#define DRC_DSL_COMPOUND(sym, op) \
	template <Type::E T> template <typename X> \
	const Reg<T>& Reg<T>::operator sym##=(const X& x) const { return *this = binary<Op::op>(read(), x); }
DRC_DSL_COMPOUND(+, Add)
DRC_DSL_COMPOUND(-, Sub)
DRC_DSL_COMPOUND(&, And)
DRC_DSL_COMPOUND(|, Or)
DRC_DSL_COMPOUND(^, Xor)
DRC_DSL_COMPOUND(<<, Shl)
DRC_DSL_COMPOUND(>>, Shr)
#undef DRC_DSL_COMPOUND

inline Bool Flag::read() const
{
	return (reg_ & (u32(1) << bit_)) != 0;
}

inline const Flag& Flag::operator=(const Bool& v) const
{
	reg_ = (reg_ & ~(u32(1) << bit_)) | (zext32(v) << bit_);
	return *this;
}

inline const Flag& Flag::operator=(bool k) const
{
	if (k)
		reg_ |= u32(1) << bit_;
	else
		reg_ &= ~(u32(1) << bit_);
	return *this;
}

// ---------------------------------------------------------------------------
// Memory

// a value of type T as one of type W, truncated when T is wider (chosen at
// compile time: no constant condition)
template <Type::E W, Type::E T, bool Wider = (int(TypeBits<T>::value) > int(TypeBits<W>::value))>
struct truncate_to {
	static Value get(Builder* b, Value v) { return b->cast(Op::Trunc, W, v); }
};
template <Type::E W, Type::E T> struct truncate_to<W, T, false> {
	static Value get(Builder*, Value v) { return v; }
};

// the value a store of width W writes: a DSL one truncated to W (never
// narrower), an integer as a constant of W
template <Type::E W, typename X, bool D = traits<X>::dsl> struct store_data;
template <Type::E W, typename X> struct store_data<W, X, true> {
	static Value get(Builder* b, const X& v)
	{
		const Type::E T = traits<X>::type;
		DRC_STATIC_ASSERT(T == W || int(TypeBits<T>::value) > int(TypeBits<W>::value), "store of a narrower value: extend it first");
		return truncate_to<W, T>::get(b, as_val<T>(b, v).value());
	}
};
template <Type::E W, typename X> struct store_data<W, X, false> {
	static Value get(Builder* b, const X& v) { return b->constant(W, u64(v)); }
};

class Mem {
public:
	Mem(Builder** builder, u32 space) : b_(builder), space_(space) {}

	template <typename A> DRC_NODISCARD V8  read8(const A& addr) const  { return V8(*b_, (*b_)->load(space_, Type::I8, address(addr))); }
	template <typename A> DRC_NODISCARD V16 read16(const A& addr) const { return V16(*b_, (*b_)->load(space_, Type::I16, address(addr))); }
	template <typename A> DRC_NODISCARD V32 read32(const A& addr) const { return V32(*b_, (*b_)->load(space_, Type::I32, address(addr))); }
	template <typename A> DRC_NODISCARD V64 read64(const A& addr) const { return V64(*b_, (*b_)->load(space_, Type::I64, address(addr))); }

	// the value is truncated to the access width
	template <typename A, typename X> void write8(const A& addr, const X& v) const  { store<Type::I8>(addr, v); }
	template <typename A, typename X> void write16(const A& addr, const X& v) const { store<Type::I16>(addr, v); }
	template <typename A, typename X> void write32(const A& addr, const X& v) const { store<Type::I32>(addr, v); }
	template <typename A, typename X> void write64(const A& addr, const X& v) const { store<Type::I64>(addr, v); }

private:
	template <typename A>
	Value address(const A& a) const { return as_val<Type::I32>(*b_, a).value(); }

	template <Type::E W, typename A, typename X>
	void store(const A& addr, const X& v) const
	{
		const Value data = store_data<W, X>::get(*b_, v);
		const Value a = address(addr);
		(*b_)->store(space_, a, data);
	}

	Builder** b_;
	u32 space_;
};

// ---------------------------------------------------------------------------
// The base of every frontend: owns the Env and hands out registers, memory
// spaces and helpers bound to it.

// a helper call's argument of IR type t: a DSL value cast to it, an integer
// as a constant
template <typename X, bool D = traits<X>::dsl> struct arg_value_of;
template <typename X> struct arg_value_of<X, true> {
	static Value get(Builder* b, Type t, const X& x)
	{
		const Type::E T = traits<X>::type;
		const Value v = as_val<T>(b, x).value();
		if (T == t)
			return v;
		return b->cast(type_bits(T) < type_bits(t) ? Op::Zext : Op::Trunc, t, v);
	}
};
template <typename X> struct arg_value_of<X, false> {
	static Value get(Builder* b, Type t, const X& x) { return b->constant(t, u64(x)); }
};

// the argument lists of call() / call32(), 0 to 6 arguments
#define DRC_CALL_TP1 template <typename A0>
#define DRC_CALL_TP2 template <typename A0, typename A1>
#define DRC_CALL_TP3 template <typename A0, typename A1, typename A2>
#define DRC_CALL_TP4 template <typename A0, typename A1, typename A2, typename A3>
#define DRC_CALL_TP5 template <typename A0, typename A1, typename A2, typename A3, typename A4>
#define DRC_CALL_TP6 template <typename A0, typename A1, typename A2, typename A3, typename A4, typename A5>
#define DRC_CALL_PARAMS1 , const A0& a0
#define DRC_CALL_PARAMS2 DRC_CALL_PARAMS1, const A1& a1
#define DRC_CALL_PARAMS3 DRC_CALL_PARAMS2, const A2& a2
#define DRC_CALL_PARAMS4 DRC_CALL_PARAMS3, const A3& a3
#define DRC_CALL_PARAMS5 DRC_CALL_PARAMS4, const A4& a4
#define DRC_CALL_PARAMS6 DRC_CALL_PARAMS5, const A5& a5
#define DRC_CALL_NAMES1 , a0
#define DRC_CALL_NAMES2 DRC_CALL_NAMES1, a1
#define DRC_CALL_NAMES3 DRC_CALL_NAMES2, a2
#define DRC_CALL_NAMES4 DRC_CALL_NAMES3, a3
#define DRC_CALL_NAMES5 DRC_CALL_NAMES4, a4
#define DRC_CALL_NAMES6 DRC_CALL_NAMES5, a5
// the arguments in order, left to right as they are emitted
#define DRC_CALL_VALUES1 values[0] = arg_value_of<A0>::get(b, types[0], a0);
#define DRC_CALL_VALUES2 DRC_CALL_VALUES1 values[1] = arg_value_of<A1>::get(b, types[1], a1);
#define DRC_CALL_VALUES3 DRC_CALL_VALUES2 values[2] = arg_value_of<A2>::get(b, types[2], a2);
#define DRC_CALL_VALUES4 DRC_CALL_VALUES3 values[3] = arg_value_of<A3>::get(b, types[3], a3);
#define DRC_CALL_VALUES5 DRC_CALL_VALUES4 values[4] = arg_value_of<A4>::get(b, types[4], a4);
#define DRC_CALL_VALUES6 DRC_CALL_VALUES5 values[5] = arg_value_of<A5>::get(b, types[5], a5);

#define DRC_CALL_ARITY(N) \
	DRC_CALL_TP##N \
	Value call(u32 helper DRC_CALL_PARAMS##N) \
	{ \
		const std::vector<Type>& types = param_types_[helper]; \
		Value values[N]; \
		DRC_CALL_VALUES##N \
		return b->call(helper, values, u32(N)); \
	} \
	DRC_CALL_TP##N \
	DRC_NODISCARD V32 call32(u32 helper DRC_CALL_PARAMS##N) { return V32(b, call(helper DRC_CALL_NAMES##N)); }

class Frontend {
public:
	Env env;

	Frontend() : b(NULL) {}

protected:
	Builder* b;		// the builder of the block being translated

	template <Type::E T>
	Reg<T> reg(void* addr, const char* name, bool exposed = false)
	{
		return Reg<T>(&b, add_slot(addr, T, name, exposed));
	}

	template <Type::E T, int N>
	RegFile<T, N> reg_file(void* first, const char* prefix, bool exposed = false)
	{
		const u32 base = u32(env.slots.size());
		for (int i = 0; i < N; i++)
			add_slot(static_cast<char*>(first) + i * (TypeBits<T>::value / 8), T, name(prefix, i), exposed);
		return RegFile<T, N>(&b, base);
	}

	Mem space(const Space& s)
	{
		env.spaces.push_back(s);
		return Mem(&b, u32(env.spaces.size() - 1));
	}

	// fn: a pointer to a C function of integers, up to 6 of them
	template <typename F>
	u32 helper(F fn, const char* name)
	{
		env.helpers.push_back(make_helper(fn, name));
		std::vector<Type> types;
		helper_param_types(fn, types);
		param_types_.push_back(types);
		return u32(env.helpers.size() - 1);
	}

	// calls a helper; integers become constants of the parameter's type
	Value call(u32 helper) { return b->call(helper, NULL, 0); }
	DRC_NODISCARD V32 call32(u32 helper) { return V32(b, call(helper)); }
	DRC_CALL_ARITY(1)
	DRC_CALL_ARITY(2)
	DRC_CALL_ARITY(3)
	DRC_CALL_ARITY(4)
	DRC_CALL_ARITY(5)
	DRC_CALL_ARITY(6)

	template <Type::E T>
	DRC_NODISCARD Val<T> imm(u64 v) { return Val<T>(b, b->constant(T, v)); }

	void exit() { b->exit(); }
	void exit_if(const Bool& c) { b->exit_if(c.value()); }
	// exits where execution goes on at a guest pc known now: blocks may chain
	void exit_to(u32 next_pc) { b->exit(true, next_pc); }
	void exit_to_if(const Bool& c, u32 next_pc) { b->exit_if(c.value(), true, next_pc); }

private:
	u32 add_slot(void* addr, Type t, const char* slot_name, bool exposed)
	{
		env.slots.push_back(make_slot(addr, t, exposed, slot_name));
		return u32(env.slots.size() - 1);
	}

	const char* name(const char* prefix, int i)
	{
		char n[16];
		snprintf(n, sizeof(n), "%d", i);
		names_.push_back(std::string(prefix) + n);
		return names_.back().c_str();
	}

	std::deque<std::string> names_;
	std::vector<std::vector<Type> > param_types_;
};

#undef DRC_CALL_ARITY

} // namespace dsl
} // namespace drc
