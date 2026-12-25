#include "nester/libsig.h"

#include <mutex>

namespace nester {
using namespace x86;

// ---------------------------------------------------------------- ortak özet

u32 codeKey(const u8* p, size_t n, bool x64) {
  u64 h = 0x9E3779B97F4A7C15ull;
  auto mix = [&](u64 v) { h = (h ^ v) * 0xFF51AFD7ED558CCDull, h ^= h >> 32; };
  size_t at = 0;
  int cnt = 0;
  for (; cnt < 8 && at < n; cnt++) {
    Insn in;
    if (!decode(p + at, n - at, 0x10000000 + at, x64, in)) break;
    mix(in.mn | (u64)in.opsz << 16 | (u64)in.cc << 24);
    for (int i = 0; i < in.nops; i++) {
      const Operand& o = in.op[i];
      u64 v = (u64)o.type | (u64)o.size << 4;
      if (o.isReg()) v |= (u64)o.reg.cls << 20 | (u64)o.reg.idx << 28;
      if (o.isMem()) {
        v |= (u64)o.base.cls << 20 | (u64)o.base.idx << 28 | (u64)o.index.cls << 36 | (u64)o.index.idx << 44 | (u64)o.scale << 52 | (u64)(o.seg & 15) << 58;
        // Yığın yerleri adres taşımaz; ötekiler bağlayıcının dolduracağı alan olabilir
        if (o.base.cls == RC::Gpr && (o.base.idx == RSP || o.base.idx == RBP) && !o.index) mix((u64)o.disp);
      }
      if (o.isImm() && o.size <= 2) mix((u64)o.imm & 0xFFFF);
      mix(v);
    }
    at += in.len;
    if (in.flow == Flow::Ret || in.flow == Flow::Jump || in.flow == Flow::Halt) { cnt++; break; }
  }
  if (!cnt) return 0;
  const u32 r = (u32)(h ^ h >> 32);
  return r ? r : 1;
}

u64 codeHash(const u8* p, size_t n) {
  u64 h = 0xCBF29CE484222325ull ^ (u64)n * 0x9E3779B97F4A7C15ull;
  while (n) {
    u64 w = 0;
    const size_t k = std::min<size_t>(n, 8);
    std::memcpy(&w, p, k);
    h = (h ^ w) * 0xFF51AFD7ED558CCDull, h ^= h >> 32;
    p += k, n -= k;
  }
  return h;
}

// ---------------------------------------------------------------- dosya

bool saveLibSigs(const std::wstring& path, const std::vector<std::string>& names, const std::vector<LibSig>& sigs, const std::vector<LibRef>& refs, std::string& err) {
  std::string o = "NSIG1";
  auto put = [&](u64 v, int n) {
    for (int i = 0; i < n; i++) o += (char)(v >> (8 * i) & 0xFF);
  };
  if (names.size() >= 1u << 24) return err = "çok fazla ad", false;
  put(names.size(), 4), put(sigs.size(), 4), put(refs.size(), 4);
  for (auto& n : names) {
    const size_t k = std::min<size_t>(n.size(), 0xFFFF);
    put(k, 2), o.append(n, 0, k);
  }
  std::vector<u32> ord(sigs.size());
  for (u32 i = 0; i < ord.size(); i++) ord[i] = i;
  std::stable_sort(ord.begin(), ord.end(), [&](u32 a, u32 b) { return sigs[a].key < sigs[b].key; });
  for (u32 i : ord) {
    const LibSig& s = sigs[i];
    put(s.key, 4), put(s.len, 2), put(s.x64, 1), put(s.hash, 8), put(s.name, 3), put(s.refs, 2);
    for (u32 k = 0; k < s.refs; k++) {
      const LibRef& r = refs[s.refAt + k];
      put(r.off, 2), put((u64)r.kind | (r.size == 8 ? 0x40 : r.size == 2 ? 0x80 : 0), 1), put(r.name, 3);
    }
  }
  if (!writeFile(path, o)) return err = "dosya yazılamadı", false;
  return true;
}

namespace {
struct Db {
  std::vector<std::string_view> names;
  std::vector<LibSig> sigs;
  std::vector<LibRef> refs;
  std::vector<u8> raw;
  Db() {
    std::string err;
    if (!readFile(moduleDir() + L"\\data\\imzalar.bin", raw, err) || raw.size() < 17 || memcmp(raw.data(), "NSIG1", 5)) return;
    size_t a = 5;
    bool ok = true;
    auto get = [&](int n) {
      u64 v = 0;
      if (a + (size_t)n > raw.size()) return ok = false, v;
      for (int i = 0; i < n; i++) v |= (u64)raw[a + (size_t)i] << (8 * i);
      a += (size_t)n;
      return v;
    };
    const size_t nn = (size_t)get(4), ns = (size_t)get(4), nr = (size_t)get(4);
    if (nn > raw.size() || ns > raw.size() || nr > raw.size()) return;
    names.reserve(nn), sigs.reserve(ns), refs.reserve(nr);
    for (size_t i = 0; i < nn && ok; i++) {
      const size_t k = (size_t)get(2);
      if (a + k > raw.size()) return;
      names.push_back({(const char*)raw.data() + a, k});
      a += k;
    }
    for (size_t i = 0; i < ns && ok; i++) {
      LibSig s;
      s.key = (u32)get(4), s.len = (u16)get(2), s.x64 = get(1) != 0, s.hash = get(8), s.name = (u32)get(3), s.refs = (u16)get(2), s.refAt = (u32)refs.size();
      for (u32 k = 0; k < s.refs && ok; k++) {
        LibRef r;
        r.off = (u16)get(2);
        const u8 q = (u8)get(1);
        r.kind = q & 0x3F, r.size = q & 0x40 ? 8 : q & 0x80 ? 2 : 4, r.name = (u32)get(3);
        if (r.name >= names.size() || r.off + r.size > s.len) ok = false;
        refs.push_back(r);
      }
      if (s.name >= names.size()) ok = false;
      if (ok) sigs.push_back(s);
    }
  }
};
const Db& db() {
  static const Db d;
  return d;
}

// Derleyicinin süslediği C adı: _strlen -> strlen, _WinMain@16 -> WinMain, @__security_check_cookie@4
std::string plainName(std::string_view s, bool x64) {
  if (s.starts_with("__imp_")) s.remove_prefix(6);
  if (s.empty()) return {};
  if (s[0] == '?') return demangle(std::string(s));
  if (!x64) {
    if (s[0] == '_' || s[0] == '@') s.remove_prefix(1);
    if (const size_t k = s.rfind('@'); k != s.npos && k && k + 1 < s.size() && s.find_first_not_of("0123456789", k + 1) == s.npos) s = s.substr(0, k);
  }
  return std::string(s);
}

struct Matcher {
  Program& P;
  const Image& I;
  const Db& D;
  struct Hit {
    std::vector<u32> cand;  // imza numaraları
    i32 pick = -1;
    bool strong = false;
    std::string name;  // birden çok ada uyuyorsa söylenecek ad
    bool vague = false;  // başvurularına güvenilmez
  };
  std::vector<Hit> hit;
  std::unordered_map<u64, std::string> known;  // adres -> süslü ad (içe aktarmalar ve tanınanlar)

