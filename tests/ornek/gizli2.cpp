// Gizli metin bulucunun zor örnekleri. Zararsızdır: yalnız kendi metinlerini çözüp ekrana yazar.
#include <windows.h>
#include <emmintrin.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#define AYRI __declspec(noinline)

// 1. RC4: hem anahtar düzenleme hem akış döngüsü
template <size_t N>
struct Rc4Metin {
  uint8_t b[N]{};
  constexpr Rc4Metin(const char (&t)[N], const char* key, size_t kn) {
    uint8_t s[256]{};
    for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
    for (int i = 0, j = 0; i < 256; i++) {
      j = (j + s[i] + (uint8_t)key[i % kn]) & 255;
      uint8_t q = s[i]; s[i] = s[j], s[j] = q;
    }
    int x = 0, y = 0;
    for (size_t i = 0; i < N; i++) {
      x = (x + 1) & 255, y = (y + s[x]) & 255;
      uint8_t q = s[x]; s[x] = s[y], s[y] = q;
      b[i] = (uint8_t)t[i] ^ s[(s[x] + s[y]) & 255];
    }
  }
};
static constexpr Rc4Metin<sizeof "https://ornek.test/panel.php"> kRc4("https://ornek.test/panel.php", "anahtar42", 9);
static constexpr Rc4Metin<sizeof "Global\\OrnekMutex01"> kRc4b("Global\\OrnekMutex01", "anahtar42", 9);

AYRI void rc4(const uint8_t* in, size_t n, char* out, const char* key) {
  uint8_t s[256];
  const size_t kn = strlen(key);
  for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
  for (int i = 0, j = 0; i < 256; i++) {
    j = (j + s[i] + (uint8_t)key[i % kn]) & 255;
    std::swap(s[i], s[j]);
  }
  int x = 0, y = 0;
  for (size_t i = 0; i < n; i++) {
    x = (x + 1) & 255, y = (y + s[x]) & 255;
    std::swap(s[x], s[y]);
    out[i] = (char)(in[i] ^ s[(s[x] + s[y]) & 255]);
  }
}

// 2. Base64: tabloyla çözme
AYRI std::string base64(const char* p) {
  static const char tablo[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string r;
  int v = 0, bits = 0;
  for (; *p && *p != '='; p++) {
    const char* q = strchr(tablo, *p);
    if (!q) break;
    v = v << 6 | (int)(q - tablo), bits += 6;
    if (bits >= 8) bits -= 8, r += (char)(v >> bits & 255);
  }
  return r;
}

// 3. xorstr tarzı: derleme sırasında şifrelenir, 16 baytlık parçalarla yığında açılır
template <size_t N>
struct SseMetin {
  static constexpr size_t K = (N + 15) / 16;
  uint64_t d[K * 2]{};
  constexpr SseMetin(const char (&t)[N]) {
    for (size_t i = 0; i < N; i++) d[i / 8] |= (uint64_t)(uint8_t)t[i] << (i % 8 * 8);
    for (size_t i = 0; i < K * 2; i++) d[i] ^= anahtar(i);
  }
  static constexpr uint64_t anahtar(size_t i) { return 0x9E3779B97F4A7C15ull * (i + 7) ^ 0xD1B54A32D192ED03ull; }
};
AYRI void sseMetin() {
  static constexpr SseMetin m("Software\\Ornek\\Ayarlar\\Gizli");
  alignas(16) volatile uint64_t veri[4], anahtar[4];
  for (int i = 0; i < 4; i++) veri[i] = 0, anahtar[i] = 0;
  veri[0] = m.d[0], veri[1] = m.d[1], veri[2] = m.d[2], veri[3] = m.d[3];
  anahtar[0] = m.anahtar(0), anahtar[1] = m.anahtar(1), anahtar[2] = m.anahtar(2), anahtar[3] = m.anahtar(3);
  char acik[32];
  _mm_storeu_si128((__m128i*)acik, _mm_xor_si128(_mm_load_si128((const __m128i*)veri), _mm_load_si128((const __m128i*)anahtar)));
  _mm_storeu_si128((__m128i*)(acik + 16), _mm_xor_si128(_mm_load_si128((const __m128i*)(veri + 2)), _mm_load_si128((const __m128i*)(anahtar + 2))));
  puts(acik);
}

// 4. Yığında karakter karakter
AYRI void yigin() {
  volatile char t[20];
  t[0] = 'g', t[1] = 'i', t[2] = 'z', t[3] = 'l', t[4] = 'i', t[5] = '_', t[6] = 'd', t[7] = 'o', t[8] = 's', t[9] = 'y', t[10] = 'a', t[11] = '.', t[12] = 't', t[13] = 'm', t[14] = 'p', t[15] = 0;
  printf("%s\n", (const char*)t);
}

// 5. Döndürme + değişen anahtar; uzunluk başta
template <size_t N>
struct DonenMetin {
  uint8_t b[N]{};
  constexpr DonenMetin(const char (&t)[N]) {
    b[0] = (uint8_t)(N - 1);
    uint8_t k = 0x5B;
    for (size_t i = 0; i + 1 < N; i++) {
      const uint8_t c = (uint8_t)(t[i] ^ k);
      b[i + 1] = (uint8_t)(c << 3 | c >> 5), k = (uint8_t)(k * 13 + 41);
    }
  }
};
static constexpr DonenMetin kDonen("powershell -NoProfile ornek.ps1");
static constexpr DonenMetin kDonen2("rapor@ornek.test");
AYRI char* donen(const uint8_t* p) {
  const size_t n = *p++;
  char* r = (char*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n + 1);
  if (!r) return nullptr;
  uint8_t k = 0x5B;
  for (size_t i = 0; i < n; i++) r[i] = (char)((uint8_t)(p[i] >> 3 | p[i] << 5) ^ k), k = (uint8_t)(k * 13 + 41);
  return r;
}

// 6. Yerinde açılan genel tablo: ilk kullanımda çözülür
static uint8_t gTablo[] = {0x1F ^ 'a', 0x1F ^ 'v', 0x1F ^ 'p', 0x1F ^ '.', 0x1F ^ 'e', 0x1F ^ 'x', 0x1F ^ 'e', 0x1F, 0x1F ^ 'd', 0x1F ^ 'e', 0x1F ^ 'f', 0x1F ^ 'e', 0x1F ^ 'n', 0x1F ^ 'd', 0x1F ^ 'e', 0x1F ^ 'r', 0x1F ^ '.', 0x1F ^ 'e', 0x1F ^ 'x', 0x1F ^ 'e', 0x1F};
AYRI void tablo() {
  static bool hazir = false;
  if (!hazir) {
    for (auto& c : gTablo) c ^= 0x1F;
    hazir = true;
  }
  printf("%s %s\n", (const char*)gTablo, (const char*)gTablo + 8);
}

int main() {
  char t[64];
  rc4(kRc4.b, sizeof kRc4.b, t, "anahtar42"), puts(t);
  rc4(kRc4b.b, sizeof kRc4b.b, t, "anahtar42"), puts(t);
  puts(base64("QzpcVXNlcnNcUHVibGljXG9ybmVrLmRsbA==").c_str());
  puts(base64("TW96aWxsYS81LjAgKG9ybmVrKQ==").c_str());
  sseMetin();
  yigin();
  puts(donen(kDonen.b)), puts(donen(kDonen2.b));
  tablo();
}
