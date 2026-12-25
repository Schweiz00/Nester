// Şifreleme sabitleri ve inceleme karşıtı numaralar. Hepsi durağan: dosya çalıştırılmaz.
#include "nester/detect.h"

#include <atomic>
#include <mutex>

namespace nester {
using namespace x86;

namespace {

// ---------------------------------------------------------------- şifreleme sabitleri

struct Table {
  const char* name;
  const char* what;
  const char* group;
  u8 size;                 // elemanın boyu (bayt)
  std::vector<u64> v;      // baştaki elemanlar
  u32 span;                // tablonun bütünü (bayt): kullanan fonksiyonlar bu aralığa bakılarak bulunur
};

const std::vector<Table>& tables() {
  static const std::vector<Table> t = {
      {"AES", "S-box tablosu", "şifreleme", 1, {0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76}, 256},
      {"AES", "ters S-box tablosu (çözme)", "şifreleme", 1, {0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7, 0xfb}, 256},
      {"AES", "şifreleme tablosu (Te)", "şifreleme", 4, {0xc66363a5, 0xf87c7c84, 0xee777799, 0xf67b7b8d}, 1024},
      {"AES", "çözme tablosu (Td)", "şifreleme", 4, {0x51f4a750, 0x7e416553, 0x1a17a4c3, 0x3a275e96}, 1024},
      {"DES", "S-box tablosu", "şifreleme", 1, {14, 4, 13, 1, 2, 15, 11, 8, 3, 10, 6, 12, 5, 9, 0, 7}, 512},
      {"DES", "birleşik S-box tablosu", "şifreleme", 4, {0x01010400, 0x00000000, 0x00010000, 0x01010404, 0x01010004}, 256},
      {"DES", "birleşik S-box tablosu", "şifreleme", 4, {0x02080800, 0x00080000, 0x02000002, 0x02080802, 0x02000000}, 256},
      {"DES", "başlangıç permütasyonu", "şifreleme", 1, {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4}, 64},
      {"DES", "anahtar permütasyonu", "şifreleme", 1, {57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18, 10, 2}, 56},
      {"Blowfish", "P dizisi", "şifreleme", 4, {0x243f6a88, 0x85a308d3, 0x13198a2e, 0x03707344}, 72},
      {"Blowfish", "S-box tablosu", "şifreleme", 4, {0xd1310ba6, 0x98dfb5ac, 0x2ffd72db, 0xd01adfb7}, 4096},
      {"Twofish", "q tablosu", "şifreleme", 1, {0xa9, 0x67, 0xb3, 0xe8, 0x04, 0xfd, 0xa3, 0x76, 0x9a, 0x92, 0x80, 0x78}, 256},
      {"Twofish", "MDS tablosu", "şifreleme", 4, {0xbcbc3275, 0xecec21f3, 0x202043c6, 0xb3b3c9f4}, 1024},
      {"Camellia", "S-box tablosu", "şifreleme", 1, {0x70, 0x82, 0x2c, 0xec, 0xb3, 0x27, 0xc0, 0xe5, 0xe4, 0x85, 0x57, 0x35}, 256},
      {"CAST-128", "S-box tablosu", "şifreleme", 4, {0x30fb40d4, 0x9fa0ff0b, 0x6beccd2f, 0x3f258c7a}, 1024},
      {"RC2", "PITABLE", "şifreleme", 1, {0xd9, 0x78, 0xf9, 0xc4, 0x19, 0xdd, 0xb5, 0xed, 0x28, 0xe9, 0xfd, 0x79}, 256},
      {"SM4", "S-box tablosu", "şifreleme", 1, {0xd6, 0x90, 0xe9, 0xfe, 0xcc, 0xe1, 0x3d, 0xb7, 0x16, 0xb6, 0x14, 0xc2}, 256},
      {"Kuznyechik / Streebog", "pi tablosu", "şifreleme", 1, {0xfc, 0xee, 0xdd, 0x11, 0xcf, 0x6e, 0x31, 0x16, 0xfb, 0xc4, 0xfa, 0xda}, 256},
      {"MD2", "pi tablosu", "özet", 1, {0x29, 0x2e, 0x43, 0xc9, 0xa2, 0xd8, 0x7c, 0x01, 0x3d, 0x36, 0x54, 0xa1}, 256},
      {"MD5", "yuvarlama sabitleri", "özet", 4, {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee}, 256},
      {"SHA-1 / MD5", "başlangıç değerleri", "özet", 4, {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}, 20},
      {"SHA-256", "yuvarlama sabitleri", "özet", 4, {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5}, 256},
      {"SHA-256 / BLAKE2s", "başlangıç değerleri", "özet", 4, {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a}, 32},
      {"SHA-224", "başlangıç değerleri", "özet", 4, {0xc1059ed8, 0x367cd507, 0x3070dd17, 0xf70e5939}, 32},
      {"SHA-512", "yuvarlama sabitleri", "özet", 8, {0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f}, 640},
      {"SHA-512 / BLAKE2b", "başlangıç değerleri", "özet", 8, {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b}, 64},
      {"SHA-384", "başlangıç değerleri", "özet", 8, {0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17}, 64},
      {"SHA-3 (Keccak)", "yuvarlama sabitleri", "özet", 8, {0x0000000000000001, 0x0000000000008082, 0x800000000000808a, 0x8000000080008000}, 192},
      {"Whirlpool", "tablosu", "özet", 8, {0x18186018c07830d8, 0x23238c2305af4626}, 2048},
      {"Tiger", "S-box tablosu", "özet", 8, {0x02aab17cf7e90c5e, 0xac424b03e243a8ec}, 2048},
      {"SM3", "başlangıç değerleri", "özet", 4, {0x7380166f, 0x4914b2b9, 0x172442d7, 0xda8a0600}, 32},
      {"CRC-32", "tablosu", "sağlama", 4, {0x00000000, 0x77073096, 0xee0e612c, 0x990951ba}, 1024},
      {"CRC-32C", "tablosu", "sağlama", 4, {0x00000000, 0xf26b8303, 0xe13b70f7, 0x1350f3f4}, 1024},
      {"CRC-32 (bzip2 / MPEG)", "tablosu", "sağlama", 4, {0x00000000, 0x04c11db7, 0x09823b6e, 0x0d4326d9}, 1024},
      {"CRC-16 (CCITT)", "tablosu", "sağlama", 2, {0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50a5, 0x60c6, 0x70e7}, 512},
      {"CRC-16", "tablosu", "sağlama", 2, {0x0000, 0xc0c1, 0xc181, 0x0140, 0xc301, 0x03c0, 0x0280, 0xc241}, 512},
      {"CRC-64", "tablosu", "sağlama", 8, {0x0000000000000000, 0xb32e4cbe03a75f6f, 0xf4843657a840a05b}, 2048},
      {"Base64", "çözme tablosu", "kodlama", 1, {62, 255, 255, 255, 63, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61}, 80},
      {"Deflate (zlib)", "uzunluk tablosu", "sıkıştırma", 2, {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31}, 62},
      {"Deflate (zlib)", "uzunluk tablosu", "sıkıştırma", 4, {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31}, 124},
      {"Deflate (zlib)", "uzaklık tablosu", "sıkıştırma", 2, {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193}, 64},
      {"Deflate (zlib)", "uzaklık tablosu", "sıkıştırma", 4, {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193}, 128},
      {"secp256k1", "eğri noktası (Bitcoin / Ethereum anahtarları)", "şifreleme", 8, {0x59f2815b16f81798, 0x029bfcdb2dce28d9, 0x55a06295ce870b07}, 64},
      {"secp256k1", "eğri noktası (Bitcoin / Ethereum anahtarları)", "şifreleme", 1, {0x79, 0xbe, 0x66, 0x7e, 0xf9, 0xdc, 0xbb, 0xac, 0x55, 0xa0, 0x62, 0x95}, 32},
      {"NIST P-256", "eğri sabiti", "şifreleme", 1, {0x5a, 0xc6, 0x35, 0xd8, 0xaa, 0x3a, 0x93, 0xe7, 0xb3, 0xeb, 0xbd, 0x55}, 32},
      {"NIST P-256", "eğri sabiti", "şifreleme", 8, {0x3bce3c3e27d2604b, 0x651d06b0cc53b0f6, 0xb3ebbd55769886bc}, 32},
  };
  return t;
}

// Kodun içine sayı olarak gömülmüş sabitler: aynı fonksiyonda en az "need" tanesi geçmeli
struct ConstSet {
  const char* name;
  const char* what;
  const char* group;
  int need;
  std::vector<u64> v;
  bool weak = false;
};
const std::vector<ConstSet>& constSets() {
  static const std::vector<ConstSet> s = {
      {"MD5", "yuvarlama sabitleri kodun içinde", "özet", 6, {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821}},
      {"SHA-1", "yuvarlama sabitleri kodun içinde", "özet", 3, {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6}},
      {"RIPEMD-160", "yuvarlama sabitleri kodun içinde", "özet", 4, {0xa953fd4e, 0x50a28be6, 0x5c4dd124, 0x6d703ef3, 0x7a6d76e9}},
      {"SHA-256", "yuvarlama sabitleri kodun içinde", "özet", 6, {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3}},
      {"SHA-256", "başlangıç değerleri kodun içinde", "özet", 5, {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}},
      {"SHA-512", "başlangıç değerleri kodun içinde", "özet", 4, {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f}},
      {"MD4 / MD5 / SHA-1", "başlangıç değerleri kodun içinde", "özet", 4, {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}},
      {"ChaCha20 / Salsa20", "“expand 32-byte k” sabiti kodun içinde", "şifreleme", 3, {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}},
      {"Poly1305", "anahtar maskesi", "şifreleme", 2, {0x0ffffffc0fffffff, 0x0ffffffc0ffffffc}},
      {"RC5 / RC6", "P ve Q sabitleri", "şifreleme", 2, {0xb7e15163, 0x9e3779b9}},
      {"CRC-32", "çok terimlisi kodun içinde", "sağlama", 1, {0xedb88320}},
      {"CRC-32C", "çok terimlisi kodun içinde", "sağlama", 1, {0x82f63b78}},
      {"Adler-32", "mod sabiti", "sağlama", 2, {0xfff1, 0x15b0}},
      {"FNV-1", "sabitleri", "özet", 2, {0x811c9dc5, 0x01000193}, true},
      {"FNV-1 (64 bit)", "sabitleri", "özet", 2, {0xcbf29ce484222325, 0x100000001b3}, true},
      {"MurmurHash3", "sabitleri", "özet", 3, {0xcc9e2d51, 0x1b873593, 0xe6546b64, 0x85ebca6b, 0xc2b2ae35}, true},
      {"MurmurHash2", "sabiti", "özet", 1, {0x5bd1e995, 0xc6a4a7935bd1e995}, true},
      {"xxHash32", "sabitleri", "özet", 3, {0x9e3779b1, 0x85ebca77, 0xc2b2ae3d, 0x27d4eb2f, 0x165667b1}, true},
      {"xxHash64", "sabitleri", "özet", 2, {0x9e3779b185ebca87, 0xc2b2ae3d27d4eb4f, 0x165667b19e3779f9, 0x85ebca77c2b2ae63, 0x27d4eb2f165667c5}, true},
      {"SipHash", "başlangıç değerleri", "özet", 3, {0x736f6d6570736575, 0x646f72616e646f6d, 0x6c7967656e657261, 0x7465646279746573}, true},
      {"Mersenne Twister", "sabitleri", "rastgele sayı", 2, {0x9908b0df, 0x9d2c5680, 0xefc60000, 0x6c078965}, true},
      {"Zstandard", "biçim imzası", "sıkıştırma", 1, {0xfd2fb528}},
      {"LZ4", "çerçeve imzası", "sıkıştırma", 1, {0x184d2204}},
  };
  return s;
}

std::string lowered(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return s;
}

void addFunc(std::vector<u32>& v, int f) {
  if (f >= 0 && std::find(v.begin(), v.end(), (u32)f) == v.end()) v.push_back((u32)f);
}
// [va, va + n) aralığına başvuran fonksiyonlar
std::vector<u32> usersOf(const Program& p, u64 va, u32 n) {
  std::vector<u32> r;
  auto it = std::lower_bound(p.xrefs.begin(), p.xrefs.end(), va, [](const Xref& x, u64 v) { return x.to < v; });
  for (; it != p.xrefs.end() && it->to < va + n && r.size() < 64; ++it)
    if (it->kind != XrefKind::Pointer) addFunc(r, p.functionContaining(it->from));
  return r;
}

void scanTables(const Program& p, std::vector<CryptoHit>& out, const std::atomic<bool>* cancel) {
  struct Pat {
    const Table* t;
    std::vector<u8> b;
    bool big;
  };
  std::vector<Pat> pats;
  for (auto& t : tables())
    for (int big = 0; big < (t.size > 1 ? 2 : 1); big++) {
      Pat q{&t, {}, big != 0};
      for (u64 v : t.v)
        for (int i = 0; i < t.size; i++) q.b.push_back((u8)(v >> (8 * (big ? t.size - 1 - i : i))));
      pats.push_back(std::move(q));
    }
  // İlk iki farklı baytına göre hızlı eleme. Sıfırla başlayanlar her yerde uyar; onlarda ilk sıfır olmayan yere bakılır.
  // İkisi de sıfır olan ikili hiç aranmaz: sıfır bölgeleri atlanır
  struct Key {
    u32 pat, skip;
  };
  std::vector<std::vector<Key>> first(65536);
  for (u32 i = 0; i < pats.size(); i++) {
    u32 k = 0;
    while (k + 2 < pats[i].b.size() && !(pats[i].b[k] && pats[i].b[k + 1])) k++;
    if (!pats[i].b[k] && !pats[i].b[k + 1])
      for (k = 0; k + 2 < pats[i].b.size() && !pats[i].b[k] && !pats[i].b[k + 1];) k++;
    first[(size_t)pats[i].b[k] | (size_t)pats[i].b[k + 1] << 8].push_back({i, k});
  }
  const auto& m = p.img->mem;
  std::vector<std::pair<const Pat*, size_t>> hits;
  std::mutex mx;
  const size_t part = 1u << 22;
  parallelFor(m.size() / part + 1, [&](size_t c) {
    if (cancel && *cancel) return;
    for (size_t i = c * part, e = std::min(m.size(), (c + 1) * part); i < e && i + 1 < m.size(); i++) {
      if (!m[i] && !m[i + 1]) { i = (size_t)(p.img->skipZeros(p.img->base + i, p.img->base + e + 1) - p.img->base) - 2; continue; }
      const auto& v = first[(size_t)m[i] | (size_t)m[i + 1] << 8];
      for (auto& k : v) {
        const Pat& q = pats[k.pat];
        if (i < k.skip || i - k.skip + q.b.size() > m.size()) continue;
        if (memcmp(&m[i - k.skip], q.b.data(), q.b.size())) continue;
        std::lock_guard g(mx);
        hits.push_back({&q, i - k.skip});
      }
    }
  });
  std::sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.second < b.second; });
  for (auto& [q, off] : hits) {
    CryptoHit h;
    h.name = q->t->name, h.what = q->t->what, h.group = q->t->group;
    h.va = p.img->base + off;
    h.funcs = usersOf(p, h.va, q->t->span);
    out.push_back(std::move(h));
  }
}

