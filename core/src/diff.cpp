// Eşleştirme sırayla en güvenilir ipucundan en zayıfına gider: ad, birebir aynı kod, aynı metin ve API'ler, çağrı
// ilişkileri, komşu fonksiyonlar, en sonda kodun biçimi. Her adımdan sonra çağrı ilişkileri yeniden yayılır.
#include "nester/diff.h"

#include <numeric>

#include "nester/listing.h"

namespace nester {

const char* matchHowName(MatchHow h) {
  static const char* const n[] = {"", "adı aynı", "kodu aynı", "metinleri ve API'leri aynı", "çağrı ilişkisi", "komşuları", "kodun biçimi"};
  return n[(size_t)h];
}

namespace {

u64 mix(u64 h, u64 v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  h *= 0xFF51AFD7ED558CCDull;
  return h ^ (h >> 33);
}
u64 hashText(std::string_view s) {
  u64 h = 0xCBF29CE484222325ull;
  for (char c : s) h = (h ^ (u8)c) * 0x100000001B3ull;
  return h;
}

struct Feat {
  u64 exact = 0, anchor = 0;
  u32 anchors = 0, blocks = 0, edges = 0;
  std::vector<u64> code, at;             // komutların adresten bağımsız özetleri ve adresleri, sırayla
  std::vector<u32> bag;                  // komut türleri, sıralı: hızlı benzerlik için
  std::vector<std::pair<u64, u32>> calls;  // çağrı yeri, hedef fonksiyon
};

// Adresi değil gösterdiği şeyi temsil eder
u64 refOf(const Program& P, u64 va, Feat* f) {
  if (const Import* m = P.importAt(va)) {
    const u64 h = hashText(m->name);
    if (f) f->anchor += mix(1, h), f->anchors++;
    return mix(11, h);
  }
  if (const StringItem* s = P.stringAt(va)) {
    const u64 h = hashText(s->text);
    if (f && s->text.size() > 3) f->anchor += mix(2, h), f->anchors++;
    return mix(12, h);
  }
  if (P.functionIndex(va) >= 0) return 13;
  return P.img->isCode(va) ? 14 : 15;
}

// x64'te dosyanın başlangıcını yazmaca alıp tablolara [yazmaç+sıra*4+RVA] ile giden fonksiyon mu
bool usesBase(const Program& P, const Function& F) {
  if (!P.img->x64) return false;
  x86::Insn in;
  for (auto& b : F.blocks)
    for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next())
      if ((in.mn == x86::I_lea && in.nops > 1 && in.op[1].absMem() && (u64)in.op[1].imm == P.img->base) || (in.mn == x86::I_mov && in.nops > 1 && in.op[1].isImm() && (u64)in.op[1].imm == P.img->base)) return true;
  return false;
}
bool isRva(const Image& I, u64 v) { return v >= 0x1000 && v < I.end() - I.base && I.sectionAt(I.base + v); }

Feat extract(const Program& P, const Function& F) {
  Feat r;
  const Image& I = *P.img;
  const bool based = usesBase(P, F);
  r.blocks = (u32)F.blocks.size();
  u64 h = 1;
  for (auto& b : F.blocks) {
    r.edges += (u32)b.succ.size();
    x86::Insn in;
    for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
      if (in.mn == x86::I_nop) continue;
      u64 k = mix((u64)in.mn, (u64)in.cc | (u64)in.lock << 8 | (u64)in.rep << 9 | (u64)in.repne << 10 | (u64)in.vex << 11);
      u32 kind = (u32)in.mn * 31 + in.cc;
      for (int o = 0; o < in.nops; o++) {
        const auto& q = in.op[o];
        kind = kind * 7 + (u32)q.type;
        k = mix(k, (u64)q.type | (u64)q.size << 8);
        if (q.isReg()) {
          k = mix(k, (u64)q.reg.cls << 8 | q.reg.idx);
        } else if (q.type == x86::OT::Rel) {
          const u64 t = (u64)q.imm;
          if (const int g = P.functionIndex(t); g >= 0 && t != F.va) {
            i32 to = g;
            if (const Function& T = P.funcs[(size_t)g]; T.thunkImport >= 0) k = mix(k, refOf(P, I.imports[(size_t)T.thunkImport].iat, &r));
            r.calls.push_back({in.va, (u32)to});
            k = mix(k, 21);
          } else {
            k = mix(k, t < F.va || F.blockAt(t) < 0 ? 22 : 23);
          }
        } else if (q.isMem()) {
          k = mix(k, (u64)q.base.cls << 24 | (u64)q.base.idx << 16 | (u64)q.index.cls << 12 | (u64)q.index.idx << 4 | q.scale);
          k = mix(k, q.seg);
          if (q.absMem() && I.contains((u64)q.imm)) k = mix(k, refOf(P, (u64)q.imm, &r));
          else if (!I.x64 && I.contains((u64)(u32)q.disp) && I.sectionAt((u64)(u32)q.disp)) k = mix(k, 16);  // tablo[ecx*4]
          else if (based && isRva(I, (u64)(i64)q.disp)) k = mix(k, 17);
          else k = mix(k, (u64)q.disp);
        } else {
          const u64 v = (u64)q.imm;
          k = mix(k, q.size == I.ptrSize() && I.contains(v) && I.sectionAt(v) ? refOf(P, v, &r) : v);
        }
      }
      r.code.push_back(k), r.at.push_back(in.va), r.bag.push_back(kind);
      h = mix(h, k);
    }
    // Akışın biçimi: dalların kaçıncı bloğa gittiği
    for (u32 s : b.succ) h = mix(h, s);
    h = mix(h, 0xB10C);
  }
  r.exact = h;
  std::sort(r.bag.begin(), r.bag.end());
  return r;
}

