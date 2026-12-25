// Sanallaştırma örneği: sonucu yalnız girdisine bağlı küçük fonksiyonlar. VMProtect gibi bir koruyucudan geçirilir,
// programın geri çevirdiği C derlenip buradaki asıl fonksiyonlarla karşılaştırılır (tests/sanal/dene.py).
//   cl /LD /O2 sanal.cpp
#include <windows.h>

#include <intrin.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#define DISA extern "C" __declspec(dllexport) __declspec(noinline)

static const u32 kTablo[8] = {0x1F3A5C77, 0x9E3779B9, 0x00C0FFEE, 0xDEADBEEF, 0x12345678, 0x0BADF00D, 0xCAFEBABE, 0x5A5A5A5A};
static u32 gSayac = 7;

// Dallanmasız hesap
DISA u32 karis(u32 a, u32 b) {
  a ^= _rotl(b, 7);
  a = a * 0x9E3779B1u + (b >> 3);
  b -= a & 0x00FF00FF;
  a |= b << 5;
  return a ^ ~b;
}
// İşaretli ve işaretsiz karşılaştırmalar
DISA int isaret(int x, u32 y) {
  if (x < 0) return y > 100 ? -1 : -2;
  if (x == 0) return 0;
  if ((u32)x <= y) return 5;
  return x > 1000 ? 3 : 4;
}
// Bellekten okuyan döngü
DISA u32 topla(const u32* p, u32 n) {
  u32 t = 0;
  for (u32 i = 0; i < n; i++) t += p[i] ^ i;
  return t;
}
// İç içe döngü
DISA u32 crc32(const u8* p, u32 n) {
  u32 c = 0xFFFFFFFF;
  for (u32 i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320 : c >> 1;
  }
  return ~c;
}
// 64 bit çarpma, bölme, kalan
DISA u64 bolum(u64 a, u64 b) {
  u64 q = a / (b | 1), r = a % (b | 1);
  return q * 3 + (r ^ b);
}
DISA int isaretli_bolum(int a, int b) { return b ? a / b + a % b : a >> 3; }
// Atlama tablosu
DISA u32 secim(u32 k, u32 v) {
  switch (k) {
    case 0: return v + 11;
    case 1: return v * 3;
    case 2: return v ^ 0x55AA;
    case 3: return v >> 2;
    case 4: return ~v;
    case 5: return v - 1000;
    case 6: return v << 4;
    default: return 0;
  }
}
// Başka fonksiyon çağrısı
DISA u32 zincir(u32 a, u32 b) {
  const u32 x = karis(a, b);
  if (x & 1) return karis(x, a) + 1;
  return x ^ (u32)isaret((int)a, b);
}
DISA u32 ozyineleme(u32 n) { return n < 2 ? 1 : ozyineleme(n - 1) * n + ozyineleme(n - 2); }
// Belleğe yazan döngü
DISA void sifrele(u8* p, u32 n, u8 key) {
  for (u32 i = 0; i < n; i++) p[i] = (u8)((p[i] ^ key) + i), key = (u8)(key * 5 + 1);
}
// Yığında dizi
DISA u32 yerel(u32 seed) {
  u32 a[16];
  for (int i = 0; i < 16; i++) a[i] = seed = seed * 1664525 + 1013904223;
  u32 t = 0;
  for (int i = 0; i < 16; i++) t = _rotl(t, 3) ^ a[(i * 7) & 15];
  return t;
}
// Sabit tablo ve genel değişken
DISA u32 genel(u32 i) {
  gSayac = gSayac * 13 + i;
  return kTablo[i & 7] + gSayac;
}
// Windows API çağrıları
DISA int api(const char* s, int k) {
  const int n = lstrlenA(s);
  return n > 3 ? MulDiv(n, k, 7) : lstrcmpiA(s, "abc");
}
// Parola denetimi: sabit metin, erken çıkış
DISA int parola(const char* s) {
  static const char dogru[] = "Nester-2026!";
  for (int i = 0; i < 12; i++)
    if ((s[i] ^ 0x21) != (dogru[i] ^ 0x21)) return 0;
  return s[12] == 0;
}
// Ondalık sayılar
DISA double ondalik(double a, double b) { return a > b ? (a - b) * 0.5 : a * b + 1.25; }
// 8 ve 16 bitlik hesap
DISA u16 dar(u8 a, u16 b) {
  a = (u8)(a + 200);
  b = (u16)(b - a);
  return (u16)(a > 100 ? b * 3 : b ^ 0xF0F0);
}
// Elde ve koşullu taşıma
DISA u64 genis(u64 a, u64 b, u64* ust) {
  u64 alt;
  const u8 e = _addcarry_u32(0, (u32)a, (u32)b, (u32*)&alt);
  _addcarry_u32(e, (u32)(a >> 32), (u32)(b >> 32), (u32*)&alt + 1);
  *ust = a > b ? a : b;
  return alt;
}
// Yapı alanları ve işaretçi
struct Kayit {
  int id;
  u16 tur;
  u8 bayrak;
  Kayit* sonraki;
};
DISA int liste(const Kayit* k, int id) {
  int n = 0;
  while (k) {
    if (k->id == id && (k->bayrak & 4)) return n * 100 + k->tur;
    k = k->sonraki, n++;
  }
  return -1;
}
