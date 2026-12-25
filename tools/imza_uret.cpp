// Kitaplık imzaları üretir: statik kitaplıklardaki (.lib) fonksiyonların özetleri -> data/imzalar.bin
//   imza_uret <cikti.bin> <kitaplik.lib ya da nesne.obj>...
// Kitaplıkların kodu saklanmaz; yalnızca ad, boy, 64 bit özet ve başka adlara başvuru yerleri yazılır.
#include <cstdio>
#include <cstring>

#include "nester/libsig.h"

using namespace nester;

namespace {
struct Rel {
  u32 off;
  u32 sym;
  u16 type;
};
struct Sym {
  std::string name;
  u32 value = 0;
  i32 section = 0;
  u16 type = 0;
  u8 cls = 0;
};

struct Builder {
  std::vector<std::string> names{""};
  std::unordered_map<std::string, u32> nameAt{{"", 0}};
  std::vector<LibSig> sigs;
  std::vector<LibRef> refs;
  std::set<std::tuple<u32, u64, u32, u16, u64>> seen;
  size_t objects = 0, functions = 0;

  u32 name(const std::string& s) {
    auto [it, isNew] = nameAt.try_emplace(s, (u32)names.size());
    if (isNew) names.push_back(s);
    return it->second;
  }
  // Derleyicinin kendi iç adları bir şey anlatmaz
  static bool useful(const std::string& s) {
    if (s.empty() || s[0] == '$' || s[0] == '.' || s.starts_with("??_C@") || s.starts_with("__real@") || s.starts_with("__xmm@") || s.starts_with("__ymm@") || s.starts_with("??_R")) return false;
    return true;
  }

  void object(const u8* p, size_t n) {
    if (n < 20) return;
    auto rd = [&](size_t o, auto& v) {
      if (o + sizeof v > n) return false;
      std::memcpy(&v, p + o, sizeof v);
      return true;
    };
    u16 m = 0, m2 = 0;
    rd(0, m), rd(2, m2);
    u32 nSec = 0, symOff = 0, nSym = 0;
    size_t secAt = 0, symSize = 18;
    bool big = false;
    if (m == 0 && m2 == 0xFFFF) {
      u16 ver = 0;
      rd(4, ver);
      if (ver < 2) return;  // içe aktarma kaydı
      rd(6, m);
      rd(44, nSec), rd(48, symOff), rd(52, nSym);
      secAt = 56, symSize = 20, big = true;
    } else {
      u16 s = 0, opt = 0;
      rd(2, s), rd(8, symOff), rd(12, nSym), rd(16, opt);
      nSec = s, secAt = 20 + opt;
    }
    if (m != 0x14C && m != 0x8664) return;
    const bool x64 = m == 0x8664;
    objects++;
    const size_t strAt = symOff + (size_t)nSym * symSize;
    auto str = [&](u32 o) {
      const size_t a = strAt + o;
      return a < n ? std::string((const char*)p + a, strnlen((const char*)p + a, n - a)) : std::string();
    };
    std::vector<Sym> syms(nSym);
    std::vector<u32> weak(nSym, UINT32_MAX);
    for (u32 i = 0; i < nSym; i++) {
      const size_t a = symOff + (size_t)i * symSize;
      if (a + symSize > n) return;
      Sym& s = syms[i];
      u32 z = 0;
      rd(a, z);
      if (z) s.name = std::string((const char*)p + a, strnlen((const char*)p + a, 8));
      else rd(a + 4, z), s.name = str(z);
      rd(a + 8, s.value);
      if (big) rd(a + 12, s.section);
      else {
        i16 q = 0;
        rd(a + 12, q), s.section = q;
      }
      rd(a + (big ? 16 : 14), s.type);
      s.cls = p[a + (big ? 18 : 16)];
      i += p[a + (big ? 19 : 17)];
    }
    for (u32 si = 0; si < nSec; si++) {
      const size_t a = secAt + (size_t)si * 40;
      u32 rawSize = 0, raw = 0, relAt = 0, flags = 0;
      u16 nRel = 0;
      if (a + 40 > n) return;
      rd(a + 16, rawSize), rd(a + 20, raw), rd(a + 24, relAt), rd(a + 32, nRel), rd(a + 36, flags);
      if (!(flags & 0x20000020) || !raw || (size_t)raw + rawSize > n) continue;
      if (!memcmp(p + a, ".text$x", 7)) continue;  // istisna blokları
      std::vector<Rel> rel;
      u32 count = nRel;
      size_t ra = relAt;
      if ((flags & 0x01000000) && nRel == 0xFFFF) rd(relAt, count), ra += 10, count--;
      for (u32 i = 0; i < count; i++, ra += 10) {
        Rel r{};
        if (!rd(ra, r.off) || !rd(ra + 4, r.sym) || !rd(ra + 8, r.type)) break;
        rel.push_back(r);
      }
      std::sort(rel.begin(), rel.end(), [](auto& x, auto& y) { return x.off < y.off; });
      // Bölümdeki fonksiyonlar
      std::vector<std::pair<u32, u32>> fn;  // konum, sembol
      std::set<u32> marks;
      for (u32 i = 0; i < nSym; i++) {
        const Sym& s = syms[i];
        if (s.section != (i32)si + 1 || s.name.empty()) continue;
        if (s.type == 0x20 && (s.cls == 2 || s.cls == 3)) fn.push_back({s.value, i});
      }
      std::sort(fn.begin(), fn.end());
      for (size_t k = 0; k < fn.size(); k++) {
        size_t q = k + 1;  // aynı yerdeki öteki adlar da ayrı imza olur
        while (q < fn.size() && fn[q].first == fn[k].first) q++;
        u32 len = (q < fn.size() ? fn[q].first : rawSize) - fn[k].first;
        const u8* c = p + raw + fn[k].first;
        while (len && (c[len - 1] == 0xCC)) len--;
        if (len < 5 || len > 60000) continue;
        add(c, len, x64, fn[k].first, rel, syms, syms[fn[k].second].name);
      }
    }
  }