// İki sıralı çoklu kümenin ortak payı: hızlı, sırasız benzerlik
float quick(const Feat& a, const Feat& b) {
  if (a.exact == b.exact) return 1;
  const size_t n = a.bag.size(), m = b.bag.size();
  if (!n || !m) return n == m ? 1.0f : 0.0f;
  size_t i = 0, j = 0, c = 0;
  while (i < n && j < m)
    if (a.bag[i] == b.bag[j]) c++, i++, j++;
    else a.bag[i] < b.bag[j] ? i++ : j++;
  return (float)c / (float)std::max(n, m);
}

// En uzun ortak alt dizi (Myers). limit: bu kadar farktan sonra vazgeçilir, -1 döner
template <class T>
i64 lcs(const std::vector<T>& a, const std::vector<T>& b, i64 limit) {
  const i64 n = (i64)a.size(), m = (i64)b.size(), most = std::min(n + m, limit);
  std::vector<i64> v((size_t)(2 * most + 3), 0);
  const i64 z = most + 1;
  for (i64 d = 0; d <= most; d++)
    for (i64 k = -d; k <= d; k += 2) {
      i64 x = k == -d || (k != d && v[(size_t)(z + k - 1)] < v[(size_t)(z + k + 1)]) ? v[(size_t)(z + k + 1)] : v[(size_t)(z + k - 1)] + 1;
      i64 y = x - k;
      while (x < n && y < m && x >= 0 && y >= 0 && a[(size_t)x] == b[(size_t)y]) x++, y++;
      v[(size_t)(z + k)] = x;
      if (x >= n && y >= m) return (n + m - d) / 2;
    }
  return -1;
}

float similarity(const Feat& a, const Feat& b) {
  if (a.exact == b.exact) return 1;
  const size_t n = a.code.size() + b.code.size();
  if (!n) return 1;
  const i64 c = lcs(a.code, b.code, 3000);
  const float q = quick(a, b);
  // Komutlar aynı ama dallar başka yere gidiyorsa da birebir aynı sayılmaz
  const float s = c < 0 ? q * 0.9f : (2.0f * (float)c / (float)n) * 0.75f + q * 0.25f;
  return std::min(s, 0.999f);
}

struct Matcher {
  const Program &A, &B;
  std::vector<Feat> fa, fb;
  std::vector<i32> toB, toA;
  std::vector<MatchHow> how;
  std::vector<u32> queue;

  void pair(u32 a, u32 b, MatchHow h) {
    if (toB[a] >= 0 || toA[b] >= 0) return;
    toB[a] = (i32)b, toA[b] = (i32)a, how[a] = h;
    queue.push_back(a);
  }

  template <class Key>
  void unique(Key key, MatchHow h, bool inOrder = false) {
    std::unordered_map<u64, std::vector<u32>> ka, kb;
    for (u32 i = 0; i < fa.size(); i++)
      if (toB[i] < 0)
        if (const u64 k = key(A, fa[i], i)) ka[k].push_back(i);
    for (u32 i = 0; i < fb.size(); i++)
      if (toA[i] < 0)
        if (const u64 k = key(B, fb[i], i)) kb[k].push_back(i);
    for (auto& [k, x] : ka) {
      auto it = kb.find(k);
      if (it == kb.end()) continue;
      auto& y = it->second;
      if (x.size() == 1 && y.size() == 1) pair(x[0], y[0], h);
      else if (inOrder)
        for (size_t i = 0; i < std::min(x.size(), y.size()); i++) pair(x[i], y[i], h);
    }
  }

