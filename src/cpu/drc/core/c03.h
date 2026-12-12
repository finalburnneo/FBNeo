// What the framework needs beyond C++03, spelled in C++03: compile-time
// checks, a few type traits, attributes, thread-local storage. Everything
// under src/cpu/drc builds with a C++03 compiler (and any later one).
#pragma once

#include <stddef.h>
#include <stdint.h>

// snprintf came with Visual C++ 2015; before, _snprintf (which leaves a string
// cut at the size unterminated: every buffer here is large enough)
#if defined(_MSC_VER) && _MSC_VER < 1900
#include <stdio.h>
#define snprintf _snprintf
#endif

#define DRC_CONCAT_(a, b) a##b
#define DRC_CONCAT(a, b) DRC_CONCAT_(a, b)

#if defined(__GNUC__)
#define DRC_UNUSED __attribute__((unused))
#else
#define DRC_UNUSED
#endif

// static_assert(cond, msg): an array of negative size when cond is false (the
// message is for the reader; the compiler names the line)
#define DRC_STATIC_ASSERT(cond, msg) \
	typedef char DRC_CONCAT(drc_static_assert_, __LINE__)[(cond) ? 1 : -1] DRC_UNUSED

// a result that must not be dropped: `R[n] + 1;` alone warns (GCC, Clang)
#if defined(__GNUC__)
#define DRC_NODISCARD __attribute__((warn_unused_result))
#else
#define DRC_NODISCARD
#endif

// thread-local storage of a plain type (a pointer): C++03 has no dynamic
// initialization of thread locals, so objects are reached through one
#if defined(_MSC_VER)
#define DRC_THREAD_LOCAL __declspec(thread)
#else
#define DRC_THREAD_LOCAL __thread
#endif

namespace drc {

// a function pointer as a data pointer and back (through an integer: a direct
// cast between them is not C++03)
template <typename F> inline void* fn_ptr(F f) { return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(f)); }
template <typename F> inline F ptr_fn(const void* p) { return reinterpret_cast<F>(reinterpret_cast<uintptr_t>(p)); }

namespace meta {

template <bool B, typename T = void> struct enable_if {};
template <typename T> struct enable_if<true, T> { typedef T type; };

template <typename A, typename B> struct is_same { enum { value = 0 }; };
template <typename A> struct is_same<A, A> { enum { value = 1 }; };

template <typename T> struct is_void { enum { value = 0 }; };
template <> struct is_void<void> { enum { value = 1 }; };

template <typename T> struct is_integral { enum { value = 0 }; };
template <> struct is_integral<bool> { enum { value = 1 }; };
template <> struct is_integral<char> { enum { value = 1 }; };
template <> struct is_integral<signed char> { enum { value = 1 }; };
template <> struct is_integral<unsigned char> { enum { value = 1 }; };
template <> struct is_integral<short> { enum { value = 1 }; };
template <> struct is_integral<unsigned short> { enum { value = 1 }; };
template <> struct is_integral<int> { enum { value = 1 }; };
template <> struct is_integral<unsigned int> { enum { value = 1 }; };
template <> struct is_integral<long> { enum { value = 1 }; };
template <> struct is_integral<unsigned long> { enum { value = 1 }; };
template <> struct is_integral<long long> { enum { value = 1 }; };
template <> struct is_integral<unsigned long long> { enum { value = 1 }; };

// a compile-time if: a value of one of two types
template <bool B, typename T, typename F> struct conditional { typedef T type; };
template <typename T, typename F> struct conditional<false, T, F> { typedef F type; };

} // namespace meta
} // namespace drc
