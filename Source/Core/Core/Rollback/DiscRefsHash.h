// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "Common/CommonTypes.h"

namespace Rollback::DiscRefs::Hash
{
constexpr size_t kWindow = 32;
constexpr u64 kPrime = 0x100000001B3ull;

constexpr u64 PowWindow()
{
  u64 value = 1;
  for (size_t i = 0; i + 1 < kWindow; ++i)
    value *= kPrime;
  return value;
}
constexpr u64 kPrimePow = PowWindow();

inline u64 Mix(u64 h)
{
  h ^= h >> 31;
  h *= 0x7FB5D329728EA185ull;
  h ^= h >> 27;
  h *= 0x81DADEF4BC2DD44Dull;
  h ^= h >> 33;
  return h;
}

inline u64 HashWindow(const u8* data)
{
  u64 h = 0;
  for (size_t i = 0; i < kWindow; ++i)
    h = h * kPrime + data[i];
  return h;
}

inline u64 Roll(u64 h, u8 out, u8 in)
{
  return (h - out * kPrimePow) * kPrime + in;
}

// Four scalar rolls modulo 2^64. Group the outgoing and incoming bytes as
// four-byte polynomials so only one multiplication depends on the preceding window.
inline u64 Roll4(u64 h, const u8* out, const u8* in)
{
  constexpr u64 p2 = kPrime * kPrime;
  constexpr u64 p3 = p2 * kPrime;
  constexpr u64 p4 = p3 * kPrime;
  constexpr u64 p32 = kPrimePow * kPrime;
  const auto group = [](const u8* b) { return b[0] * p3 + b[1] * p2 + b[2] * kPrime + b[3]; };
  return h * p4 - group(out) * p32 + group(in);
}
}  // namespace Rollback::DiscRefs::Hash