// Fonksiyonun içinden toplananlar
struct CodeMarks {
  std::map<size_t, std::set<u64>> sets;  // sabit kümesi -> geçen değerler
  std::map<size_t, u64> at;
  u64 aesni = 0, shani = 0, clmul = 0, crc = 0, rdrand = 0;
  u64 golden = 0;           // TEA'nın delta sabiti
  bool shl4 = false, shr5 = false;
  u64 cmp256 = 0;           // 256 ile karşılaştırma
  u64 swap = 0;             // aynı blokta iki bayt okuyup ikisini yer değiştirerek yazma
};

void marksOf(const Program& p, const Function& f, const std::unordered_map<u64, std::vector<size_t>>& index, CodeMarks& r) {
  Insn in;
  for (auto& b : f.blocks) {
    int loads = 0, stores = 0;
    u64 firstStore = 0;
    for (u64 a = b.start; a < b.end; a = in.next()) {
      if (!p.decode(a, in)) break;
      auto first = [&](u64& at) { at = at ? at : a; };
      switch (in.mn) {
        case I_aesenc: case I_aesenclast: case I_aesdec: case I_aesdeclast: case I_aesimc: case I_aeskeygenassist: first(r.aesni); break;
        case I_sha1nexte: case I_sha1msg1: case I_sha1msg2: case I_sha1rnds4: case I_sha256msg1: case I_sha256msg2: case I_sha256rnds2: first(r.shani); break;
        case I_pclmulqdq: first(r.clmul); break;
        case I_crc32: first(r.crc); break;
        case I_rdrand: case I_rdseed: first(r.rdrand); break;
        default: break;
      }
      for (int k = 0; k < in.nops; k++) {
        const Operand& o = in.op[k];
        if (o.isMem() && o.size == 1 && (o.base || o.index)) {
          if (o.acc & AccW) stores++, firstStore = firstStore ? firstStore : a;
          if (o.acc & AccR) loads++;
        }
        u64 v = 0;
        if (o.isImm()) v = (u64)o.imm;
        else if (o.isMem() && !o.absMem() && (o.disp > 0xFFFF || o.disp < -0xFFFF)) v = (u64)o.disp;  // lea r, [r + r - sabit]
        else continue;
        if (in.opsz < 8 || o.isMem()) v &= 0xFFFFFFFF;
        if (v == 0x100 && in.mn == I_cmp) r.cmp256 = r.cmp256 ? r.cmp256 : a;
        if (v == 0x9e3779b9 || v == 0x61c88647) r.golden = r.golden ? r.golden : a;
        if (in.mn == I_shl && v == 4) r.shl4 = true;
        if ((in.mn == I_shr || in.mn == I_sar) && v == 5) r.shr5 = true;
        for (const u64 w : {v, (~v + 1) & (v >> 32 ? ~0ull : 0xFFFFFFFFull)})  // çıkarma olarak da yazılabilir
          if (auto it = index.find(w); it != index.end())
            for (size_t s : it->second) r.sets[s].insert(w), r.at.try_emplace(s, a);
      }
    }
    if (loads >= 2 && stores >= 2 && !r.swap) r.swap = firstStore;
  }
}