  // Eşleşen fonksiyonların aynı sırada çağırdıkları da büyük olasılıkla birbirinin karşılığıdır
  void spread(const std::atomic<bool>* cancel) {
    while (!queue.empty()) {
      if (cancel && *cancel) return;
      const u32 a = queue.back();
      queue.pop_back();
      const auto &ca = fa[a].calls, &cb = fb[(size_t)toB[a]].calls;
      if (ca.empty() || cb.empty()) continue;
      if (ca.size() == cb.size()) {
        for (size_t i = 0; i < ca.size(); i++) {
          const u32 x = ca[i].second, y = cb[i].second;
          if (toB[x] < 0 && toA[y] < 0 && quick(fa[x], fb[y]) >= 0.5f) pair(x, y, MatchHow::Calls);
        }
        continue;
      }
      // Sayıları tutmuyorsa: eşleşmemişler arasında karşılıklı en benzeyen çift
      auto open = [](const auto& calls, const auto& to) {
        std::vector<u32> v;
        for (auto& c : calls)
          if (to[c.second] < 0 && std::find(v.begin(), v.end(), c.second) == v.end()) v.push_back(c.second);
        if (v.size() > 60) v.resize(60);
        return v;
      };
      const auto x = open(ca, toB), y = open(cb, toA);
      for (u32 p : x) {
        float best = 0.7f, second = 0;
        i32 at = -1;
        for (u32 q : y) {
          if (toA[q] >= 0) continue;
          const float s = quick(fa[p], fb[q]);
          if (s > best) second = at >= 0 ? best : second, best = s, at = (i32)q;
          else second = std::max(second, s);
        }
        if (at >= 0 && best > second + 0.05f && toB[p] < 0) pair(p, (u32)at, MatchHow::Calls);
      }
    }
  }

  // Bağlayıcı fonksiyonların sırasını çoğunlukla korur: iki eşleşme arasında kalanlar
  void neighbours() {
    for (u32 i = 0; i < fa.size(); i++) {
      if (toB[i] >= 0) continue;
      u32 j = i;
      while (j < fa.size() && toB[j] < 0) j++;
      const i32 lo = i ? toB[i - 1] : -1, hi = j < fa.size() ? toB[j] : (i32)fb.size();
      if (hi > lo && hi - lo - 1 == (i32)(j - i)) {
        for (u32 k = 0; k < j - i; k++)
          if (toA[(size_t)(lo + 1) + k] < 0 && quick(fa[i + k], fb[(size_t)(lo + 1) + k]) >= 0.5f) pair(i + k, (u32)(lo + 1) + k, MatchHow::Order);
      }
      i = j;
    }
  }

  // Eşleşenlerin hemen yanındakiler. Birbirinin aynısı olan küçük fonksiyonlar en iyi böyle ayrılır.
  void beside(float need) {
    std::vector<u32> work;
    for (u32 i = 0; i < fa.size(); i++)
      if (toB[i] >= 0) work.push_back(i);
    while (!work.empty()) {
      const u32 a = work.back();
      work.pop_back();
      for (const i64 d : {1, -1}) {
        const i64 x = (i64)a + d, y = (i64)toB[a] + d;
        if (x < 0 || y < 0 || x >= (i64)fa.size() || y >= (i64)fb.size() || toB[(size_t)x] >= 0 || toA[(size_t)y] >= 0) continue;
        const Feat &p = fa[(size_t)x], &q = fb[(size_t)y];
        if (need >= 1 ? p.exact != q.exact : quick(p, q) < need) continue;
        pair((u32)x, (u32)y, MatchHow::Order), work.push_back((u32)x);
      }
    }
  }

  // Kalanlar: boyu yakın olanlar arasında karşılıklı en benzeyen
  void shape(const std::atomic<bool>* cancel) {
    std::vector<u32> x, y;
    for (u32 i = 0; i < fa.size(); i++)
      if (toB[i] < 0 && fa[i].code.size() >= 12) x.push_back(i);
    for (u32 i = 0; i < fb.size(); i++)
      if (toA[i] < 0 && fb[i].code.size() >= 12) y.push_back(i);
    std::sort(y.begin(), y.end(), [&](u32 p, u32 q) { return fb[p].code.size() < fb[q].code.size(); });
    struct Best {
      float s = 0, second = 0;
      i32 at = -1;
    };
    std::vector<Best> best(x.size());
    parallelFor(x.size(), [&](size_t k) {
      if (cancel && *cancel) return;
      const Feat& f = fa[x[k]];
      const size_t n = f.code.size();
      auto lo = std::lower_bound(y.begin(), y.end(), n * 3 / 5, [&](u32 p, size_t v) { return fb[p].code.size() < v; });
      Best b;
      size_t seen = 0;
      for (auto it = lo; it != y.end() && fb[*it].code.size() <= n * 5 / 3 && seen < 6000; ++it, seen++) {
        const Feat& g = fb[*it];
        const u32 db = f.blocks > g.blocks ? f.blocks - g.blocks : g.blocks - f.blocks;
        if (db > 3 + std::max(f.blocks, g.blocks) / 2) continue;
        const float s = quick(f, g) - (f.anchors && g.anchors && f.anchor != g.anchor ? 0.04f : 0) + (f.anchors && f.anchor == g.anchor ? 0.1f : 0);
        if (s > b.s) b.second = b.s, b.s = s, b.at = (i32)*it;
        else b.second = std::max(b.second, s);
      }
      best[k] = b;
    });
    std::vector<size_t> order(x.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::sort(order.begin(), order.end(), [&](size_t p, size_t q) { return best[p].s > best[q].s; });
    for (size_t k : order) {
      const Best& b = best[k];
      const float need = fa[x[k]].code.size() > 40 ? 0.62f : 0.78f;
      if (b.at >= 0 && b.s >= need && b.s > b.second + 0.01f) pair(x[k], (u32)b.at, MatchHow::Shape);
    }
  }
};

}  // namespace

