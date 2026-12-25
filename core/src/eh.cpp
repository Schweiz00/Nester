#include "nester/eh.h"

#include "gcc.h"

namespace nester {

const char* ehKindName(EhBlock::Kind k) {
  static const char* const n[] = {"catch", "temizlik", "__except süzgeci", "__except", "__finally"};
  return n[(size_t)k];
}

namespace {
// ".?AVruntime_error@std@@" -> "std::runtime_error", ".H" -> "int"
std::string typeText(const std::string& raw) {
  if (raw.starts_with(".?A")) return demangleType(raw);
  if (raw.size() < 2 || raw[0] != '.') return raw;
  const bool ptr = raw[1] == 'P' || raw[1] == 'Q' || raw[1] == 'A';
  for (const char* tail : {ptr ? "EA" : "A", "A"}) {
    const std::string m = "?x@@3" + raw.substr(1) + tail;
    std::string d = demangle(m, false);
    if (d == m) continue;
    if (const size_t k = d.rfind(" x"); k != d.npos && k + 2 == d.size()) d.resize(k);
    else if (const size_t q = d.rfind("x"); q != d.npos && q + 1 == d.size()) d.resize(q);
    while (!d.empty() && d.back() == ' ') d.pop_back();
    return d;
  }
  return raw;
}

// Durum numarası -> kodun o durumda olduğu adres aralığı; duruma göre sıralı, her durum bir kez. Fonksiyonun her durumu
// için bütün harita baştan gezilmesin
struct States {
  struct Span {
    i32 st;
    u64 from, to;
  };
  std::vector<Span> v;
  void sort() {
    std::sort(v.begin(), v.end(), [](const Span& a, const Span& b) { return a.st < b.st; });
    size_t n = 0;
    for (const Span& s : v) {
      if (n && v[n - 1].st == s.st) v[n - 1].from = std::min(v[n - 1].from, s.from), v[n - 1].to = std::max(v[n - 1].to, s.to);
      else v[n++] = s;
    }
    v.resize(n);
  }
  // Bakılan durum sayısını döndürür
  size_t range(i32 lo, i32 hi, u64& b, u64& e) const {
    size_t n = 0;
    for (auto it = std::lower_bound(v.begin(), v.end(), lo, [](const Span& s, i32 x) { return s.st < x; }); it != v.end() && it->st <= hi; ++it, n++) {
      if (!b || it->from < b) b = it->from;
      e = std::max(e, it->to);
    }
    return n;
  }
};

struct Reader {
  const Image& I;
  std::vector<EhBlock> out;
  ReadLimit left{I};
  std::unordered_map<u64, std::string> types;

  bool put(std::vector<EhBlock>& to, const EhBlock& k) {
    if (!left.take(sizeof k + k.type.size())) return false;
    return to.push_back(k), true;
  }

  bool code(u64 va) const { return va && I.isCode(va); }
  bool data(u64 va, size_t n = 4) const {
    const Section* s = I.sectionAt(va);
    return s && !s->exec() && I.contains(va, n);
  }
  std::string typeName(u64 desc) {
    if (!data(desc, 24)) return "?";
    const auto [it, fresh] = types.try_emplace(desc, "?");
    if (fresh)
      if (const std::string raw = I.readCString(desc + 2 * (u64)I.ptrSize(), 1024); left.take(raw.size() * 8 + 256)) it->second = typeText(raw);
    return it->second;
  }
  static std::string withQualifiers(std::string t, u32 adj) {
    if (adj & 1) t = "const " + t;
    if (adj & 8) t += "&";
    return t;
  }

  u64 endOf(u64 a) const {
    const UnwindEntry* u = I.unwindAt(a);
    return u ? I.base + u->end : a;
  }

