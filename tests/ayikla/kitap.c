// DLL yukleyici denemesi: dosya tek basina yuklenir, disa verdigi islev verilen degerlerle cagrilir
#include <windows.h>
#include <stdio.h>
static int g_kurulum = 0;
__declspec(dllexport) int Topla(int a, int b) { return a + b + g_kurulum; }
__declspec(dllexport) int __stdcall Uzunluk(const char* s, int kat) { return (int)strlen(s) * kat; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD neden, LPVOID p) { if (neden == DLL_PROCESS_ATTACH) { g_kurulum = 100; OutputDebugStringA("kitap yuklendi"); } return TRUE; }
