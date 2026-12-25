// Doğrulama işlevleri: her biri DLL'den dışa verilir, bizim çözücümüzle C'ye çevrilir, yeniden derlenir ve özgün
// kodla aynı girdilerde karşılaştırılır. D("...") içindeki harfler parametrelerin nasıl üretileceğini söyler:
//   i/u int, l/L 64 bit, c char, h short, z 0..7, n 0..24, N 1..24, y yıl, d double, f float
//   s metin, w geniş metin, b rastgele bayt tamponu, D double dizisi, F float dizisi, o sıfırlanmış çıktı tamponu, p int(*)(int)
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <intrin.h>

#define D(spec) extern "C" __declspec(dllexport)
#define ICERIDE static __declspec(noinline)
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i64 = int64_t;

// ---------------------------------------------------------------- tamsayılar
D("ii") int topla(int a, int b) { return a + b * 3 - 7; }
D("ii") int carpBol(int a, int b) { return (a * b) / (b & 0xFF | 1) + a % 7; }
D("uu") u32 isaretsizBol(u32 a, u32 b) { return a / (b | 1) + a % 10 + b / 7; }
D("ll") i64 bol64(i64 a, i64 b) { return a / (b & 0xFFFF | 1) - b % 1000; }
D("LL") u64 mod64(u64 a, u64 b) { return a % (b | 1) + a / 10 + b / 1000000007ull; }
D("ii") int kaydir(int a, int n) { return (a << (n & 31)) ^ (a >> (n & 15)) ^ (int)((u32)a >> (n & 7)); }
D("li") i64 kaydir64(i64 a, int n) { return (a << (n & 63)) ^ (a >> (n & 31)) ^ (i64)((u64)a >> (n & 15)); }
D("ui") u32 dondur(u32 a, int n) { return _rotl(a, n & 31) + _rotr(a, 7); }
D("u") int bitSay(u32 a) {
  int n = 0;
  while (a) a &= a - 1, n++;
  return n;
}
D("u") u32 bitTersle(u32 a) {
  a = (a >> 1 & 0x55555555) | (a & 0x55555555) << 1;
  a = (a >> 2 & 0x33333333) | (a & 0x33333333) << 2;
  a = (a >> 4 & 0x0F0F0F0F) | (a & 0x0F0F0F0F) << 4;
  a = (a >> 8 & 0x00FF00FF) | (a & 0x00FF00FF) << 8;
  return a >> 16 | a << 16;
}
D("i") int mutlak(int a) { return a < 0 ? -a : a; }
D("iii") int sikistir(int a, int lo, int hi) { return a < lo ? lo : a > hi ? hi : a; }
D("i") int isaret(int a) { return (a > 0) - (a < 0); }
D("ii") int ortasi(int a, int b) { return (a + b) / 2; }
D("ii") int ebob(int a, int b) {
  a = a < 0 ? -a & 0xFFFFF : a & 0xFFFFF, b &= 0xFFFFF;
  while (b) {
    const int t = a % b;
    a = b, b = t;
  }
  return a;
}
D("uuu") u32 usMod(u32 t, u32 u, u32 m) {
  m = m & 0xFFFF | 1;
  u &= 0xFFFF;
  u64 r = 1, b = t % m;
  while (u) {
    if (u & 1) r = r * b % m;
    b = b * b % m, u >>= 1;
  }
  return (u32)r;
}
D("u") int collatz(u32 a) {
  a = a % 5000 + 1;
  int n = 0;
  while (a != 1 && n < 400) a = a & 1 ? 3 * a + 1 : a / 2, n++;
  return n;
}
D("u") bool asalMi(u32 a) {
  a %= 100000;
  if (a < 2) return false;
  if (a % 2 == 0) return a == 2;
  for (u32 i = 3; i * i <= a; i += 2)
    if (a % i == 0) return false;
  return true;
}
D("i") u64 fibonacci(int n) {
  n &= 63;
  u64 a = 0, b = 1;
  for (int i = 0; i < n; i++) {
    const u64 t = a + b;
    a = b, b = t;
  }
  return a;
}
D("i") u64 faktoriyel(int n) { return (n & 15) < 2 ? 1 : (n & 15) * faktoriyel((n & 15) - 1); }
D("zz") int ackermann(int m, int n) {
  m &= 1;
  if (!m) return n + 1;
  if (!n) return ackermann(m - 1, 1);
  return ackermann(m - 1, ackermann(m, n - 1));
}
D("iiii") int kosulZinciri(int a, int b, int c, int d) {
  if ((a > b && c < d) || (a == c && b != d) || !(a & 4)) return 1;
  if (a < 0 || (b > 100 && c > 100) || d == 5) return 2;
  return a > d ? 3 : b > c ? 4 : 5;
}
D("i") int yogunSecim(int a) {
  switch (a & 15) {
    case 0: return 10;
    case 1: return 21;
    case 2: a += 5;
    case 3: return a * 2;
    case 4: case 5: case 6: return -a;
    case 9: return a ^ 0x55;
    case 12: return a >> 3;
    default: return 0;
  }
}
D("i") int seyrekSecim(int a) {
  switch (a % 2000) {
    case -5: return 1;
    case 7: return 2;
    case 100: return 3;
    case 101: return 4;
    case 999: return 5;
    case 1500: return 6;
    default: return a % 3;
  }
}
D("iiii") u32 paketle(int r, int g, int b, int a) { return (u32)(u8)a << 24 | (u32)(u8)r << 16 | (u32)(u8)g << 8 | (u8)b; }
D("uo") void coz(u32 v, int* c) { c[0] = v >> 24, c[1] = v >> 16 & 255, c[2] = v >> 8 & 255, c[3] = v & 255; }
D("c") int hexDeger(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
D("cc") char buyuk(char c, char d) { return c >= 'a' && c <= 'z' ? c - 32 : d; }
D("hh") short kisa(short a, short b) { return (short)(a * b + (a >> 3) - (u16)b / 5); }
D("cc") int bayt(signed char a, u8 b) { return (signed char)(a + b) * 3 + (u8)(a - b) - (a > b); }
D("iii") int sabitBol(int a, int b, int c) { return a / 3 + a / 5 - b / 7 + b / 10 + c / 100 - c / -3 + a / 1000 + b / 16 + c % 8; }
D("uu") u32 sabitBolU(u32 a, u32 b) { return a / 3 + a / 7 + a / 10 + b / 641 + b / 1000 + a % 13 + b / 32; }
D("l") i64 sabitBol64(i64 a) { return a / 10 + a / 3 - a / 1000 + a % 7 + a / 64; }
D("L") u64 sabitBolU64(u64 a) { return a / 10 + a / 3 + a % 1000000007 + a / 7; }
D("uu") u32 doygunTopla(u32 a, u32 b) {
  const u32 c = a + b;
  return c < a ? 0xFFFFFFFF : c;
}
D("LLLo") bool topla128(u64 a, u64 b, u64 c, u64* r) {
  r[0] = a + b;
  r[1] = c + (r[0] < a);
  return r[1] < c;
}
D("iiu") i64 karisikGenislik(int a, int b, u32 c) { return (i64)a * b + c - (u16)a + (signed char)b; }
D("ii") bool tasmaVar(int a, int b) {
  const i64 c = (i64)a * b;
  return c != (int)c;
}
D("L") int ilkBit(u64 a) {
  for (int i = 0; i < 64; i++)
    if (a >> i & 1) return i;
  return -1;
}
D("i") int basamakTopla(int a) {
  int r = 0;
  do r += a % 10, a /= 10;
  while (a);
  return r;
}
D("uu") int hamming(u32 a, u32 b) {
  int n = 0;
  for (u32 x = a ^ b; x; x >>= 1) n += x & 1;
  return n;
}
D("i") int esik(int a) { return (a >= 10) + (a >= 20) * 2 + (a <= -7) * 4 + (a != 3) * 8; }
D("uu") u32 gray(u32 a, u32 b) {
  a ^= a >> 1;
  for (int i = 16; i; i >>= 1) b ^= b >> i;
  return a - b;
}

// ---------------------------------------------------------------- metin ve bellek
D("s") int uzunluk(const char* s) {
  const char* p = s;
  while (*p) p++;
  return (int)(p - s);
}
D("os") char* kopyala(char* d, const char* s) {
  char* r = d;
  while ((*d++ = *s++) != 0) {}
  return r;
}
D("s") void tersCevir(char* s) {
  int i = 0, j = (int)strlen(s) - 1;
  while (i < j) {
    const char t = s[i];
    s[i++] = s[j], s[j--] = t;
  }
}
D("ss") int karsilastir(const char* a, const char* b) {
  while (*a && *a == *b) a++, b++;
  return (u8)*a - (u8)*b;
}
D("sc") const char* harfBul(const char* s, char c) {
  for (; *s; s++)
    if (*s == c) return s;
  return nullptr;
}
D("ss") int altMetin(const char* a, const char* b) {
  for (int i = 0; a[i]; i++) {
    int k = 0;
    while (b[k] && a[i + k] == b[k]) k++;
    if (!b[k]) return i;
  }
  return -1;
}
D("s") int sayiOku(const char* s) {
  int r = 0, g = 1;
  while (*s == ' ' || *s == '\t') s++;
  if (*s == '-') g = -1, s++;
  else if (*s == '+') s++;
  for (; *s >= '0' && *s <= '9'; s++) r = r * 10 + (*s - '0');
  return r * g;
}
D("io") int sayiYaz(int v, char* o) {
  char t[16];
  int n = 0, k = 0;
  u32 u = v < 0 ? 0u - (u32)v : (u32)v;
  do t[n++] = (char)('0' + u % 10), u /= 10;
  while (u);
  if (v < 0) o[k++] = '-';
  while (n) o[k++] = t[--n];
  o[k] = 0;
  return k;
}
D("uo") void hexYaz(u32 v, char* o) {
  static const char h[] = "0123456789ABCDEF";
  for (int i = 7; i >= 0; i--, v >>= 4) o[i] = h[v & 15];
  o[8] = 0;
}
D("s") int kelimeSay(const char* s) {
  int n = 0;
  bool in = false;
  for (; *s; s++) {
    if (*s == ' ' || *s == ',' || *s == '.') in = false;
    else if (!in) in = true, n++;
  }
  return n;
}
D("s") void buyukHarf(char* s) {
  for (; *s; s++)
    if (*s >= 'a' && *s <= 'z') *s -= 32;
}
D("bcn") void doldur(u8* p, char c, int n) {
  for (int i = 0; i < n; i++) p[i] = (u8)(c + i);
}
D("bbn") void aktar(u32* d, const u32* s, int n) {
  while (n--) *d++ = *s++;
}
D("bz") void kaydirBellek(u8* p, int k) {
  for (int i = 40; i-- > 0;) p[i + k] = p[i];
}
D("bn") int topDizi(const int* a, int n) {
  int r = 0;
  for (int i = 0; i < n; i++) r += a[i];
  return r;
}
D("bN") int enBuyuk(const int* a, int n) {
  int r = a[0];
  for (int i = 1; i < n; i++)
    if (a[i] > r) r = a[i];
  return r;
}
D("bn") i64 topKisa(const short* a, int n) {
  i64 r = 0;
  for (int i = 0; i < n; i++) r += a[i] * (i & 1 ? -1 : 1);
  return r;
}
D("bn") void kabarcik(int* a, int n) {
  for (int i = 0; i + 1 < n; i++)
    for (int j = 0; j + 1 < n - i; j++)
      if (a[j] > a[j + 1]) {
        const int t = a[j];
        a[j] = a[j + 1], a[j + 1] = t;
      }
}
D("bn") void araya(u32* a, int n) {
  for (int i = 1; i < n; i++) {
    const u32 v = a[i];
    int j = i - 1;
    while (j >= 0 && a[j] > v) a[j + 1] = a[j], j--;
    a[j + 1] = v;
  }
}
ICERIDE void hizliSirala(int* a, int lo, int hi) {
  if (lo >= hi) return;
  const int p = a[(lo + hi) / 2];
  int i = lo, j = hi;
  while (i <= j) {
    while (a[i] < p) i++;
    while (a[j] > p) j--;
    if (i <= j) {
      const int t = a[i];
      a[i++] = a[j], a[j--] = t;
    }
  }
  hizliSirala(a, lo, j), hizliSirala(a, i, hi);
}
D("bn") void hizli(int* a, int n) { hizliSirala(a, 0, n - 1); }
D("bn") void yiginSirala(int* a, int n) {
  auto it = [&](int k, int m) {
    for (;;) {
      int c = 2 * k + 1;
      if (c >= m) return;
      if (c + 1 < m && a[c] < a[c + 1]) c++;
      if (a[k] >= a[c]) return;
      const int t = a[k];
      a[k] = a[c], a[c] = t, k = c;
    }
  };
  for (int i = n / 2 - 1; i >= 0; i--) it(i, n);
  for (int i = n - 1; i > 0; i--) {
    const int t = a[0];
    a[0] = a[i], a[i] = t;
    it(0, i);
  }
}
D("bni") int ikiliAra(int* a, int n, int v) {
  for (int i = 0; i < n; i++) a[i] = i * 7;
  v &= 255;
  int lo = 0, hi = n - 1;
  while (lo <= hi) {
    const int m = lo + (hi - lo) / 2;
    if (a[m] == v) return m;
    if (a[m] < v) lo = m + 1;
    else hi = m - 1;
  }
  return ~lo;
}
D("bbo") void matrisCarp(const int* a, const int* b, int* c) {
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++) {
      int t = 0;
      for (int k = 0; k < 4; k++) t += a[i * 4 + k] * b[k * 4 + j];
      c[i * 4 + j] = t;
    }
}
u32 g_crc[256];
D("bn") u32 crc32(const u8* p, int n) {
  if (!g_crc[1])
    for (u32 i = 0; i < 256; i++) {
      u32 c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
      g_crc[i] = c;
    }
  u32 c = ~0u;
  while (n-- > 0) c = g_crc[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
D("bn") u32 fnv(const u8* p, int n) {
  u32 h = 2166136261u;
  for (int i = 0; i < n; i++) h = (h ^ p[i]) * 16777619;
  return h;
}
D("s") u32 djb2(const char* s) {
  u32 h = 5381;
  while (*s) h = h * 33 + *s++;
  return h;
}
D("bn") u32 adler32(const u8* p, int n) {
  u32 a = 1, b = 0;
  for (int i = 0; i < n; i++) a = (a + p[i]) % 65521, b = (b + a) % 65521;
  return b << 16 | a;
}
D("bnbN") void rc4(u8* d, int n, const u8* k, int kn) {
  u8 s[256];
  for (int i = 0; i < 256; i++) s[i] = (u8)i;
  int j = 0;
  for (int i = 0; i < 256; i++) {
    j = (j + s[i] + k[i % kn]) & 255;
    const u8 t = s[i];
    s[i] = s[j], s[j] = t;
  }
  int x = 0, y = 0;
  for (int i = 0; i < n; i++) {
    x = (x + 1) & 255, y = (y + s[x]) & 255;
    const u8 t = s[x];
    s[x] = s[y], s[y] = t;
    d[i] ^= s[(s[x] + s[y]) & 255];
  }
}
D("o") void gizliMetin(char* o) {
  static const u8 g[] = {0x1B, 0x34, 0x2F, 0x2B, 0x33, 0x7A, 0x37, 0x3F, 0x2E, 0x33, 0x34, 0x5A};
  for (int i = 0; i < 12; i++) o[i] = (char)(g[i] ^ 0x5A);
}
D("bno") int base64(const u8* p, int n, char* o) {
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int k = 0;
  for (int i = 0; i < n; i += 3) {
    const u32 v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    o[k++] = t[v >> 18], o[k++] = t[v >> 12 & 63];
    o[k++] = i + 1 < n ? t[v >> 6 & 63] : '=', o[k++] = i + 2 < n ? t[v & 63] : '=';
  }
  o[k] = 0;
  return k;
}
D("bb") void tea(u32* v, const u32* k) {
  u32 a = v[0], b = v[1], s = 0;
  for (int i = 0; i < 32; i++) {
    s += 0x9E3779B9;
    a += (b << 4) + k[0] ^ b + s ^ (b >> 5) + k[1];
    b += (a << 4) + k[2] ^ a + s ^ (a >> 5) + k[3];
  }
  v[0] = a, v[1] = b;
}
D("bb") void sha256(u32* h, const u8* p) {
  static const u32 k[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  u32 w[64], s[8];
  for (int i = 0; i < 16; i++) w[i] = p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (int i = 16; i < 64; i++) w[i] = (_rotr(w[i - 2], 17) ^ _rotr(w[i - 2], 19) ^ w[i - 2] >> 10) + w[i - 7] + (_rotr(w[i - 15], 7) ^ _rotr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 16];
  for (int i = 0; i < 8; i++) s[i] = h[i];
  for (int i = 0; i < 64; i++) {
    const u32 a = s[7] + (_rotr(s[4], 6) ^ _rotr(s[4], 11) ^ _rotr(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
    const u32 b = (_rotr(s[0], 2) ^ _rotr(s[0], 13) ^ _rotr(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
    s[7] = s[6], s[6] = s[5], s[5] = s[4], s[4] = s[3] + a, s[3] = s[2], s[2] = s[1], s[1] = s[0], s[0] = a + b;
  }
  for (int i = 0; i < 8; i++) h[i] += s[i];
}
D("bno") int rleYaz(const u8* p, int n, u8* o) {
  int k = 0;
  for (int i = 0; i < n;) {
    int m = 1;
    while (i + m < n && p[i + m] == p[i] && m < 255) m++;
    o[k++] = (u8)m, o[k++] = p[i], i += m;
  }
  return k;
}
D("bo") int utf8Coz(const u8* p, u32* o) {
  int n = 0;
  for (int i = 0; i < 24;) {
    const u8 c = p[i++];
    if (c < 0x80) o[n++] = c;
    else if (c < 0xE0) o[n++] = (c & 31) << 6 | (p[i++] & 63);
    else if (c < 0xF0) o[n] = (c & 15) << 12 | (p[i] & 63) << 6 | (p[i + 1] & 63), i += 2, n++;
    else o[n++] = 0xFFFD;
  }
  return n;
}
D("w") int genisUzunluk(const wchar_t* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}
D("wo") void daralt(const wchar_t* s, char* o) {
  while (*s) *o++ = *s < 128 ? (char)*s : '?', s++;
  *o = 0;
}
D("bbn") bool ayni(const u8* a, const u8* b, int n) { return memcmp(a, b, (size_t)n) == 0; }
D("sc") int sonBul(const char* s, char c) {
  int r = -1;
  for (int i = 0; s[i]; i++)
    if (s[i] == c) r = i;
  return r;
}

// ---------------------------------------------------------------- ondalık sayılar
D("Dn") double ortalama(const double* a, int n) {
  double t = 0;
  for (int i = 0; i < n; i++) t += a[i];
  return n ? t / n : 0;
}
D("FFn") float skaler(const float* a, const float* b, int n) {
  float t = 0;
  for (int i = 0; i < n; i++) t += a[i] * b[i];
  return t;
}
D("d") double karekok(double x) {
  if (x < 0) x = -x;
  double r = x / 2 + 1;
  for (int i = 0; i < 12; i++) r = (r + x / r) * 0.5;
  return r;
}
D("d") double polinom(double x) { return ((2.5 * x - 1.25) * x + 3) * x - 0.1; }
D("id") double karma(int a, double b) { return a * 1.5 + (int)b - (a > b ? 2.0 : -3.0); }
D("dd") int siralama(double a, double b) { return a < b ? 1 : a > b ? 2 : a == b ? 3 : 4; }
D("dd") double kucuk(double a, double b) { return a < b ? a : b; }
D("dddd") double mesafe(double a, double b, double c, double d) { return sqrt((a - c) * (a - c) + (b - d) * (b - d)); }
D("d") double sinus(double x) {
  double t = x, r = x;
  for (int i = 1; i < 10; i++) t *= -x * x / ((2 * i) * (2 * i + 1)), r += t;
  return r;
}
D("L") double isaretsizdenOndalik(u64 a) { return (double)a * 0.5; }
D("l") double i64denOndalik(i64 a) { return (double)a / 3.0; }
D("d") i64 ondaliktanI64(double x) { return (i64)(x * 1000.0); }
D("d") u32 ondaliktanU32(double x) { return (u32)fabs(x * 100.0); }
D("ff") float faktor(float a, float b) { return a * 2.0f + b / 4.0f - (a < b ? 1.0f : 0.5f); }
D("Dn") double varyans(const double* a, int n) {
  if (n < 2) return 0;
  double m = 0, s = 0;
  for (int i = 0; i < n; i++) m += a[i];
  m /= n;
  for (int i = 0; i < n; i++) s += (a[i] - m) * (a[i] - m);
  return s / (n - 1);
}
D("DDo") void capraz(const double* a, const double* b, double* o) {
  o[0] = a[1] * b[2] - a[2] * b[1];
  o[1] = a[2] * b[0] - a[0] * b[2];
  o[2] = a[0] * b[1] - a[1] * b[0];
}
D("Dn") int enBuyukYeri(const double* a, int n) {
  int k = -1;
  double m = -1e300;
  for (int i = 0; i < n; i++)
    if (a[i] > m) m = a[i], k = i;
  return k;
}
D("Fnf") void olcekle(float* a, int n, float k) {
  for (int i = 0; i < n; i++) a[i] = a[i] * k + 1.0f;
}

// ---------------------------------------------------------------- yapılar
struct Nokta { int x, y; };
struct Kayit {
  int no;
  char ad[12];
  double puan;
  Nokta yer;
  Kayit* sonraki;
};
union Bitler { float f; u32 u; };

D("bz") int kayitDoldur(Kayit* k, int n) {
  memset(k, 0, sizeof(Kayit) * 4);
  for (int i = 0; i < 4; i++) {
    k[i].no = i * n;
    k[i].puan = i * 1.5 + n;
    k[i].yer.x = n - i, k[i].yer.y = n + i;
    k[i].ad[0] = (char)('A' + i);
  }
  int t = 0;
  for (int i = 0; i < 4; i++) t += k[i].no + k[i].yer.x * k[i].yer.y + (int)k[i].puan;
  return t;
}
D("bz") int listeTopla(Kayit* k, int n) {
  for (int i = 0; i < 4; i++) k[i].no = i + n, k[i].sonraki = i < 3 ? &k[i + 1] : nullptr;
  Kayit* bas = nullptr;
  for (Kayit* p = k; p;) {  // listeyi ters çevir
    Kayit* s = p->sonraki;
    p->sonraki = bas, bas = p, p = s;
  }
  int t = 0;
  for (Kayit* p = bas; p; p = p->sonraki) t = t * 10 + p->no;
  for (int i = 0; i < 4; i++) k[i].sonraki = nullptr;
  return t;
}
D("ii") Nokta noktaYap(int x, int y) { return {x + y, x - y}; }
struct Uclu { int a, b, c, d, e; };
D("ii") Uclu ucluYap(int a, int b) { return {a, b, a + b, a - b, a * b}; }
D("f") u32 ondalikBit(float f) {
  Bitler b;
  b.f = f;
  return b.u >> 23 & 255;
}
struct Dugum { int v; int sol, sag; };
D("bn") int agac(const int* a, int n) {
  Dugum d[24];
  int k = 0;
  for (int i = 0; i < n; i++) {
    const int v = a[i] % 100;
    d[k] = {v, -1, -1};
    if (k) {
      int p = 0;
      for (;;) {
        int& c = v < d[p].v ? d[p].sol : d[p].sag;
        if (c < 0) { c = k; break; }
        p = c;
      }
    }
    k++;
  }
  int der = 0, yig[24], dy[24], s = 0;
  if (k) yig[s] = 0, dy[s++] = 1;
  while (s) {
    const int p = yig[--s], q = dy[s];
    if (q > der) der = q;
    if (d[p].sol >= 0) yig[s] = d[p].sol, dy[s++] = q + 1;
    if (d[p].sag >= 0) yig[s] = d[p].sag, dy[s++] = q + 1;
  }
  return der;
}

// ---------------------------------------------------------------- akış
D("bn") int icIce(const u8* a, int n) {
  int r = 0;
  for (int i = 0; i < n; i++) {
    if (a[i] == 0) continue;
    for (int j = i; j < n; j++) {
      if (a[j] > 200) break;
      if ((a[i] ^ a[j]) == 0x55) return -r;
      if (a[j] & 1) continue;
      r += a[j];
    }
    if (r > 5000) goto son;
  }
  r++;
son:
  return r;
}
D("s") int durumMakinesi(const char* s) {
  int d = 0, n = 0;
  for (; *s; s++) switch (d) {
      case 0:
        if (*s == '"') d = 1;
        else if (*s == '/') d = 3;
        else if (*s >= '0' && *s <= '9') d = 2, n = n * 10 + *s - '0';
        break;
      case 1:
        if (*s == '"') d = 0, n++;
        else if (*s == '\\') d = 4;
        break;
      case 2:
        if (*s < '0' || *s > '9') d = 0;
        else n = n * 10 + *s - '0';
        break;
      case 3: d = *s == '/' ? 5 : 0; break;
      case 4: d = 1; break;
      default: return n ^ 0x7F;
    }
  return n * 8 + d;
}
ICERIDE int t0(int a, int b) { return a + b; }
ICERIDE int t1(int a, int b) { return a - b; }
ICERIDE int t2(int a, int b) { return a * b; }
ICERIDE int t3(int a, int b) { return b ? a % b : a; }
static int (*const g_tablo[])(int, int) = {t0, t1, t2, t3};
D("ziz") int tabloCagir(int k, int a, int b) { return g_tablo[k & 3](a, b) + g_tablo[(k + 1) & 3](b, a); }
D("bnp") int uygula(const int* a, int n, int (*f)(int)) {
  int r = 0;
  for (int i = 0; i < n; i++) r = r * 31 + f(a[i]);
  return r;
}
int g_sayac = 5;
D("i") int sayacArtir(int k) { return g_sayac += k & 7; }
u8 g_harita[8][8];
D("zzc") int haritaYaz(int x, int y, char c) {
  g_harita[y & 7][x & 7] = (u8)c;
  int n = 0;
  for (auto& r : g_harita)
    for (u8 v : r) n += v != 0;
  return n;
}
struct Sekil {
  virtual ~Sekil() {}
  virtual int alan() const = 0;
  virtual int cevre() const { return 0; }
};
struct Kare : Sekil {
  int k;
  explicit Kare(int a) : k(a) {}
  int alan() const override { return k * k; }
  int cevre() const override { return 4 * k; }
};
struct Dikdortgen : Sekil {
  int a, b;
  Dikdortgen(int x, int y) : a(x), b(y) {}
  int alan() const override { return a * b; }
};
ICERIDE int sekilTopla(const Sekil* s) { return s->alan() * 3 + s->cevre(); }
D("ii") int sinifli(int a, int b) {
  Kare k(a & 63);
  Dikdortgen d(a & 31, b & 31);
  return sekilTopla(&k) - sekilTopla(&d);
}
D("i") int hanoi(int n) { return (n & 7) == 0 ? 0 : 2 * hanoi((n & 7) - 1) + 1; }
D("zyz") int gunNo(int ay, int yil, int gun) {
  static const short once[] = {0, 31, 59, 90, 120, 151, 181, 212};
  const bool artik = yil % 4 == 0 && (yil % 100 != 0 || yil % 400 == 0);
  return yil * 365 + yil / 4 - yil / 100 + yil / 400 + once[ay & 7] + gun + (artik && ay > 1);
}
D("yo") void romen(int v, char* o) {
  static const int d[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
  static const char* const a[] = {"M", "CM", "D", "CD", "C", "XC", "L", "XL", "X", "IX", "V", "IV", "I"};
  v %= 4000;
  for (int i = 0; i < 13; i++)
    while (v >= d[i]) {
      for (const char* p = a[i]; *p;) *o++ = *p++;
      v -= d[i];
    }
  *o = 0;
}
D("bo") void yasam(const u8* a, u8* o) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      int n = 0;
      for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++)
          if (i || j) n += a[((y + j) & 7) * 8 + ((x + i) & 7)] & 1;
      const bool c = a[y * 8 + x] & 1;
      o[y * 8 + x] = c ? n == 2 || n == 3 : n == 3;
    }
}
D("iii") int ucluOrta(int a, int b, int c) {
  if (a > b) { const int t = a; a = b, b = t; }
  if (b > c) { const int t = b; b = c, c = t; }
  if (a > b) b = a;
  return b;
}
D("lli") i64 parametre64(i64 a, i64 b, int c) { return c > 0 ? a - b : a * 3 + b; }
D("dfid") double karisikParametre(double a, float b, int c, double d) { return a * b + c - d; }
D("iiiiiiii") int cokParametre(int a, int b, int c, int d, int e, int f, int g, int h) { return a - b + c * 2 - d + (e ^ f) + g / 3 + (h & 0xF0); }
D("ziiiiiii") int degiskenTopla(int n, ...) {
  va_list a;
  va_start(a, n);
  int r = 0;
  while (n-- > 0) r += va_arg(a, int);
  va_end(a);
  return r;
}
D("bbn") int ortakAltDizi(const u8* a, const u8* b, int n) {
  int t[2][25]{};
  for (int i = 1; i <= n; i++)
    for (int j = 1; j <= n; j++) {
      const int k = i & 1;
      t[k][j] = (a[i - 1] & 3) == (b[j - 1] & 3) ? t[k ^ 1][j - 1] + 1 : t[k ^ 1][j] > t[k][j - 1] ? t[k ^ 1][j] : t[k][j - 1];
    }
  return t[n & 1][n];
}
D("bn") int vezir(u8* p, int n) {  // vezir problemi: yinelemeli geri izleme
  n = n % 6 + 1;
  int say = 0, r = 0;
  int s[8];
  s[0] = -1;
  while (r >= 0) {
    s[r]++;
    if (s[r] >= n) { r--; continue; }
    bool ok = true;
    for (int i = 0; i < r && ok; i++) ok = s[i] != s[r] && s[i] - s[r] != r - i && s[r] - s[i] != r - i;
    if (!ok) continue;
    if (r == n - 1) say++;
    else s[++r] = -1;
  }
  p[0] = (u8)say;
  return say;
}
D("LL") u64 xorshift(u64 a, u64 b) {
  a ^= a << 13, a ^= a >> 7, a ^= a << 17;
  return a * 0x2545F4914F6CDD1Dull + _rotl64(b, 11);
}
D("bn") u16 ipSaglama(const u16* p, int n) {
  u32 t = 0;
  for (int i = 0; i < n; i++) t += (u16)(p[i] << 8 | p[i] >> 8);
  while (t >> 16) t = (t & 0xFFFF) + (t >> 16);
  return (u16)~t;
}
// ---------------------------------------------------------------- metin, tablo ve yapı ağırlıklı işlevler
D("bn") int komutBul(const u8* p, int n) {
  char t[8];
  int k = n % 4;
  for (int i = 0; i < k; i++) t[i] = "abc"[p[i] % 3];
  t[k] = 0;
  if (!strcmp(t, "a")) return 1;
  if (!strcmp(t, "ab")) return 2;
  if (!strcmp(t, "ba") || !strcmp(t, "bab")) return 3;
  if (strcmp(t, "abc") > 0) return 4;
  return t[0] ? 5 : 6;
}
D("bn") int genisKomut(const u8* p, int n) {
  wchar_t t[8];
  int k = n % 4, r = 0;
  for (int i = 0; i < k; i++) t[i] = (wchar_t)(L'x' + p[i] % 2);
  t[k] = 0;
  static const wchar_t* const ad[] = {L"x", L"xy", L"yy", L"yxy"};
  for (int i = 0; i < 4; i++)
    if (!wcscmp(t, ad[i])) r = r * 10 + i + 1;
  return wcscmp(t, L"yx") ? r : -r - 1;
}
D("sso") int birlestir(const char* a, const char* b, char* o) {
  strcpy(o, a);
  strcat(o, "-");
  strcat(o, b);
  return (int)strlen(o);
}
D("iso") int bicimle(int a, const char* s, char* o) { return snprintf(o, 60, "%d:%.10s:%u:%c", a, s, (u32)a * 3u, 'A' + (a & 7)); }
D("dlo") int bicimle2(double d, i64 l, char* o) { return snprintf(o, 60, "%.3f|%lld|%x", d > 1e9 || d < -1e9 ? 1.5 : d, l, (u32)l); }
struct Kayit3 {
  int no;
  double puan;
  char ad[12];
  Kayit3* sonra;
};
D("bn") int bagliListe(const u8* p, int n) {
  Kayit3 k[25];
  Kayit3* bas = nullptr;
  for (int i = 0; i < n; i++) {
    k[i].no = p[i], k[i].puan = p[i] * 0.5, k[i].ad[0] = (char)('a' + i);
    Kayit3** q = &bas;
    while (*q && (*q)->no < k[i].no) q = &(*q)->sonra;
    k[i].sonra = *q, *q = &k[i];
  }
  int r = 0;
  double t = 0;
  for (Kayit3* q = bas; q; q = q->sonra) r = r * 7 + q->ad[0], t += q->puan;
  return r + (int)t;
}
ICERIDE int opTopla(int a, int b) { return a + b; }
ICERIDE int opCikar(int a, int b) { return a - b; }
ICERIDE int opCarp(int a, int b) { return a * b; }
ICERIDE int opVeya(int a, int b) { return a | b; }
D("uii") int islemTablosu(u32 op, int a, int b) {
  static int (*const tablo[])(int, int) = {opTopla, opCikar, opCarp, opVeya};
  return tablo[op & 3](a, b) + tablo[op >> 2 & 3](b, a);
}
struct BitAlani {
  u32 a : 3, b : 7, c : 1, d : 12, e : 9;
};
D("ui") u32 bitAlan(u32 v, int k) {
  BitAlani t;
  memcpy(&t, &v, 4);
  t.b += (u32)k, t.c ^= 1, t.e = t.a * 5 + t.d;
  u32 r;
  memcpy(&r, &t, 4);
  return r ^ t.d;
}
D("s") i64 tabanliOku(const char* s) {
  while (*s == ' ' || *s == '\t') s++;
  const bool eksi = *s == '-';
  if (*s == '-' || *s == '+') s++;
  int taban = 10;
  if (s[0] == '0' && (s[1] | 32) == 'x') taban = 16, s += 2;
  i64 r = 0;
  for (;; s++) {
    int c = *s;
    if (c >= '0' && c <= '9') c -= '0';
    else if (taban == 16 && (c | 32) >= 'a' && (c | 32) <= 'f') c = (c | 32) - 'a' + 10;
    else break;
    r = r * taban + c;
  }
  return eksi ? -r : r;
}
D("zz") int ackerman2(int m, int n) { return !(m &= 1) ? n + 1 : !n ? ackerman2(m - 1, 1) : ackerman2(m - 1, ackerman2(m, n - 1)); }
D("Dn") double enlerFarki(const double* d, int n) {
  if (!n) return -1;
  double k = d[0], b = d[0];
  for (int i = 1; i < n; i++) {
    if (d[i] < k) k = d[i];
    if (d[i] > b) b = d[i];
  }
  return b - k;
}
D("bn") void ortuseTasi(u8* p, int n) {
  memmove(p + 1, p, (size_t)n);
  p[0] = (u8)n;
  memset(p + n / 2, 0xAA, 3);
}
D("Fn") float devrik(const float* f, int n) {
  float m[3][4], t[4][3];
  for (int i = 0; i < 12; i++) m[i / 4][i % 4] = i < n ? f[i] : (float)i;
  for (int y = 0; y < 3; y++)
    for (int x = 0; x < 4; x++) t[x][y] = m[y][x] * 2;
  float r = 0;
  for (int x = 0; x < 4; x++) r += t[x][0] - t[x][2];
  return r;
}
struct Buyuk {
  int v[10];
  u8 isaret;
};
ICERIDE Buyuk buyukYap(int a) {
  Buyuk b;
  for (int i = 0; i < 10; i++) b.v[i] = a * i;
  b.isaret = (u8)a;
  return b;
}
ICERIDE int buyukTopla(Buyuk b, int k) {
  b.v[k % 10] += 100;
  int t = b.isaret;
  for (int x : b.v) t += x;
  return t;
}
D("ii") int degerleGecir(int a, int k) {
  const Buyuk b = buyukYap(a);
  return buyukTopla(b, k & 7) - buyukTopla(b, 0) + b.v[k & 7];
}
D("Li") u64 isaretsizKarma(u64 a, int k) {
  u64 r = 0;
  for (int i = 0; i < (k & 15); i++) {
    const u64 t = a >> 63;
    a = a << 1 | t;
    if (a > 0x8000000000000000ull) r += a / 3;
    else r ^= a % 1000;
  }
  return r;
}
D("sn") int kelimeSayi(const char* s, int n) {
  enum { Bosluk, Kelime, Sayi } d = Bosluk;
  int k = 0, sy = 0;
  for (int i = 0; s[i] && i < n; i++) {
    const char c = s[i];
    switch (d) {
      case Bosluk:
        if (c >= '0' && c <= '9') d = Sayi, sy++;
        else if (c != ' ') d = Kelime, k++;
        break;
      case Kelime:
        if (c == ' ') d = Bosluk;
        break;
      case Sayi:
        if (c == ' ') d = Bosluk;
        else if (c < '0' || c > '9') d = Kelime, k++, sy--;
        break;
    }
  }
  return k * 100 + sy;
}
// ---------------------------------------------------------------- xmm0'da dönen iç fonksiyonlar
// 32 bitte derleyici birlikte derlediği fonksiyonların sonucunu x87 yerine xmm0'da bırakır; eax'te hesaptan artan değer kalır
ICERIDE float sabitNokta(const u16* p) { return p[0] * (1.0f / 65536) + (float)(short)p[1]; }
D("bz") float noktaOku(const u16* p, int k) { return sabitNokta(p + k) * 2.0f - sabitNokta(p + k + 2); }
static const float g_ust[8] = {1, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3, 3.5f};
ICERIDE float usKazanc(u32 k) {
  k = k > 71 ? 71 : k;
  return g_ust[k & 7] / (float)(1 << (k >> 2 & 31));
}
D("uF") float kazancTopla(u32 k, const float* p) {
  float t = 0;
  for (u32 i = 0; i < 6; i++) t += usKazanc((k & 63) + i * 3) * p[i];
  return t;
}
ICERIDE double agirlik(const u8* p, int n) {
  if (n <= 0) return 1.0;
  return p[n] / 255.0 + p[n - 1];
}
D("bn") double agirlikTopla(const u8* p, int n) { return agirlik(p, n) * agirlik(p + 7, n - 3) + agirlik(p + 1, 0); }
ICERIDE __m128 dortluYukle(const float* p, int k) { return _mm_mul_ps(_mm_loadu_ps(p), _mm_set1_ps((float)k)); }
ICERIDE __m128 dortluSec(const float* p, int k) {
  if (k > 5) return _mm_loadu_ps(p + 4);
  if (k < 2) return _mm_setr_ps(1, 0, 0, 1);
  return _mm_sub_ps(_mm_loadu_ps(p), _mm_loadu_ps(p + k));
}
ICERIDE __m128i dortluKarma(const u8* p) { return _mm_xor_si128(_mm_loadu_si128((const __m128i*)p), _mm_loadu_si128((const __m128i*)(p + 16))); }
D("Fzbo") void dortluIsle(const float* p, int k, const u8* b, float* c) {
  _mm_storeu_ps(c, _mm_add_ps(dortluYukle(p, k), dortluSec(p, k)));
  _mm_storeu_ps(c + 4, dortluYukle(c, 3));
  _mm_storeu_si128((__m128i*)(c + 8), dortluKarma(b));
}
// ---------------------------------------------------------------- uzun zincirler
// Tek ifadede onlarca iç içe okuma: yazıcı alt ifadeyi her düzeyde yeniden yazarsa süre katlanır ve çeviri hiç bitmez
struct Halka {
  Halka* n;
  int v;
};
#define DORT_N(p) p->n->n->n->n
#define DORT_V(i) p[p[p[p[i]->v]->v]->v]->v
ICERIDE int halkaGez(const Halka* p) { return DORT_N(DORT_N(DORT_N(DORT_N(DORT_N(DORT_N(DORT_N(DORT_N(p))))))))->v; }
ICERIDE int halkaSec(Halka** p, int i) { return DORT_V(DORT_V(DORT_V(DORT_V(DORT_V(DORT_V(i)))))); }
D("ii") int zincir(int a, int b) {
  Halka h[4], *q[4];
  for (int i = 0; i < 4; i++) h[i] = {&h[(i + 1 + (a & 1)) & 3], b >> i * 2 & 3}, q[i] = &h[i];
  return halkaGez(h) + halkaSec(q, a & 3) * 5;
}
#ifndef _WIN64
D("ii") int __stdcall stdIslev(int a, int b) { return a * 5 - b; }
D("iii") int __fastcall hizliIslev(int a, int b, int c) { return a * 5 - b + c / 3; }
#endif
