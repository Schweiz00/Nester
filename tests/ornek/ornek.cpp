// Neşter'in tanıtım ve doğrulama örneği. Kaynağı elimizde olan küçük bir program:
// analiz sonucunu buradaki gerçek kodla karşılaştırıyoruz.
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#define DISA extern "C" __declspec(dllexport) __declspec(noinline)

// ---------------------------------------------------------------- TLS callback
volatile long g_tlsSayac = 0;
static void NTAPI tlsBir(PVOID, DWORD neden, PVOID) {
  if (neden == DLL_PROCESS_ATTACH) InterlockedIncrement(&g_tlsSayac);
}
static void NTAPI tlsIki(PVOID, DWORD neden, PVOID) {
  if (neden == DLL_THREAD_ATTACH) InterlockedExchangeAdd(&g_tlsSayac, 10);
}
#ifdef _WIN64
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:g_tlsTablo")
#pragma const_seg(".CRT$XLF")
extern "C" const PIMAGE_TLS_CALLBACK g_tlsTablo[] = {tlsBir, tlsIki};
#pragma const_seg()
#else
#pragma comment(linker, "/INCLUDE:__tls_used")
#pragma comment(linker, "/INCLUDE:_g_tlsTablo")
#pragma data_seg(".CRT$XLF")
extern "C" PIMAGE_TLS_CALLBACK g_tlsTablo[] = {tlsBir, tlsIki};
#pragma data_seg()
#endif

// ---------------------------------------------------------------- sınıflar
class Hesap {
 public:
  Hesap(int no, double bakiye) : no_(no), bakiye_(bakiye) {}
  virtual ~Hesap() { printf("Hesap %d kapandi\n", no_); }
  virtual double faiz() const { return bakiye_ * 0.01; }
  virtual const char* tur() const { return "normal"; }
  void yatir(double m) {
    if (m > 0) bakiye_ += m;
  }
  bool cek(double m) {
    if (m > bakiye_) return false;
    bakiye_ -= m;
    return true;
  }
  int no() const { return no_; }

 protected:
  int no_;
  double bakiye_;
};

class VadeliHesap : public Hesap {
 public:
  VadeliHesap(int no, double b, int ay) : Hesap(no, b), ay_(ay) {}
  double faiz() const override { return bakiye_ * 0.02 * ay_; }
  const char* tur() const override { return "vadeli"; }
  virtual int kalanGun() const { return ay_ * 30; }

 private:
  int ay_;
};

struct Yazici {
  virtual ~Yazici() = default;
  virtual void yaz(const char* s) = 0;
};
class EkranYazici : public Yazici {
 public:
  void yaz(const char* s) override { printf("[ekran] %s\n", s), adet_++; }

 private:
  int adet_ = 0;
};
class CokluRapor : public VadeliHesap, public EkranYazici {
 public:
  CokluRapor() : VadeliHesap(99, 5000, 3) {}
  const char* tur() const override { return "rapor"; }
  void yaz(const char* s) override {
    EkranYazici::yaz(s);
    EkranYazici::yaz(tur());
  }
};

// ---------------------------------------------------------------- düz fonksiyonlar (decompiler ölçümü)
DISA uint32_t crc32Hesapla(const uint8_t* d, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
  }
  return ~c;
}

DISA int notHarfi(int puan) {
  if (puan >= 85) return 'A';
  if (puan >= 70) return 'B';
  if (puan >= 55) return 'C';
  return 'F';
}

DISA int gunSayisi(int ay, int yil) {
  switch (ay) {
    case 1: case 3: case 5: case 7: case 8: case 10: case 12: return 31;
    case 4: case 6: case 9: case 11: return 30;
    case 2: return (yil % 4 == 0 && yil % 100 != 0) || yil % 400 == 0 ? 29 : 28;
    default: return 0;
  }
}

DISA void kabarcikSirala(int* a, int n) {
  for (int i = 0; i < n - 1; i++)
    for (int j = 0; j < n - 1 - i; j++)
      if (a[j] > a[j + 1]) {
        int t = a[j];
        a[j] = a[j + 1];
        a[j + 1] = t;
      }
}