u64 functionHash(const Program& p, const Function& f, size_t* insns) {
  const Feat x = extract(p, f);
  if (insns) *insns = x.code.size();
  return x.exact;
}
void functionCode(const Program& p, const Function& f, std::vector<u64>& at, std::vector<u64>& code) {
  Feat x = extract(p, f);
  at = std::move(x.at), code = std::move(x.code);
}

ProgramDiff compare(const Program& A, const Program& B, const Program::Progress& progress, const std::atomic<bool>* cancel) {
  ProgramDiff r;
  auto stop = [&] { return cancel && *cancel; };
  auto say = [&](float f, const char* t) {
    if (progress) progress(f, t);
  };
  Matcher m{A, B, {}, {}, {}, {}, {}, {}};
  say(0.02f, "Fonksiyonların özetleri çıkarılıyor");
  m.fa.resize(A.funcs.size()), m.fb.resize(B.funcs.size());
  parallelFor(A.funcs.size(), [&](size_t i) { if (!stop()) m.fa[i] = extract(A, A.funcs[i]); });
  parallelFor(B.funcs.size(), [&](size_t i) { if (!stop()) m.fb[i] = extract(B, B.funcs[i]); });
  if (stop()) return r;
  m.toB.assign(A.funcs.size(), -1), m.toA.assign(B.funcs.size(), -1), m.how.assign(A.funcs.size(), MatchHow::None);
  say(0.5f, "Fonksiyonlar eşleştiriliyor");
  // Aynı dosyanın iki hâli (yama): yeri ve kodu aynı olanlar tartışmasız
  if (A.img->base == B.img->base)
    for (u32 i = 0; i < A.funcs.size(); i++)
      if (const int k = B.functionIndex(A.funcs[i].va); k >= 0 && m.fa[i].exact == m.fb[(size_t)k].exact) m.pair(i, (u32)k, MatchHow::Code);
  m.unique([](const Program& P, const Feat&, u32 i) {
    const std::string s = P.symbol(P.funcs[i].va);
    // Neşter'in uydurduğu, içinde adres geçen adlar iki dosyada aynı şeyi göstermez
    if (s.empty() || s.find("Class_") != s.npos || s.find("sub_") != s.npos || P.funcs[i].thunkImport >= 0) return u64{0};
    return mix(3, hashText(s));
  }, MatchHow::Name);
  auto exact = [](const Program&, const Feat& f, u32) { return f.code.size() >= 5 ? f.exact : 0; };
  m.unique(exact, MatchHow::Code);
  if (A.mainVa && B.mainVa)
    if (const int a = A.functionIndex(A.mainVa), b = B.functionIndex(B.mainVa); a >= 0 && b >= 0) m.pair((u32)a, (u32)b, MatchHow::Name);
  m.spread(cancel);
  m.unique([](const Program&, const Feat& f, u32) { return f.anchors >= 2 ? f.anchor : 0; }, MatchHow::Anchor);
  m.spread(cancel);
  m.beside(1);
  m.spread(cancel);
  m.neighbours();
  m.spread(cancel);
  m.beside(1), m.beside(0.8f);
  m.spread(cancel);
  say(0.65f, "Benzeyen fonksiyonlar aranıyor");
  m.unique([](const Program&, const Feat& f, u32) { return f.exact; }, MatchHow::Code, true);
  m.spread(cancel);
  if (stop()) return r;
  m.shape(cancel);
  m.spread(cancel);
  m.neighbours();
  m.spread(cancel);
  m.beside(0.8f);
  if (stop()) return r;
  say(0.85f, "Benzerlikler ölçülüyor");
  r.toA = std::move(m.toA), r.toB = std::move(m.toB);
  std::vector<float> same(A.funcs.size(), 0);
  parallelFor(A.funcs.size(), [&](size_t i) { if (r.toB[i] >= 0 && !stop()) same[i] = similarity(m.fa[i], m.fb[(size_t)r.toB[i]]); });
  if (stop()) return ProgramDiff();
  // Yalnız biçimine bakılarak kurulan eşleme, kod gerçekten benzemiyorsa tahminden ibarettir
  for (u32 i = 0; i < A.funcs.size(); i++)
    if (m.how[i] == MatchHow::Shape && r.toB[i] >= 0 && same[i] < 0.6f) r.toA[(size_t)r.toB[i]] = -1, r.toB[i] = -1, m.how[i] = MatchHow::None;
  for (u32 i = 0; i < A.funcs.size(); i++) {
    const i32 b = r.toB[i];
    r.funcs.push_back({(i32)i, b, b < 0 ? 0 : same[i], m.how[i]});
    if (b < 0) r.onlyA++;
    else same[i] >= 1 ? r.equal++ : r.changed++;
  }
  for (u32 i = 0; i < B.funcs.size(); i++)
    if (r.toA[i] < 0) r.funcs.push_back({-1, (i32)i, 0, MatchHow::None}), r.onlyB++;
  std::stable_sort(r.funcs.begin(), r.funcs.end(), [](const FuncMatch& x, const FuncMatch& y) {
    auto rank = [](const FuncMatch& f) { return f.a >= 0 && f.b >= 0 ? (f.same < 1 ? 0 : 3) : f.b >= 0 ? 1 : 2; };
    return rank(x) != rank(y) ? rank(x) < rank(y) : rank(x) == 0 && x.same < y.same;
  });
  auto only = [](const std::set<std::string>& x, const std::set<std::string>& y) {
    std::vector<std::string> v;
    std::set_difference(x.begin(), x.end(), y.begin(), y.end(), std::back_inserter(v));
    return v;
  };
  std::set<std::string> sa, sb, ia, ib;
  for (auto& s : A.strings) sa.insert(s.text);
  for (auto& s : B.strings) sb.insert(s.text);
  for (auto& i : A.img->imports) ia.insert(i.name);
  for (auto& i : B.img->imports) ib.insert(i.name);
  r.stringsA = only(sa, sb), r.stringsB = only(sb, sa), r.importsA = only(ia, ib), r.importsB = only(ib, ia);
  say(1, "Bitti");
  return r;
}

