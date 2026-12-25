// Karşılaştırma düzeneği: özgün fonksiyonla yeniden derleneni aynı rastgele girdilerle çağırır, dönüş değerini ve bellekteki bütün değişiklikleri karşılaştırır.
#pragma once
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <type_traits>

extern "C" { extern char* IMG; }
struct Yapi8 { int a, b; };
struct Yapi20 { int a, b, c, d, e; };

constexpr int kBoy = 640, kEn = 9;
alignas(32) inline uint8_t g_ilk[kEn][kBoy], g_a[kEn][kBoy], g_b[kEn][kBoy];
inline uint64_t g_tohum = 0x9E3779B97F4A7C15ull;
inline uint64_t rastgele() {
  g_tohum ^= g_tohum << 13, g_tohum ^= g_tohum >> 7, g_tohum ^= g_tohum << 17;
  return g_tohum * 0x2545F4914F6CDD1Dull;
}
inline int __cdecl geriCagri(int x) { return x * x - 3 * x + 7; }

struct Girdi {
  char tur = 0;
  uint64_t v = 0;
  double d = 0;
};
inline Girdi g_in[kEn];
struct Dugum { int id; uint16_t tur; uint8_t bayrak; Dugum* sonraki; };  // bağlı liste: iki fonksiyon da aynısını okur
inline Dugum g_liste[12];
inline uint8_t (*g_tampon)[kBoy] = g_a;