  // ---- __CxxFrameHandler3 ----
  bool isFH3(u64 fi) const {
    u32 m = 0;
    if (!data(fi, 36) || !I.read(fi, m)) return false;
    m &= 0x1FFFFFFF;
    return m >= 0x19930520 && m <= 0x19930522;
  }
  // Tablodaki adresler x64'te görüntü başına göre, x86'da mutlaktır
  u64 abs(u32 v) const { return !v ? 0 : I.x64 ? I.base + v : v; }
  void fh3(u64 owner, u64 fi) {
    u32 h[9]{};
    if (!I.read(fi, h)) return;
    const i32 states = (i32)h[1];
    const u64 unwind = abs(h[2]), tries = abs(h[4]), ips = I.x64 ? abs(h[6]) : 0;
    const u32 nTry = h[3], nIp = I.x64 ? h[5] : 0;
    if (states < 0 || states > 65536 || nTry > 65536 || nIp > 1000000) return;
    States at;
    for (u32 i = 0; i < nIp && left.take(sizeof(States::Span)); i++) {
      u32 a[2]{}, n[2]{};
      if (!I.read(ips + 8ull * i, a)) break;
      const u64 from = abs(a[0]);
      at.v.push_back({(i32)a[1], from, i + 1 < nIp && I.read(ips + 8ull * (i + 1), n) ? abs(n[0]) : endOf(from)});
    }
    at.sort();
    for (u32 t = 0; t < nTry; t++) {
      u32 r[5]{};
      if (!I.read(tries + 20ull * t, r) || r[3] > 256) return;
      EhBlock k;
      k.func = owner, k.anchor = fi;
      if (!left.take(20 + at.range((i32)r[0], (i32)r[1], k.begin, k.end))) return;
      const u64 hs = abs(r[4]);
      const u32 step = I.x64 ? 20 : 16;
      for (u32 c = 0; c < r[3]; c++) {
        u32 q[4]{};
        if (!I.read(hs + (u64)step * c, q) || !code(abs(q[3]))) break;
        k.kind = EhBlock::Catch;
        k.handler = abs(q[3]);
        k.type = q[1] ? withQualifiers(typeName(abs(q[1])), q[0]) : "...";
        if (!put(out, k)) return;
      }
    }
    for (i32 s = 0; s < states && unwind; s++) {
      u32 u[2]{};
      if (!left.take(8) || !I.read(unwind + 8ull * (u32)s, u)) return;
      if (!code(abs(u[1]))) continue;
      EhBlock k;
      k.func = owner, k.anchor = fi, k.kind = EhBlock::Cleanup, k.handler = abs(u[1]);
      at.range(s, s, k.begin, k.end);
      if (!put(out, k)) return;
    }
  }