// ---------------------------------------------------------------- satır farkı

namespace {

// Myers farkı, izli: eşleşen çiftler
std::vector<std::pair<i32, i32>> common(const std::vector<u64>& a, const std::vector<u64>& b) {
  const int n = (int)a.size(), m = (int)b.size();
  std::vector<std::pair<i32, i32>> r;
  // Baştaki ve sondaki aynı satırlar ayrılınca kalan iş çoğunlukla küçüktür
  int lo = 0, hi = 0;
  while (lo < n && lo < m && a[(size_t)lo] == b[(size_t)lo]) r.push_back({lo, lo}), lo++;
  while (hi < n - lo && hi < m - lo && a[(size_t)(n - 1 - hi)] == b[(size_t)(m - 1 - hi)]) hi++;
  const int N = n - lo - hi, M = m - lo - hi;
  constexpr int kMost = 3000;
  if (N && M) {
    const int most = std::min(N + M, kMost);
    std::vector<std::vector<int>> trace;
    std::vector<int> v((size_t)(2 * most + 3), 0);
    const int z = most + 1;
    int end = -1;
    for (int d = 0; d <= most && end < 0; d++) {
      trace.push_back({v.begin() + (z - d - 1), v.begin() + (z + d + 2)});
      for (int k = -d; k <= d; k += 2) {
        int x = k == -d || (k != d && v[(size_t)(z + k - 1)] < v[(size_t)(z + k + 1)]) ? v[(size_t)(z + k + 1)] : v[(size_t)(z + k - 1)] + 1;
        int y = x - k;
        while (x < N && y < M && x >= 0 && y >= 0 && a[(size_t)(lo + x)] == b[(size_t)(lo + y)]) x++, y++;
        v[(size_t)(z + k)] = x;
        if (x >= N && y >= M) { end = d; break; }
      }
    }
    if (end >= 0) {
      std::vector<std::pair<i32, i32>> mid;
      int x = N, y = M;
      for (int d = end; d > 0; d--) {
        const auto& t = trace[(size_t)d];  // t[i]: k = i - d - 1
        const int k = x - y;
        auto at = [&](int q) { return t[(size_t)(q + d + 1)]; };
        const int pk = k == -d || (k != d && at(k - 1) < at(k + 1)) ? k + 1 : k - 1;
        const int px = at(pk), py = px - pk;
        while (x > px && y > py && x > 0 && y > 0 && a[(size_t)(lo + x - 1)] == b[(size_t)(lo + y - 1)]) x--, y--, mid.push_back({lo + x, lo + y});
        x = px, y = py;
      }
      while (x > 0 && y > 0 && a[(size_t)(lo + x - 1)] == b[(size_t)(lo + y - 1)]) x--, y--, mid.push_back({lo + x, lo + y});
      r.insert(r.end(), mid.rbegin(), mid.rend());
    }
  }
  for (int k = hi; k > 0; k--) r.push_back({n - k, m - k});
  return r;
}

// Satırın karşılaştırılan parçası. Etiketin, yerel değişkenin ve adsız verinin adı kendi başına bir şey söylemez:
// önce yalnız türü karşılaştırılır, sonra hep aynı karşılığa denk gelip gelmediğine bakılır.
struct Piece {
  enum Soft : u8 { No, Label, Var, Data, Type };
  u32 pos = 0, len = 0;
  u64 key = 0;
  Soft soft = No;
};
struct Line {
  std::vector<Piece> parts;
  std::vector<std::pair<u64, u32>> bag;  // anahtar, ağırlık; sıralı
  u32 weight = 0, info = 0;  // info: adı önemli olan parçaların ağırlığı
  u64 key = 1;
};

Line lineOf(const CodeLine& l, const Program& p, const ProgramDiff& d, bool second, bool assembly) {
  Line r;
  const std::string_view s = l.text;
  auto add = [&](size_t pos, size_t len, u64 key, u32 weight, Piece::Soft soft = Piece::No) {
    r.parts.push_back({(u32)pos, (u32)len, key, soft});
    r.bag.push_back({key, weight}), r.weight += weight;
    if (!soft) r.info += weight;
    r.key = mix(r.key, key);
  };
  auto plain = [&](size_t i, size_t end) {
    auto w = [](char c) { return std::isalnum((u8)c) || c == '_' || (u8)c >= 0x80; };
    while (i < end) {
      if (s[i] == ' ') { i++; continue; }
      size_t j = i + 1;
      const bool word = w(s[i]);
      if (word) while (j < end && w(s[j])) j++;
      add(i, j - i, hashText(s.substr(i, j - i)), word ? 3 : 1);
      i = j;
    }
  };
  size_t at = 0;
  for (auto& t : l.tokens) {
    if (t.pos < at || t.pos + t.len > s.size() || !t.len) continue;
    plain(at, t.pos);
    at = t.pos + t.len;
    const std::string_view w = s.substr(t.pos, t.len);
    if (t.kind == Tok::Func && t.ref)
      if (const int f = p.functionIndex(t.ref); f >= 0)
        if (const i32 x = second ? d.toA[(size_t)f] : d.toB[(size_t)f] >= 0 ? f : -1; x >= 0) { add(t.pos, t.len, mix(31, (u64)x), 4); continue; }
    Piece::Soft soft = Piece::No;
    if (t.kind == Tok::Label) soft = Piece::Label;
    else if (t.kind == Tok::Var && !assembly) soft = Piece::Var;
    else if (t.kind == Tok::Global && t.ref && w.find(std::format("{:X}", t.ref)) != w.npos) soft = Piece::Data;
    else if (t.kind == Tok::Type && w.size() > 1 && w[0] == 'S' && w.find_first_not_of("0123456789", 1) == w.npos) soft = Piece::Type;
    if (soft) add(t.pos, t.len, mix(41, soft), 2, soft);
    else plain(t.pos, at);
  }
  plain(at, s.size());
  std::sort(r.bag.begin(), r.bag.end());
  return r;
}

float likeness(const Line& a, const Line& b) {
  u32 c = 0;
  for (size_t i = 0, j = 0; i < a.bag.size() && j < b.bag.size();)
    if (a.bag[i].first == b.bag[j].first) c += a.bag[i].second, i++, j++;
    else a.bag[i].first < b.bag[j].first ? i++ : j++;
  return a.weight + b.weight ? 2.0f * (float)c / (float)(a.weight + b.weight) : 1.0f;
}

// İki parçayı satır satır karşı karşıya getirir. Önce iki tarafta da aynen geçen, bilgi taşıyan satırlar dayanak olur ("}" ya
// da boş satır olmaz); aralarında kalanlar toplam benzerlik en yüksek olacak biçimde eşlenir.
struct Aligner {
  const std::vector<Line>&a, &b;
  std::vector<DiffRow>& out;
  static constexpr size_t kCells = 600000;

