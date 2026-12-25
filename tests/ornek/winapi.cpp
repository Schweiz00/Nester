// Neşter'in çözücüsünü sınamak için Windows API örnekleri. Çalıştırıldığında yalnızca bilgi yazdırır.
#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <intrin.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>

#include <cstdio>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

#define DISARI extern "C" __declspec(noinline)

DISARI LRESULT CALLBACK pencereYordami(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w, &ps);
      RECT r;
      GetClientRect(w, &r);
      r.top += 10;
      DrawTextW(dc, L"Merhaba", -1, &r, DT_CENTER);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE) DestroyWindow(w);
      return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

DISARI int pencereAc(HINSTANCE h) {
  WNDCLASSEXW c{};
  c.cbSize = sizeof c;
  c.style = CS_HREDRAW | CS_VREDRAW;
  c.lpfnWndProc = pencereYordami;
  c.hInstance = h;
  c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  c.lpszClassName = L"OrnekSinif";
  if (!RegisterClassExW(&c)) return 0;
  HWND w = CreateWindowExW(0, L"OrnekSinif", L"Örnek", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr, h, nullptr);
  if (!w) return 0;
  ShowWindow(w, SW_SHOW);
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return (int)m.wParam;
}

DISARI DWORD surecBul(const wchar_t* ad) {
  HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (s == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W e;
  e.dwSize = sizeof e;
  DWORD id = 0;
  if (Process32FirstW(s, &e)) {
    do {
      if (!_wcsicmp(e.szExeFile, ad)) {
        id = e.th32ProcessID;
        break;
      }
    } while (Process32NextW(s, &e));
  }
  CloseHandle(s);
  return id;
}

DISARI int programCalistir(wchar_t* komut, HANDLE cikti) {
  STARTUPINFOW si{};
  PROCESS_INFORMATION pi{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = cikti;
  si.hStdError = cikti;
  if (!CreateProcessW(nullptr, komut, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
  WaitForSingleObject(pi.hProcess, 5000);
  DWORD kod = 0;
  GetExitCodeProcess(pi.hProcess, &kod);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return (int)kod;
}

DISARI int genisBaslatma(wchar_t* komut, LPPROC_THREAD_ATTRIBUTE_LIST liste) {  // STARTUPINFOEX
  STARTUPINFOEXW si{};
  PROCESS_INFORMATION pi{};
  si.StartupInfo.cb = sizeof si;
  si.lpAttributeList = liste;
  if (!CreateProcessW(nullptr, komut, nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi)) return -1;
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return (int)pi.dwProcessId;
}

DISARI int sunucuyaBaglan(const char* veri) {
  WSADATA d;
  if (WSAStartup(MAKEWORD(2, 2), &d)) return -1;
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return -2;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(8080);
  a.sin_addr.s_addr = inet_addr("127.0.0.1");
  int r = -3;
  if (connect(s, (sockaddr*)&a, sizeof a) != SOCKET_ERROR) r = send(s, veri, (int)strlen(veri), 0);
  closesocket(s);
  WSACleanup();
  return r;
}

DISARI bool hataAyiklayiciVar() {
#ifdef _WIN64
  PEB* p = (PEB*)__readgsqword(0x60);
#else
  PEB* p = (PEB*)__readfsdword(0x30);
#endif
  return p->BeingDebugged || IsDebuggerPresent();
}

DISARI void modulleriYaz() {
#ifdef _WIN64
  PEB* p = (PEB*)__readgsqword(0x60);
#else
  PEB* p = (PEB*)__readfsdword(0x30);
#endif
  LIST_ENTRY* bas = &p->Ldr->InMemoryOrderModuleList;
  for (LIST_ENTRY* e = bas->Flink; e != bas; e = e->Flink) {
    auto* m = CONTAINING_RECORD(e, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks);
    printf("%p %.*ls\n", m->DllBase, m->FullDllName.Length / 2, m->FullDllName.Buffer);
  }
}

DISARI bool yetkiAc(const wchar_t* ad) {
  HANDLE t;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) return false;
  TOKEN_PRIVILEGES p;
  p.PrivilegeCount = 1;
  p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  bool ok = LookupPrivilegeValueW(nullptr, ad, &p.Privileges[0].Luid) && AdjustTokenPrivileges(t, FALSE, &p, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
  CloseHandle(t);
  return ok;
}

DISARI size_t yazilabilirBellek() {
  MEMORY_BASIC_INFORMATION m;
  size_t toplam = 0;
  for (char* a = nullptr; VirtualQuery(a, &m, sizeof m); a = (char*)m.BaseAddress + m.RegionSize)
    if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && (m.Protect & PAGE_READWRITE)) toplam += m.RegionSize;
  return toplam;
}

DISARI int dosyalariSay(const wchar_t* desen) {
  WIN32_FIND_DATAW f;
  HANDLE h = FindFirstFileW(desen, &f);
  if (h == INVALID_HANDLE_VALUE) return 0;
  int n = 0;
  ULONGLONG boy = 0;
  do {
    if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    if (!wcscmp(f.cFileName, L".")) continue;
    boy += ((ULONGLONG)f.nFileSizeHigh << 32) | f.nFileSizeLow;
    n++;
  } while (FindNextFileW(h, &f));
  FindClose(h);
  printf("%d dosya, %llu bayt\n", n, boy);
  return n;
}

DISARI DWORD WINAPI isParcasi(LPVOID p) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  printf("%s %02d:%02d:%02d\n", (const char*)p, t.wHour, t.wMinute, t.wSecond);
  return t.wMilliseconds;
}

DISARI LONG WINAPI istisnaYakala(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
    printf("%p adresinde bellek hatası\n", e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

DISARI DWORD peGirisi(const BYTE* taban) {
  auto* d = (const IMAGE_DOS_HEADER*)taban;
  if (d->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  auto* n = (const IMAGE_NT_HEADERS*)(taban + d->e_lfanew);
  return n->Signature == IMAGE_NT_SIGNATURE ? n->OptionalHeader.AddressOfEntryPoint : 0;
}

int main(int argc, char** argv) {
  SetUnhandledExceptionFilter(istisnaYakala);
  HANDLE h = CreateThread(nullptr, 0, isParcasi, (void*)"saat", 0, nullptr);
  if (h) WaitForSingleObject(h, INFINITE), CloseHandle(h);
  printf("%d %u %zu %d %X\n", hataAyiklayiciVar(), surecBul(L"explorer.exe"), yazilabilirBellek(), dosyalariSay(L"C:\\Windows\\*.exe"), peGirisi((BYTE*)GetModuleHandleW(nullptr)));
  modulleriYaz();
  if (argc > 100) {  // yalnızca kodu dursun diye; çalışmaz
    wchar_t komut[] = L"cmd.exe /c ver";
    pencereAc(GetModuleHandleW(nullptr));
    programCalistir(komut, nullptr);
    genisBaslatma(komut, nullptr);
    sunucuyaBaglan(argv[1]);
    yetkiAc(L"SeDebugPrivilege");
  }
  return 0;
}