  bool fits(const Function& f, const LibSig& s, std::vector<u8>& buf) const {
    const u8* p = I.at(f.va, s.len);
    if (!p) return false;
    for (auto& b : f.blocks)
      if (b.start < f.va || b.end > f.va + s.len) return false;
    buf.assign(p, p + s.len);
    for (u32 k = 0; k < s.refs; k++) {
      const LibRef& r = D.refs[s.refAt + k];
      std::memset(buf.data() + r.off, 0, r.size);
    }
    return codeHash(buf.data(), s.len) == s.hash;
  }
  // Başvurunun gösterdiği adres; adsızsa 0
  u64 target(const Function& f, const LibRef& r) const {
    if (!r.name) return 0;
    const u64 at = f.va + r.off;
    if (r.kind >= LibRef::Rel) {
      i32 d = 0;
      if (!I.read(at, d)) return 0;
      const u64 t = at + 4 + (u64)(r.kind - LibRef::Rel) + (u64)(i64)d;
      return I.x64 ? t : (u32)t;
    }
    if (r.kind == LibRef::Abs) {
      if (r.size == 8) {
        u64 v = 0;
        return I.read(at, v) ? v : 0;
      }
      u32 v = 0;
      return I.read(at, v) ? v : 0;
    }
    return 0;
  }
  u64 through(u64 t) const {  // köprülerin ardı
    for (int g = 0; g < 4; g++) {
      const Function* f = P.functionAt(t);
      if (!f || !f->thunk) break;
      if (f->thunkImport >= 0) return I.imports[(size_t)f->thunkImport].iat;
      if (!f->thunkTarget) break;
      t = f->thunkTarget;
    }
    return t;
  }
  const std::string* nameAt(u64 t) const {
    if (auto it = known.find(t); it != known.end()) return &it->second;
    if (auto it = known.find(through(t)); it != known.end()) return &it->second;
    return nullptr;
  }
  // RTTI'si olan sanal tablonun süslü adının başı: "??_7bad_alloc@std@@6B"
  std::string vtableName(u64 t) const {
    const u64 z = (u64)I.ptrSize();
    u64 col = 0;
    u32 sig = 0, td = 0;
    if (t % z || !I.readPtr(t - z, col) || !I.read(col, sig) || sig != (I.x64 ? 1u : 0u) || !I.read(col + 12, td)) return {};
    const u64 a = (I.x64 ? I.base + td : td) + 2 * z;
    if (!I.contains(a, 6)) return {};
    const std::string n = I.readCString(a, 1024);
    return n.starts_with(".?A") && n.size() > 5 ? "??_7" + n.substr(4) + "6B" : std::string();
  }
  static std::string_view core(std::string_view s) {
    if (s.starts_with("__imp_")) s.remove_prefix(6);
    return s;
  }
  // Uyuşan ve çelişen başvurular
  std::pair<int, int> agree(const Function& f, const LibSig& s) const {
    int yes = 0, no = 0;
    for (u32 k = 0; k < s.refs; k++) {
      const LibRef& r = D.refs[s.refAt + k];
      const u64 t = target(f, r);
      if (!t) continue;
      if (!I.contains(t)) { no++; continue; }
      const std::string_view want = D.names[r.name];
      if (want.starts_with("??_7"))
        if (const std::string v = vtableName(t); !v.empty()) {
          want.starts_with(v) ? yes += 2 : no += 2;
          continue;
        }
      if (const std::string* n = nameAt(t)) core(*n) == core(want) || plainName(*n, I.x64) == plainName(want, I.x64) ? yes++ : no++;
    }
    return {yes, no};
  }