void scanCode(const Program& p, std::vector<CryptoHit>& out, const std::atomic<bool>* cancel) {
  std::unordered_map<u64, std::vector<size_t>> index;
  const auto& sets = constSets();
  for (size_t i = 0; i < sets.size(); i++)
    for (u64 v : sets[i].v) index[v].push_back(i);
  std::vector<CodeMarks> all(p.funcs.size());
  parallelFor(p.funcs.size(), [&](size_t i) {
    if (!(cancel && *cancel)) marksOf(p, p.funcs[i], index, all[i]);
  });
  std::map<std::string, size_t> seen;  // aynı algoritma: tek kayıt, birden çok fonksiyon
  auto add = [&](const char* name, const char* what, const char* group, u64 at, size_t f, bool weak) {
    auto [it, fresh] = seen.try_emplace(std::string(name) + "|" + what, out.size());
    if (fresh) out.push_back({name, what, group, at, {}, weak});
    addFunc(out[it->second].funcs, (int)f);
  };
  for (size_t i = 0; i < all.size(); i++) {
    const CodeMarks& m = all[i];
    for (auto& [s, vals] : m.sets)
      if ((int)vals.size() >= sets[s].need) add(sets[s].name, sets[s].what, sets[s].group, m.at.at(s), i, sets[s].weak);
    if (m.aesni) add("AES", "AES-NI komutları", "şifreleme", m.aesni, i, false);
    if (m.shani) add("SHA-1 / SHA-256", "SHA komutları", "özet", m.shani, i, false);
    if (m.clmul) add("CRC / GCM", "taşımasız çarpma komutu (pclmulqdq)", "sağlama", m.clmul, i, true);
    if (m.crc) add("CRC-32C", "crc32 komutu", "sağlama", m.crc, i, false);
    if (m.rdrand) add("RDRAND", "donanım rastgele sayı üreteci", "rastgele sayı", m.rdrand, i, true);
    if (m.golden && m.shl4 && m.shr5) add("TEA / XTEA", "delta sabiti ve kaydırma düzeni", "şifreleme", m.golden, i, false);
    if (m.cmp256 && m.swap && !p.funcs[i].library && p.funcs[i].blocks.size() < 60) add("RC4", "256 baytlık tabloyu karıştıran döngü", "şifreleme", m.swap, i, true);
  }
}

