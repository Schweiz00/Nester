// x64dbg'nin ayrı DLL olarak beklediği küçük kitaplıkların yerine geçenler: assembler ve ad çözücü Neşter'inkidir.
// x64dbg'nin DLL'inin içine derlenir.
#define XEDPARSE_BUILD
#include "nester/asm.h"
#include "nester/pe.h"

#include <windows.h>

#include "DeviceNameResolver/DeviceNameResolver.h"
#include "LLVMDemangle/LLVMDemangle.h"
#include "XEDParse/XEDParse.h"

using namespace nester;

XEDPARSE_STATUS XEDParseAssemble(XEDPARSE* p) {
  x86::AsmOptions o;
  o.symbol = [&](const std::string& s, bool, u64& v) {
    ULONGLONG x = 0;
    if (!p->cbUnknown || !p->cbUnknown(s.c_str(), &x)) return false;
    v = x;
    return true;
  };
  std::vector<u8> out;
  std::string err;
  if (!x86::assemble(p->instr, p->cip, p->x64, out, err, o) || out.empty() || out.size() > XEDPARSE_MAXASMSIZE) {
    strncpy_s(p->error, err.empty() ? "komut cevrilemedi" : err.c_str(), _TRUNCATE);
    return XEDPARSE_ERROR;
  }
  std::memcpy(p->dest, out.data(), out.size());
  p->dest_size = (unsigned)out.size();
  return XEDPARSE_OK;
}

char* LLVMDemangle(const char* s) {
  std::string params;
  const std::string r = s ? demangleItanium(s, &params) : std::string();
  return r.empty() ? nullptr : _strdup((r + params).c_str());
}
void LLVMDemangleFree(char* s) { free(s); }

// "\Device\HarddiskVolume3\Windows" -> "C:\Windows"
bool DevicePathToPathW(const wchar_t* dev, wchar_t* path, size_t n) {
  wchar_t drives[512];
  if (!dev || !GetLogicalDriveStringsW(511, drives)) return false;
  for (const wchar_t* d = drives; *d; d += wcslen(d) + 1) {
    const wchar_t name[] = {d[0], L':', 0};
    wchar_t to[1024];
    if (!QueryDosDeviceW(name, to, 1024)) continue;
    const size_t k = wcslen(to);
    if (_wcsnicmp(dev, to, k) || (dev[k] != L'\\' && dev[k])) continue;
    return _snwprintf_s(path, n, _TRUNCATE, L"%s%s", name, dev + k) >= 0;
  }
  return false;
}
bool PathFromFileHandleW(HANDLE f, wchar_t* path, size_t n) {
  wchar_t b[32768];
  const DWORD k = GetFinalPathNameByHandleW(f, b, 32768, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (!k || k >= 32768) return false;
  const bool unc = !wcsncmp(b, L"\\\\?\\UNC\\", 8);
  return _snwprintf_s(path, n, _TRUNCATE, L"%s%s", unc ? L"\\" : L"", unc ? b + 7 : !wcsncmp(b, L"\\\\?\\", 4) ? b + 4 : b) >= 0;
}

// Veritabanı düz JSON olarak yazılır; sıkıştırma yoktur
extern "C" int LZ4_compress_fileW(const wchar_t*, const wchar_t*) { return 0; }
extern "C" int LZ4_decompress_fileW(const wchar_t*, const wchar_t*) { return 4; }  // LZ4_INVALID_ARCHIVE: zaten düz metin
