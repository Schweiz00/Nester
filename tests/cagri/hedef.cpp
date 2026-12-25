// "cagir" komutunun denemesi: her türden değer alan, her biçimde biten fonksiyonlar. Program çağrılardan etkilenmeden sonuna dek
// aynı çıktıyı vermelidir: "koru" bölümü bütün yazmaçların çağrıdan sonra da aynı kaldığını kendisi denetler.
#include <windows.h>
#include <intrin.h>
#include <process.h>
#include <stdio.h>
#include <string.h>

#include <string>

#define UZAK __declspec(noinline)

volatile int g_ek = 0, g_isaret = 0, g_sayi = 41, g_cik = 0;
volatile long g_tik = 0;
volatile double g_oran = 2.5;
char g_ad[32] = "ali";
int g_dizi[5] = {5, 3, 9, 1, 7};
HANDLE g_olay, g_iste;

extern "C" {
UZAK int topla(int a, int b) { return a + b + g_ek; }
UZAK double carp(double a, float b, int c) { return a * b + c + g_ek; }
UZAK float yarim(float a) { return a / 2 + g_ek; }
UZAK __m128 kat4(__m128 v, __m128 k) { return _mm_add_ps(_mm_mul_ps(v, k), _mm_set1_ps((float)g_ek)); }
UZAK long long uzun(long long a, int b) { return a * b + g_ek; }
UZAK int on_deger(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + g_ek; }
UZAK double karisik(int a, double b, int c, double d, int e, double f) { return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g_ek; }
UZAK int __stdcall std_fark(int a, int b, int c) { return a - b - c + g_ek; }
UZAK int __fastcall hizli(int a, int b, int c) { return a * 100 + b * 10 + c + g_ek; }
UZAK int uzunluk(const char* s) { int n = g_ek; while (s[n]) n++; return n; }
UZAK int genis(const wchar_t* s) { int n = g_ek; while (s[n]) n++; return n; }
UZAK int doldur(char* yer, int n, char c) {
  for (int i = 0; i < n; i++) yer[i] = (char)(c + i);
  yer[n] = 0;
  return n + g_ek;
}
UZAK void sirala(int* v, int n) {
  for (int i = 0; i < n; i++)
    for (int k = i + 1; k < n; k++)
      if (v[k] < v[i]) { const int t = v[i]; v[i] = v[k]; v[k] = t; }
}
UZAK const char* coz(const unsigned char* gizli, int anahtar) {
  static char s[64];
  int i = 0;
  for (; gizli[i] && i < 63; i++) s[i] = (char)(gizli[i] ^ anahtar);
  s[i] = 0;
  return s;
}
UZAK int artir(int* p) { return ++*p; }
UZAK int bol(int a, int b) { return a / b; }
UZAK int oku_adres(const int* p) { return *p + g_ek; }
UZAK int hizli_son(int a) { if (a > 5) __fastfail(7); return a + g_ek; }
UZAK int sonsuz(int a) { while (!g_cik) g_tik += a; return a; }
UZAK int uyu(int ms) { Sleep((DWORD)ms); return ms + g_ek; }
UZAK int bekle_is(int a) { SetEvent(g_iste); return WaitForSingleObject(g_olay, 20000) == WAIT_OBJECT_0 ? a + g_ek : -1; }  // öteki iş parçacığı yanıtlamalı
UZAK int is_bitir(int a) { if (a) ExitThread(5); return g_ek; }
UZAK int hata_koy(int a) { SetLastError((DWORD)a); return a + g_ek; }
UZAK int icten(int a) { return topla(a, 1) * topla(a, 2); }
UZAK int derin(int n) { volatile char yer[512]; yer[n & 511] = 1; return n ? derin(n - 1) + yer[n & 511] : g_ek; }
UZAK unsigned kimlik(int a) { return GetCurrentThreadId() * (a != 0); }
UZAK int yerlesim(void) { return (int)((size_t)_AddressOfReturnAddress() & 15); }  // yığının hizası
UZAK int yazdir(const char* bicim, ...) {
  char s[128];
  va_list a;
  va_start(a, bicim);
  const int n = vsnprintf(s, sizeof s, bicim, a);
  va_end(a);
  strcpy_s(g_ad, s);
  return n + g_ek;
}
}

struct Hesap {
  int x, y;
  UZAK int ekle(int a) { return x * 10 + y + a + g_ek; }
};
UZAK int firlat(int a) { if (a > 5) throw 42; return a + g_ek; }
UZAK int yakala(int a) {
  try { return firlat(a); }
  catch (int k) { return k * 10 + g_ek; }
}
UZAK size_t metin_boyu(const std::string& s) { return s.size() * 100 + (size_t)s[0] + (size_t)g_ek; }

static unsigned __stdcall isci(void*) {
  while (WaitForSingleObject(g_iste, INFINITE) == WAIT_OBJECT_0 && !g_cik) SetEvent(g_olay);
  return 0;
}
static unsigned __stdcall sayan(void*) {
  while (!g_cik) _InterlockedIncrement(&g_tik), YieldProcessor();
  return 0;
}