  // Aynı kodun char ve wchar_t biçimleri yalnız başvurdukları adlarla ayrılır
  static std::string narrow(std::string_view s) {
    std::string r(s);
    for (auto [a, b] : {std::pair{"wide", "narrow"}, {"wargv", "argv"}, {"wmain", "main"}, {"wWinMain", "WinMain"}, {"wcmdln", "acmdln"}, {"wenviron", "environ"}})
      for (size_t k; (k = r.find(a)) != r.npos;) r.replace(k, strlen(a), b);
    return r;
  }
  bool sameRefs(u32 a, u32 b, bool loose) const {
    const LibSig &x = D.sigs[a], &y = D.sigs[b];
    if (x.refs != y.refs) return false;
    for (u32 k = 0; k < x.refs; k++) {
      const std::string_view p = D.names[D.refs[x.refAt + k].name], q = D.names[D.refs[y.refAt + k].name];
      if (p != q && !(loose && narrow(p) == narrow(q))) return false;
    }
    return true;
  }
  int wide_ = 0;  // > 0: program wchar_t girişli (wmain, wWinMain)

  // "std::vector<int,A>::push_back" -> "std::vector<?>::push_back"
  static std::string noArgs(const std::string& s) {
    std::string r;
    int d = 0;
    for (size_t i = 0; i < s.size(); i++) {
      const char c = s[i];
      const bool op = i >= 8 && r.ends_with("operator") && !d;
      if (c == '<' && !op) {
        if (!d++) r += "<?>";
      } else if (c == '>' && d) d--;
      else if (!d) r += c;
    }
    return r;
  }
  static std::string scope(const std::string& s) {
    int d = 0;
    size_t k = 0;
    for (size_t i = 0; i + 1 < s.size(); i++) {
      if (s[i] == '<') d++;
      else if (s[i] == '>' && d) d--;
      else if (!d && s[i] == ':' && s[i + 1] == ':') k = i;
    }
    return s.substr(0, k);
  }
  // Aynı koda uyan adlar arasından söylenebilecek olanı seçer; boş: hangisi olduğu bilinemez
  std::string choose(const std::vector<u32>& left, u32& pick, bool& vague) const {
    std::vector<std::pair<std::string, u32>> n;
    for (u32 c : left) n.push_back({plainName(D.names[D.sigs[c].name], I.x64), c});
    pick = left[0];
    auto wideOnly = [&](u32 c) {
      if (narrow(D.names[D.sigs[c].name]) != D.names[D.sigs[c].name]) return true;
      for (u32 k = 0; k < D.sigs[c].refs; k++)
        if (const std::string_view q = D.names[D.refs[D.sigs[c].refAt + k].name]; narrow(q) != q) return true;
      return false;
    };
    if (std::all_of(n.begin(), n.end(), [&](auto& x) { return scope(x.first) == scope(n[0].first); }) &&
        std::all_of(left.begin(), left.end(), [&](u32 c) { return sameRefs(left[0], c, true); })) {
      auto rank = [&](const std::pair<std::string, u32>& x) {
        const std::string last = x.first.substr(scope(x.first).size());
        auto stem = [](const std::string& s) { return s.size() && std::isdigit((u8)s.back()) ? s.substr(0, s.size() - 1) : s; };
        const bool older = std::any_of(n.begin(), n.end(), [&](auto& y) { return y.first > x.first && y.first.size() <= x.first.size() + 1 && std::isdigit((u8)y.first.back()) && stem(y.first) == stem(x.first); });
        return std::tuple(wideOnly(x.second) != (wide_ > 0), older, last.starts_with("::_"), x.first.size(), x.first);
      };
      const auto& b = *std::min_element(n.begin(), n.end(), [&](auto& x, auto& y) { return rank(x) < rank(y); });
      pick = b.second;
      return b.first;
    }
    // Ad kesin, yalnız başvurduğu yerler belirsiz
    if (std::all_of(n.begin(), n.end(), [&](auto& x) { return x.first == n[0].first; })) return vague = true, n[0].first;
    const std::string g = noArgs(n[0].first);
    if (g != n[0].first && std::all_of(n.begin(), n.end(), [&](auto& x) { return noArgs(x.first) == g; })) return g;
    return {};
  }