  // ---- __CxxFrameHandler4: sıkıştırılmış tablo ----
  struct Bytes {
    const Image& I;
    u64 at;
    bool ok = true;
    u8 byte() {
      u8 b = 0;
      if (!I.read(at++, b)) ok = false;
      return b;
    }
    u32 raw() {
      u32 v = 0;
      if (!I.read(at, v)) ok = false;
      at += 4;
      return v;
    }
    u32 packed() {
      u8 b[5]{};
      if (!I.read(at, b[0])) return ok = false, 0;
      const int n = !(b[0] & 1) ? 1 : (b[0] & 3) == 1 ? 2 : (b[0] & 7) == 3 ? 3 : (b[0] & 15) == 7 ? 4 : 5;
      for (int i = 1; i < n; i++)
        if (!I.read(at + (u64)i, b[i])) return ok = false, 0;
      at += (u64)n;
      if (n == 5) return (u32)b[1] | (u32)b[2] << 8 | (u32)b[3] << 16 | (u32)b[4] << 24;
      const u32 v = (u32)b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
      return n == 4 ? v >> 4 : (v & ((1u << (8 * n)) - 1)) >> n;
    }
  };
  bool fh4(u64 owner, u64 fi) {
    if (!data(fi, 9)) return false;
    Bytes b{I, fi};
    const u8 h = b.byte();
    if (h & 0x80) return false;
    if (h & 4) b.packed();
    const u32 unwind = h & 8 ? b.raw() : 0, tries = h & 16 ? b.raw() : 0, ips = b.raw();
    if (!b.ok || (unwind && !data(I.base + unwind)) || (tries && !data(I.base + tries)) || !data(I.base + ips) || (!unwind && !tries)) return false;
    States map;
    if (!(h & 2)) {
      Bytes q{I, I.base + ips};
      const u32 n = q.packed();
      if (!n || n > 100000 || !left.take(n * sizeof(States::Span))) return false;
      u64 a = owner;
      for (u32 i = 0; i < n && q.ok; i++) {
        a += q.packed();
        if (i) map.v.back().to = a;
        map.v.push_back({(i32)q.packed() - 1, a, 0});
      }
      if (!q.ok) return false;
      map.v.back().to = endOf(a);
      map.sort();
    }
    std::vector<EhBlock> r;
    if (tries) {
      Bytes q{I, I.base + tries};
      const u32 n = q.packed();
      if (n > 10000) return false;
      for (u32 i = 0; i < n; i++) {
        const i32 lo = (i32)q.packed(), hi = (i32)q.packed();
        q.packed();
        const u32 hs = q.raw();
        if (!q.ok || !data(I.base + hs)) return false;
        EhBlock k;
        k.func = owner, k.anchor = fi;
        if (!left.take(8 + map.range(lo, hi, k.begin, k.end))) return false;
        Bytes c{I, I.base + hs};
        const u32 m = c.packed();
        if (m > 256) return false;
        for (u32 j = 0; j < m; j++) {
          const u8 f = c.byte();
          const u32 adj = f & 1 ? c.packed() : 0, ty = f & 2 ? c.raw() : 0;
          if (f & 4) c.packed();
          const u32 code_ = c.raw();
          for (int z = 0; z < ((f >> 4) & 3); z++) f & 8 ? c.raw() : c.packed();
          if (!c.ok || !code(I.base + code_)) return false;
          k.kind = EhBlock::Catch, k.handler = I.base + code_;
          k.type = ty ? withQualifiers(typeName(I.base + ty), adj) : "...";
          if (!put(r, k)) return false;
        }
      }
    }
    if (unwind) {
      Bytes q{I, I.base + unwind};
      const u32 n = q.packed();
      if (n > 100000 || !left.take(n)) return false;
      for (u32 i = 0; i < n; i++) {
        const u32 t = q.packed() & 3;
        const u32 act = t ? q.raw() : 0;
        if (t == 1 || t == 2) q.packed();
        if (!q.ok || (t && !code(I.base + act))) return false;
        if (t != 3) continue;  // 1, 2: yıkıcı doğrudan çağrılır, ayrı blok yok
        EhBlock k;
        k.func = owner, k.anchor = fi, k.kind = EhBlock::Cleanup, k.handler = I.base + act;
        map.range((i32)i, (i32)i, k.begin, k.end);
        if (!put(r, k)) return false;
      }
    }
    out.insert(out.end(), r.begin(), r.end());
    return true;
  }

  // ---- __C_specific_handler ----
  bool scopes64(u64 owner, u64 at) {
    u32 n = 0;
    if (!data(at) || !I.read(at, n) || !n || n > 4096 || !left.take(n * 16ull)) return false;
    std::vector<EhBlock> r;
    for (u32 i = 0; i < n; i++) {
      u32 e[4]{};
      if (!I.read(at + 4 + 16ull * i, e) || e[0] >= e[1] || !code(I.base + e[0]) || !code(I.base + e[1] - 1)) return false;
      if (e[2] > 1 && !code(I.base + e[2])) return false;
      if (e[3] && !code(I.base + e[3])) return false;
      if (!e[3] && e[2] <= 1) return false;
      EhBlock k;
      k.func = owner, k.begin = I.base + e[0], k.end = I.base + e[1];
      if (!e[3]) {
        k.kind = EhBlock::Finally, k.handler = I.base + e[2];
        if (!put(r, k)) return false;
        continue;
      }
      if (e[2] > 1) {
        k.kind = EhBlock::Filter, k.handler = I.base + e[2];
        if (!put(r, k)) return false;
        k.filter = k.handler;
      }
      k.kind = EhBlock::Except, k.handler = I.base + e[3];
      if (!put(r, k)) return false;
    }
    out.insert(out.end(), r.begin(), r.end());
    return true;
  }