// Harf dizileri: base64 ve benzerleri. 64 farklı karakterden oluşan, sırası değiştirilmiş alfabeler de yakalanır.
void scanAlphabets(const Program& p, std::vector<CryptoHit>& out) {
  static const std::pair<const char*, const char*> known[] = {
      {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", "Base64"},
      {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_", "Base64 (URL)"},
      {"123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz", "Base58"},
      {"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567", "Base32"},
      {"./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", "crypt / bcrypt"},
  };
  for (auto& s : p.strings) {
    const std::string& t = s.text;
    if (t.size() < 32) continue;
    if (t.find("expand 32-byte k") != t.npos || t.find("expand 16-byte k") != t.npos) {
      out.push_back({"ChaCha20 / Salsa20", "“expand 32-byte k” metni", "şifreleme", s.va, usersOf(p, s.va, 16), false});
      continue;
    }
    bool done = false;
    for (auto& [a, n] : known)
      if (const size_t k = t.find(a); k != t.npos) {
        out.push_back({n, "alfabesi", "kodlama", s.va + k * (s.wide ? 2 : 1), usersOf(p, s.va, s.bytes), false});
        done = true;
        break;
      }
    if (done || (t.size() != 64 && t.size() != 65)) continue;
    std::set<char> u(t.begin(), t.begin() + 64);
    size_t alnum = 0;
    for (char c : u) alnum += std::isalnum((u8)c) != 0;
    if (u.size() == 64 && alnum >= 60) out.push_back({"Base64", "karakterlerinin yeri değiştirilmiş alfabe", "kodlama", s.va, usersOf(p, s.va, s.bytes), false});
  }
  for (auto& s : p.strings)
    for (const char* k : {"expand 32-byte k", "expand 16-byte k"})
      if (s.text.size() < 32 && s.text.find(k) != s.text.npos) out.push_back({"ChaCha20 / Salsa20", "“expand 32-byte k” metni", "şifreleme", s.va, usersOf(p, s.va, 16), false});
}

}  // namespace

std::vector<CryptoHit> findCrypto(const Program& p, const std::atomic<bool>* cancel) {
  std::vector<CryptoHit> r;
  scanTables(p, r, cancel);
  scanCode(p, r, cancel);
  scanAlphabets(p, r);
  // Kesin olanlar önce; başkasının içinde kalan genel kayıtlar elenir ("SHA-1 / MD5 başlangıç değerleri" yanında MD5 varsa kalsın, zararı yok)
  std::stable_sort(r.begin(), r.end(), [](const CryptoHit& a, const CryptoHit& b) { return std::tuple(a.weak, a.name) < std::tuple(b.weak, b.name); });
  return r;
}

// ---------------------------------------------------------------- inceleme karşıtı numaralar

const char* trickKindName(Trick::Kind k) {
  static const char* const n[] = {"hata ayıklayıcı arama", "sanal makine / kum havuzu arama", "süre ölçümü", "gizleme"};
  return n[(size_t)k];
}

namespace {

struct Needle {
  const char* text;  // küçük harfle
  Trick::Kind kind;
  const char* what;
  bool whole = false;  // sözcük olarak geçmeli
};
const Needle kNeedles[] = {
    // İnceleme araçları
    {"ollydbg", Trick::Debugger, "OllyDbg"}, {"x64dbg", Trick::Debugger, "x64dbg"}, {"x32dbg", Trick::Debugger, "x32dbg"}, {"windbg", Trick::Debugger, "WinDbg"},
    {"idaq", Trick::Debugger, "IDA"}, {"ida64", Trick::Debugger, "IDA"}, {"ida.exe", Trick::Debugger, "IDA", true}, {"immunitydebugger", Trick::Debugger, "Immunity Debugger"},
    {"processhacker", Trick::Debugger, "Process Hacker"}, {"procmon", Trick::Debugger, "Process Monitor"}, {"procexp", Trick::Debugger, "Process Explorer"}, {"wireshark", Trick::Debugger, "Wireshark"},
    {"dumpcap", Trick::Debugger, "Wireshark"}, {"fiddler", Trick::Debugger, "Fiddler"}, {"httpdebugger", Trick::Debugger, "HTTP Debugger"}, {"dnspy", Trick::Debugger, "dnSpy"},
    {"cheatengine", Trick::Debugger, "Cheat Engine"}, {"cheat engine", Trick::Debugger, "Cheat Engine"}, {"pestudio", Trick::Debugger, "PEStudio"}, {"importrec", Trick::Debugger, "ImportREC"},
    {"lordpe", Trick::Debugger, "LordPE"}, {"tcpview", Trick::Debugger, "TCPView"}, {"autoruns", Trick::Debugger, "Autoruns", true}, {"filemon", Trick::Debugger, "FileMon", true},
    {"regmon", Trick::Debugger, "RegMon", true}, {"joeboxcontrol", Trick::Machine, "Joe Sandbox"},
    // Kum havuzları
    {"sbiedll", Trick::Machine, "Sandboxie"}, {"cuckoomon", Trick::Machine, "Cuckoo Sandbox"}, {"api_log.dll", Trick::Machine, "SunBelt Sandbox"}, {"dir_watch.dll", Trick::Machine, "SunBelt Sandbox"},
    {"pstorec.dll", Trick::Machine, "SunBelt Sandbox"}, {"vmcheck.dll", Trick::Machine, "Virtual PC"}, {"wpespy.dll", Trick::Machine, "WPE Pro"}, {"sxin.dll", Trick::Machine, "360 Sandbox"},
    {"cmdvrt32.dll", Trick::Machine, "Comodo Container"}, {"cmdvrt64.dll", Trick::Machine, "Comodo Container"}, {"avghook", Trick::Machine, "AVG"},
    // Sanal makineler
    {"vboxguest", Trick::Machine, "VirtualBox"}, {"vboxservice", Trick::Machine, "VirtualBox"}, {"vboxtray", Trick::Machine, "VirtualBox"}, {"vboxmouse", Trick::Machine, "VirtualBox"},
    {"vboxsf", Trick::Machine, "VirtualBox"}, {"vbox__", Trick::Machine, "VirtualBox"}, {"vboxminirdr", Trick::Machine, "VirtualBox"}, {"vboxvboxvbox", Trick::Machine, "VirtualBox"},
    {"virtualbox", Trick::Machine, "VirtualBox"}, {"vmwarevmware", Trick::Machine, "VMware"}, {"vmware", Trick::Machine, "VMware"}, {"vmtoolsd", Trick::Machine, "VMware"}, {"vmhgfs", Trick::Machine, "VMware"},
    {"vmmouse", Trick::Machine, "VMware"}, {"vm3dmp", Trick::Machine, "VMware"}, {"qemu", Trick::Machine, "QEMU"}, {"kvmkvmkvm", Trick::Machine, "KVM"}, {"microsoft hv", Trick::Machine, "Hyper-V"},
    {"xenvmmxenvmm", Trick::Machine, "Xen"}, {"xenservice", Trick::Machine, "Xen"}, {"prl_cc", Trick::Machine, "Parallels"}, {"prl_tools", Trick::Machine, "Parallels"}, {"prl hyperv", Trick::Machine, "Parallels"},
    {"vmusrvc", Trick::Machine, "Virtual PC"}, {"vmsrvc", Trick::Machine, "Virtual PC"}, {"tcgtcgtcg", Trick::Machine, "QEMU (TCG)"}, {"bhyve bhyve", Trick::Machine, "bhyve"},
    {"wine_get_version", Trick::Machine, "Wine"}, {"wine_get_unix_file_name", Trick::Machine, "Wine"}, {"systembiosversion", Trick::Machine, "BIOS sürümü"}, {"videobiosversion", Trick::Machine, "ekran BIOS sürümü"},
};

bool wordChar(char c) { return std::isalnum((u8)c) || c == '_'; }

struct TrickFinder {
  const Program& p;
  const FunctionMap& m;
  std::vector<Trick> out;
  std::mutex mx;

  void add(Trick::Kind k, std::string title, std::string detail, u64 at, u64 func, bool weak = false) {
    std::lock_guard g(mx);
    out.push_back({k, std::move(title), std::move(detail), at, func, weak});
  }

  // Yazmaçların ne gösterdiği: süreç bilgi bloğu (PEB) ve oradan ulaşılanlar
  enum What : u8 { Nothing, Teb, Peb, Heap, Ldr };

  void code(const Function& f) {
    const bool x64 = p.img->x64;
    What reg[16]{};
    std::vector<u64> tsc;
    bool vmxh = false, ldr = false;
    u64 inPort = 0;
    Insn in;
    for (auto& b : f.blocks) {
      i64 eax = -1;
      u64 cpuidOne = 0;
      int since = 0;
      bool trapFlag = false;
      for (u64 a = b.start; a < b.end; a = in.next()) {
        if (!p.decode(a, in)) break;
        for (int k = 0; k < in.nops; k++) {
          const Operand& o = in.op[k];
          if (o.isImm() && ((u64)o.imm & 0xFFFFFFFF) == 0x564D5868) vmxh = true;
          if (!o.isMem()) continue;
          if (o.absMem() && o.seg == SegNone && (o.imm == 0x7FFE02D4)) add(Trick::Debugger, "Çekirdek hata ayıklayıcısı var mı diye bakıyor", "KUSER_SHARED_DATA.KdDebuggerEnabled okunuyor", a, f.va);
          if (o.base && o.base.cls == RC::Gpr && !o.index) {
            const What w = reg[o.base.idx & 15];
            const i64 d = o.disp;
            if (w == Peb && d == 2 && o.size == 1) add(Trick::Debugger, "Hata ayıklayıcı işaretini doğrudan bellekten okuyor", "PEB.BeingDebugged; IsDebuggerPresent çağrılmadığı için içe aktarmalarda görünmez", a, f.va);
            if (w == Peb && d == (x64 ? 0xBC : 0x68) && (o.acc & AccR)) add(Trick::Debugger, "NtGlobalFlag değerine bakıyor", "Hata ayıklayıcıyla başlatılan süreçte 0x70 olur", a, f.va);
            if (w == Heap && (d == (x64 ? 0x70 : 0x40) || d == (x64 ? 0x74 : 0x44))) add(Trick::Debugger, "Yığın (heap) bayraklarına bakıyor", "Hata ayıklayıcı altında yığın denetim bayraklarıyla açılır", a, f.va);
            if (w == Ldr) ldr = true;
          }
        }
        switch (in.mn) {
          case I_rdtsc: tsc.push_back(a); break;
          case I_cpuid:
            if (eax == 1) cpuidOne = a, since = 0;
            else if (eax >= 0x40000000 && eax <= 0x400000FF) add(Trick::Machine, "Sanallaştırma yazılımının adını soruyor", std::format("cpuid, eax = {:#x}", (u64)eax), a, f.va);
            break;
          case I_popf:
            if (trapFlag) add(Trick::Debugger, "Tek adım işaretini (trap flag) kendisi açıyor", "Hata ayıklayıcı varsa oluşan istisnayı o yutar, program bunu fark eder", a, f.va);
            break;
          case I_rdtscp: tsc.push_back(a); break;
          case I_or:
            if (in.op[0].isMem() && in.op[0].base.cls == RC::Gpr && in.op[0].base.idx == RSP && in.op[1].isImm() && (in.op[1].imm & 0x100)) trapFlag = true;
            break;
          case I_sidt: case I_sgdt: case I_sldt: case I_str: case I_smsw:
            add(Trick::Machine, std::string("İşlemcinin sistem tablolarına bakıyor (") + mnemonicName(in.mn) + ")", "Eski sanal makinelerde bu tabloların yeri farklıdır", a, f.va);
            break;
          case I_in:
            if (in.op[1].isReg()) inPort = a;
            break;
          case I_int1: add(Trick::Debugger, "int1 (icebp) komutuyla hata ayıklayıcı deniyor", "Hata ayıklayıcı varsa istisnayı o yutar", a, f.va); break;
          case I_int:
            if ((in.op[0].imm & 0xFF) == 0x2D) add(Trick::Debugger, "int 2D komutuyla hata ayıklayıcı deniyor", "Hata ayıklayıcı varsa istisnayı o yutar", a, f.va);
            else if ((in.op[0].imm & 0xFF) == 3) add(Trick::Debugger, "Uzun biçimli int 3 ile hata ayıklayıcı deniyor", "CD 03: bazı hata ayıklayıcılar bu biçimde bir bayt yanlış ilerler", a, f.va);
            break;
          default: break;
        }
        if (cpuidOne && a != cpuidOne) {
          // ecx'in 31. biti: sanal makinedeyiz
          bool bit = false;
          for (int k = 0; k < in.nops; k++)
            if (in.op[k].isImm()) bit |= ((in.mn == I_test || in.mn == I_and) && ((u64)in.op[k].imm & 0xFFFFFFFF) == 0x80000000) || ((in.mn == I_bt || in.mn == I_shr) && in.op[k].imm == 31);
          if (bit) add(Trick::Machine, "Sanal makinede mi çalıştığını işlemciye soruyor", "cpuid 1, ecx'in 31. biti", cpuidOne, f.va), cpuidOne = 0;
          else if (++since > 14) cpuidOne = 0;
        }
        // Yazmaç izleme
        if (in.nops && in.op[0].isGpr() && (in.op[0].acc & AccW)) {
          const int d = in.op[0].reg.idx & 15;
          What w = Nothing;
          if (in.mn == I_mov && in.nops > 1) {
            const Operand& s = in.op[1];
            if (s.isReg() && s.reg.cls == RC::Gpr) w = reg[s.reg.idx & 15];
            else if (s.isMem() && s.seg == (x64 ? SegGS : SegFS) && !s.index && !s.base) w = s.disp == (x64 ? 0x60 : 0x30) || s.imm == (x64 ? 0x60 : 0x30) ? Peb : s.imm == (x64 ? 0x30 : 0x18) ? Teb : Nothing;
            else if (s.isMem() && s.base && s.base.cls == RC::Gpr && !s.index) {
              const What o = reg[s.base.idx & 15];
              if (o == Teb && s.disp == (x64 ? 0x60 : 0x30)) w = Peb;
              else if (o == Peb && s.disp == (x64 ? 0x30 : 0x18)) w = Heap;
              else if (o == Peb && s.disp == (x64 ? 0x18 : 0x0C)) w = Ldr;
            }
          }
          reg[d] = w;
          if (d == RAX) eax = in.mn == I_mov && in.nops > 1 && in.op[1].isImm() ? (i64)((u64)in.op[1].imm & 0xFFFFFFFF) : in.mn == I_xor && in.op[1] .isReg() && in.op[1].reg == in.op[0].reg ? 0 : -1;
        }
        if (in.flow == Flow::Call)
          for (int r : {RAX, RCX, RDX}) reg[r] = Nothing;
      }
    }
    if (inPort && vmxh) add(Trick::Machine, "VMware'in gizli kapısını yokluyor", "in komutu, 'VMXh' değeriyle", inPort, f.va);
    if (tsc.size() >= 2) {
      // Birbirine yakın iki okuma: aradaki kod izleniyor mu diye bakılıyor. Uzaksa çoğunlukla başarım ölçümüdür.
      std::sort(tsc.begin(), tsc.end());
      u64 gap = ~0ull, where = tsc[0];
      for (size_t i = 1; i < tsc.size(); i++)
        if (tsc[i] - tsc[i - 1] < gap) gap = tsc[i] - tsc[i - 1], where = tsc[i - 1];
      const bool tight = gap <= 0x180;
      add(Trick::Timing, tight ? "İki nokta arasında geçen işlemci süresini ölçüyor" : "İşlemcinin zaman sayacını okuyor", std::format("{} rdtsc komutu{}", tsc.size(), tight ? std::format(", en yakın ikisinin arası {} bayt; adım adım ilerlerken süre çok uzar", gap) : "; birbirinden uzak oldukları için başarım ölçümü de olabilir"), where, f.va, !tight);
    }
    if (ldr) add(Trick::Hiding, "Yüklü modülleri elle geziyor", "PEB.Ldr listesi; API adreslerini içe aktarma tablosunu kullanmadan bulmak için yapılır", f.va, f.va);
  }

  void calls(const Function& f, const std::vector<CallUse>& list) {
    std::map<std::string, std::vector<u64>> clocks;
    for (auto& c : list) {
      std::string n = c.name;
      for (std::string_view pre : {"__imp_", "_o_"})
        if (n.starts_with(pre)) n.erase(0, pre.size());
      if (n.starts_with("Zw")) n = "Nt" + n.substr(2);
      auto arg = [&](size_t k) -> i64 { return k < c.args.size() && c.args[k].known ? (i64)c.args[k].value : -1; };
      if (n == "IsDebuggerPresent") add(Trick::Debugger, "Hata ayıklayıcı var mı diye bakıyor", "IsDebuggerPresent", c.at, f.va, true);
      else if (n == "CheckRemoteDebuggerPresent") add(Trick::Debugger, "Hata ayıklayıcı var mı diye bakıyor", "CheckRemoteDebuggerPresent", c.at, f.va);
      else if (n == "NtQueryInformationProcess" && (arg(1) == 7 || arg(1) == 0x1E || arg(1) == 0x1F)) add(Trick::Debugger, "Hata ayıklayıcı var mı diye çekirdeğe soruyor", std::string("NtQueryInformationProcess, ") + (arg(1) == 7 ? "ProcessDebugPort" : arg(1) == 0x1E ? "ProcessDebugObjectHandle" : "ProcessDebugFlags"), c.at, f.va);
      else if (n == "NtSetInformationThread" && arg(1) == 0x11) add(Trick::Debugger, "İş parçacığını hata ayıklayıcıdan gizliyor", "NtSetInformationThread, ThreadHideFromDebugger", c.at, f.va);
      else if (n == "NtQuerySystemInformation" && arg(0) == 0x23) add(Trick::Debugger, "Çekirdek hata ayıklayıcısı var mı diye bakıyor", "NtQuerySystemInformation, SystemKernelDebuggerInformation", c.at, f.va);
      else if (n == "DebugActiveProcess") add(Trick::Debugger, "Bir süreci hata ayıklıyor", "Kendi alt sürecine bağlanıp başka bir hata ayıklayıcının bağlanmasını önlemek için de kullanılır", c.at, f.va, true);
      else if ((n == "CloseHandle" || n == "NtClose") && arg(0) > 0xFFFF && arg(0) != 0xFFFFFFFF && !p.img->contains((u64)arg(0))) add(Trick::Debugger, "Geçersiz bir tutamacı kapatıyor", std::format("{}({:#x}); hata ayıklayıcı varsa istisna oluşur", n, (u64)arg(0)), c.at, f.va);
      else if (n == "BlockInput") add(Trick::Debugger, "Klavye ve fareyi kilitliyor", "BlockInput", c.at, f.va);
      else if ((n == "GetThreadContext" || n == "NtGetContextThread") && debugContext(f)) add(Trick::Debugger, "Donanım kesme noktalarına bakıyor", n + ", CONTEXT_DEBUG_REGISTERS", c.at, f.va);
      else if ((n == "Sleep" || n == "SleepEx") && arg(0) >= 60000 && arg(0) != 0xFFFFFFFF) add(Trick::Timing, "Uzun süre bekliyor", std::format("{} saniye; kum havuzlarının süresini doldurmak için kullanılabilir", arg(0) / 1000), c.at, f.va, true);
      if (n == "GetTickCount" || n == "GetTickCount64" || n == "timeGetTime" || n == "QueryPerformanceCounter")
        if (auto& v = clocks[n]; std::find(v.begin(), v.end(), c.at) == v.end()) v.push_back(c.at);
    }
    for (auto& [n, at] : clocks)
      if (at.size() >= 2) add(Trick::Timing, "İki nokta arasında geçen süreyi ölçüyor", std::format("{} x{}", n, at.size()), at[0], f.va, true);
  }
  bool debugContext(const Function& f) const {
    Insn in;
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next())
        for (int k = 0; k < in.nops; k++)
          if (in.op[k].isImm())
            if (const u64 v = (u64)in.op[k].imm & 0xFFFFFFFF; (v & 0xFFF0FFE0) == 0x00100000 || (v & 0xFFFFFFE0) == 0x00010000)
              if ((v & 0x10) && (v & 0x110000)) return true;
    return false;
  }

  // Araç ve sanal makine adları. Tek başına bir "vmware" sözcüğü yetmez: metni kullanan kod olmalı.
  void text(const std::string& t, u64 at, u64 func) {
    if (t.size() < 3 || t.size() > 300) return;
    const std::string l = lowered(t);
    for (auto& n : kNeedles) {
      const size_t k = l.find(n.text);
      if (k == l.npos) continue;
      const size_t e = k + strlen(n.text);
      if (n.whole && ((k && wordChar(l[k - 1])) || (e < l.size() && wordChar(l[e])))) continue;
      add(n.kind, n.kind == Trick::Debugger ? "İnceleme araçlarını arıyor" : "Sanal makine ya da kum havuzu izi arıyor", std::string(n.what) + ": “" + t.substr(0, 80) + "”", at, func, l.find(' ') != l.npos && l.size() > 40);
      return;
    }
  }

  void run(const Secrets* s) {
    parallelFor(p.funcs.size(), [&](size_t i) {
      const FuncKind k = m.info[i].kind;
      if (p.funcs[i].library || k == FuncKind::Library || k == FuncKind::Startup || p.funcs[i].virt) return;
      code(p.funcs[i]);
      calls(p.funcs[i], m.info[i].calls);
    });
    std::unordered_map<u32, u32> user;
    for (size_t i = 0; i < m.info.size(); i++)
      if (!p.funcs[i].library)
        for (u32 k : m.info[i].strings) user.try_emplace(k, (u32)i);
    // Tablolarda duran adlar (işaretçiyle ulaşılan) da sayılır
    for (size_t k = 0; k < p.strings.size(); k++) {
      const auto it = user.find((u32)k);
      const auto refs = p.xrefsTo(p.strings[k].va);
      if (it == user.end() && refs.empty()) continue;
      text(p.strings[k].text, p.strings[k].va, it == user.end() ? 0 : p.funcs[it->second].va);
    }
    if (s)
      for (auto& h : s->strings) text(h.text, h.at, h.func);
    finish();
  }
  void finish() {
    std::sort(out.begin(), out.end(), [](const Trick& a, const Trick& b) { return std::tie(a.weak, a.kind, a.title, a.at, a.detail) < std::tie(b.weak, b.kind, b.title, b.at, b.detail); });
    out.erase(std::unique(out.begin(), out.end(), [](const Trick& a, const Trick& b) { return a.at == b.at && a.title == b.title; }), out.end());
  }
};

}  // namespace

std::vector<Trick> findTricks(const Program& p, const FunctionMap& m, const Secrets* s) {
  TrickFinder f{p, m, {}, {}};
  f.run(s);
  return std::move(f.out);
}
std::vector<Trick> findLiveTricks(const Program& p, const FunctionMap& m, const std::map<u64, std::vector<CallUse>>& calls, const std::vector<std::pair<std::string, u64>>& texts) {
  TrickFinder f{p, m, {}, {}};
  for (auto& [va, list] : calls)
    if (const Function* fn = p.functionAt(va)) f.calls(*fn, list);
  for (auto& [t, at] : texts) {
    const int k = p.functionContaining(at);
    f.text(t, at, k < 0 ? 0 : p.funcs[(size_t)k].va);
  }
  f.finish();
  return std::move(f.out);
}

}  // namespace nester
