// Kuralların dayandığı okuyucuların denemesi.
//   kural_check imza            imza yazımının her parçası, bilinen baytlarda
//   kural_check pe DOSYA...     içe/dışa aktarma ve kaynaklar, programın kendi okuyucusuyla aynı mı
//   kural_check net DOSYA       .NET yöntemleri: sıra, ad alanı, tip, ad, kod boyu, hata yakalama var mı, kodun toplamı
//   kural_check bozuk SANİYE TOHUM DOSYA...   rastgele bozulmuş kopyalar; bellek denetimli derlemede (NESTER_ASAN) anlamlı
#include <chrono>
#include <cstdio>
#include <random>

#include "imza.h"
#include "pe.h"

using namespace nester;
using namespace nester::kural;

namespace {
int bad = 0, all = 0;
void check(const std::string& name, bool ok, const std::string& seen = {}) {
  all++;
  if (!ok) bad++, printf("HATA %s  %s\n", name.c_str(), seen.c_str());
}

void patterns() {
  std::vector<u8> d(256, 0xCC);
  const u8 head[] = {0x60, 0xE8, 0x03, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 'U', 'P', 'X', '1', 0x00, 0x90, 0xC3, 0xEB, 0xEE};
  std::memcpy(d.data(), head, sizeof head);
  d[40] = 0x41, d[70] = 0xAB, d[71] = 0xCD;
  const u32 abs = 0x400000 + 0x1000 + 9;  // 9. bayt
  std::memcpy(&d[100], &abs, 4);
  const Places w{[](u64 va) { return va >= 0x401000 && va < 0x401100 ? (i64)(va - 0x401000) : (i64)-1; }, [](i64 at) { return at >= 0 && at < 256 ? at + 0x401000 : (i64)-1; }};
  struct Case {
    const char* text;
    i64 at;
    bool want;
  };
  const Case cases[] = {
      {"60E8", 0, true}, {"60 e8", 0, true}, {"60E9", 0, false}, {"60..03", 0, true}, {"60??03", 0, true}, {"60....00", 0, true}, {"60....01", 0, false},
      {"'UPX1'", 9, true}, {"'UPX'31", 9, true}, {"'upx'", 9, false}, {"**", 0, true}, {"**", 13, false}, {"%%%%%%%%", 9, true}, {"%%", 13, false},
      {"%&", 12, true}, {"%&", 9, false}, {"!%", 13, true}, {"!%", 9, false}, {"_%", 14, true}, {"_%", 13, false}, {"_%", 9, false},
      {"E8$$$$$$$$'UPX'", 1, true}, {"E8$$$$$$$$'UPY'", 1, false}, {"EB$$60E8", 16, true}, {"EB$$61", 16, false}, {"########'UPX'", 100, true}, {"########'UPY'", 100, false},
      {"60+'UPX'", 0, true}, {"60+41", 0, false}, {"60++41", 0, true}, {"60+++ABCD", 0, true}, {"60++ABCD", 0, false}, {"CC", 255, true}, {"CCCC", 255, false}, {"CC", 256, false}, {"CC", -1, false},
      {"6", 0, false}, {"6G", 0, false}, {"'UPX", 9, false}, {"", 0, false}, {"E8$$$", 1, false}, {"60+", 0, false}, {"$$$$$$$$", 251, false}};
  for (auto& c : cases) check(std::string("imza ") + c.text + " @" + std::to_string(c.at), matchPattern(parsePattern(c.text), d, c.at, w) == c.want);
  struct Search {
    const char* text;
    i64 from, size, want;
  };
  const Search finds[] = {{"'UPX'", 0, 256, 9}, {"'UPX'", 0, 12, 9}, {"'UPX'", 0, 11, -1}, {"'UPX'", 9, 3, 9}, {"'UPX'", 10, 200, -1}, {"'UPX'", 0, -1, 9}, {"..'PX'", 0, 256, 9}, {"%%%%%%%%", 0, 256, 7},
                          {"ABCD", 60, 1000, 70}, {"CC", 255, 1, 255}, {"CC", 256, 1, -1}, {"CC", 0, 0, -1}, {"EB$$60", 0, 256, 16}, {"**00", 0, 256, 2}};
  for (auto& f : finds) {
    const i64 k = findPattern(parsePattern(f.text), d, f.from, f.size, w, [] { return false; });
    check(std::format("arama {} {}+{}", f.text, f.from, f.size), k == f.want, std::format("{} yerine {}", f.want, k));
  }
  // Rastgele: hızlı arama, tek tek denemeyle aynı yeri bulmalı
  u32 seed = 7;
  auto next = [&](u32 n) { return (seed = seed * 1103515245 + 12345, seed >> 16) % n; };
  for (int k = 0; k < 20000; k++) {
    std::vector<u8> t(1 + next(80));
    for (u8& b : t) b = (u8)next(3);
    std::string s;
    for (u32 n = 1 + next(4), i = 0; i < n; i++) {
      const u32 r = next(8);
      s += r < 5 ? std::format("{:02X}", next(3)) : r == 5 ? std::string("..") : r == 6 ? std::string("**") : std::format("+{:02X}", next(3));
    }
    const Pattern p = parsePattern(s);
    const i64 from = next((u32)t.size()), size = next((u32)t.size() + 4), end = std::min<i64>(from + size, (i64)t.size());
    i64 slow = -1;
    for (i64 at = from; at < end && slow < 0; at++)
      if ((!p.length || at + (i64)p.length <= end) && matchPattern(p, t, at, w)) slow = at;
    const i64 fast = findPattern(p, t, from, size, w, [] { return false; });
    check("rastgele " + s, slow == fast, std::format("{} yerine {}", slow, fast));
  }
}

void compare(const wchar_t* path) {
  std::string err;
  const auto img = Image::load(path, err);
  const std::string n = toUtf8(path);
  if (!img) return void(printf("açılmadı %s: %s\n", n.c_str(), err.c_str()));
  const Pe p(*img);
  size_t mine = 0, theirs = 0, named = 0, exported = 0;
  for (auto& l : p.libs) mine += l.functions.size();
  for (auto& m : img->imports) theirs += !m.delay;
  check(n + " alınan", mine == theirs, std::format("{} / {}", mine, theirs));
  std::unordered_set<std::string> names;
  for (auto& e : p.exports)
    if (!e.empty()) named++, names.insert(e);
  for (auto& e : img->exports) exported += !e.name.empty() && names.contains(e.name);
  std::unordered_set<u32> places;  // aynı yere iki ad verilmişse biri sırada görünür
  for (auto& e : img->exports) if (!e.name.empty()) places.insert(e.ordinal);
  check(n + " verilen", named == places.size() && exported >= named, std::format("{} / {}, ortak {}", named, places.size(), exported));
  check(n + " kaynak", p.resources.size() == img->resources.size(), std::format("{} / {}", p.resources.size(), img->resources.size()));
  bool same = p.sections.size() == img->sections.size();
  for (size_t k = 0; same && k < p.sections.size(); k++) same = p.sections[k].rva == img->sections[k].rva && (p.sections[k].off & (img->fileAlign >= 0x200 ? ~0x1FFu : ~0u)) == img->sections[k].rawOff && p.sections[k].flags == img->sections[k].flags;
  check(n + " bölüm", same);
  // Adres çevirisi iki yönde birbirini tutmalı
  for (auto& s : p.sections)
    for (const u32 k : {0u, s.size / 2, s.size ? s.size - 1 : 0}) {
      if (k >= s.size || k >= s.vsize) continue;
      const i64 o = p.toOffset((u64)s.rva + k);
      check(n + " adres " + s.name, o == (i64)s.off + k && p.toRva(o) == (i64)s.rva + k, std::format("{:X} -> {:X}", s.rva + k, o));
    }
}

int methods(const wchar_t* path) {
  std::string err;
  const auto img = Image::load(path, err);
  if (!img) return printf("%s\n", err.c_str()), 1;
  const Net n = readNet(*img);
  for (size_t k = 1; k < n.methods.size(); k++) {
    const auto& m = n.methods[k];
    u32 sum = 0;
    if (m.body)
      for (u32 i = 0; i < m.size; i++) sum = sum * 31 + img->file[(size_t)m.code + i];
    printf("%zu\t%.*s\t%.*s\t%.*s\t%u\t%d\t%u\n", k, (int)n.types[m.owner].space.size(), n.types[m.owner].space.data(), (int)n.types[m.owner].name.size(), n.types[m.owner].name.data(), (int)m.name.size(), m.name.data(),
           m.body ? m.size : 0, m.handlers, sum);
  }
  return 0;
}

// Yalnız okuyucular çalışır: bozuk_check'ten yüzlerce kat hızlı. Bozulan yerler tabloların kendisi: başlık, dizinlerin gösterdiği yerler, .NET üst verisi
int spoiled(double secs, u64 seed, std::span<wchar_t*> paths) {
  std::vector<std::pair<std::string, std::vector<u8>>> good;
  std::vector<std::vector<std::pair<size_t, size_t>>> places;
  for (const wchar_t* p : paths) {
    std::string err;
    std::vector<u8> f;
    const auto img = Image::load(p, err);
    if (!img || !readFile(p, f, err)) return printf("%s\n", err.c_str()), 2;
    std::vector<std::pair<size_t, size_t>> w{{0x3C, 0x400}, {0, f.size()}};
    auto add = [&](u64 rva, size_t n) {
      if (const auto o = rva ? img->fileOffset(img->base + rva) : std::nullopt; o && *o < f.size()) w.push_back({*o, std::min(f.size(), *o + n)});
    };
    for (const int d : {0, 1, 2, 6, 14}) add(img->directory(d).first, std::clamp<size_t>(img->directory(d).second, 64, 0x600));
    if (const u8* cli = img->at(img->base + img->directory(14).first, 72); cli && img->directory(14).first) {
      u32 md = 0, size = 0;
      std::memcpy(&md, cli + 8, 4), std::memcpy(&size, cli + 12, 4);
      add(md, 0x80), add(md, 0x400), add(md, size);
    }
    places.push_back(std::move(w)), good.push_back({toUtf8(p), std::move(f)});
  }
  const auto t0 = std::chrono::steady_clock::now();
  auto since = [](auto t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); };
  static const u32 odd[] = {0, 1, 2, 0x7F, 0x80, 0xC0, 0xDF, 0xFF, 0x1000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFF0, 0xFFFFFFFF};
  size_t n = 0, opened = 0, net = 0;
  double slow = 0;
  u64 slowSeed = 0, sum = 0;
  for (; since(t0) < secs || !n; seed++, n++) {
    std::mt19937_64 r(seed);
    const size_t k = r() % good.size();
    auto f = good[k].second;
    for (u64 m = 1 + r() % 12; m--;) {
      const auto [a, b] = places[k][r() % places[k].size()];
      const size_t at = a + r() % (b - a);
      const u32 v = r() & 1 ? odd[r() % std::size(odd)] : (u32)r();
      if (at + 4 <= f.size()) std::memcpy(&f[at], &v, r() % 3 ? r() % 3 ? 1 : 2 : 4);
    }
    if (r() % 10 == 0) f.resize(1 + r() % f.size());
    printf("\r%llu", seed), fflush(stdout);  // çökerse son yazılan tohumdan yinelenir
    const auto t = std::chrono::steady_clock::now();
    std::string err;
    if (const auto img = Image::parse(std::move(f), "bozuk.exe", err)) {
      opened++;
      const Pe p(*img);
      const Net w = readNet(*img);
      net += w.ok;
      for (size_t i = 0; i < p.sections.size(); i++) sum += (u64)p.toRva(p.sections[i].off) + p.sections[i].name.size();
      for (auto& x : p.resources) sum += p.num(x.off, 4);
      for (u32 i = 0; i < w.methods.size() && i < 200; i++) {
        auto& m = w.methods[i];
        sum += m.name.size() + w.types[m.owner].name.size() + w.calls(*img, i, (u32)(r() % w.methods.size())) + w.method(w.types[m.owner].space, w.types[m.owner].name, m.name);
        for (const u8 x : m.signature) sum += x;
        if (m.body && (u64)m.code + m.size > img->file.size()) bad++, printf("\ntohum %llu: yöntem %u dosyanın dışına taşıyor: %llX + %X > %zX\n", seed, i, (u64)m.code, m.size, img->file.size());
        else if (m.body && m.size) sum += img->file[(size_t)m.code + m.size - 1];
      }
      for (u32 i = 0; i < w.types.size() && i < 100; i++) sum += w.type(w.types[i].space, w.types[i].name) + (w.fields.size() > 1 ? w.field(w.types[i].space, w.types[i].name, w.fields[1 + r() % (w.fields.size() - 1)]) : 0);
      for (int i = 0; i < 100; i++) sum += w.userString(*img, 0x70000000u | (u32)(r() % 0x400)).value_or("").size();
      sum += w.userString(*img, (u32)r()).has_value();
      const Places q{[&](u64 va) { return va >= img->base ? p.toOffset(va - img->base) : -1; }, [&](i64 at) { const i64 x = p.toRva(at); return x < 0 ? -1 : (i64)img->base + x; }};
      for (const char* s : {"E8$$$$$$$$55", "FF15########", "'BSJB'....+'#~'", "%%%%%%%%**..C3", "60E8$$$$$$$$++5D"}) sum += (u64)findPattern(parsePattern(s), img->file, (i64)(r() % img->file.size()), (i64)(r() % (2 * img->file.size())) - 1, q, [] { return false; });
    }
    if (const double d = since(t); d > slow) slow = d, slowSeed = seed;
  }
  printf("\rtamam: %zu deneme, %zu açıldı, %zu .NET, en uzun %.2f sn (tohum %llu), toplam %llX\n", n, opened, net, slow, slowSeed, sum);
  return bad != 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  const std::wstring_view what = argc > 1 ? argv[1] : L"";
  if (what == L"net" && argc > 2) return methods(argv[2]);
  if (what == L"bozuk" && argc > 4) return spoiled(_wtof(argv[2]), wcstoull(argv[3], nullptr, 10), {argv + 4, (size_t)argc - 4});
  if (what == L"imza") patterns();
  else if (what == L"pe" && argc > 2) for (int k = 2; k < argc; k++) compare(argv[k]);
  else return printf("kural_check imza | pe DOSYA... | net DOSYA | bozuk SANİYE TOHUM DOSYA...\n"), 2;
  printf("%d denetim, %d hata\n", all, bad);
  return bad != 0;
}
