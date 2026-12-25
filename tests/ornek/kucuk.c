// Bozuk dosya testinin küçük örneği: CRT'siz, birkaç KB; ama yükleyicinin baktığı her tablodan biraz var
// (içe / dışa aktarma, yeniden yerleştirme, kaynak, TLS, istisna, switch, işaretçi tablosu).
// cl /O2 /GS- /LD kucuk.c kucuk.res /link /NODEFAULTLIB /ENTRY:giris kernel32.lib user32.lib advapi32.lib
#include <windows.h>
#pragma function(memset, memcpy)
int _fltused = 0;
#ifdef _WIN64
int __C_specific_handler(void* a, void* b, void* c, void* d) { return 1; }
#else
int _except_handler3(void* a, void* b, void* c, void* d) { return 1; }
#endif
void* memset(void* d, int c, size_t n) { char* p = d; while (n--) *p++ = (char)c; return d; }
void* memcpy(void* d, const void* s, size_t n) { char* p = d; const char* q = s; while (n--) *p++ = *q++; return d; }
typedef struct Kisi { struct Kisi* sonraki; int yas; wchar_t ad[20]; double maas; } Kisi;
static Kisi g[4];
__declspec(dllexport) int topla(int a, int b) { return a + b; }
static int carp(int a, int b) { return a * b; }
static int fark(int a, int b) { return a - b; }
int (*const islemler[])(int, int) = {topla, carp, fark};
__declspec(dllexport) int hesapla(int is, int a, int b) { return is >= 0 && is < 3 ? islemler[is](a, b) : -1; }
__declspec(dllexport) const wchar_t* gun(int n) {
  switch (n) {
    case 0: return L"Pazartesi"; case 1: return L"Salı"; case 2: return L"Çarşamba"; case 3: return L"Perşembe";
    case 4: return L"Cuma"; case 5: return L"Cumartesi"; case 6: return L"Pazar"; default: return NULL;
  }
}
__declspec(dllexport) DWORD oku(const wchar_t* yol, char* to, DWORD n) {
  DWORD k = 0;
  HANDLE h = CreateFileW(yol, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) return GetLastError();
  __try { ReadFile(h, to, n, &k, NULL); } __finally { CloseHandle(h); }
  for (DWORD i = 0; i < k; i++) to[i] ^= (char)(0x5A + i);
  return k;
}
__declspec(dllexport) double yasli(Kisi* k) { double t = 0; for (; k; k = k->sonraki) if (k->yas > 65) t += k->maas; return t; }
__declspec(dllexport) LONG kaydet(const wchar_t* v) {
  HKEY k;
  LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Ornek", 0, NULL, 0, KEY_WRITE, NULL, &k, NULL);
  if (!r) r = RegSetValueExW(k, L"Deger", 0, REG_SZ, (const BYTE*)v, (lstrlenW(v) + 1) * 2), RegCloseKey(k);
  g[1].sonraki = &g[2], g[1].yas = r;
  return r;
}
static void NTAPI tls(PVOID m, DWORD why, PVOID x) { if (why == DLL_PROCESS_ATTACH) g[0].yas = GetTickCount(); }
#ifdef _WIN64
#pragma comment(linker, "/INCLUDE:_tls_used")
#else
#pragma comment(linker, "/INCLUDE:__tls_used")
#endif
static DWORD idx;
static const PIMAGE_TLS_CALLBACK geri[] = {tls, NULL};
const IMAGE_TLS_DIRECTORY _tls_used = {0, 0, (ULONG_PTR)&idx, (ULONG_PTR)geri, 0, 0};
BOOL WINAPI giris(HINSTANCE h, DWORD why, void* x) {
  if (why == DLL_PROCESS_ATTACH && IsDebuggerPresent()) MessageBoxW(NULL, gun(why), L"Başlık", MB_ICONWARNING);
  return TRUE;
}