  size_t run() {
    const size_t n = P.funcs.size();
    hit.resize(n);
    for (auto& im : I.imports) known[im.iat] = "__imp_" + (I.x64 || im.name[0] == '?' ? im.name : "_" + im.name);
    parallelFor(n, [&](size_t i) {
      const Function& f = P.funcs[i];
      if (f.thunk || f.blocks.empty()) return;
      const u8* p = I.at(f.va);
      if (!p) return;
      const u32 key = codeKey(p, std::min<size_t>(I.available(f.va), 256), I.x64);
      if (!key) return;
      auto lo = std::lower_bound(D.sigs.begin(), D.sigs.end(), key, [](const LibSig& s, u32 k) { return s.key < k; });
      std::vector<u8> buf;
      for (; lo != D.sigs.end() && lo->key == key; ++lo)
        if (lo->x64 == I.x64 && fits(f, *lo, buf)) hit[i].cand.push_back((u32)(lo - D.sigs.begin()));
      if (hit[i].cand.empty()) return;
      // Bir şey anlatacak kadar uzun mu?
      const LibSig& s = D.sigs[hit[i].cand[0]];
      hit[i].strong = f.insns >= 8 && s.len - 4 * s.refs >= 20;
    });
    size_t found = 0;
    std::unordered_map<u64, std::map<std::string, int>> votes;
    for (int round = 0; round < 12; round++) {
      std::vector<std::pair<size_t, u32>> now;
      for (size_t i = 0; i < n; i++) {
        Hit& h = hit[i];
        if (h.pick >= 0 || h.cand.empty()) continue;
        int bestY = -1;
        i32 best = -1;
        bool tie = false;
        int minNo = INT_MAX;
        for (u32 c : h.cand) minNo = std::min(minNo, agree(P.funcs[i], D.sigs[c]).second);
        for (u32 c : h.cand) {
          const auto [y, no] = agree(P.funcs[i], D.sigs[c]);
          if (no > minNo) continue;
          if (y > bestY) bestY = y, best = (i32)c, tie = false;
          else if (y == bestY && (D.sigs[c].name != D.sigs[(size_t)best].name || !sameRefs(c, (u32)best, false))) tie = true;
        }
        if (best < 0 || (minNo && !(h.strong && bestY > 2 * minNo))) continue;
        // Başka fonksiyonların başvurusu da ipucudur
        const std::map<std::string, int>* v = nullptr;
        if (auto it = votes.find(P.funcs[i].va); it != votes.end()) v = &it->second;
        std::vector<u32> left;
        if (v)
          for (u32 c : h.cand)
            if (v->count(std::string(D.names[D.sigs[c].name])) && agree(P.funcs[i], D.sigs[c]).second == minNo) left.push_back(c);
        if (!left.empty()) {
          best = (i32)left[0], bestY += 2;
          tie = std::any_of(left.begin(), left.end(), [&](u32 c) { return D.sigs[c].name != D.sigs[left[0]].name || !sameRefs(c, left[0], false); });
        } else {
          for (u32 c : h.cand)
            if (const auto [y, no] = agree(P.funcs[i], D.sigs[c]); no == minNo && y == bestY) left.push_back(c);
        }
        if (tie) {
          if (round < 6) continue;
          if (left.empty()) continue;
          if (!h.strong && bestY < 1) continue;
          u32 pick = 0;
          h.vague = false;
          h.name = choose(left, pick, h.vague);
          if (h.name.empty()) {  // yalnız kitaplık kodu olduğu kesin
            if (h.strong && round == 11) P.funcs[i].library = true;
            continue;
          }
          best = (i32)pick;
        }
        if (!h.strong && bestY < 1) continue;
        now.push_back({i, (u32)best});
      }
#ifdef NESTER_IZLE
      if (static const char* dbg = getenv("NESTER_IMZA"); dbg)
        for (size_t i = 0; i < n; i++)
          if (P.funcs[i].va == strtoull(dbg, nullptr, 16))
            for (u32 c : hit[i].cand) fprintf(stderr, "tur %d %s uyan %d celisen %d%s\n", round, plainName(D.names[D.sigs[c].name], I.x64).c_str(), agree(P.funcs[i], D.sigs[c]).first, agree(P.funcs[i], D.sigs[c]).second, hit[i].pick == (i32)c ? " <-" : "");
#endif
      if (now.empty() && round >= 6 && round < 11) round = 10;
      for (auto& [i, c] : now) {
        const Function& f = P.funcs[i];
        const LibSig& s = D.sigs[c];
        hit[i].pick = (i32)c;
        if (const std::string_view q = D.names[s.name]; q.find("_configure_wide_argv") != q.npos) wide_++;
        else if (q.find("_configure_narrow_argv") != q.npos) wide_--;
        known[f.va] = std::string(D.names[s.name]);
        found++;
        if (hit[i].vague) continue;
        for (u32 k = 0; k < s.refs; k++) {
          const LibRef& r = D.refs[s.refAt + k];
          const u64 t = target(f, r);
          if (t && I.contains(t) && !D.names[r.name].starts_with("__imp_")) votes[t][std::string(D.names[r.name])]++;
#ifdef NESTER_IZLE
          if (static const char* dbg = getenv("NESTER_IMZA"); dbg && t == strtoull(dbg, nullptr, 16)) fprintf(stderr, "oy: %s <- %s (%llX, tur %d, genis %d)\n", std::string(D.names[r.name]).c_str(), std::string(D.names[s.name]).c_str(), f.va, round, wide_);
#endif
        }
      }
    }
    // Adlar
    for (size_t i = 0; i < n; i++)
      if (hit[i].pick >= 0) {
        P.funcs[i].library = true;
        P.setAutoName(P.funcs[i].va, hit[i].name.empty() ? plainName(D.names[D.sigs[(size_t)hit[i].pick].name], I.x64) : hit[i].name);
      }
    // Yalnızca tanınan fonksiyonların başvurusundan bilinen yerler
    static const std::set<std::string> mains = {"main", "wmain", "WinMain", "wWinMain", "DllMain"};
    for (auto& [t, m] : votes) {
      if (m.size() != 1) continue;
      const std::string nm = plainName(m.begin()->first, I.x64);
      if (nm.empty()) continue;
      const int k = P.functionIndex(t);
      if (mains.count(nm)) {
        u64 a = t;
        for (int g = 0; g < 4; g++)
          if (const Function* f = P.functionAt(a); f && f->thunk && f->thunkTarget) a = f->thunkTarget;
        if (nm != "DllMain" && P.functionIndex(a) >= 0) P.mainVa = a;
        P.setAutoName(a, nm);
        continue;
      }
      if (k >= 0 && P.funcs[(size_t)k].thunk) continue;
      if (k < 0 && I.isCode(t)) continue;
      P.setAutoName(t, nm);
      if (k >= 0) P.funcs[(size_t)k].library = true;
    }
    spread();
    return found;
  }

