// Hata ayiklayici denemeleri icin hedef: dongu, girdi, yeniden yazilan kod, kuyruk atlamasi, dolayli cagri, istisna, is parcacigi
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
volatile int g_sayac = 0;
volatile int g_kilit = 1;
volatile int g_can = 0;
char g_metin[32] = "eski deger";
__declspec(noinline) int carp(int a, int b) { return a * b; }
__declspec(noinline) int ekle(int a, int b) { return a + b; }
typedef int (*Is)(int, int);
Is g_is[2] = {carp, ekle};
__declspec(noinline) int sec(int i, int a, int b) { return g_is[i & 1](a, b); }       // dolayli kuyruk atlamasi
__declspec(noinline) int kuyruk(int a) { return carp(a, 7); }                          // dogrudan kuyruk atlamasi
__declspec(noinline) void artir(int n) { g_sayac += n; }
__declspec(noinline) int denetle(const char* s) { return strcmp(s, "acil susam") == 0; }
DWORD WINAPI isci(void* p) { for (int i = 0; i < 3; i++) { InterlockedExchangeAdd((volatile LONG*)&g_sayac, (LONG)(size_t)p); Sleep(5); } return 5; }
volatile LONG g_hata = 0;
__declspec(noinline) int yaris1(int a) { return a * 3 + 1; }
__declspec(noinline) int yaris2(int a) { volatile int b[4]; b[a & 3] = a; return b[a & 3] + yaris1(a); }
DWORD WINAPI yarisci(void* p) { for (unsigned n = 0; g_kilit; n++) { int a = n & 1023; if (yaris2(a) != a * 4 + 1) InterlockedIncrement(&g_hata); if (!(n & 63)) Sleep(0); } return 0; }
DWORD WINAPI askici(void* ana) { while (g_kilit) SuspendThread(ana), Sleep(15), ResumeThread(ana), Sleep(15); return 0; }
volatile int g_geri = 0;
__declspec(noinline) int iki(int a) { return a + 2; }
BOOL CALLBACK sayfa(char* ad) { g_geri += iki(1); return g_geri % 9 != 0; }             // Windows'un geri cagirdiklari: 3 sayfa sonra durur
BOOL CALLBACK ilk(PINIT_ONCE o, void* p, void** c) { g_geri += (int)(size_t)p; EnumSystemCodePagesA(sayfa, CP_INSTALLED); return TRUE; }
int main(int argc, char** argv) {
  for (int i = 0; i < 10; i++) artir(i);
  printf("sayac %d\n", g_sayac);
  printf("sec %d %d\n", sec(0, 6, 7), sec(1, 6, 7));
  printf("kuyruk %d\n", kuyruk(argc));
  HANDLE h = CreateThread(0, 0, isci, (void*)100, 0, 0);
  WaitForSingleObject(h, INFINITE);
  printf("isci %d\n", g_sayac);
  __try { *(volatile int*)0 = 1; } __except (1) { printf("istisna yakalandi\n"); }
  printf("metin %s\n", g_metin);
  OutputDebugStringA("hata ayiklayiciya not");
  if (argc > 1 && !strcmp(argv[1], "geri")) {
    static INIT_ONCE o;
    InitOnceExecuteOnce(&o, ilk, (void*)90, 0);
    EnumSystemCodePagesA(sayfa, CP_INSTALLED);
    printf("geri %d\n", g_geri);
  }
  if (argc > 1 && !strcmp(argv[1], "bekle")) {
    int n = 0;
    while (g_kilit && n++ < 600) Sleep(50);
    printf("kilit acildi %d\n", g_kilit);
  }
  if (argc > 1 && !strcmp(argv[1], "sonsuz")) WaitForSingleObject(CreateEventA(0, 1, 0, 0), INFINITE);  // hic bitmeyecek bekleme
  if (argc > 1 && !strcmp(argv[1], "yaris")) {  // dort is parcacigi durmadan ayni fonksiyonlari cagirir
    HANDLE t[4];
    for (int i = 0; i < 4; i++) t[i] = CreateThread(0, 0, yarisci, 0, 0, 0);
    WaitForMultipleObjects(4, t, TRUE, 90000);
    printf("yaris bitti, hata %d\n", g_hata);
  }
  if (argc > 1 && !strcmp(argv[1], "askida")) {  // cop toplayicilar gibi: ana is parcacigi durmadan askiya alinip birakilir
    HANDLE t = CreateThread(0, 0, askici, OpenThread(THREAD_ALL_ACCESS, FALSE, GetCurrentThreadId()), 0, 0);
    while (g_kilit) g_hata++;
    WaitForSingleObject(t, INFINITE);
    printf("askida bitti\n");
  }
  if (argc > 1 && !strcmp(argv[1], "tara")) {  // her satirda can azalir, sure artar
    char satir[32];
    float* sure = (float*)malloc(64 * sizeof(float));
    sure[7] = 1234.5f, g_can = 7654;
    printf("hazir\n"), fflush(stdout);
    while (fgets(satir, sizeof satir, stdin) && satir[0] != 'b') g_can -= 100, sure[7] += 2.25f, printf("can %d sure %.2f\n", g_can, sure[7]), fflush(stdout);
    return g_can == 4800 ? 3 : 4;
  }
  if (argc > 1 && !strcmp(argv[1], "sor")) {
    char b[64];
    printf("parola? "); fflush(stdout);
    if (fgets(b, sizeof b, stdin)) { b[strcspn(b, "\r\n")] = 0; printf(denetle(b) ? "dogru\n" : "yanlis\n"); }
  }
  if (denetle(argc > 2 ? argv[2] : "yok")) printf("kapi acik\n"); else printf("kapi kapali\n");
  return 3;
}
