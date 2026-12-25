// Hata yakalama örnekleri: C++ try/catch, yerel nesne temizliği, __try/__except, __finally, hata ayıklayıcı tuzağı.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

__declspec(noinline) int bol(int a, int b) {
  if (!b) throw std::runtime_error("sifira bolme");
  if (a < 0) throw a;
  return a / b;
}

struct Kayit {
  char* veri;
  explicit Kayit(size_t n) : veri(new char[n]) { std::strcpy(veri, "kayit"); }
  ~Kayit() { std::puts("kayit silindi"); delete[] veri; }
};

__declspec(noinline) int guvenliBol(int a, int b) {
  Kayit k(32);
  try {
    return bol(a, b) + (int)std::strlen(k.veri);
  } catch (const std::exception& e) {
    std::printf("hata: %s\n", e.what());
    return -1;
  } catch (int n) {
    std::printf("eksi sayi: %d\n", n);
    return n;
  } catch (...) {
    std::puts("bilinmeyen");
  }
  return -2;
}

__declspec(noinline) int icIce(int a) {
  int adim = 0;
  try {
    adim = 1;
    try {
      adim = 2;
      if (bol(a, a - 5) > 3) adim = 3;
    } catch (const std::logic_error&) {
      adim = 4;
    }
    adim += bol(a, 1);
  } catch (const std::runtime_error&) {
    adim += 100;
  }
  return adim;
}

// Hata ayıklayıcı varsa int3'ü o yakalar, __except hiç çalışmaz
__declspec(noinline) bool ayiklayiciTuzagi() {
  bool var = true;
  __try {
    __debugbreak();
  } __except (GetExceptionCode() == EXCEPTION_BREAKPOINT ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    var = false;
  }
  return var;
}

__declspec(noinline) int guvenliOku(const int* p) {
  __try {
    return *p;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    std::printf("okunamadi: %p\n", (const void*)p);
    return -1;
  }
}

__declspec(noinline) DWORD kilitliIs(CRITICAL_SECTION* cs, const char* ad) {
  DWORD boy = 0;
  EnterCriticalSection(cs);
  __try {
    HANDLE h = CreateFileA(ad, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      boy = GetFileSize(h, nullptr);
      CloseHandle(h);
    }
  } __finally {
    LeaveCriticalSection(cs);
  }
  return boy;
}

int main(int argc, char** argv) {
  std::printf("%d %d %d\n", guvenliBol(10, argc), guvenliBol(-3, 1), guvenliBol(5, argc - 1));
  std::printf("%d %d\n", icIce(argc), icIce(5));
  std::printf("ayiklayici: %d\n", (int)ayiklayiciTuzagi());
  std::printf("oku: %d %d\n", guvenliOku(&argc), guvenliOku((const int*)(size_t)(argc * 8)));
  CRITICAL_SECTION cs;
  InitializeCriticalSection(&cs);
  std::printf("boy: %lu\n", kilitliIs(&cs, argv[0]));
  return 0;
}
