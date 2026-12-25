// Neşter - ortak tipler ve yardımcılar
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(NESTER_BUILD)
#define NESTER_API __declspec(dllexport)
#else
#define NESTER_API __declspec(dllimport)
#endif

// DLL ile onu kullanan EXE aynı derleyici ve aynı CRT ile derleniyor; bu yüzden
// arayüzde STL tipleri taşımak güvenli.
#pragma warning(disable : 4251 4275)

namespace nester {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

NESTER_API std::string toUtf8(std::wstring_view s);
NESTER_API std::wstring toWide(std::string_view s);

// s[i]'de başlayan UTF-8 karakterinin boyu; geçersizse 0
NESTER_API size_t utf8Length(std::string_view s, size_t i);
// Geçersiz baytları U+FFFD yapar
NESTER_API std::string cleanUtf8(std::string_view s);

// JSON ve C string kaçışları. Girdi UTF-8; jsonEscape geçersiz baytları U+FFFD yapar.
NESTER_API std::string jsonEscape(std::string_view s);
NESTER_API std::string cEscape(std::string_view s);

NESTER_API bool readFile(const std::wstring& path, std::vector<u8>& out, std::string& err);
NESTER_API bool writeFile(const std::wstring& path, std::string_view data);
NESTER_API void makeFolder(const std::wstring& path);  // aradakilerle birlikte
NESTER_API void removeFile(const std::wstring& path);

// Bu DLL'in bulunduğu klasör (data\ dosyaları buna göre aranır).
NESTER_API std::wstring moduleDir();

// n işi çekirdek sayısı kadar iş parçacığına böler. fn(i) istisna atmamalı.
NESTER_API void parallelFor(size_t n, const std::function<void(size_t)>& fn);
// NESTER_SURE tanımlıysa: paralel işin toplamını ve en uzun süren parçalarını hata çıkışına yazar
NESTER_API bool timing();
NESTER_API void timeReport(const char* what, const std::vector<float>& ms, const std::function<std::string(size_t)>& name);

NESTER_API double entropyOf(std::span<const u8> d);

// İşaret genişletme / maskeleme
inline u64 maskOf(int bytes) { return bytes >= 8 ? ~0ull : ((1ull << (bytes * 8)) - 1); }
inline i64 signExt(u64 v, int bytes) {
  if (bytes >= 8) return (i64)v;
  int sh = 64 - bytes * 8;
  return (i64)(v << sh) >> sh;
}

}  // namespace nester
