// Bellek denetimi testinin DLL'leri: KOPYA tanımlıysa ötekinin yerine yazılan, ondan bütünüyle farklı kod
#include <windows.h>
#ifdef KOPYA
__declspec(dllexport) double yerine_gecen(const double* a, int n) {
  double t = 0;
  for (int i = 0; i < n; i++) t += a[i] * a[i] / (i + 3.5);
  return t;
}
__declspec(dllexport) int ters_cevir(char* s, int n) {
  for (int i = 0; i < n / 2; i++) { char c = s[i]; s[i] = s[n - 1 - i], s[n - 1 - i] = c; }
  return n;
}
#else
__declspec(dllexport) int topla(const int* a, int n) {
  int t = 0;
  for (int i = 0; i < n; i++) t += a[i] ^ (i * 7);
  return t;
}
__declspec(dllexport) unsigned karistir(const char* s) {
  unsigned h = 2166136261u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}
#endif
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void* r) { (void)h, (void)why, (void)r; return TRUE; }
