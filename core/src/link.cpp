#include "link.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <map>

namespace nester {

HelperProcess::~HelperProcess() {
  finish();
  if (out_) CloseHandle(out_);
  if (process_) CloseHandle(process_);
}
bool HelperProcess::start(const std::wstring& exe, const std::wstring& dir, std::string& err, const wchar_t* role) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
  if (!CreatePipe(&inR, &inW, &sa, 1 << 20) || !CreatePipe(&outR, &outW, &sa, 1 << 20)) return err = "boru açılamadı", false;
  SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0), SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
  // Yalnız bu iki boru geçer. Bizi çağıranın boruları da geçseydi, incelenen programın açtığı bir süreç onları açık tutar, çağıran beklerdi
  HANDLE pass[2] = {inR, outW};
  SIZE_T room = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &room);
  std::vector<uint8_t> list(room);
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si, si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = inR, si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = outW;
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + exe + L"\" \"" + dir + L"\"" + (role ? std::wstring(L" ") + role : L"");
  const BOOL ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &room) &&
                  UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, nullptr, nullptr) &&
                  CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
  const DWORD e = GetLastError();
  DeleteProcThreadAttributeList(si.lpAttributeList);
  CloseHandle(inR), CloseHandle(outW);
  if (!ok) return CloseHandle(inW), CloseHandle(outR), err = "yardımcı program başlatılamadı (" + std::to_string(e) + ")", false;
  CloseHandle(pi.hThread);
  process_ = pi.hProcess, in_ = inW, out_ = outR;
  return true;
}
int HelperProcess::read(char* b, int n) {
  DWORD k = 0;
  return out_ && ReadFile(out_, b, (DWORD)n, &k, nullptr) ? (int)k : 0;
}
int HelperProcess::write(const char* b, int n) {
  DWORD k = 0;
  return in_ && WriteFile(in_, b, (DWORD)n, &k, nullptr) ? (int)k : 0;
}
void HelperProcess::finish() {
  if (in_) CloseHandle(in_), in_ = nullptr;
}
bool HelperProcess::ended(int ms) { return !process_ || WaitForSingleObject(process_, (DWORD)ms) == WAIT_OBJECT_0; }
void HelperProcess::kill() {
  if (process_) TerminateProcess(process_, 1);
}
uint32_t HelperProcess::crashed() {
  DWORD c = 0;
  return process_ && WaitForSingleObject(process_, 3000) == WAIT_OBJECT_0 && GetExitCodeProcess(process_, &c) && c >= 0xC0000000 ? c : 0;
}

void HelperProcess::allowForeground() {
  if (process_) AllowSetForegroundWindow(GetProcessId(process_));
}

std::vector<ProcessInfo> processList() {
  std::map<uint32_t, std::wstring> titles;
  EnumWindows([](HWND w, LPARAM p) -> BOOL {
    wchar_t t[200];
    DWORD pid = 0;
    if (IsWindowVisible(w) && !GetWindow(w, GW_OWNER) && GetWindowTextW(w, t, 200) && GetWindowThreadProcessId(w, &pid)) (*(std::map<uint32_t, std::wstring>*)p).try_emplace(pid, t);
    return TRUE;
  }, (LPARAM)&titles);
  SYSTEM_INFO si;
  GetNativeSystemInfo(&si);
  const bool wide = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64;
  std::vector<ProcessInfo> v;
  const HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W e{sizeof e};
  for (BOOL ok = Process32FirstW(h, &e); ok; ok = Process32NextW(h, &e)) {
    if (e.th32ProcessID <= 4) continue;
    BOOL narrow = FALSE;
    if (const HANDLE q = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID)) IsWow64Process(q, &narrow), CloseHandle(q);
    const auto t = titles.find(e.th32ProcessID);
    v.push_back({e.th32ProcessID, wide && !narrow, e.szExeFile, t == titles.end() ? L"" : t->second});
  }
  if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  for (auto& p : v)
    for (wchar_t& c : p.title)
      if (c < 32) c = L' ';
  std::sort(v.begin(), v.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
    const int c = _wcsicmp(a.name.c_str(), b.name.c_str());
    return c ? c < 0 : a.pid < b.pid;
  });
  return v;
}

}  // namespace nester
