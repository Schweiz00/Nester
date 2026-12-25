// Elle düzeltme denemesinin hedefi: ortadan bölünebilen, geri dönmeyen, kod bölümünde veri taşıyan bir program
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#define YAZ __declspec(noinline)

volatile int g = 3;

// Kod bölümünde duran veri: başı bir fonksiyonunkine benzer, içinde metin vardır
#pragma section(".text", read, execute)
__declspec(allocate(".text")) extern const unsigned char tablo[80] = {
    0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x53, 0x56, 0x57, 0x33, 0xDB, 0x33, 0xF6, 0x8B, 0x45, 0x08, 0x85, 0xC0, 0x74, 0x10, 0x5F, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC3, 0x90, 0x90, 0x90, 0x90, 0x90,
    'k', 'o', 'd', 'd', 'a', 'k', 'i', ' ', 'g', 'i', 'z', 'l', 'i', ' ', 'm', 'e', 't', 'i', 'n', 0, 0x55, 0x8B, 0xEC, 0x5D, 0xC3, 0, 0, 0};

YAZ int topla(int a, int b) { return a * 3 + b + g; }

YAZ int uzun(int n) {
  int r = 0, i;
  for (i = 0; i < n; i++) r += topla(i, n);
  if (r > 100) {
    puts("cok geldi");
    r -= topla(r, 100);
    if (r & g) puts("tek kaldi");
  } else
    puts("az geldi");
  return r ^ g;
}

YAZ void bitir(const char* s) {
  puts(s);
  ExitProcess(7);
}

YAZ void belki(int k) {
  if (k > g) ExitProcess(k);
  puts("belki dondu");
}

YAZ int bak(int k) { return tablo[k & 31] + g; }

YAZ int once(int k) {
  belki(k);
  puts("belkiden sonra");
  return k * g;
}

YAZ int sonra(int k) {
  if (k == g) bitir("bitti");
  puts("bitirden sonra");
  return k + g;
}

// Kendiliğinden doğru çıkması gereken: istisna işleyicisi ud2'nin ardından sürdürür
LONG CALLBACK surdur(EXCEPTION_POINTERS* e) {
#ifdef _WIN64
  e->ContextRecord->Rip += 2;
#else
  e->ContextRecord->Eip += 2;
#endif
  return EXCEPTION_CONTINUE_EXECUTION;
}
YAZ void tuzak(void) {
  void* h = AddVectoredExceptionHandler(1, surdur);
  __ud2();
  puts("tuzaktan sonra");
  RemoveVectoredExceptionHandler(h);
}

int main(int argc, char** argv) {
  int r = uzun(argc + 4) + bak(argc);
  tuzak();
  (void)argv;
  r += once(argc - 1);
  r += sonra(argc + 7);
  printf("%d\n", r);
  return r & 1;
}
