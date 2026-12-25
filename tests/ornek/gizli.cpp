// Şifreli metin testi için örnek: zararlı yazılımlarda sık görülen gizleme biçimlerinin zararsız birer kopyası.
// Program yalnızca metinleri çözüp ekrana yazar.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#define YALIN __declspec(noinline)

// 1. Tek bayt xor, sonucu tampona yazar
YALIN void xorCoz(const unsigned char* s, char* d, int n, unsigned char k) {
  for (int i = 0; i < n; i++) d[i] = (char)(s[i] ^ k);
  d[n] = 0;
}
// 2. Anahtarı dönen xor, yer ayırıp adresini döndürür
static const unsigned char anahtar[] = {0x13, 0x37, 0xC0, 0xDE, 0x5A};
YALIN char* donenCoz(const unsigned char* s, int n) {
  char* d = (char*)malloc((size_t)n + 1);
  if (!d) return nullptr;
  for (int i = 0; i < n; i++) d[i] = (char)((s[i] ^ anahtar[i % 5]) - (i & 3));
  d[n] = 0;
  return d;
}
// 3. Numarayla istenen metin: tablodan çözer, wchar_t
static const unsigned short tablo[3][14] = {{0x6D ^ 0x55, 0x61 ^ 0x55, 0x6C ^ 0x55, 0x77 ^ 0x55, 0x61 ^ 0x55, 0x72 ^ 0x55, 0x65 ^ 0x55, 0x2E ^ 0x55, 0x65 ^ 0x55, 0x78 ^ 0x55, 0x65 ^ 0x55, 0x55},
                                            {0x63 ^ 0x55, 0x6F ^ 0x55, 0x6E ^ 0x55, 0x66 ^ 0x55, 0x69 ^ 0x55, 0x67 ^ 0x55, 0x2E ^ 0x55, 0x64 ^ 0x55, 0x61 ^ 0x55, 0x74 ^ 0x55, 0x55},
                                            {0x74 ^ 0x55, 0x65 ^ 0x55, 0x73 ^ 0x55, 0x74 ^ 0x55, 0x20 ^ 0x55, 0x76 ^ 0x55, 0x65 ^ 0x55, 0x72 ^ 0x55, 0x69 ^ 0x55, 0x73 ^ 0x55, 0x69 ^ 0x55, 0x55}};
static wchar_t cozulen[16];
YALIN const wchar_t* numaraCoz(int k) {
  int i = 0;
  do cozulen[i] = (wchar_t)(tablo[k][i] ^ 0x55);
  while (cozulen[i++]);
  return cozulen;
}
// 4. RC4
YALIN void rc4(unsigned char* v, int n, const char* key) {
  unsigned char s[256];
  const int kn = (int)strlen(key);
  for (int i = 0; i < 256; i++) s[i] = (unsigned char)i;
  for (int i = 0, j = 0; i < 256; i++) {
    j = (j + s[i] + key[i % kn]) & 255;
    unsigned char t = s[i];
    s[i] = s[j], s[j] = t;
  }
  for (int k = 0, i = 0, j = 0; k < n; k++) {
    i = (i + 1) & 255, j = (j + s[i]) & 255;
    unsigned char t = s[i];
    s[i] = s[j], s[j] = t;
    v[k] ^= s[(s[i] + s[j]) & 255];
  }
}
// "http://ornek.test/guncelle" -> anahtar "gizli"
static unsigned char adres[] = {0xC3, 0x18, 0x53, 0x0A, 0x23, 0xBA, 0xD7, 0xE1, 0xD8, 0x2A, 0x07, 0x5F, 0xEB, 0x5B, 0xDE, 0x65, 0x44, 0xE5, 0xF5, 0xEC, 0xA0, 0x63, 0xCF, 0x38, 0x16, 0x54};

// 5. API adını özetinden bulan kod: yalnız sayıları karşılaştırır
YALIN unsigned ozet(const char* s) {
  unsigned h = 0x1505;
  while (*s) h = ((h << 5) + h) ^ (unsigned char)*s++;
  return h;
}
YALIN unsigned ror13(const char* s) {
  unsigned h = 0;
  while (*s) h = (h >> 13 | h << 19) + (unsigned char)*s++;
  return h;
}
YALIN int hangiApi(const char* ad) {
  switch (ror13(ad)) {
    case 0xEC0E4E8E: return 1;  // LoadLibraryA
    case 0x7C0DFCAA: return 2;  // GetProcAddress
    case 0x91AFCA54: return 3;  // VirtualAlloc
  }
  return 0;
}

// 6. Yığında kurulup aynı fonksiyonun içinde çözülen metin
YALIN void yerinde() {
  volatile char t[] = {'k' ^ 7, 'e' ^ 7, 'r' ^ 7, 'n' ^ 7, 'e' ^ 7, 'l' ^ 7, '3' ^ 7, '2' ^ 7, '.' ^ 7, 'd' ^ 7, 'l' ^ 7, 'l' ^ 7, 7};
  char s[13];
  for (int i = 0; i < 13; i++) s[i] = (char)(t[i] ^ 7);
  printf("%p\n", (void*)GetModuleHandleA(s));
}

// 7. std::string döndüren çözücü
YALIN std::string metinCoz(const char* s, char k) {
  std::string r;
  for (; *s; s++) r += (char)(*s - k);
  return r;
}

int main(int argc, char** argv) {
  static const unsigned char a[] = {0x17, 0x3F, 0x28, 0x32, 0x3B, 0x38, 0x3B, 0x7A, 0x3E, 0x2F, 0x34, 0x23, 0x3B};  // xor 0x5A
  static const unsigned char b[] = {0x39, 0x37, 0x3E, 0x74, 0x3F, 0x22, 0x3F, 0x7A, 0x75, 0x39, 0x7A, 0x3E, 0x33, 0x28};
  char d[64];
  xorCoz(a, d, 13, 0x5A), puts(d);
  xorCoz(b, d, 14, 0x5A), puts(d);
  static const unsigned char c[] = {0x40, 0x67, 0x88, 0x89, 0x0D, 0x51, 0x63, 0x88, 0x82, 0x0A, 0x67, 0x46, 0xA5, 0xB2, 0x04, 0x46, 0x42, 0xAF};
  if (char* p = donenCoz(c, 18)) puts(p), free(p);
  for (int i = 0; i < 3; i++) wprintf(L"%s\n", numaraCoz(i));
  _putws(numaraCoz(0)), _putws(numaraCoz(1)), _putws(numaraCoz(2));
  rc4(adres, (int)sizeof adres, "gizli"), printf("%.*s\n", (int)sizeof adres, (char*)adres);
  yerinde();
  puts(metinCoz("nfslfa", 1).c_str()), puts(metinCoz("tvodvdv!tjoftj", 1).c_str());
  printf("%u %d\n", ozet(argv[0]), hangiApi(argc > 1 ? argv[1] : "LoadLibraryA"));
  return 0;
}