  void pair(i32 i, i32 j) { out.push_back({i, j, a[(size_t)i].key != b[(size_t)j].key, {}, {}}); }
  void run(i32 i0, i32 i1, i32 j0, i32 j1, u32 info = 6) {
    std::vector<i32> ia, ib;
    std::vector<u64> ka, kb;
    for (i32 i = i0; i < i1; i++)
      if (a[(size_t)i].info >= info) ia.push_back(i), ka.push_back(a[(size_t)i].key);
    for (i32 j = j0; j < j1; j++)
      if (b[(size_t)j].info >= info) ib.push_back(j), kb.push_back(b[(size_t)j].key);
    i32 i = i0, j = j0;
    for (auto& [x, y] : common(ka, kb)) {
      const i32 p = ia[(size_t)x], q = ib[(size_t)y];
      gap(i, p, j, q, info), pair(p, q);
      i = p + 1, j = q + 1;
    }
    gap(i, i1, j, j1, info);
  }
  void gap(i32 i0, i32 i1, i32 j0, i32 j1, u32 info) {
    const size_t n = (size_t)(i1 - i0), m = (size_t)(j1 - j0);
    if (n && m && n * m > kCells && info) return run(i0, i1, j0, j1, 0);
    size_t i = 0, j = 0;
    if (n && m && n * m <= kCells) {
      std::vector<float> gain(n * m), best((n + 1) * (m + 1), 0.0f);
      auto B = [&](size_t x, size_t y) -> float& { return best[x * (m + 1) + y]; };
      for (size_t x = n; x--;)
        for (size_t y = m; y--;) {
          const Line &p = a[(size_t)i0 + x], &q = b[(size_t)j0 + y];
          const float l = likeness(p, q), g = l < 0.5f ? 0 : l * (1 + (float)std::min(p.weight + q.weight, 60u));
          gain[x * m + y] = g;
          B(x, y) = std::max({B(x + 1, y), B(x, y + 1), g > 0 ? B(x + 1, y + 1) + g : 0.0f});
        }
      while (i < n && j < m) {
        const float g = gain[i * m + j];
        if (g > 0 && B(i, j) == B(i + 1, j + 1) + g) pair(i0 + (i32)i++, j0 + (i32)j++);
        else if (B(i, j) == B(i + 1, j)) out.push_back({i0 + (i32)i++, -1, false, {}, {}});
        else out.push_back({-1, j0 + (i32)j++, false, {}, {}});
      }
    }
    while (i < n) out.push_back({i0 + (i32)i++, -1, false, {}, {}});
    while (j < m) out.push_back({-1, j0 + (i32)j++, false, {}, {}});
  }
};

// Yalnız türüyle eşlenen adların iki taraftaki karşılığı: en çok hangisiyle yan yana geldiyse o
struct Pairing {
  std::unordered_map<std::string, std::unordered_map<std::string, u32>> ab, ba;
  std::unordered_map<std::string, std::string> toB, toA;

