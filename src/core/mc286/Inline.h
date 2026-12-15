// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#if defined(_MSC_VER) && !defined(_DEBUG)
#define MC286_FORCE_INLINE __forceinline
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__OPTIMIZE__)
#define MC286_FORCE_INLINE inline __attribute__((always_inline))
#else
#define MC286_FORCE_INLINE inline
#endif