  // Yalnızca kitaplığın kullandığı fonksiyonlar da kitaplığındır
  void spread() {
    const size_t n = P.funcs.size();
    std::vector<std::vector<u32>> users(n);
    std::vector<u8> fixed(n, 0);
    for (auto& x : P.xrefs) {
      const int t = P.functionIndex(x.to);
      if (t < 0) continue;
      const int f = P.functionContaining(x.from);
      if (f < 0) fixed[(size_t)t] = 1;  // veriden gösteriliyor
      else if (f != t) users[(size_t)t].push_back((u32)f);
    }
    for (size_t i = 0; i < n; i++) {
      if (P.funcs[i].ehOwner)
        if (const int o = P.functionIndex(P.funcs[i].ehOwner); o >= 0) users[i].push_back((u32)o), fixed[i] = 0;
      if (P.funcs[i].exported || P.funcs[i].va == P.mainVa || P.funcs[i].va == I.entry()) fixed[i] = 1;
    }
    for (u64 t : I.tlsCallbacks)
      if (const int k = P.functionIndex(t); k >= 0) fixed[(size_t)k] = 1;
    if (std::none_of(P.funcs.begin(), P.funcs.end(), [](const Function& f) { return f.library; })) return;
    if (const int e = P.functionIndex(I.entry()); e >= 0 && !I.dll && P.mainVa && P.mainVa != I.entry()) P.funcs[(size_t)e].library = true;
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < n; i++) {
        if (P.funcs[i].library || fixed[i] || users[i].empty()) continue;
        if (std::all_of(users[i].begin(), users[i].end(), [&](u32 u) { return P.funcs[u].library; })) P.funcs[i].library = true, ch = true;
      }
    }
  }
};
}  // namespace

size_t nameLibrary(Program& p) {
  if (db().sigs.empty()) return 0;
  Matcher m{p, *p.img, db(), {}, {}};
  return m.run();
}

}  // namespace nester