inline uint64_t tamsayi(int bit) {
  static const int64_t ozel[] = {0, 1, -1, 2, -2, 7, 10, 100, 127, 128, 255, 256, 1000, 32767, 32768, 65535, 65536, INT32_MAX, INT32_MIN, 0xFFFFFFFFll, 0x100000000ll, INT64_MAX, INT64_MIN};
  const uint64_t r = rastgele(), k = r >> 56;
  if (k < 60) return (uint64_t)((int64_t)(rastgele() % 41) - 20);
  if (k < 100) return (uint64_t)ozel[rastgele() % (sizeof(ozel) / 8)];
  uint64_t v = rastgele() >> (rastgele() % (uint64_t)bit) >> (64 - bit);
  return k & 1 ? 0 - v : v;
}
inline double ondalik() {
  const uint64_t k = rastgele() % 100;
  if (k < 4) return 0.0;
  if (k < 6) return NAN;
  if (k < 30) return (double)((int)(rastgele() % 41) - 20);
  const double u = (double)(rastgele() >> 11) / 9007199254740992.0;
  return (k & 1 ? -1.0 : 1.0) * u * (k < 60 ? 10.0 : k < 90 ? 1000.0 : 1000000.0);
}
inline void doldur(const char* tur) {
  static const char harf[] = "ab ab,ab.ABzZ09 \"/\\-+12 xyqw\t";
  for (int i = 0; tur[i]; i++) {
    Girdi& g = g_in[i];
    g = {tur[i]};
    uint8_t* p = g_ilk[i];
    memset(p, 0, kBoy);
    switch (tur[i]) {
      case 'i': case 'u': g.v = tamsayi(32); break;
      case 'l': case 'L': g.v = tamsayi(64); break;
      case 'c': g.v = rastgele() % 4 ? 32 + rastgele() % 95 : rastgele() & 255; break;
      case 'h': g.v = tamsayi(16); break;
      case 'z': g.v = rastgele() % 8; break;
      case 'n': g.v = rastgele() % 25; break;
      case 'N': g.v = 1 + rastgele() % 24; break;
      case 'y': g.v = 1 + rastgele() % 4000; break;
      case 'd': case 'f': g.d = ondalik(); break;
      case 's': case 'w': {
        const int n = (int)(rastgele() % (i ? 5 : 40)), az = rastgele() % 2 ? 2 : sizeof(harf) - 1;
        const bool sayi = rastgele() % 5 == 0;
        for (int k = 0; k < n; k++) {
          int c = sayi ? (k || rastgele() % 3 ? '0' + (int)(rastgele() % 10) : '-') : harf[rastgele() % (uint64_t)az];
          if (sayi && k > 8) break;
          if (tur[i] == 's') p[k] = (uint8_t)c;
          else ((wchar_t*)p)[k] = (wchar_t)(rastgele() % 6 ? c : 0x100 + rastgele() % 400);
        }
        break;
      }
      case 'k': {
        const int n = (int)(rastgele() % 13);
        for (int k = 0; k < n; k++) g_liste[k] = {(int)(rastgele() % 8), (uint16_t)rastgele(), (uint8_t)rastgele(), k + 1 < n ? g_liste + k + 1 : nullptr};
        g.v = (uint64_t)n;
        break;
      }
      case 'P': {  // örnekteki parolaya yakın metinler
        strcpy_s((char*)p, 32, "Nester-2026!");
        const uint64_t k = rastgele() % 4;
        if (k == 1) p[rastgele() % 13] = (uint8_t)(32 + rastgele() % 95);
        if (k == 2) p[rastgele() % 13] = 0;
        if (k == 3) for (int q = 0; q < 14; q++) p[q] = (uint8_t)rastgele();
        break;
      }
      case 'b': {
        const uint64_t k = rastgele() % 4;
        for (int q = 0; q < kBoy; q++) p[q] = (uint8_t)(k == 0 ? rastgele() % 3 : rastgele());
        if (k == 1) for (int q = 0; q < kBoy / 4; q++) ((int*)p)[q] = (int)(rastgele() % 200) - 60;
        break;
      }
      case 'D': for (int q = 0; q < kBoy / 8; q++) do ((double*)p)[q] = ondalik(); while (((double*)p)[q] != ((double*)p)[q]); break;
      case 'F': for (int q = 0; q < kBoy / 4; q++) do ((float*)p)[q] = (float)ondalik(); while (((float*)p)[q] != ((float*)p)[q]); break;
    }
  }
}
// i. parametre
struct Arg {
  int i;
  operator int() const { return (int)g_in[i].v; }
  operator unsigned() const { return (unsigned)g_in[i].v; }
  operator int64_t() const { return (int64_t)g_in[i].v; }
  operator uint64_t() const { return g_in[i].v; }
  operator char() const { return (char)g_in[i].v; }
  operator signed char() const { return (signed char)g_in[i].v; }
  operator unsigned char() const { return (unsigned char)g_in[i].v; }
  operator short() const { return (short)g_in[i].v; }
  operator unsigned short() const { return (unsigned short)g_in[i].v; }
  operator double() const { return g_in[i].d; }
  operator float() const { return (float)g_in[i].d; }
  operator void*() const { return g_in[i].tur == 'p' ? (void*)geriCagri : g_in[i].tur == 'k' ? (g_in[i].v ? g_liste : nullptr) : (void*)g_tampon[i]; }
};
struct Sonuc {
  unsigned long hata = 0;
  int boy = 0;
  bool ondalik = false;
  alignas(8) uint8_t v[32]{};
  template <class T> void yaz(T x) {
    boy = sizeof(T), ondalik = std::is_floating_point_v<T>;
    if constexpr (std::is_pointer_v<T>) {
      uint64_t r = (uint64_t)(uintptr_t)x;
      for (int k = 0; k < kEn; k++)
        if ((uint8_t*)x >= g_tampon[k] && (uint8_t*)x <= g_tampon[k] + kBoy) r = 0xBBull << 56 | (uint64_t)k << 32 | (uint64_t)((uint8_t*)x - g_tampon[k]);
      boy = 8, memcpy(v, &r, 8);
    } else {
      memcpy(v, &x, sizeof(T));
    }
  }
  bool ayni(const Sonuc& o) const {
    if (hata || o.hata) return hata == o.hata;
    if (ondalik) {
      if (boy == 4) { float a, b; memcpy(&a, v, 4), memcpy(&b, o.v, 4); if (a != a && b != b) return true; }
      else { double a, b; memcpy(&a, v, 8), memcpy(&b, o.v, 8); if (a != a && b != b) return true; }
    }
    return !memcmp(v, o.v, (size_t)boy);
  }
  void goster(const char* ad) const {
    if (hata) { printf(" %s=HATA %08lX", ad, hata); return; }
    if (ondalik) { double d = 0; if (boy == 4) { float f; memcpy(&f, v, 4), d = f; } else memcpy(&d, v, 8); printf(" %s=%.17g", ad, d); return; }
    printf(" %s=", ad);
    for (int i = boy; i--;) printf("%02X", v[i]);
  }
};
struct Deney {
  const char* ad;
  const char* tur;
  uint32_t rva;
  void* bizim;
  void (*cagir)(void* f, Sonuc& s);
};
inline void guvenli(const Deney& d, void* f, Sonuc& s) {
  __try { d.cagir(f, s); } __except (EXCEPTION_EXECUTE_HANDLER) { s.hata = GetExceptionCode(); if (s.hata == EXCEPTION_STACK_OVERFLOW) _resetstkoflw(); }
}
inline volatile LONG g_sira = 0;
inline const char* volatile g_ad = "";