  // ---- GCC ----
  // İşleyici GCC'nin mi: tabloları bu biçimde okunabiliyorsa öyledir (adı çoğu dosyada silinmiştir)
  std::unordered_set<u32> gcc64() {
    std::unordered_set<u32> mine;
    if (!I.rich.empty()) return mine;
    const gcc::Tables T(I);
    std::map<u32, std::pair<int, int>> n;
    std::vector<std::pair<const UnwindEntry*, gcc::Table>> got;
    for (auto& u : I.unwind) {
      if (!u.handler || !u.handlerData || (u.root != u.begin && !u.cold)) continue;
      gcc::Table t = T.read(I.base + u.handlerData, I.base + u.root, I.base + u.begin, I.base + u.end);
      t.valid ? n[u.handler].first++ : n[u.handler].second++;
      if (t.valid) got.push_back({&u, std::move(t)});
    }
    for (auto& [h, c] : n)
      if (c.first >= 9 * c.second + 1) mine.insert(h);
    for (auto& [u, t] : got) {
      if (!mine.count(u->handler)) continue;
      if (!left.take(512)) break;
      const UnwindFrame f = unwindFrame(I, u->begin);
      for (auto& b : t.blocks) b.frame = f, out.push_back(std::move(b));
    }
    return mine;
  }
  void gcc86() {
    if (!I.rich.empty()) return;
    const gcc::Tables T(I);
    for (auto& f : gcc::frames(I)) {
      if (!f.lsda) continue;
      const UnwindEntry* u = I.unwindAt(f.begin);
      gcc::Table t = T.read(f.lsda, u ? I.base + u->root : f.begin, f.begin, f.end);
      if (!t.valid) continue;
      for (auto& b : t.blocks)
        if (left.take(64 + (f.codeEnd - f.code) + (f.cieEnd - f.cie)) && gcc::frameAt(I, f, b.begin, b.frame)) out.push_back(std::move(b));
    }
  }

  void x64() {
    const std::unordered_set<u32> gnu = gcc64();
    std::unordered_map<u64, std::vector<u64>> shared;  // __CxxFrameHandler3 tablosu -> onu gösteren fonksiyonlar
    for (auto& u : I.unwind) {
      if (u.root != u.begin || !u.handler || !u.handlerData || gnu.count(u.handler)) continue;
      const u64 owner = I.base + u.begin, at = I.base + u.handlerData;
      u32 r = 0;
      if (scopes64(owner, at) || !I.read(at, r) || r < I.sizeOfHeaders) continue;
      if (!isFH3(I.base + r)) {
        fh4(owner, I.base + r);
        continue;
      }
      auto& users = shared[I.base + r];
      users.push_back(owner);
      if (users.size() == 1) fh3(owner, I.base + r);  // sonuç gösterenden bağımsızdır, sahibi aşağıda bulunur
    }
    // __CxxFrameHandler3: catch bloğu sahibiyle aynı tabloyu gösterir; sahibi, tabloda blok olarak geçmeyendir
    std::unordered_set<u64> blocks;
    for (auto& b : out)
      if (b.kind != EhBlock::Except) blocks.insert(b.handler);
    std::unordered_map<u64, u64> real;
    for (auto& b : out)
      if (b.anchor && !blocks.count(b.func)) real.try_emplace(b.anchor, b.func);
    for (auto& [fi, users] : shared)
      for (u64 f : users)
        if (!blocks.count(f)) {
          real.try_emplace(fi, f);
          break;
        }
    std::set<std::tuple<u64, u64, u64, u64, std::string>> seen;
    std::vector<EhBlock> r;
    for (auto& b : out) {
      if (auto it = real.find(b.anchor); b.anchor && it != real.end()) b.func = it->second;
      if (b.func != b.handler && seen.insert({b.func, b.handler, b.begin, (u64)b.kind, b.type}).second) r.push_back(b);
    }
    out = std::move(r);
  }

