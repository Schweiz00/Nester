#include "nester/pipe.h"

#include <windows.h>

#include <mutex>


namespace nester {

struct LinePipe::Impl {
  HANDLE h = nullptr, stop = nullptr, reading = nullptr, writing = nullptr;
  std::mutex w;
  std::string buf;
  size_t from = 0;  // buf'ın buraya kadarında satır sonu yok

  // 1 tamam, 0 kapandı ya da hata, -1 süre doldu
  int io(bool out, void* p, DWORD n, DWORD& k, DWORD ms) {
    OVERLAPPED o{};
    o.hEvent = out ? writing : reading;
    ResetEvent(o.hEvent);
    const BOOL now = out ? WriteFile(h, p, n, nullptr, &o) : ReadFile(h, p, n, nullptr, &o);
    if (!now && GetLastError() != ERROR_IO_PENDING) return 0;
    const HANDLE both[2] = {o.hEvent, stop};
    const DWORD r = WaitForMultipleObjects(2, both, FALSE, ms);
    if (r != WAIT_OBJECT_0) CancelIoEx(h, &o);
    const BOOL ok = GetOverlappedResult(h, &o, &k, TRUE) && k;  // vazgeçilen iş de tampona dokunmayı bitirmeli
    return ok ? 1 : r == WAIT_TIMEOUT ? -1 : 0;
  }
};

LinePipe::LinePipe(void* handle) : i_(std::make_unique<Impl>()) {
  i_->h = handle;
  i_->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr), i_->reading = CreateEventW(nullptr, TRUE, FALSE, nullptr), i_->writing = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
LinePipe::~LinePipe() {
  for (HANDLE h : {i_->h, i_->stop, i_->reading, i_->writing}) CloseHandle(h);
}
void LinePipe::close() { SetEvent(i_->stop); }

bool LinePipe::write(std::string s) {
  Impl& I = *i_;
  s += '\n';
  std::lock_guard l(I.w);
  for (size_t i = 0; i < s.size();) {
    DWORD k = 0;
    if (WaitForSingleObject(I.stop, 0) == WAIT_OBJECT_0 || I.io(true, s.data() + i, (DWORD)std::min<size_t>(s.size() - i, 1 << 16), k, 15000) != 1) return false;
    i += k;
  }
  return true;
}
bool LinePipe::read(std::string& line, int ms) {
  Impl& I = *i_;
  const ULONGLONG t0 = GetTickCount64();
  for (;;) {
    if (const size_t e = I.buf.find('\n', I.from); e != I.buf.npos) {
      line.assign(I.buf, 0, e);
      I.buf.erase(0, e + 1), I.from = 0;
      return true;
    }
    I.from = I.buf.size();
    if (I.buf.size() > 64u << 20 || WaitForSingleObject(I.stop, 0) == WAIT_OBJECT_0) return false;
    const ULONGLONG t = GetTickCount64() - t0;
    if (ms >= 0 && t >= (ULONGLONG)ms) return false;
    char b[1 << 14];
    DWORD k = 0;
    if (I.io(false, b, sizeof b, k, ms < 0 ? INFINITE : (DWORD)((ULONGLONG)ms - t)) != 1) return false;
    I.buf.append(b, k);
  }
}

std::wstring bridgeName(u32 pid) { return L"\\\\.\\pipe\\nester-asistan-" + std::to_wstring(pid); }
bool isOurs(u32 pid, const wchar_t* name) {
  const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!p) return false;
  wchar_t b[1024];
  DWORD n = 1024;
  const bool ok = QueryFullProcessImageNameW(p, 0, b, &n);
  CloseHandle(p);
  std::wstring dir = moduleDir();
  wchar_t full[1024];
  if (const DWORD k = GetLongPathNameW(dir.c_str(), full, 1024); k && k < 1024) dir = full;
  return ok && _wcsicmp(b, (dir + L"\\" + name).c_str()) == 0;
}

}  // namespace nester
