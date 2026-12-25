// Yama testinin hedefi: davranışı değiştirilecek küçük program
#include <stdio.h>
#define F __declspec(dllexport) __declspec(noinline)
int tablo[4] = {3, 5, 7, 11};
int sayac;
const char* const acikMetni = "ACIK";
F int lisans(const char* k) {
  unsigned t = 0;
  while (*k) t = t * 31 + (unsigned char)*k++;
  return t == 0x1234567u;
}
F int __stdcall ucgen(int a, int b, int c) { return a + b > c && a + c > b && b + c > a ? tablo[a & 3] : -1; }
F int deger(int i) { return tablo[i & 3]; }
F void yaz(const char* s) { puts(s); }
F void acildi(const char* k) { yaz(acikMetni); sayac += *k; }
F void kapali(void) { yaz("KILITLI"); sayac--; }
F int sinama(int argc, char** argv) {
  const char* k = argc > 1 ? argv[1] : "yok";
  if (lisans(k)) acildi(k);
  else kapali();
  printf("%d %d %d\n", ucgen(3, 4, 5), ucgen(1, 1, 9), deger(2));
  return 0;
}
int main(int argc, char** argv) { return sinama(argc, argv); }
