#include "nester/common.h"

#include <process.h>
#include <windows.h>

#include <atomic>
#include <cmath>
#include <thread>

namespace nester {

std::string toUtf8(std::wstring_view s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string r(n, 0);
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
  return r;
}

std::wstring toWide(std::string_view s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring r(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n);
  return r;
}

size_t utf8Length(std::string_view s, size_t i) {
  const unsigned char c = (unsigned char)s[i];
  if (c < 0x80) return 1;
  const size_t n = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
  if (!n || i + n > s.size()) return 0;
  for (size_t k = 1; k < n; k++)
    if (((unsigned char)s[i + k] & 0xC0) != 0x80) return 0;
  const unsigned char d = (unsigned char)s[i + 1];
  if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return 0;
  return n;
}

std::string cleanUtf8(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const size_t n = utf8Length(s, i);
    if (n) r.append(s, i, n), i += n;
    else r += "\xEF\xBF\xBD", i++;
  }
  return r;
}

std::string jsonEscape(std::string_view s) {
  std::string r;
  r.reserve(s.size() + 8);
  for (size_t i = 0; i < s.size(); i++) {
    const unsigned char c = (unsigned char)s[i];
    switch (c) {
      case '"': r += "\\\""; break;
      case '\\': r += "\\\\"; break;
      case '\n': r += "\\n"; break;
      case '\r': r += "\\r"; break;
      case '\t': r += "\\t"; break;
      default:
        if (c < 0x20 || c == 0x7f) r += std::format("\\u{:04x}", c);
        else if (const size_t n = utf8Length(s, i); n) r.append(s, i, n), i += n - 1;
        else r += "\\ufffd";
    }
  }
  return r;
}

std::string cEscape(std::string_view s) {
  std::string r;
  r.reserve(s.size() + 8);
  bool hex = false;  // önceki karakter \x.. ise ardından gelen hex rakamı ona yapışmasın
  for (unsigned char c : s) {
    bool wasHex = hex;
    hex = false;
    switch (c) {
      case '"': r += "\\\""; break;
      case '\\': r += "\\\\"; break;
      case '\n': r += "\\n"; break;
      case '\r': r += "\\r"; break;
      case '\t': r += "\\t"; break;
      default:
        if (c < 0x20 || c == 0x7f) {
          r += std::format("\\x{:02X}", c);
          hex = true;
        } else {
          if (wasHex && isxdigit(c)) r += "\"\"";
          r += (char)c;
        }
    }
  }
  return r;
}

bool readFile(const std::wstring& path, std::vector<u8>& out, std::string& err) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    err = std::format("Dosya açılamadı (Windows hata kodu {}): {}", GetLastError(), toUtf8(path));
    return false;
  }
  LARGE_INTEGER sz{};
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart > (2ll << 30)) {
    CloseHandle(h);
    err = "Dosya boyutu okunamadı veya 2 GB sınırını aşıyor";
    return false;
  }
  out.resize((size_t)sz.QuadPart);
  size_t pos = 0;
  while (pos < out.size()) {
    DWORD want = (DWORD)std::min<size_t>(out.size() - pos, 1u << 26), got = 0;
    if (!ReadFile(h, out.data() + pos, want, &got, nullptr) || !got) break;
    pos += got;
  }
  CloseHandle(h);
  if (pos != out.size()) {
    err = "Dosya tamamen okunamadı";
    return false;
  }
  return true;
}

bool writeFile(const std::wstring& path, std::string_view data) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  size_t pos = 0;
  while (pos < data.size()) {
    DWORD want = (DWORD)std::min<size_t>(data.size() - pos, 1u << 26), put = 0;
    if (!WriteFile(h, data.data() + pos, want, &put, nullptr) || !put) break;
    pos += put;
  }
  CloseHandle(h);
  return pos == data.size();
}

void makeFolder(const std::wstring& path) {
  if (path.size() < 4 || CreateDirectoryW(path.c_str(), nullptr) || GetLastError() != ERROR_PATH_NOT_FOUND) return;
  const size_t k = path.find_last_of(L"\\/");
  if (k == path.npos || k < 3) return;
  makeFolder(path.substr(0, k));
  CreateDirectoryW(path.c_str(), nullptr);
}
void removeFile(const std::wstring& path) { DeleteFileW(path.c_str()); }

std::wstring moduleDir() {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)&moduleDir, &self);
  std::wstring p(1024, 0);
  DWORD n = GetModuleFileNameW(self, p.data(), (DWORD)p.size());
  p.resize(n);
  size_t k = p.find_last_of(L"\\/");
  return k == std::wstring::npos ? L"." : p.substr(0, k);
}

bool timing() {
  static const bool on = _wgetenv(L"NESTER_SURE") != nullptr;
  return on;
}
void timeReport(const char* what, const std::vector<float>& ms, const std::function<std::string(size_t)>& name) {
  std::vector<size_t> o(ms.size());
  double sum = 0;
  for (size_t i = 0; i < o.size(); i++) o[i] = i, sum += ms[i];
  const size_t k = std::min<size_t>(8, o.size());
  std::partial_sort(o.begin(), o.begin() + (ptrdiff_t)k, o.end(), [&](size_t a, size_t b) { return ms[a] > ms[b]; });
  fprintf(stderr, "          %s: %zu parça, işlemci %.1f sn; en uzunlar:", what, ms.size(), sum / 1000);
  for (size_t i = 0; i < k; i++) fprintf(stderr, " %s %.0f ms%s", name(o[i]).c_str(), ms[o[i]], i + 1 < k ? "," : "\n");
}

void parallelFor(size_t n, const std::function<void(size_t)>& fn) {
  unsigned hw = std::max(1u, std::thread::hardware_concurrency());
  unsigned t = (unsigned)std::min<size_t>(hw, n);
  if (t <= 1) {
    for (size_t i = 0; i < n; i++) fn(i);
    return;
  }
  // Derin özyineleme için geniş yığınlı iş parçacıkları
  struct Job {
    std::atomic<size_t> next{0};
    size_t n;
    const std::function<void(size_t)>* fn;
  } job;
  job.n = n, job.fn = &fn;
  auto body = [](void* q) -> unsigned {
    Job& j = *(Job*)q;
    for (;;) {
      const size_t i = j.next.fetch_add(1, std::memory_order_relaxed);
      if (i >= j.n) return 0;
      (*j.fn)(i);
    }
  };
  std::vector<HANDLE> pool;
  for (unsigned k = 0; k < t; k++)
    if (const uintptr_t h = _beginthreadex(nullptr, 64u << 20, body, &job, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) pool.push_back((HANDLE)h);
  if (pool.empty()) body(&job);
  for (HANDLE h : pool) WaitForSingleObject(h, INFINITE), CloseHandle(h);
}

double entropyOf(std::span<const u8> d) {
  if (d.empty()) return 0;
  std::array<size_t, 256> h{};
  for (u8 b : d) h[b]++;
  double e = 0;
  for (size_t c : h)
    if (c) {
      double p = (double)c / (double)d.size();
      e -= p * std::log2(p);
    }
  return e;
}

}  // namespace nester
