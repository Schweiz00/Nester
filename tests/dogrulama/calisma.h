// Çözücünün ürettiği C'nin doğrulama sırasında derlenebilmesi için gereken küçük çalışma ortamı.
#pragma once
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS
#include <windows.h>
#include <immintrin.h>
#include <intrin.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern char* IMG;  // özgün DLL'in ikinci kopyası: genel veriler oradan okunur

typedef struct { uint8_t b[10]; } onbayt;
static __forceinline float asFloat(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static __forceinline double asDouble(uint64_t v) { double f; memcpy(&f, &v, 8); return f; }
static __forceinline uint32_t asInt32(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static __forceinline uint64_t asInt64(double f) { uint64_t v; memcpy(&v, &f, 8); return v; }
static __forceinline __m128i __part(__m256i v, int off) { __m128i r[3]; _mm256_storeu_si256((__m256i*)r, v); return _mm_loadu_si128((__m128i*)((char*)r + off)); }
static __forceinline int __parity(uint8_t v) { return !(__popcnt(v) & 1); }
static __forceinline int __add_overflow8(int8_t a, int8_t b) { return (int8_t)(a + b) != a + b; }
static __forceinline int __sub_overflow8(int8_t a, int8_t b) { return (int8_t)(a - b) != a - b; }
static __forceinline int __add_overflow16(int16_t a, int16_t b) { return (int16_t)(a + b) != a + b; }
static __forceinline int __sub_overflow16(int16_t a, int16_t b) { return (int16_t)(a - b) != a - b; }
static __forceinline int __add_overflow32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b) != (int64_t)a + b; }
static __forceinline int __sub_overflow32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b) != (int64_t)a - b; }
static __forceinline int __add_overflow64(int64_t a, int64_t b) { int64_t r = (int64_t)((uint64_t)a + (uint64_t)b); return ((a ^ r) & (b ^ r)) < 0; }
static __forceinline int __sub_overflow64(int64_t a, int64_t b) { int64_t r = (int64_t)((uint64_t)a - (uint64_t)b); return ((a ^ b) & (a ^ r)) < 0; }
static __forceinline size_t __scan_byte(const void* p, int c, size_t n) {  // repne scasb: taranan bayt sayısı
  const uint8_t* q = (const uint8_t*)p;
  size_t i = 0;
  while (i < n) if (q[i++] == (uint8_t)c) break;
  return i;
}
#ifndef _WIN64
static __forceinline __m128i _mm_cvtsi64_si128(int64_t v) { return _mm_loadl_epi64((const __m128i*)&v); }
static __forceinline int64_t _mm_cvtsi128_si64(__m128i v) { int64_t r; _mm_storel_epi64((__m128i*)&r, v); return r; }
static __forceinline uint64_t __shiftleft128(uint64_t a, uint64_t b, uint8_t n) { n &= 63; return n ? b << n | a >> (64 - n) : b; }
static __forceinline uint64_t __shiftright128(uint64_t a, uint64_t b, uint8_t n) { n &= 63; return n ? b << (64 - n) | a >> n : a; }
#endif
#pragma warning(disable : 4005 4022 4024 4028 4029 4047 4133 4142 4244 4267 4305 4306 4307 4309 4311 4312 4313 4477 4552 4553 4554 4700 4701 4703 4715 4716 4756 4723 4724 4789 4013 4018 4146 4245 4293 4996 4101 4102 4189)
