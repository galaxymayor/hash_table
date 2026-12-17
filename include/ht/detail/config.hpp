#pragma once
// Compiler and build configuration macros. Internal header.

#if defined(_MSC_VER) && !defined(__clang__)
#define HT_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define HT_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

// SSE2 is part of the x86-64 baseline; MSVC does not define __SSE2__, so test the architecture too.
#if defined(__SSE2__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#define HT_HAS_SSE2 1
#else
#define HT_HAS_SSE2 0
#endif

#if defined(__GNUC__) || defined(__clang__)
#define HT_LIKELY(x) (__builtin_expect(static_cast<bool>(x), 1))
#define HT_UNLIKELY(x) (__builtin_expect(static_cast<bool>(x), 0))
#define HT_PREFETCH(address) __builtin_prefetch(address)
#else
#define HT_LIKELY(x) (static_cast<bool>(x))
#define HT_UNLIKELY(x) (static_cast<bool>(x))
#define HT_PREFETCH(address) ((void)(address))
#endif

// HT_ASSERT checks internal invariants when HT_DEBUG is defined (the tests define it in Debug builds).
#ifdef HT_DEBUG
#include <cassert>
#define HT_ASSERT(condition) assert(condition)
#else
#define HT_ASSERT(condition) ((void)0)
#endif
