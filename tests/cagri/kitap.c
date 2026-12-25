// "cagir" komutunun DLL denemesi: dışa verilmeyen fonksiyonlar da çağrılır, DllMain'in hazırladıkları yerindedir
#include <windows.h>

static int g_hazir;
static __declspec(noinline) int gizli_topla(int a, int b) { return a * 7 + b + g_hazir; }
static __declspec(noinline) int gizli_ayar(int a) { return a ? g_hazir += a : g_hazir; }
__declspec(dllexport) int disa(int a) { return gizli_topla(a, 1) + gizli_ayar(a); }

BOOL WINAPI DllMain(HINSTANCE h, DWORD neden, void* p) {
  (void)h, (void)p;
  if (neden == DLL_PROCESS_ATTACH) g_hazir = 1000;
  return !GetEnvironmentVariableA("KITAP_OLMAZ", NULL, 0);
}
