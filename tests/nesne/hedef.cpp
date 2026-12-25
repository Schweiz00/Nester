// Nesne dosyası denemesi: aynı kaynaktan .obj, .lib ve .dll çıkar; üçünde de aynı fonksiyonlar aynı C koduna dönmeli
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define DISA __declspec(dllexport)

extern "C" int disKaynak;                 // başka dosyada
extern "C" int disIslem(int a, int b);    // başka dosyada
extern "C" DISA int sayac;
int sayac = 3;
static const char* const gunler[] = {"pazartesi", "sali", "carsamba", "persembe", "cuma"};
static double oranlar[4] = {1.5, 2.25, 3.0, 4.75};

struct DISA Nokta {
  int x, y;
  double agirlik;
  Nokta(int a, int b);
  virtual ~Nokta();
  virtual int uzaklik(const Nokta& o) const;
  int tasi(int dx, int dy);
  double olcekle(double k, float s);
  static int toplam(const Nokta* p, int n);
};

Nokta::Nokta(int a, int b) : x(a), y(b), agirlik(a * 0.5) { sayac++; }
Nokta::~Nokta() { sayac--; }
int Nokta::uzaklik(const Nokta& o) const {
  const int a = x - o.x, b = y - o.y;
  return a * a + b * b;
}
int Nokta::tasi(int dx, int dy) {
  x += dx, y += dy;
  return disIslem(x, y) + disKaynak;
}
double Nokta::olcekle(double k, float s) { return agirlik = agirlik * k + s; }
int Nokta::toplam(const Nokta* p, int n) {
  int t = 0;
  for (int i = 0; i < n; i++) t += p[i].x * p[i].y;
  return t;
}

extern "C" DISA const char* gun(unsigned n) { return n < 5 ? gunler[n] : "yok"; }
extern "C" DISA double oran(int i, double x) { return oranlar[i & 3] * x + 0.125; }

extern "C" DISA int secim(int tur, int a, int b) {
  switch (tur) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a * b;
    case 3: return b ? a / b : 0;
    case 4: return a & b;
    case 5: return a | b;
    case 6: return a ^ b;
    case 7: printf("bilinmeyen %d\n", a); return -1;
    default: return tur;
  }
}

extern "C" DISA int dosyaYaz(const char* yol, const char* metin) {
  HANDLE h = CreateFileA(yol, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return GetLastError();
  DWORD n = 0;
  WriteFile(h, metin, (DWORD)strlen(metin), &n, nullptr);
  CloseHandle(h);
  return n == strlen(metin) ? 0 : -1;
}

extern "C" DISA int koru(int* p) {
  __try {
    return *p + sayac;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION) {
    return -7;
  }
}

DISA int kopyala(wchar_t* to, const wchar_t* from, unsigned __int64 n) {
  unsigned __int64 i = 0;
  while (i < n && from[i]) to[i] = from[i], i++;
  to[i] = 0;
  return (int)i;
}

DISA Nokta* yap(int a) { return new Nokta(a, disIslem(a, 2)); }