  void add(const u8* c, u32 len, bool x64, u32 base, const std::vector<Rel>& rel, const std::vector<Sym>& syms, const std::string& nm) {
    LibSig s;
    s.len = (u16)len, s.x64 = x64;
    std::vector<u8> b(c, c + len);
    std::vector<LibRef> rs;
    for (auto& r : rel) {
      if (r.off < base || r.off >= base + len) continue;
      LibRef q;
      q.off = (u16)(r.off - base);
      q.size = 4;
      if (x64) {
        if (r.type == 1) q.size = 8, q.kind = LibRef::Abs;                                  // ADDR64
        else if (r.type >= 4 && r.type <= 9) q.kind = (u8)(LibRef::Rel + (r.type - 4));     // REL32, REL32_1 ...
        else q.kind = LibRef::Other;                                                        // ADDR32NB, SECREL ...
      } else {
        q.kind = r.type == 20 ? LibRef::Rel : r.type == 6 ? LibRef::Abs : LibRef::Other;
        if (r.type == 10) q.size = 2;
      }
      if (q.off + q.size > len) return;
      // Aynı nesnedeki etiketler (atlama tabloları) ve adsız veriler adsız başvuru sayılır
      const Sym* y = r.sym < syms.size() ? &syms[r.sym] : nullptr;
      i32 addend = 0;
      if (q.size == 4) std::memcpy(&addend, b.data() + q.off, 4);
      if (y && useful(y->name) && y->cls != 6 && !addend && q.kind != LibRef::Other) q.name = name(y->name);
      std::memset(b.data() + q.off, 0, q.size);
      rs.push_back(q);
    }
    s.key = codeKey(c, len, x64);
    s.hash = codeHash(b.data(), len);
    s.name = name(nm);
    if (!s.key) return;
    functions++;
    // Aynı ad ve aynı kod, başka yerlere başvurabilir: __scrt_common_main_seh -> main ya da wmain
    u64 to = 0;
    for (auto& q : rs) to = (to ^ q.name) * 0xFF51AFD7ED558CCDull, to ^= to >> 32;
    if (!seen.insert({s.key, s.hash, s.name, s.len, to}).second) return;
    s.refAt = (u32)refs.size(), s.refs = (u16)rs.size();
    refs.insert(refs.end(), rs.begin(), rs.end());
    sigs.push_back(s);
  }

  void library(const std::vector<u8>& f) {
    if (f.size() < 8 || memcmp(f.data(), "!<arch>\n", 8)) return object(f.data(), f.size());  // tek nesne dosyası
    size_t a = 8;
    while (a + 60 <= f.size()) {
      const std::string sz((const char*)&f[a + 48], 10);
      const size_t n = (size_t)atoll(sz.c_str());
      const char c = (char)f[a];
      const bool special = c == '/' && !(f[a + 1] >= '0' && f[a + 1] <= '9');
      if (!special && a + 60 + n <= f.size()) object(&f[a + 60], n);
      a += 60 + n + (n & 1);
    }
  }
};
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) return printf("imza_uret <cikti.bin> <kitaplik.lib ya da nesne.obj>...\n"), 1;
  Builder b;
  std::vector<std::wstring> in(argv + 2, argv + argc);
  if (in[0][0] == L'@') {  // dosya listesi
    std::vector<u8> f;
    std::string err;
    if (!readFile(in[0].substr(1), f, err)) return printf("%s\n", err.c_str()), 1;
    in.clear();
    std::string line;
    for (u8 c : f)
      if (c == '\n') {
        if (!line.empty()) in.push_back(toWide(line));
        line.clear();
      } else if (c != '\r') line += (char)c;
  }
  for (auto& path : in) {
    std::vector<u8> f;
    std::string err;
    if (!readFile(path, f, err)) {
      printf("okunamadi: %s\n", toUtf8(path).c_str());
      continue;
    }
    const size_t before = b.sigs.size();
    b.library(f);
    if (b.sigs.size() > before) printf("%7zu yeni imza  %s\n", b.sigs.size() - before, toUtf8(path).c_str());
  }
  std::string err;
  if (!saveLibSigs(argv[1], b.names, b.sigs, b.refs, err)) return printf("%s\n", err.c_str()), 1;
  printf("%zu nesne, %zu fonksiyon, %zu imza, %zu ad, %zu basvuru\n", b.objects, b.functions, b.sigs.size(), b.names.size(), b.refs.size());
  return 0;
}
