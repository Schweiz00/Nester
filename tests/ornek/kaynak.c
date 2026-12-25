// Kaynak başvurusu, ad aktarma ve bilinen fonksiyon testlerinin örneği.
// SURUM=1 eski, SURUM=2 yeni sürüm: araya fonksiyon girer, bazılarının içi değişir, adresler kayar.
// rc kaynak.rc && cl /O2 /DSURUM=1 kaynak.c kaynak.res user32.lib
#include <stdio.h>
#include <windows.h>
#include "kaynak.h"

int sayac = 3;
char tampon[128];
#if SURUM == 2
int araya_giren[40] = {1};
__declspec(noinline) int yeniIslev(int a) { for (int i = 0; i < 40; i++) a = a * 7 + araya_giren[i]; return a; }
#endif
// İki sürümde birebir aynı
__declspec(noinline) unsigned ozet(const char* s) {
  unsigned h = 0x811C9DC5;
  for (; *s; s++) h = (h ^ (unsigned char)*s) * 0x01000193, h ^= h >> 13;
  return h + sayac;
}
__declspec(noinline) void metinGetir(HINSTANCE m, int hata) {
  LoadStringA(m, hata ? M_HATA : M_SELAM, tampon, sizeof tampon);
  sayac++;
}
INT_PTR CALLBACK ayarIslemi(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_INITDIALOG) return SetWindowTextA(h, tampon), TRUE;
  if (msg == WM_COMMAND && LOWORD(w) == IDOK) return EndDialog(h, 1), TRUE;
  return FALSE;
}
// Yeni sürümde bir satırı değişir
__declspec(noinline) int ayarAc(HINSTANCE m, HWND ust) {
  metinGetir(m, 0);
#if SURUM == 2
  if (yeniIslev(sayac) == 5) return -2;
#endif
  HICON i = LoadIconA(m, MAKEINTRESOURCEA(S_ANA));
  if (!i) return -1;
  return (int)DialogBoxParamA(m, MAKEINTRESOURCEA(P_AYAR), ust, ayarIslemi, (LPARAM)i);
}
__declspec(noinline) const void* veriAl(HMODULE m, DWORD* boy) {
  HRSRC r = FindResourceA(m, "GIZLI", RT_RCDATA);
  if (!r) return NULL;
  *boy = SizeofResource(m, r);
  return LockResource(LoadResource(m, r));
}
int main(int argc, char** argv) {
  HINSTANCE m = GetModuleHandleA(NULL);
  DWORD n = 0;
#if SURUM == 2
  if (argc > 5) printf("%d\n", yeniIslev(argc));
#endif
  char ad[64];
  if (LoadStringA(m, M_SELAM, ad, sizeof ad)) puts(ad);
  const unsigned char* v = veriAl(m, &n);
  printf("%u %u\n", ozet(argv[0]), v ? v[0] + n : 0);
  LoadCursorA(NULL, MAKEINTRESOURCEA(32512));
  return argc > 1 ? ayarAc(m, NULL) : 0;
}
