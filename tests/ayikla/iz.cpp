// Iz kaydinin kopmamasi gereken yerler: istisnalar, Windows'un geri cagirdigi fonksiyonlar, longjmp, ayni kodu kosan is parcaciklari
#include <windows.h>
#include <intrin.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
volatile int g_adim = 0;
volatile LONG g_dur = 0;
#define YAZ __declspec(noinline)
YAZ void isaret(int n) { g_adim += n; }
// 1: __except, suzgecli ve sabit; bolme hatasi ve bos adres
YAZ int suzgec(unsigned long kod) { isaret(1); return kod == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }
YAZ int oku(int* p) { return *(volatile int*)p; }
YAZ int seh1(int* p) { __try { return oku(p); } __except (suzgec(GetExceptionCode())) { isaret(2); } return 7; }
YAZ int seh2(int b) { int r = 0; __try { __try { r = 100 / b; } __finally { isaret(3); } } __except (EXCEPTION_EXECUTE_HANDLER) { isaret(4); r = -1; } return r; }
// 2: C++ istisnasi: ayni fonksiyonda, cagrilandan, yeniden atilan; aradaki nesne temizlenir
struct Bekci { int n; ~Bekci() { isaret(n); } };
YAZ void at(int n) { Bekci b{5}; if (n) throw n; isaret(1000); }
YAZ int yakala(int n) { int r = 0; try { at(n); } catch (int x) { isaret(6); r = x * 2; } isaret(7); return r; }
YAZ int yeniden(int n) { try { try { at(n); } catch (int) { isaret(8); throw; } } catch (...) { isaret(9); return 1; } return 0; }
// 3: isleyici komutun yerini degistirir ve program oradan surer
YAZ void bozuk(void) { __ud2(); }
LONG CALLBACK vektor(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION) return EXCEPTION_CONTINUE_SEARCH;
  isaret(10);
#ifdef _WIN64
  e->ContextRecord->Rip += 2;
#else
  e->ContextRecord->Eip += 2;
#endif
  return EXCEPTION_CONTINUE_EXECUTION;
}
YAZ void atla(void) { void* h = AddVectoredExceptionHandler(1, vektor); bozuk(); isaret(11); RemoveVectoredExceptionHandler(h); }
// 4: longjmp
jmp_buf g_yer;
YAZ void don(int n) { isaret(12); longjmp(g_yer, n); }
YAZ int zipla(void) { int k = setjmp(g_yer); if (!k) don(3); isaret(13); return k; }
// 5: kitapligin ve Windows'un geri cagirdiklari
YAZ int karsilastir(const void* a, const void* b) { isaret(1); return *(const int*)a - *(const int*)b; }
YAZ int sirala(void) { int v[3] = {3, 1, 2}; qsort(v, 3, sizeof v[0], karsilastir); return v[0]; }
LRESULT CALLBACK pencere(HWND h, UINT m, WPARAM w, LPARAM l) { if (m == WM_APP) { isaret((int)w); return l * 2; } return DefWindowProcA(h, m, w, l); }
YAZ int mesaj(void) {
  WNDCLASSA c = {}; c.lpfnWndProc = pencere, c.lpszClassName = "nester_iz", c.hInstance = GetModuleHandleA(0);
  RegisterClassA(&c);
  HWND h = CreateWindowExA(0, "nester_iz", "", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0);
  const int r = (int)SendMessageA(h, WM_APP, 14, 21);
  DestroyWindow(h);
  return r;
}
// 6: oteki is parcaciklari ayni kodu kosarken; ozyineleme
YAZ void ortak(int n) { Sleep(0); if (n) isaret(n); }
DWORD WINAPI isci(void*) { while (!g_dur) ortak(0); return 0; }
YAZ int kalabalik(void) { HANDLE t[3]; for (auto& x : t) x = CreateThread(0, 0, isci, 0, 0, 0); for (int i = 0; i < 5; i++) ortak(15); g_dur = 1; WaitForMultipleObjects(3, t, TRUE, INFINITE); return 5; }
YAZ int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
YAZ void son(int n) { printf("son %d adim %d\n", n, g_adim); }
int main() {
  int r = seh1(0);
  r += seh2(0);
  r += yakala(4);
  r += yeniden(5);
  atla();
  r += zipla();
  r += sirala();
  r += mesaj();
  r += kalabalik();
  r += fib(6);
  son(r);
  return 3;
}