  static std::string name(const CodeLine& l, const Piece& p) { return char('0' + p.soft) + l.text.substr(p.pos, p.len); }
  void vote(const std::string& x, const std::string& y) { ab[x][y]++, ba[y][x]++; }
  void settle() {
    auto pick = [](const auto& v, auto& out) {
      for (auto& [x, c] : v) {
        const std::pair<const std::string, u32>* top = nullptr;
        for (auto& e : c)
          if (!top || e.second > top->second || (e.second == top->second && e.first < top->first)) top = &e;
        out[x] = top->first;
      }
    };
    pick(ab, toB), pick(ba, toA);
  }
  bool agree(const std::string& x, const std::string& y) const {
    auto i = toB.find(x);
    auto j = toA.find(y);
    return i != toB.end() && j != toA.end() && i->second == y && j->second == x;
  }
};

}  // namespace

CodeDiff diffCode(const ProgramDiff& d, const Session& sa, const Session& sb, i32 fa, i32 fb, bool assembly) {
  CodeDiff r;
  auto lines = [&](const Session& s, i32 f, std::vector<CodeLine>& out) {
    if (f < 0) return;
    const Program& p = *s.program;
    const Function& F = p.funcs[(size_t)f];
    if (!assembly) {
      const auto c = s.plain((u32)f);
      out = c->lines;
      return;
    }
    auto blocks = F.blocks;
    std::sort(blocks.begin(), blocks.end(), [](const Block& x, const Block& y) { return x.start < y.start; });
    const bool based = usesBase(p, F);
    // Etiket yalnız atlanan bloklara: bir üstteki bloktan düz geçiliyorsa gerek yok
    std::set<u64> target;
    for (auto& b : F.blocks)
      for (u32 q : b.succ)
        if (F.blocks[q].start != b.end) target.insert(F.blocks[q].start);
    for (auto& b : blocks) {
      if (target.count(b.start)) {
        CodeLine l;
        l.text = std::format("loc_{:X}:", b.start), l.va = b.start;
        l.tokens.push_back({0, (u32)l.text.size() - 1, Tok::Label, b.start});
        out.push_back(std::move(l));
      }
      x86::Insn in;
      for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
        CodeLine l;
        std::vector<AsmToken> t;
        l.text = "  " + formatTokens(p, in, t, false), l.va = a;
        for (auto& x : t) {
          using K = AsmToken;
          const Tok kind = x.kind == K::Mnemonic || x.kind == K::Branch || x.kind == K::CallOp ? Tok::Keyword : x.kind == K::Register ? Tok::Var : x.kind == K::Number ? Tok::Number : x.kind == K::Func || x.kind == K::Import ? Tok::Func : x.kind == K::Label ? Tok::Label : x.kind == K::Data ? Tok::Global : x.kind == K::String ? Tok::String : Tok::Text;
          // Dosyanın başına göre verilmiş tablo adresi de adres gibi karşılaştırılır
          const std::string_view w = std::string_view(l.text).substr(x.pos + 2, x.len);
          if (based && kind == Tok::Number && w.starts_with("0x") && l.text.find('[') < x.pos + 2)
            if (const u64 v = strtoull(std::string(w).c_str(), nullptr, 16); isRva(*p.img, v)) {
              l.tokens.push_back({x.pos + 4, x.len - 2, Tok::Global, v});
              continue;
            }
          l.tokens.push_back({x.pos + 2, x.len, kind, x.ref});
        }
        out.push_back(std::move(l));
      }
    }
  };
  lines(sa, fa, r.a), lines(sb, fb, r.b);

  std::vector<Line> A, B;
  for (auto& l : r.a) A.push_back(lineOf(l, *sa.program, d, false, assembly));
  for (auto& l : r.b) B.push_back(lineOf(l, *sb.program, d, true, assembly));
  Aligner al{A, B, r.rows};
  // Fonksiyonun imzası her zaman imzasıyla yan yana durur: öncesi yapı tanımları, sonrası gövde
  auto head = [&](const Session& s, i32 f, const std::vector<CodeLine>& v) {
    if (f >= 0 && !assembly)
      for (size_t k = 0; k < v.size(); k++)
        for (auto& t : v[k].tokens)
          if (t.kind == Tok::Func && t.ref == s.program->funcs[(size_t)f].va && v[k].text[0] != ' ') return (i32)k;
    return -1;
  };
  const i32 ha = head(sa, fa, r.a), hb = head(sb, fb, r.b), na = (i32)A.size(), nb = (i32)B.size();
  if (ha >= 0 && hb >= 0) al.run(0, ha, 0, hb), al.pair(ha, hb), al.run(ha + 1, na, hb + 1, nb);
  else al.run(0, na, 0, nb);

  Pairing names;
  for (auto& q : r.rows) {
    if (q.a < 0 || q.b < 0 || q.changed) continue;
    const auto &x = A[(size_t)q.a].parts, &y = B[(size_t)q.b].parts;
    for (size_t k = 0; k < x.size() && k < y.size(); k++)
      if (x[k].soft && y[k].soft) names.vote(Pairing::name(r.a[(size_t)q.a], x[k]), Pairing::name(r.b[(size_t)q.b], y[k]));
  }
  names.settle();
  for (auto& q : r.rows) {
    if (q.a < 0 || q.b < 0) { r.changed++; continue; }
    const CodeLine &la = r.a[(size_t)q.a], &lb = r.b[(size_t)q.b];
    const auto &x = A[(size_t)q.a].parts, &y = B[(size_t)q.b].parts;
    if (!q.changed)
      for (size_t k = 0; k < x.size() && k < y.size() && !q.changed; k++) q.changed = x[k].soft && !names.agree(Pairing::name(la, x[k]), Pairing::name(lb, y[k]));
    if (!q.changed) continue;
    r.changed++;
    // Satırın hangi parçaları değişmiş: karşılığı bilinen ad karşılığıyla, bilinmeyen yalnız türüyle karşılaştırılır
    auto keys = [&](const CodeLine& l, const std::vector<Piece>& v, bool second) {
      std::vector<u64> k;
      for (auto& e : v) {
        if (!e.soft) { k.push_back(e.key); continue; }
        const std::string n = Pairing::name(l, e);
        const auto& map = second ? names.toA : names.toB;
        const auto it = map.find(n);
        k.push_back(it == map.end() ? e.key : second ? hashText(n) : hashText(it->second));
      }
      return k;
    };
    const auto eq = common(keys(la, x, false), keys(lb, y, true));
    std::vector<bool> ea(x.size()), eb(y.size());
    for (auto& [m, n] : eq) ea[(size_t)m] = eb[(size_t)n] = true;
    auto rest = [](const std::string& s, const std::vector<Piece>& v, const std::vector<bool>& keep, DiffSpans& out) {
      for (size_t k = 0; k < v.size(); k++) {
        if (keep[k]) continue;
        // Arada yalnız boşluk varsa tek parça
        if (!out.empty() && k && !keep[k - 1] && s.find_first_not_of(' ', out.back().first + out.back().second) == v[k].pos) out.back().second = v[k].pos + v[k].len - out.back().first;
        else out.push_back({v[k].pos, v[k].len});
      }
    };
    rest(la.text, x, ea, q.da), rest(lb.text, y, eb, q.db);
  }
  return r;
}

}  // namespace nester