// Yazmaçların hepsi doluyken durulur (g_isaret'e yazılan yer), çağrılar yapılır, sonra hepsi denetlenir
UZAK int koru() {
  int bozuk = 0;
  __declspec(align(32)) unsigned v[8][8], w[8];
  for (int i = 0; i < 8; i++)
    for (int k = 0; k < 8; k++) v[i][k] = 0x01010101u * (unsigned)(i * 8 + k + 1);
  volatile double bir = 1.25, iki = 3.5;
  int kim[4];
  __cpuidex(kim, 7, 0);
  if (kim[1] & 32) {
    __m256i a = _mm256_load_si256((__m256i*)v[0]), b = _mm256_load_si256((__m256i*)v[1]), c = _mm256_load_si256((__m256i*)v[2]), d = _mm256_load_si256((__m256i*)v[3]);
    __m256i e = _mm256_load_si256((__m256i*)v[4]), f = _mm256_load_si256((__m256i*)v[5]);
    g_isaret = 0x51AB1E;
    a = _mm256_xor_si256(a, _mm256_load_si256((__m256i*)v[0])), b = _mm256_xor_si256(b, _mm256_load_si256((__m256i*)v[1]));
    c = _mm256_xor_si256(c, _mm256_load_si256((__m256i*)v[2])), d = _mm256_xor_si256(d, _mm256_load_si256((__m256i*)v[3]));
    e = _mm256_xor_si256(e, _mm256_load_si256((__m256i*)v[4])), f = _mm256_xor_si256(f, _mm256_load_si256((__m256i*)v[5]));
    a = _mm256_or_si256(_mm256_or_si256(a, b), _mm256_or_si256(c, _mm256_or_si256(d, _mm256_or_si256(e, f))));
    _mm256_store_si256((__m256i*)w, a);
    for (unsigned x : w) bozuk += x != 0;
    _mm256_zeroupper();
  } else {
    g_isaret = 0x51AB1E;
  }
  return bozuk + (bir * iki != 4.375);
}

int main(int argc, char** argv) {
  g_olay = CreateEventW(nullptr, FALSE, FALSE, nullptr), g_iste = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE is[2] = {(HANDLE)_beginthreadex(nullptr, 0, isci, nullptr, 0, nullptr), nullptr};
  if (argc > 1 && !strcmp(argv[1], "sayan")) is[1] = (HANDLE)_beginthreadex(nullptr, 0, sayan, nullptr, 0, nullptr);
  if (argc > 1 && !strcmp(argv[1], "girdi")) {
    char s[64] = "";
    printf("yaz: "), fflush(stdout);
    if (fgets(s, sizeof s, stdin)) printf("okundu %zu\n", strlen(s));
  }
  SetLastError(1234);
  int v[5];
  memcpy(v, g_dizi, sizeof v);
  char yer[32];
  Hesap h{3, 4};
  int n = 5;
  printf("bozuk %d hata %lu\n", koru(), GetLastError());
  printf("%d %g %g %lld %d %g\n", topla(3, 4), carp(1.5, 2.5f, 3), yarim(5), uzun(5000000000LL, 3), on_deger(1, 2, 3, 4, 5, 6, 7, 8, 9, 10), karisik(1, 2.5, 3, 4.5, 5, 6.5));
  const __m128 kat = kat4(_mm_setr_ps(1, 2, 3, 10), _mm_setr_ps(2, 2, 0.5f, -1));
  printf("%g %g\n", kat.m128_f32[2], kat.m128_f32[3]);
  printf("%d %d %d %d\n", std_fark(10, 3, 2), hizli(1, 2, 3), uzunluk("merhaba"), genis(L"selam"));
  sirala(v, 5);
  printf("%d %s %d%d%d\n", doldur(yer, 5, 'a'), yer, v[0], v[1], v[2]);
  printf("%s %d %d %d %d\n", coz((const unsigned char*)"\x2a\x27\x22", 0x4B), artir(&n), bol(20, 4), oku_adres(&n), hizli_son(2));
  printf("%d %d %d %d %d\n", h.ekle(5), firlat(1), yakala(9), (int)metin_boyu("abc"), icten(2));
  printf("%d %d %d %d %d\n", uyu(1), bekle_is(8), is_bitir(0), hata_koy(5), derin(10));
  printf("%d %d %d\n", kimlik(1) == GetCurrentThreadId(), yerlesim() == (sizeof(void*) == 8 ? 8 : yerlesim()), yazdir("%d-%s", 5, "on"));
  if (argc > 9) sonsuz(argc);
  g_cik = 1;
  SetEvent(g_iste);
  WaitForSingleObject(is[0], 5000);
  if (is[1]) WaitForSingleObject(is[1], 5000);
  printf("son %s\n", g_ad);
  return 3;
}
