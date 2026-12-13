// Describes a C function as an IR helper, keeping its real signature: the IR
// interpreter calls it through a generated thunk, the native backends will
// call it directly with the host ABI.
//
// Helpers take 0 to 6 integer arguments: one set of templates per count,
// written once by DRC_HELPER_ARITY below.
#pragma once

#include "ir.h"

#include <vector>

namespace drc {

template <typename T>
inline Type ir_type_of()
{
	DRC_STATIC_ASSERT(meta::is_integral<T>::value, "helpers take and return integers");
	return meta::is_same<T, bool>::value ? Type::I1 : sizeof(T) == 1 ? Type::I8 : sizeof(T) == 2 ? Type::I16
		: sizeof(T) == 4 ? Type::I32 : Type::I64;
}

// a helper's result: none (void), or an integer of an IR type
template <typename R> struct HelperResult {
	static bool has() { return true; }
	static Type type() { return ir_type_of<R>(); }
};
template <> struct HelperResult<void> {
	static bool has() { return false; }
	static Type type() { return Type::I32; }
};

// the lists each arity is spelled with
#define DRC_HELPER_TP0
#define DRC_HELPER_TP1 , typename A0
#define DRC_HELPER_TP2 , typename A0, typename A1
#define DRC_HELPER_TP3 , typename A0, typename A1, typename A2
#define DRC_HELPER_TP4 , typename A0, typename A1, typename A2, typename A3
#define DRC_HELPER_TP5 , typename A0, typename A1, typename A2, typename A3, typename A4
#define DRC_HELPER_TP6 , typename A0, typename A1, typename A2, typename A3, typename A4, typename A5

#define DRC_HELPER_VTP0
#define DRC_HELPER_VTP1 typename A0
#define DRC_HELPER_VTP2 typename A0, typename A1
#define DRC_HELPER_VTP3 typename A0, typename A1, typename A2
#define DRC_HELPER_VTP4 typename A0, typename A1, typename A2, typename A3
#define DRC_HELPER_VTP5 typename A0, typename A1, typename A2, typename A3, typename A4
#define DRC_HELPER_VTP6 typename A0, typename A1, typename A2, typename A3, typename A4, typename A5

#define DRC_HELPER_TA0
#define DRC_HELPER_TA1 , A0
#define DRC_HELPER_TA2 , A0, A1
#define DRC_HELPER_TA3 , A0, A1, A2
#define DRC_HELPER_TA4 , A0, A1, A2, A3
#define DRC_HELPER_TA5 , A0, A1, A2, A3, A4
#define DRC_HELPER_TA6 , A0, A1, A2, A3, A4, A5

#define DRC_HELPER_SIG0
#define DRC_HELPER_SIG1 A0
#define DRC_HELPER_SIG2 A0, A1
#define DRC_HELPER_SIG3 A0, A1, A2
#define DRC_HELPER_SIG4 A0, A1, A2, A3
#define DRC_HELPER_SIG5 A0, A1, A2, A3, A4
#define DRC_HELPER_SIG6 A0, A1, A2, A3, A4, A5

#define DRC_HELPER_ARGS0
#define DRC_HELPER_ARGS1 static_cast<A0>(args[0])
#define DRC_HELPER_ARGS2 DRC_HELPER_ARGS1, static_cast<A1>(args[1])
#define DRC_HELPER_ARGS3 DRC_HELPER_ARGS2, static_cast<A2>(args[2])
#define DRC_HELPER_ARGS4 DRC_HELPER_ARGS3, static_cast<A3>(args[3])
#define DRC_HELPER_ARGS5 DRC_HELPER_ARGS4, static_cast<A4>(args[4])
#define DRC_HELPER_ARGS6 DRC_HELPER_ARGS5, static_cast<A5>(args[5])

#define DRC_HELPER_TYPES0
#define DRC_HELPER_TYPES1 t.push_back(ir_type_of<A0>());
#define DRC_HELPER_TYPES2 DRC_HELPER_TYPES1 t.push_back(ir_type_of<A1>());
#define DRC_HELPER_TYPES3 DRC_HELPER_TYPES2 t.push_back(ir_type_of<A2>());
#define DRC_HELPER_TYPES4 DRC_HELPER_TYPES3 t.push_back(ir_type_of<A3>());
#define DRC_HELPER_TYPES5 DRC_HELPER_TYPES4 t.push_back(ir_type_of<A4>());
#define DRC_HELPER_TYPES6 DRC_HELPER_TYPES5 t.push_back(ir_type_of<A5>());

// HelperThunkN: calls the function from the u64 arguments of the IR
// interpreter; make_helper: the Helper of a function; helper_param_types:
// its parameters' IR types
#define DRC_HELPER_ARITY(N) \
	template <typename R DRC_HELPER_TP##N> \
	struct HelperThunk##N { \
		static u64 call(void* fn, const u64* args) \
		{ \
			(void)args; \
			R (*f)(DRC_HELPER_SIG##N) = ptr_fn<R (*)(DRC_HELPER_SIG##N)>(fn); \
			return u64(f(DRC_HELPER_ARGS##N)) & type_mask(ir_type_of<R>()); \
		} \
	}; \
	template <DRC_HELPER_VTP##N> \
	struct HelperThunk##N<void DRC_HELPER_TA##N> { \
		static u64 call(void* fn, const u64* args) \
		{ \
			(void)args; \
			void (*f)(DRC_HELPER_SIG##N) = ptr_fn<void (*)(DRC_HELPER_SIG##N)>(fn); \
			f(DRC_HELPER_ARGS##N); \
			return 0; \
		} \
	}; \
	template <typename R DRC_HELPER_TP##N> \
	Helper make_helper(R (*fn)(DRC_HELPER_SIG##N), const char* name) \
	{ \
		Helper h; \
		h.fn = fn_ptr(fn); \
		h.thunk = &HelperThunk##N<R DRC_HELPER_TA##N>::call; \
		h.nargs = u8(N); \
		h.has_result = HelperResult<R>::has(); \
		h.result = HelperResult<R>::type(); \
		h.name = name; \
		return h; \
	} \
	template <typename R DRC_HELPER_TP##N> \
	void helper_param_types(R (*)(DRC_HELPER_SIG##N), std::vector<Type>& t) \
	{ \
		(void)t; \
		DRC_HELPER_TYPES##N \
	}

// the zero-argument thunk is a full specialization: written apart
template <typename R>
struct HelperThunk0 {
	static u64 call(void* fn, const u64*)
	{
		R (*f)() = ptr_fn<R (*)()>(fn);
		return u64(f()) & type_mask(ir_type_of<R>());
	}
};
template <>
struct HelperThunk0<void> {
	static u64 call(void* fn, const u64*)
	{
		void (*f)() = ptr_fn<void (*)()>(fn);
		f();
		return 0;
	}
};
template <typename R>
Helper make_helper(R (*fn)(), const char* name)
{
	Helper h;
	h.fn = fn_ptr(fn);
	h.thunk = &HelperThunk0<R>::call;
	h.nargs = 0;
	h.has_result = HelperResult<R>::has();
	h.result = HelperResult<R>::type();
	h.name = name;
	return h;
}
template <typename R>
void helper_param_types(R (*)(), std::vector<Type>&)
{
}

DRC_HELPER_ARITY(1)
DRC_HELPER_ARITY(2)
DRC_HELPER_ARITY(3)
DRC_HELPER_ARITY(4)
DRC_HELPER_ARITY(5)
DRC_HELPER_ARITY(6)

#undef DRC_HELPER_ARITY

} // namespace drc