inline bool dene(const Deney& d, char* asil, int tur) {
  g_tohum = 0x9E3779B97F4A7C15ull ^ (d.rva * 0x1234567ull);
  const DWORD t0 = GetTickCount();
  int i = 0;
  for (; i < tur && (i < 100 || GetTickCount() - t0 < 400); i++) {
    doldur(d.tur);
    memcpy(g_a, g_ilk, sizeof(g_a)), memcpy(g_b, g_ilk, sizeof(g_b));
    Sonuc a, b;
    g_tampon = g_a, guvenli(d, asil + d.rva, a);
    g_tampon = g_b, guvenli(d, d.bizim, b);
    const int fark = memcmp(g_a, g_b, sizeof(g_a));
    if (a.ayni(b) && (a.hata || !fark)) continue;
    printf("FARK %s tur %d:", d.ad, i);
    for (int k = 0; d.tur[k]; k++) {
      const Girdi& g = g_in[k];
      if (strchr("df", g.tur)) printf(" %c=%.17g", g.tur, g.d);
      else if (g.tur == 's') printf(" s=\"%s\"", (char*)g_ilk[k]);
      else if (strchr("bDFow", g.tur)) printf(" %c=[%d %d..]", g.tur, ((int*)g_ilk[k])[0], ((int*)g_ilk[k])[1]);
      else printf(" %c=%lld", g.tur, (long long)(strchr("iu", g.tur) ? (int64_t)(int)g.v : (int64_t)g.v));
    }
    a.goster("asil"), b.goster("bizim");
    if (fark)
      for (int k = 0; k < kEn; k++)
        for (int q = 0; q < kBoy; q++)
          if (g_a[k][q] != g_b[k][q]) { printf(" bellek[%d]+%d asil=%02X bizim=%02X", k, q, g_a[k][q], g_b[k][q]); k = kEn; break; }
    printf("\n");
    return false;
  }
  printf("TAMAM %s %d\n", d.ad, i);
  return true;
}
// Kopyadaki veri bölümlerinde duran fonksiyon işaretçileri (sanal tablolar, çağrı tabloları) yeni derlenenlere çevrilir
struct Yer { uint32_t rva; void** p; void* yeni; };
inline void bagla(const Yer* y, int n) {
  auto* dos = (IMAGE_DOS_HEADER*)IMG;
  auto* nt = (IMAGE_NT_HEADERS*)(IMG + dos->e_lfanew);
  for (int i = 0; i < n; i++) *y[i].p = y[i].yeni ? y[i].yeni : IMG + y[i].rva;
  const auto& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
  auto* s = IMAGE_FIRST_SECTION(nt);
  for (DWORD at = 0; at + 8 <= d.Size;) {
    auto* b = (IMAGE_BASE_RELOCATION*)(IMG + d.VirtualAddress + at);
    if (!b->SizeOfBlock) break;
    auto* w = (WORD*)(b + 1);
    for (DWORD k = 0; k < (b->SizeOfBlock - 8) / 2; k++) {
      if (!(w[k] >> 12)) continue;
      const uint32_t rva = b->VirtualAddress + (w[k] & 0xFFF);
      bool kod = false;
      for (int q = 0; q < nt->FileHeader.NumberOfSections; q++) kod |= rva >= s[q].VirtualAddress && rva < s[q].VirtualAddress + s[q].Misc.VirtualSize && (s[q].Characteristics & IMAGE_SCN_MEM_EXECUTE);
      if (kod) continue;
      auto* yuva = (char**)(IMG + rva);
      for (int i = 0; i < n; i++)
        if (y[i].yeni && *yuva == IMG + y[i].rva) {
          DWORD eski;
          VirtualProtect(yuva, sizeof(void*), PAGE_READWRITE, &eski), *yuva = (char*)y[i].yeni, VirtualProtect(yuva, sizeof(void*), eski, &eski);
        }
    }
    at += b->SizeOfBlock;
  }
}
inline DWORD WINAPI bekci(void*) {
  for (LONG son = -1, n = 0;;) {
    Sleep(500);
    if (g_sira != son) son = g_sira, n = 0;
    else if (++n > 8) printf("TAKILDI %s\n", g_ad), fflush(stdout), ExitProcess(3);
  }
}
inline int calistir(const Deney* d, int nd, const Yer* y, int ny, int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  char* asil = (char*)LoadLibraryA("asil.dll");
  IMG = (char*)LoadLibraryA("kopya.dll");
  if (!asil || !IMG) return printf("DLL yuklenemedi\n"), 2;
  bagla(y, ny);
  CloseHandle(CreateThread(nullptr, 0, bekci, nullptr, 0, nullptr));
  for (int i = argc > 1 ? atoi(argv[1]) : 0; i < nd; i++) {
    g_ad = d[i].ad, g_sira = i + 1;
    printf("BASLA %d %s\n", i, d[i].ad);
    dene(d[i], asil, argc > 2 ? atoi(argv[2]) : 2000);
  }
  printf("BITTI\n");
  return 0;
}