  // ---- x86 ----
  void scopes86(u64 at) {
    // _except_handler4: önce dört dword çerez bilgisi; _except_handler3: doğrudan kayıtlar
    i32 h[4]{};
    if (!left.left || !data(at, 16) || !I.read(at, h)) return;
    const bool v4 = (h[0] == -2 || (h[0] < 0 && h[0] > -0x100000)) && h[1] >= 0 && h[1] < 0x10000 && h[2] < 0 && h[2] > -0x100000 && h[3] >= 0 && h[3] < 0x10000;
    const i32 none = v4 ? -2 : -1;
    std::vector<EhBlock> r;
    for (u64 p = at + (v4 ? 16 : 0), i = 0; i < 256; i++, p += 12) {
      i32 e[3]{};
      if (!I.read(p, e) || !(e[0] == none || (e[0] >= 0 && e[0] < (i32)i)) || !code((u32)e[2]) || (e[1] && !code((u32)e[1])) || (!i && e[0] != none)) break;
      EhBlock k;
      k.anchor = at;
      if (e[1]) {
        k.kind = EhBlock::Filter, k.handler = (u32)e[1];
        if (!put(r, k)) return;
        k.filter = k.handler;
        k.kind = EhBlock::Except;
      } else {
        k.kind = EhBlock::Finally;
      }
      k.handler = (u32)e[2];
      if (!put(r, k)) return;
    }
    out.insert(out.end(), r.begin(), r.end());
  }
  void x86() {
    for (auto& s : I.sections) {
      if (s.exec()) {  // push tablo
        const u64 b = I.base + s.rva;
        const u8* p = I.at(b);
        const size_t n = p ? std::min<size_t>(s.vsize, I.available(b)) : 0;
        for (size_t i = 0; i + 10 < n; i++) {
          if (p[i] != 0x68) continue;
          // ardından işleyicinin push'u ya da __SEH_prolog çağrısı gelir
          if (p[i + 5] != 0x68 && p[i + 5] != 0xE8) continue;
          u32 v = 0;
          std::memcpy(&v, p + i + 1, 4);
          if (v & 3) continue;
          scopes86(v);
        }
      } else {
        const u64 b = I.base + s.rva;
        const u8* p = I.at(b);
        const size_t n = p ? std::min<size_t>(s.vsize, I.available(b)) : 0;
        for (size_t i = 0; i + 36 <= n; i += 4) {
          u32 v = 0;
          std::memcpy(&v, p + i, 4);
          if ((v & 0x1FFFFFFF) - 0x19930520 <= 2 && isFH3(b + i)) fh3(0, b + i);
        }
      }
    }
    std::set<std::pair<u64, u64>> seen;
    std::vector<EhBlock> msvc = std::move(out);
    out.clear();
    gcc86();
    msvc.swap(out);
    std::erase_if(out, [&](const EhBlock& b) { return !seen.insert({b.anchor * 8 + b.kind, b.handler}).second; });
    out.insert(out.end(), msvc.begin(), msvc.end());
  }
};
}  // namespace

std::vector<EhBlock> readExceptionBlocks(const Image& I) {
  Reader r{I};
  if (I.x64) r.x64();
  else if (I.machine == 0x14C) r.x86();
  return std::move(r.out);
}

UnwindFrame unwindFrame(const Image& I, u32 rva) {
  UnwindFrame f;
  const UnwindEntry* u = I.unwindAt(I.base + rva);
  if (!u) return f;
  u32 rec[3]{};
  // Kaydın kendisi .pdata'da: aynı başlangıcı taşıyan asıl kaydın UNWIND_INFO'su zincirden bulunur
  u32 info = u->info;
  for (int depth = 0; depth < 32 && info; depth++) {
    u8 h[4]{};
    if (!I.read(I.base + info, h)) break;
    const u32 n = h[2];
    std::vector<u16> c(n);
    for (u32 i = 0; i < n; i++)
      if (!I.read(I.base + info + 4 + 2ull * i, c[i])) return f;
    // Kodlar sondan başa sıralıdır
    std::vector<size_t> at;
    for (size_t i = 0; i < n;) {
      at.push_back(i);
      const int op = c[i] >> 8 & 15, in = c[i] >> 12;
      i += op == 1 ? (in ? 3 : 2) : op == 4 || op == 8 ? 2 : op == 5 || op == 9 ? 3 : 1;
    }
    i32 sp = 0;
    for (size_t q = at.size(); q--;) {
      const size_t i = at[q];
      const int op = c[i] >> 8 & 15, in = c[i] >> 12;
      if (op == 0) sp -= 8;
      else if (op == 1) sp -= in ? (i + 2 < n ? (i32)(c[i + 1] | (u32)c[i + 2] << 16) : 0) : (i + 1 < n ? c[i + 1] * 8 : 0);
      else if (op == 2) sp -= in * 8 + 8;
      else if (op == 3) f.reg = h[3] & 15, f.regOff = f.sp + sp + (h[3] >> 4) * 16;
      else if (op == 10) sp -= in ? 48 : 40;
    }
    f.sp += sp;
    if (!((h[0] >> 3) & 4)) break;
    if (!I.read(I.base + info + 4 + ((n + 1) & ~1u) * 2, rec)) break;
    info = rec[2];
  }
  return f;
}

}  // namespace nester