DISA uint64_t faktoriyel(uint32_t n) { return n < 2 ? 1 : n * faktoriyel(n - 1); }

struct Dugum {
  int deger;
  Dugum* sol;
  Dugum* sag;
};
DISA int agacToplam(const Dugum* d) {
  if (!d) return 0;
  return d->deger + agacToplam(d->sol) + agacToplam(d->sag);
}

DISA double ortalama(const double* v, int n) {
  if (n <= 0) return 0.0;
  double t = 0;
  for (int i = 0; i < n; i++) t += v[i];
  return t / n;
}

DISA int metinAra(const char* s, const char* w) {
  for (int i = 0; s[i]; i++) {
    int j = 0;
    while (w[j] && s[i + j] == w[j]) j++;
    if (!w[j]) return i;
  }
  return -1;
}

DISA int64_t bolmeler(int64_t x, uint32_t y) { return x / 7 + x % 10 + (int64_t)(y / 1000) * 3 - (int64_t)(y % 60); }

DISA uint32_t karistir(uint32_t x) {
  x ^= x >> 16;
  x *= 0x85EBCA6B;
  x = (x << 13) | (x >> 19);
  x ^= x >> 13;
  return x * 0xC2B2AE35;
}

// ---------------------------------------------------------------- Windows işleri
static bool kayitYaz(const wchar_t* ad, const std::string& s) {
  HANDLE h = CreateFileW(ad, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD n = 0;
  BOOL ok = WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
  CloseHandle(h);
  DeleteFileW(ad);
  return ok && n == s.size();
}

static std::string surumOku() {
  HKEY k;
  char buf[128] = {};
  DWORD n = sizeof buf - 1;
  if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &k) == ERROR_SUCCESS) {
    RegQueryValueExA(k, "ProductName", nullptr, nullptr, (BYTE*)buf, &n);
    RegCloseKey(k);
  }
  return buf;
}

static DWORD WINAPI isParcacigi(LPVOID p) {
  int* v = (int*)p;
  for (int i = 0; i < 10; i++) *v += i;
  return 0;
}

int main(int argc, char** argv) {
  printf("Neşter örnek programı, %d argüman\n", argc);
  std::vector<std::unique_ptr<Hesap>> h;
  h.push_back(std::make_unique<Hesap>(1, 100.0));
  h.push_back(std::make_unique<VadeliHesap>(2, 250.0, 6));
  auto r = std::make_unique<CokluRapor>();
  r->yaz("merhaba");
  for (auto& x : h) {
    x->yatir(50);
    printf("%d %s %.2f\n", x->no(), x->tur(), x->faiz());
  }
  h.push_back(std::move(r));
  int a[] = {5, 3, 9, 1, 7, 2};
  kabarcikSirala(a, 6);
  for (int v : a) printf("%d ", v);
  printf("\n%08X %c %d %llu\n", crc32Hesapla((const uint8_t*)"123456789", 9), notHarfi(argc * 60), gunSayisi(2, 2024), faktoriyel(10));
  Dugum s1{2, nullptr, nullptr}, s2{3, nullptr, nullptr}, kok{1, &s1, &s2};
  double d[] = {1.5, 2.5, 4.0};
  printf("%d %.3f %d %lld %08X\n", agacToplam(&kok), ortalama(d, 3), metinAra(argv[0], ".exe"), bolmeler(-12345, 98765), karistir(42));
  int sayi = 0;
  if (HANDLE t = CreateThread(nullptr, 0, isParcacigi, &sayi, 0, nullptr)) {
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
  }
  wchar_t yol[MAX_PATH + 32];
  GetTempPathW(MAX_PATH, yol);
  wcscat_s(yol, L"nester_ornek.tmp");
  printf("%d %ld %d %s\n", sayi, g_tlsSayac, (int)kayitYaz(yol, "gizli not"), surumOku().c_str());
  return 0;
}
