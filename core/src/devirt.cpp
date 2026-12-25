// Sanal kod çözücü. VMProtect ve Themida gibi koruyucular fonksiyonu uydurma bir makinenin bayt koduna çevirir ve yanına
// onu çalıştıran, her dosyada değişen bir yorumlayıcı koyar. Burada yorumlayıcı tanınmaya çalışılmaz: gerçek x86 komutları
// sembolik değerlerle yürütülür (kısmi değerlendirme). Bayt kodu değişmediğinden yorumlayıcının bütün iç işleri (imleç,
// dönen anahtar, işleyici adresi, yığın düzeni) sabite iner; geriye asıl programın hesabı, bellek erişimleri, çağrıları ve
// dallanmaları kalır. Sonuç ara dile yazılır, gerisini normal decompiler yapar. Aynı yol, araya çöp komut katılmış ve
// atlamalarla parçalanmış (mutasyona uğramış) kodu da toparlar.
//
// Yürütme izlere (Trace) bölünür. İki yol aynı yere aynı bağlamla varırsa birleşir: farklı değerler o izin In yaprağı olur.
// Bağlam, sanal makinenin denetim yerlerinin (imleç, anahtar) değeridir. Bu yerler önceden bilinmez: birleşme yüzünden
// hedefi hesaplanamayan bir atlama çıkarsa hedefin dayandığı yerler bağlama eklenir ve yürütme baştan yapılır.
#include <bit>
#include <chrono>
#include <deque>

#include "nester/emu.h"
#include "ssa.h"
#include "symeval.h"

namespace nester::ir {
namespace {
using namespace x86;
using sym::Graph;
using sym::kBits;
using sym::kCarry;
using sym::kMix;
using sym::kPopf;
using sym::N;

constexpr i64 kNoStack = INT64_MAX;
enum : u8 { kDirty = 1, kReal = 2 };  // kDirty: değer gerçek belleğe yazılmadı; kReal: değer yalnız gerçek bellekte

struct Cell {
  N n = nullptr;  // değeri taşıyan düğüm ve içindeki bayt sırası
  u8 off = 0, fl = 0;
  bool operator==(const Cell&) const = default;
};
struct Chunk {
  std::array<Cell, 64> c{};
};
using ChunkP = std::shared_ptr<Chunk>;

struct State {
  std::array<N, kRegs> r{};
  std::vector<std::pair<u64, ChunkP>> mem;  // yığın ve koruyucunun kendi belleği; 64 baytlık parçalar, adrese göre sıralı
  std::vector<std::pair<N, bool>> facts;    // bu yolda doğru / yanlış olduğu bilinen koşullar
  struct Inner {
    u64 ret = 0, sp = 0, ctx = 0;
    bool operator==(const Inner&) const = default;
  };
  std::vector<Inner> calls;  // içine girilen çağrılar (yorumlayıcının fonksiyonları)
  std::vector<u64> spent;    // içindeki imleç kullanılmış yığın yerleri: eski içerik bağlamı bölmesin
  i64 esc = kNoStack;        // adresi dışarı verilen en düşük yığın yeri: bilinmeyen işaretçiler buradan yukarıya erişebilir
  bool above = false;        // çağıranın alanındaki bir adres de verildi
  u64 ctx = 0;               // sanal makine içindeki yer; 0: normal kod
  int fp = 0;
  bool df = false;
};

enum class LK : u8 { Entry, RetAddr, Import, Tmp, In, Junk };
struct Leaf {
  LK kind = LK::Junk;
  u8 size = 0;
  int block = -1;       // Tmp, In
  u64 loc = 0;          // Entry: yazmaç, Import: sıra, Tmp: iz içindeki sıra, In: yer (< 64 yazmaç, değilse adres)
  i64 low = kNoStack;   // In: taşıyabileceği en düşük yığın adresi
  i64 least = 0;        // In: girebilecek en küçük eksi sabit
  int drops = 0;
};

struct Eff {  // sırası korunan işler
  enum K : u8 { Load, Store, Call, Intrin } k = Load;
  u8 size = 0;
  bool need = false;
  u64 va = 0;
  N addr = nullptr, val = nullptr;
  int leaf = -1, leaf2 = -1;
  const CallInfo* ci = nullptr;
  const char* name = nullptr;
  std::vector<N> args;
};

enum class TK : u8 { Goto, Fork, Switch, Ret, Stop };
struct Fork {
  N q;
  int yes, no;  // >= 0: sonraki Fork, < 0: ~çıkış sırası
};
struct Out {
  int to = -1;
  State st;
};
struct Trace {
  u64 key = 0, ip = 0, tail = 0;
  State in;
  bool ready = false, queued = false, force = false, dead = false;
  u64 dist = ~0ull;
  int runs = 0;
  u32 gen = 0;
  std::vector<int> pred;
  std::vector<Eff> eff;
  TK term = TK::Stop;
  std::vector<Fork> forks;
  N on = nullptr;                          // Switch
  std::vector<std::pair<i64, int>> cases;  // değer -> çıkış
  std::vector<Out> out;
  State end;        // Ret
  bool tailCall = false;
  std::string why;  // Stop: çözülemediyse nedeni
  std::vector<int> asked;  // yığın sınırına bakılan birleşik yapraklar: sınır değişirse iz yeniden yürütülür
};

struct Fail {
  std::string why;
};
#ifdef NESTER_IZLE  // geliştirme: NESTER_DEVIRT=1 izleri, 2 her komutu, 3 yazmaçları da yazar
const int kSay = getenv("NESTER_DEVIRT") ? atoi(getenv("NESTER_DEVIRT")) : 0;
const u64 kTsc = getenv("NESTER_TSC") ? strtoull(getenv("NESTER_TSC"), nullptr, 0) : 0;
const u64 kMostSteps = getenv("NESTER_ADIM") ? strtoull(getenv("NESTER_ADIM"), nullptr, 0) : 30'000'000;
const double kMostSeconds = getenv("NESTER_SANIYE") ? atof(getenv("NESTER_SANIYE")) : 120;
#define ESLE(x)      \
  do {               \
    if (sh) sh->x;   \
  } while (false)
#else
constexpr int kSay = 0;
constexpr u64 kMostSteps = 30'000'000;  // sanallaştırılmış topla 12-18 milyon adım istiyor
constexpr double kMostSeconds = 120;     // adım sınırı her turda sıfırlanır, bu bütün turların toplamıdır
constexpr u64 kTsc = 0;
#define ESLE(x) (void)0
#endif
template <class... A>
void say(std::format_string<A...> f, A&&... a) {
  fputs((std::format(f, std::forward<A>(a)...) + "\n").c_str(), stderr);
}
struct Again {};

u64 mix(u64 h, u64 v) {
  h = (h ^ v) * 0xFF51AFD7ED558CCDull;
  return h ^ h >> 31;
}
bool pow2(u64 v) { return v && !(v & (v - 1)); }

class Devirt {
 public:
  Devirt(Func& fn, int width) : f(fn), P(fn.P), I(fn.I), x64(fn.x64), ps(fn.ps), xs(width), L(fn.P, fn.S, fn.C, fn.F, width) {
    if (x64) {
      S0 = 0x00006B5D3A1C8018, winLo = S0 - 0x4000000, winLen = 0x8000000;
    } else {
      for (u64 b : {0x0E5C7F2Cu, 0x5E3C7F2Cu, 0x7B1C7F2Cu}) {
        S0 = b, winLo = S0 - 0x40000, winLen = 0x42000;
        if (winLo + winLen <= I.base || winLo >= I.end()) break;
      }
    }
    // Kendini çağırıyorsa imzası ilk yürütmede bilinmez; çıkan imza öğretilip yeniden yürütülür
    if (!given.known) given = {}, given.retSize = (u8)ps, given.conv = x64 ? 'x' : 'c', taught = given, L.teach(f.F.va, taught);
  }
  bool ymm = false;  // 256 bitlik yazmaç görüldü: daha geniş yazmaçlarla baştan
  bool run(std::string& err) {
    started = std::chrono::steady_clock::now();
    for (int round = 0;; round++) {
      if (late()) return err = kTooLong, false;
      reset();
      try {
        solve();
        f.dv.rounds = round + 1, f.dv.traces = (int)tr.size(), f.dv.insns = total, f.dv.nodes = g->count();
        if (kSay) say("tur {}, iz {}, komut {}, düğüm {}", f.dv.rounds, f.dv.traces, total, f.dv.nodes);
        emit();
        return true;
      } catch (Again&) {
        if (round > 300) return err = "sanal makinenin denetim yerleri bulunamadı", false;
      } catch (Fail& e) {
        return err = e.why, false;
      }
      if (ymm) return false;
    }
  }

 private:
  static constexpr const char* kTooLong = "çok uzun: sanal kodun tamamı yürütülemedi";
  std::chrono::steady_clock::time_point started;
  bool late() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() > (devirtSeconds > 0 ? devirtSeconds : kMostSeconds); }
  Func& f;
  const Program& P;
  const Image& I;
  const bool x64;
  const int ps, xs;
  InsnLifter L;
  Signature given = f.sig, taught;  // f.sig'in ilk hâli; özyinelemede öğretilen imza
  int lessons = 0;
  std::unique_ptr<Graph> g;
  u64 S0 = 0, winLo = 0, winLen = 0;

  // ---------------------------------------------------------------- yapraklar
  std::vector<Leaf> leaves;
  std::map<std::tuple<int, int, u64, int>, int> leafIds;
  N leaf(LK k, int size, int block = -1, u64 loc = 0) {
    auto [it, fresh] = leafIds.try_emplace({(int)k, block, loc, size}, (int)leaves.size());
    if (fresh) {
      Leaf l;
      l.kind = k, l.size = (u8)size, l.block = block, l.loc = loc;
      leaves.push_back(l);
    }
    return g->leaf(it->second, size);
  }
  // Tanımsız değerler birbirinden ayrıdır: aynı yaprak olsalardı "x ^ y" yanlışlıkla sıfır çıkardı
  N junk(int size) { return leaf(LK::Junk, size, cur, seq++); }
  N junkAt(u64 a, int size) { return leaf(LK::Junk, size, -1, a); }
  const Leaf* leafOf(N n) const { return n->is(Op::Var) ? &leaves[(size_t)n->leaf] : nullptr; }
  // Bellekten okunmuş değerin okunduğu adres; okuma değilse nullptr
  N loadedFrom(N n) const {
    const Leaf* l = leafOf(n);
    if (!l || l->kind != LK::Tmp || l->block < 0 || (size_t)l->block >= tr.size()) return nullptr;
    for (const Eff& e : l->block == cur ? eff : tr[(size_t)l->block].eff)
      if (e.k == Eff::Load && e.leaf == n->leaf) return e.addr;
    return nullptr;
  }
  bool isLeaf(N n, LK k) const { return n->is(Op::Var) && leaves[(size_t)n->leaf].kind == k; }

  std::string show(N n, int depth = 0) const {
    if (!n) return "-";
    if (n->isC()) return n->sp ? std::format("{}SP{:+X}", n->sp < 0 ? "-" : "", n->sp < 0 ? (i64)(0 - n->val - S0) : (i64)(n->val - S0)) : std::format("{:X}", n->val);
    if (n->is(Op::Var)) {
      const Leaf& l = leaves[(size_t)n->leaf];
      static const char* const nm[] = {"girdi", "RET", "imp", "t", "in", "?"};
      return l.kind == LK::Junk ? "?" : l.kind == LK::Tmp || l.kind == LK::In ? std::format("{}{}.{:X}:{}", nm[(int)l.kind], l.block, l.loc >= 64 && l.kind == LK::In ? l.loc - S0 : l.loc, l.size) : std::format("{}{}", nm[(int)l.kind], l.loc);
    }
    if (depth > (kSay > 3 ? 40 : 5)) return "...";
    static const char* const op[] = {"const", "stack", "var", "undef", "load", "neg", "not", "!", "zx", "sx", "ext", "bswap", "fneg", "fabs", "fsqrt", "i2f", "u2f", "f2i", "f2f",
                                     "+", "-", "*", "mulhu", "mulhs", "/u", "/s", "%u", "%s", "&", "|", "^", "<<", ">>", ">>s", "rol", "ror", "concat", "==", "!=", "<u", "<=u", "<s", "<=s",
                                     "==f", "!=f", "<f", "<=f", "&&", "||", "+f", "-f", "*f", "/f", "select", "ins", "flags", "cond", "call", "intrin", "result", "tuple"};
    std::string s = n->is(kBits) ? std::format("bits:{:X}", n->val) : n->is(Op::Intrin) ? n->name : op[(int)n->op];
    if (n->aux) s += std::format("#{}", n->aux);
    s += "(";
    for (int i = 0; i < n->n; i++) s += (i ? ", " : "") + show(n->k[i], depth + 1);
    return s + std::format("):{}", n->size);
  }

  // Yürütülen ya da birleştirilen iz hangi yaprakların yığın sınırına baktı
  std::vector<int>* noting = nullptr;
  void note(int leaf) const {
    if (noting && leaves[(size_t)leaf].kind == LK::In) noting->push_back(leaf);
  }
  // Değerin gösterebileceği en düşük yığın adresi
  i64 lowOf(N n, int depth = 0) const {
    if (n->isC()) return n->sp == 1 ? (i64)n->val : kNoStack;
    if (n->size != ps || depth > 30) return kNoStack;
    switch (n->op) {
      case Op::Var: return note(n->leaf), leaves[(size_t)n->leaf].low;
      case Op::Add: {
        const i64 a = lowOf(n->k[0], depth + 1), b = lowOf(n->k[1], depth + 1);
        return a != kNoStack ? a + leastOf(n->k[1], depth + 1) : b != kNoStack ? b + leastOf(n->k[0], depth + 1) : kNoStack;
      }
      case Op::Select: return std::min(lowOf(n->k[1], depth + 1), lowOf(n->k[2], depth + 1));
      default: return kNoStack;
    }
  }
  // Dizi indeksi eksi olabilir mi? Bilinmeyen değer eksi sayılmaz
  i64 leastOf(N n, int depth) const {
    if (n->isC()) return n->sp ? 0 : signExt(n->val, n->size);
    if (depth > 30) return 0;
    switch (n->op) {
      case Op::Var: return note(n->leaf), leaves[(size_t)n->leaf].least;
      case Op::Add: return leastOf(n->k[0], depth + 1) + leastOf(n->k[1], depth + 1);
      case Op::SExt: return leastOf(n->k[0], depth + 1);
      case Op::Select: return std::min(leastOf(n->k[1], depth + 1), leastOf(n->k[2], depth + 1));
      case Op::Mul: {
        if (!n->k[1]->isC()) return 0;
        const i64 k = signExt(n->k[1]->val, n->size);
        if (k > 0) return leastOf(n->k[0], depth + 1) * k;
        const u64 m = mostOf(n->k[0]);
        return m < 0x10000 ? (i64)m * k : -0x2000;
      }
      default: return 0;
    }
  }
  u64 mostOf(N n) const {
    if (n->isC()) return n->val;
    u64 m = maskOf(n->size);
    if (n->is(Op::And) && n->k[1]->isC()) m = n->k[1]->val;
    if (n->is(Op::ZExt)) m = mostOf(n->k[0]);
    for (auto& [q, v] : S.facts) {
      if (!q->is(Op::ULt)) continue;
      if (v && q->k[0] == n && q->k[1]->isC() && q->k[1]->val) m = std::min(m, q->k[1]->val - 1);
      if (!v && q->k[1] == n && q->k[0]->isC()) m = std::min(m, q->k[0]->val);
    }
    return m;
  }

  // ---------------------------------------------------------------- bellek
  State S;
  u64 at = 0;  // yürütülen komut
  u64 lastIp = 0;  // bir önceki komut (yalnız hata iletisi için)
  std::vector<Eff> eff;
  int cur = 0;
  u64 seq = 0;

  bool onStack(u64 a) const { return a - winLo < winLen; }
  bool inZone(u64 a) const { return P.inZone(a); }
  N address(u64 a) { return g->c(a, ps); }

  static const Chunk* chunk(const State& s, u64 a) {
    a &= ~63ull;
    auto it = std::lower_bound(s.mem.begin(), s.mem.end(), a, [](auto& p, u64 v) { return p.first < v; });
    return it != s.mem.end() && it->first == a ? it->second.get() : nullptr;
  }
  static Cell& cellRef(State& s, u64 a) {
    const u64 b = a & ~63ull;
    auto it = std::lower_bound(s.mem.begin(), s.mem.end(), b, [](auto& p, u64 v) { return p.first < v; });
    if (it == s.mem.end() || it->first != b) it = s.mem.insert(it, {b, std::make_shared<Chunk>()});
    else if (it->second.use_count() > 1) it->second = std::make_shared<Chunk>(*it->second);
    return it->second->c[a & 63];
  }
  // Hiç dokunulmamış yer: çağıranın alanı ve adresi dışarı verilmiş yerler gerçek bellektedir, kalanı tanımsızdır
  Cell cell(const State& s, u64 a) const {
    if (const Chunk* k = chunk(s, a))
      if (const Cell& c = k->c[a & 63]; c.n || c.fl) return c;
    return {nullptr, 0, (u8)(onStack(a) && (a >= S0 || (i64)a >= s.esc) ? kReal : 0)};
  }
  bool constBytes(u64 a, int size, u64* o) const {
    const u8* p = I.at(a, (size_t)size);
    if (!p) p = I.outside(a, (size_t)size);
    if (!p || size > 16) return false;
    o[0] = o[1] = 0;
    memcpy(o, p, (size_t)size);
    return true;
  }
  // Tek düğümden gelen (ya da hiç yazılmamış) size bayt; değilse nullptr
  N piece(const State& s, u64 a, int size) {
    const Cell c = cell(s, a);
    if (!c.n) {
      for (int i = 0; i < size; i++)
        if (const Cell q = cell(s, a + (u64)i); q.n || q.fl != c.fl) return nullptr;
      if (onStack(a)) return junkAt(a, size);
      u64 o[2];
      return constBytes(a, size, o) ? g->wide(o[0], o[1], size) : junkAt(a, size);
    }
    for (int i = 1; i < size; i++)
      if (const Cell q = cell(s, a + (u64)i); q.n != c.n || q.off != c.off + i) return nullptr;
    return c.off + size <= c.n->size ? g->ext(c.n, c.off, size) : nullptr;
  }
  N compose(const State& s, u64 a, int size) {
    if (N p = piece(s, a, size)) return p;
    // Baytların çoğu tek düğümdense kalanlar onun üzerine yazılmıştır
    for (int i = 0; i < size && size <= 16; i++) {
      const Cell c = cell(s, a + (u64)i);
      if (!c.n || c.n->isC() || c.off < i || c.off - i + size > c.n->size) continue;
      auto same = [&](int j) {
        const Cell q = cell(s, a + (u64)j);
        return q.n == c.n && q.off - j == c.off - i;
      };
      int k = 0;
      for (int j = 0; j < size; j++) k += same(j);
      if (k * 2 <= size) continue;
      N v = g->ext(c.n, c.off - i, size);
      for (int j = 0; j < size;) {
        if (same(j)) {
          j++;
          continue;
        }
        int m = 1;
        for (bool ok = true; ok && j % (m * 2) == 0 && j + m * 2 <= size;) {
          for (int q = m; q < m * 2; q++) ok &= !same(j + q);
          if (ok) m *= 2;
        }
        v = g->ins(v, compose(s, a + (u64)j, m), j);
        j += m;
      }
      return v;
    }
    int h = 1;
    while (h * 2 < size) h *= 2;
    N lo = compose(s, a, h), hi = compose(s, a + (u64)h, size - h);
    return g->bin(Op::Concat, size, hi, lo);
  }
  // Yerin değeri, yan etkisiz. Bayraklar sayı olarak okunur
  N peek(const State& s, u64 loc, int size) {
    if (loc >= 64) return compose(s, loc, size);
    return loc == kFlagsReg ? g->eflags(s.r[(size_t)loc], size) : g->ext(s.r[(size_t)loc], 0, size);
  }

  Eff& add(Eff::K k) {
    Eff e;
    e.k = k, e.va = at;
    eff.push_back(std::move(e));
    return eff.back();
  }
  N result(Eff& e, int size) {
    N v = leaf(LK::Tmp, size, cur, seq++);
    e.leaf = v->leaf, e.size = (u8)size;
    return v;
  }
  N loadEff(N a, int size) {
    // Sanal makine bir işleneni birkaç kez okur (nor(x, x) gibi): araya yazma ya da çağrı girmediyse değer aynıdır
    if (P.isVmCode(at))
      for (auto e = eff.rbegin(); e != eff.rend(); ++e) {
        if (e->k == Eff::Load) {
          if (e->addr == a && e->size == size && P.isVmCode(e->va)) return g->leaf(e->leaf, size);
        } else if (e->k != Eff::Intrin || intrinKind(e->name) == 2) {
          break;
        }
      }
    Eff& e = add(Eff::Load);
    e.addr = a;
    N v = result(e, size);
    if (kSay) say("  {:X} oku {} = {}", at, show(v), show(a));
    ESLE(loaded(v->leaf, a, size));
    return v;
  }
  void storeEff(N a, N v) {
    Eff& e = add(Eff::Store);
    e.addr = a, e.val = v, e.size = v->size;
    if (kSay) say("  {:X} yaz {} = {}", at, show(a), show(v));
  }

  N read(u64 a, int size) {
    bool real = false, known = false;
    for (int i = 0; i < size; i++) (cell(S, a + (u64)i).fl & kReal ? real : known) = true;
    if (real && !known && pow2((u64)size)) {
      N v = loadEff(address(a), size);
      for (int i = 0; i < size; i++) cellRef(S, a + (u64)i) = {v, (u8)i, 0};
      return v;
    }
    for (int i = 0; real && i < size;) {
      auto isReal = [&](int j) { return (cell(S, a + (u64)j).fl & kReal) != 0; };
      if (!isReal(i)) {
        i++;
        continue;
      }
      int m = 1;
      for (bool ok = true; ok && m < 8 && i % (m * 2) == 0 && i + m * 2 <= size;) {
        for (int q = m; q < m * 2; q++) ok &= isReal(i + q);
        if (ok) m *= 2;
      }
      N v = loadEff(address(a + (u64)i), m);
      for (int j = 0; j < m; j++) cellRef(S, a + (u64)(i + j)) = {v, (u8)j, 0};
      i += m;
    }
    return compose(S, a, size);
  }
  void write(u64 a, N v) {
    if (!S.spent.empty()) std::erase_if(S.spent, [&](u64 q) { return q + (u64)ps > a && q < a + (u64)v->size; });
    for (int i = 0; i < v->size; i++) cellRef(S, a + (u64)i) = {v, (u8)i, kDirty};
  }

  static bool calleeSaved(u64 r, bool x64) { return r == RBX || r == RBP || r == RSI || r == RDI || (x64 && ((r >= 12 && r < 16) || (r >= 22 && r < 32))); }
  // Programın verisi olmayan içerik: tanımsız değer, dönüş adresi, saklanan yazmaç
  bool aside(N n) const {
    const Leaf* l = leafOf(n);
    return l && (l->kind == LK::Junk || l->kind == LK::RetAddr || (l->kind == LK::Entry && calleeSaved(l->loc, x64)));
  }
  i64 clampLow(i64 low) const {
    const i64 sp = (i64)S.r[RSP]->val + (S.ctx ? 0x200 : 0);
    return low < sp ? std::min(sp, (i64)S0) : low;
  }
  // lo'dan yukarıdaki yığın içeriğini gerçek belleğe yazar
  void flush(i64 lo) {
    for (bool again = true; again;) {
      again = false;
      const u64 hi = lo < (i64)S0 && !S.above ? S0 : ~0ull;
      for (size_t m = 0; m < S.mem.size(); m++) {
        const u64 b = S.mem[m].first;
        if (!onStack(b) || (i64)b + 64 <= lo || b >= hi) continue;
        for (int i = 0; i < 64; i++) {
          const Cell c = S.mem[m].second->c[(size_t)i];
          if (!(c.fl & kDirty) || !c.n || (i64)(b + (u64)i) < lo || b + (u64)i >= hi || aside(c.n)) continue;
          int n = 1;
          for (bool ok = true; ok && n < 16 && i % (n * 2) == 0 && i + n * 2 <= 64 && c.off + n * 2 <= c.n->size;) {
            for (int q = n; q < n * 2; q++) {
              const Cell& w = S.mem[m].second->c[(size_t)(i + q)];
              ok &= (w.fl & kDirty) && w.n == c.n && w.off == c.off + q;
            }
            if (ok) n *= 2;
          }
          N v = g->ext(c.n, c.off, n);
          storeEff(address(b + (u64)i), v);
          for (int q = 0; q < n; q++) cellRef(S, b + (u64)(i + q)).fl &= (u8)~kDirty;
          if (const i64 l = lowOf(v); l < lo) S.esc = std::min(S.esc, lo = clampLow(l)), again = true;  // belleğe bir yığın adresi yazıldı
          i += n - 1;
        }
      }
    }
  }
  // Bilinmeyen bir yazma: lo'dan yukarıdaki içerik artık yalnız gerçek bellekte
  void clobber(i64 lo) {
    const u64 hi = lo < (i64)S0 && !S.above ? S0 : ~0ull;
    for (size_t m = 0; m < S.mem.size(); m++) {
      const u64 b = S.mem[m].first;
      if (!onStack(b) || (i64)b + 64 <= lo || b >= hi) continue;
      for (int i = 0; i < 64; i++) {
        const Cell c = S.mem[m].second->c[(size_t)i];
        if (c.n && !aside(c.n) && (i64)(b + (u64)i) >= lo && b + (u64)i < hi) cellRef(S, b + (u64)i) = {nullptr, 0, kReal};
      }
    }
  }
  void escape(i64 low) {
    if (low == kNoStack) return;
    low = clampLow(low);
    if (low >= (i64)S0) S.above = true;
    S.esc = std::min(S.esc, low);
  }

  // Programın hiç yazmadığı bellek
  bool rom(u64 a, int size, u64* o) const {
    if (!constBytes(a, size, o)) return false;
    if (inZone(a)) return true;
    if (!I.contains(a, (size_t)size)) return inZone(at);  // paket açılırken ayrılan bellek: koruyucunun kendi verisi
    const Section* s = I.sectionAt(a);
    if (s ? s->write() : a >= I.base + I.sizeOfHeaders) return P.isConstData(a, (size_t)size);
    return a != I.guardCheckPtr && a != I.guardDispatchPtr;
  }
  bool romLike(N a) const {  // sabit tablo + bilinmeyen indeks
    u64 o[2];
    return a->is(Op::Add) && a->k[1]->isC() && !a->k[1]->sp && !a->k[0]->stk && rom(a->k[1]->val, 1, o);
  }
  // Adresin yalnız birkaç biti bilinmiyorsa sabitler arasından seçim: koşullu sanal atlama, hedefini yığına koyduğu iki
  // değerden "yığın + (bayrak & 8)" adresiyle okur. Yalnız içeriği izlenen yerler için
  N choice(N a, int size, bool write) {
    if (a->isC() || a->arms || !a->is(Op::Add) || !a->k[1]->isC()) return a;
    N x = a->k[0], root = a->k[1];
    if (x->stk || x->size != ps || !(root->sp == 1 || inZone(root->val))) {
      if (kSay && root->sp == 1) say("   seçim yok: stk {} boy {} ({})", x->stk, x->size, show(a, 3));
      return a;
    }
    const Graph::Known k = g->known(x);
    const u64 un = maskOf(ps) & ~(k.zero | k.one);
    const int free = std::popcount(un);
    if (!free) return g->c(root->val + k.one, ps, root->sp);  // bütün bitler belli: sadeleştirici katlayamamış
    if (free > (write ? 1 : 3)) {
      if (kSay && root->sp == 1) say("   seçim yok: serbest {} ({})", free, show(a, 3));
      return a;
    }
    for (u64 q = un;; q = (q - 1) & un) {
      const u64 to = root->val + (k.one | q);
      for (int i = 0; i < size; i++) {
        const Cell c = cell(S, to + (u64)i);
        if (root->sp == 1 && !c.n) {
          if (kSay) say("   seçim yok: {:X}+{} boş ({})", to, i, show(a, 3));
          return a;
        }
        if (free > 1 && c.n && !c.n->isC()) return a;
      }
      if (!q) break;
    }
    const std::function<N(u64, u64)> tree = [&](u64 left, u64 v) -> N {
      if (!left) return g->c(root->val + v, ps, root->sp);
      const int i = std::countr_zero(left);
      left &= left - 1;
      N yes = tree(left, v | 1ull << i), no = tree(left, v);
      return g->sel(g->bitOf(x, i), yes, no);
    };
    N t = tree(un, k.one);
    return t->arms ? t : a;
  }
  // Bayt kodu bir yığın yerindeki hedeften okunmaya başladıysa o hedefe atlanmıştır: yerdeki değer artık eskidir
  void arrived(u64 v, int size) {
    for (auto& [loc, z] : learned) {
      if (loc < 64 || z != ps || keepers.count(loc)) continue;
      const Cell c = cell(S, loc);
      if (!c.n || !c.n->isC() || c.n->sp || c.off || c.n->size != ps || (c.n->val != v && c.n->val != v + (u64)size)) continue;
      if (auto it = std::lower_bound(S.spent.begin(), S.spent.end(), loc); it == S.spent.end() || *it != loc) S.spent.insert(it, loc);
    }
  }
  N rdMem(N a, int size) {
    a = choice(a, size, false);
    if (a->isC()) {
      if (a->sp == 1) return read(a->val, size);
      const u64 v = a->val;
      if (const int k = P.importIndex(v); k >= 0 && size <= ps) return g->ext(leaf(LK::Import, ps, -1, (u64)k), 0, size);
      if (inZone(v)) {
        if (!learned.empty()) arrived(v, size);
        return read(v, size);
      }
      u64 o[2];
      return rom(v, size, o) ? g->wide(o[0], o[1], size) : loadEff(a, size);
    }
    if (a->arms) {  // sabitler arasından seçim
      bool st = true, ro = true;
      const std::function<void(N)> look = [&](N n) {
        if (n->is(Op::Select)) return look(n->k[1]), look(n->k[2]);
        u64 o[2];
        st &= n->isC() && n->sp == 1, ro &= n->isC() && !n->sp && rom(n->val, size, o) && P.importIndex(n->val) < 0;
      };
      look(a);
      if (st) return g->mapTree(a, [&](N v) { return read(v->val, size); });
      if (ro) return g->load(a, size);
    }
    if (romLike(a)) return g->load(a, size);
    if (const i64 low = lowOf(a); low != kNoStack) flush(clampLow(low));
    else if (S.esc != kNoStack) flush(S.esc);
    return loadEff(a, size);
  }
  void wrMem(N a, N v) {
    a = choice(a, v->size, true);
    if (a->isC()) {
      if (a->sp == 1 || inZone(a->val)) return write(a->val, v);
      escape(lowOf(v));
      return storeEff(a, v);
    }
    if (a->arms) {
      std::vector<u64> to;
      bool st = true;
      const std::function<void(N)> look = [&](N n) {
        if (n->is(Op::Select)) return look(n->k[1]), look(n->k[2]);
        st &= n->isC() && n->sp == 1;
        if (n->isC() && std::find(to.begin(), to.end(), n->val) == to.end()) to.push_back(n->val);
      };
      look(a);
      if (st) {
        for (u64 t : to) write(t, g->sel(g->eq(a, address(t)), v, read(t, v->size)));
        return;
      }
    }
    const i64 low = lowOf(a);
    escape(lowOf(v)), escape(low);
    if (S.esc != kNoStack) flush(S.esc);
    storeEff(a, v);
    if (S.esc != kNoStack) clobber(S.esc);
  }

  // ---------------------------------------------------------------- tek komut
  struct Code {
    Insn in;
    bool ok = false, vm = false;
    struct Lift {
      int fp = 0, out = 0;
      bool dead = false;
      std::vector<Stmt*> st;
    };
    std::vector<Lift> lifts;
    Code* after = nullptr;  // en son bunun ardından gelen komut
    const std::vector<std::pair<u64, int>>* place = nullptr;  // buradaki denetim yerleri
  };
  std::unordered_map<u64, Code> code;
  Code* last = nullptr;
  std::vector<N> tmps;
  bool dead = false;

  Code& fetch(u64 ip) {
    if (last) {
      if (last->in.va == ip) return *last;
      if (last->after && last->after->in.va == ip) return *(last = last->after);
    }
    Code& c = fetchSlow(ip);
    if (last) last->after = &c;
    return *(last = &c);
  }
  Code& fetchSlow(u64 ip) {
    auto [it, fresh] = code.try_emplace(ip);
    Code& c = it->second;
    if (fresh) {
      c.ok = P.decode(ip, c.in) && I.isCode(ip), c.vm = P.isVmCode(ip);
      if (!c.ok) c.in = {}, c.in.va = ip;
      for (int i = 0; i < c.in.nops; i++)
        if (c.ok && c.in.op[i].isReg() && xs < 32 && (c.in.op[i].reg.cls == RC::Ymm || c.in.op[i].reg.cls == RC::Zmm)) ymm = true;
      if (ymm) throw Fail{"ymm"};
    }
    return c;
  }

  N reg(int r, int size, int off = 0) { return g->ext(S.r[(size_t)r], off, size); }
  void setReg(int r, N v, int off = 0) {
    N& d = S.r[(size_t)r];
    if (v->size == ps && !off) d = v;
    else if (x64 && v->size == 4 && !off) d = g->zx(v, 8);
    else d = g->ins(d, v, off);
  }
  N addrOf(const Operand& o) {
    if (o.absMem()) return address((u64)o.imm);
    N a = o.base && o.base.cls == RC::Gpr ? S.r[o.base.idx] : address(0);
    if (o.index && o.index.cls == RC::Gpr) a = g->add(a, g->bin(Op::Mul, ps, S.r[o.index.idx], g->c(o.scale, ps)));
    a = g->add(a, o.disp);
    return adsize(o, a);
  }
  int adsz = 0;
  N adsize(const Operand&, N a) { return adsz && adsz < ps ? g->zx(g->ext(a, 0, adsz), ps) : a; }
  static bool plain(const Operand& o) { return o.isReg() ? o.reg.cls == RC::Gpr || o.reg.cls == RC::GprHi : o.isImm() || (o.isMem() && o.seg != SegFS && o.seg != SegGS); }
  N rd(const Operand& o, int size = 0) {
    if (!size) size = o.size;
    if (o.isImm()) return g->c((u64)o.imm, size);
    if (o.isMem()) return rdMem(addrOf(o), size);
    return o.reg.cls == RC::GprHi ? reg(o.reg.idx, 1, 1) : reg(o.reg.idx, std::min(size, ps));
  }
  void wr(const Operand& o, N v) {
    if (o.isMem()) return wrMem(addrOf(o), v);
    setReg(o.reg.idx, v, o.reg.cls == RC::GprHi ? 1 : 0);
  }
  N& flagsReg() { return S.r[kFlagsReg]; }
  N mk(Fl k, std::initializer_list<N> a) { return g->flags((u16)k, {a.begin(), a.size()}); }
  N mk(u16 k, std::initializer_list<N> a) { return g->flags(k, {a.begin(), a.size()}); }
  // CF (ve OF) değişir, kalan bayraklar durur: düğümler iç içe birikmesin
  void setCarry(N old, N cf) {
    if (old->is(Op::Flags) && old->aux == kCarry) old = old->k[0];
    if (old->is(Op::Flags) && old->aux == kMix) flagsReg() = mk(kMix, {old->k[0], cf, old->k[2]});
    else flagsReg() = mk(kCarry, {old, cf});
  }
  void setCarryOver(N old, N cf, N of) {
    while (old->is(Op::Flags) && (old->aux == kCarry || old->aux == kMix)) old = old->k[0];
    flagsReg() = mk(kMix, {old, cf, of});
  }

  void moveSp(i64 n) { S.r[RSP] = g->add(S.r[RSP], n); }
  void push(N v) {
    moveSp(-(i64)v->size);
    wrMem(S.r[RSP], v);
  }
  N pop(int size) {
    N v = rdMem(S.r[RSP], size);
    moveSp(size);
    return v;
  }

  N ev(E e) {
    switch (e->op) {
      case Op::Const: return e->size > 8 ? g->wide(e->val, e->hi, e->size) : g->c(e->val, e->size);
      case Op::Var: return e->var < kRegs ? S.r[(size_t)e->var] : tmps[(size_t)e->var];
      case Op::Undef: return junk(e->size);
      case Op::Load: return rdMem(ev(e->k[0]), e->size);
      default: break;
    }
    N few[6];
    std::vector<N> many;
    if (e->n > 6) many.resize(e->n);
    const std::span<N> k(e->n > 6 ? many.data() : few, e->n);
    for (u32 i = 0; i < e->n; i++) k[i] = ev(e->k[i]);
    switch (e->op) {
      case Op::Flags:
        if (e->aux == (u16)Fl::Unknown && e->val == 1) return mk(kMix, {mk(Fl::Sub, {k[0], k[1]}), g->slt(k[0], k[1]), g->c(0, 1)});  // memcmp sonucu
        return g->flags(e->aux, k);
      case Op::Cond: return g->cond(e->aux, k[0]);
      case Op::Select: return g->sel(k[0], k[1], k[2]);
      case Op::Extract: return g->ext(k[0], e->aux, e->size);
      case Op::Insert: return g->ins(k[0], k[1], e->aux);
      case Op::Intrin: {
        // Koruyucu zaman sayacını rastgele sayı diye kullanır (bütünlük denetimi tablodan rastgele bir kayıt seçer). Hangi
        // kayıt seçilirse seçilsin bozulmamış kodda sonuç aynıdır: sabit bir değer yolu tek ve izlenebilir kılar.
        if (inZone(at) && (!strcmp(e->name, "__rdtsc") || !strcmp(e->name, "__rdtscp_"))) return g->c(kTsc, e->size);
        // cpuid'nin çoğu yaprağı ecx'e bakmaz: oradaki artık değer parametre sanılmasın
        if (!strncmp(e->name, "__cpuid", 7) && k.size() >= 2 && k[0]->isC() && !cpuidSubleaf((u32)k[0]->val)) k[1] = g->c(0, k[1]->size);
        const int kind = intrinKind(e->name);
        return kind || k.size() > 5 ? effect(e->name, e->size, {k.begin(), k.end()}, kind) : g->intrin(e->name, e->size, k);
      }
      default: return e->n == 1 ? g->un(e->op, e->size, k[0]) : g->bin(e->op, e->size, k[0], k[1]);
    }
  }
  static bool cpuidSubleaf(u32 leaf) {
    switch (leaf) {
      case 4: case 7: case 0xB: case 0xD: case 0xF: case 0x10: case 0x12: case 0x14: case 0x17: case 0x18: case 0x1A: case 0x1B:
      case 0x1D: case 0x1E: case 0x1F: case 0x20: case 0x23: case 0x24: case 0x8000001D: case 0x80000020: case 0x80000026: return true;
      default: return false;
    }
  }
  N effect(const char* name, int size, std::vector<N> a, int kind) {
    auto pre = [&](const char* p) { return !strncmp(name, p, strlen(p)); };
    const bool mem = pre("mem") || pre("str") || pre("wcs") || pre("_Inter") || pre("_inter") || pre("__stos") || pre("__scan") || pre("__load80") || pre("__store80") || pre("__cmpxchg") || pre("__syscall");
    if (mem) {
      for (N x : a) escape(lowOf(x));
      if (S.esc != kNoStack) flush(S.esc);
    }
    Eff& e = add(Eff::Intrin);
    e.name = name, e.args = std::move(a);
    N r = size ? result(e, size) : nullptr;
    if (mem && kind == 2 && S.esc != kNoStack) clobber(S.esc);
    return r;
  }
  void put(int dst, N v) {
    if (dst < kRegs) S.r[(size_t)dst] = v;
    else {
      if (tmps.size() <= (size_t)dst) tmps.resize((size_t)dst + 64);
      tmps[(size_t)dst] = v;
    }
  }
  void callStmt(const Stmt* s) {
    std::vector<N> a;
    for (u32 i = 0; i < s->e->n; i++) a.push_back(ev(s->e->k[i]));
    for (N x : a) escape(lowOf(x));
    if (S.esc != kNoStack) flush(S.esc);
    Eff& e = add(Eff::Call);
    e.ci = s->e->call, e.args = std::move(a);
    const auto& vars = L.func().vars;
    if (s->dst >= 0) put(s->dst, result(e, vars[(size_t)s->dst].size));
    if (s->dst2 >= 0) {
      N v = leaf(LK::Tmp, vars[(size_t)s->dst2].size, cur, seq++);
      e.leaf2 = v->leaf;
      put(s->dst2, v);
    }
    if (S.esc != kNoStack) clobber(S.esc);
    for (int i = 0; i < 33; i++)
      if (s->clob >> i & 1) S.r[(size_t)i] = junk(vars[(size_t)i].size);
  }
  void exec(const std::vector<Stmt*>& st) {
    for (const Stmt* s : st) {
      if (s->k == Stmt::Store) {
        N a = ev(s->addr), v = ev(s->e);
        wrMem(a, v);
      } else if (s->e->is(Op::Call)) {
        callStmt(s);
      } else if (N v = ev(s->e); s->k == Stmt::Set) {
        put(s->dst, v);
      }
    }
  }
  void generic(Code& c) {
    auto it = std::find_if(c.lifts.begin(), c.lifts.end(), [&](auto& l) { return l.fp == S.fp; });
    if (it == c.lifts.end()) {
      Code::Lift l;
      l.fp = l.out = S.fp;
      l.st = L.insn(c.in, l.out, l.dead);
      c.lifts.push_back(std::move(l));
      it = c.lifts.end() - 1;
    }
    exec(it->st);
    S.fp = it->out, dead = it->dead;
  }

  // Bayrakları ya da belleği genel çeviriciden daha kesin izlenmesi gereken komutlar
  bool special(Code& c) {
    const Insn& in = c.in;
    const Operand &d = in.op[0], &s = in.op[1];
    const int z = d.size;
    N old = flagsReg();
    switch (in.mn) {
      case I_push: {
        if (d.isReg() && d.reg.cls != RC::Gpr) return false;
        if (d.isMem() && !plain(d)) return false;
        const int n = d.size == 2 && !d.isImm() ? 2 : ps;
        push(d.isImm() ? g->c((u64)d.imm, n) : g->zx(rd(d), n));
        return true;
      }
      case I_pop: {
        if (!plain(d)) return false;
        const int n = z == 2 ? 2 : ps;
        N v = pop(n);
        wr(d, v);
        return true;
      }
      case I_pushf: push(g->eflags(old, in.opsz == 2 ? 2 : ps)); return true;
      case I_popf: {
        N v = pop(in.opsz == 2 ? 2 : ps);
        flagsReg() = mk(kPopf, {v});
        return true;
      }
      case I_pusha: {
        N sp = S.r[RSP];
        for (int r : {RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI}) push(r == RSP ? sp : S.r[(size_t)r]);
        return true;
      }
      case I_popa:
        for (int r : {RDI, RSI, RBP, RSP, RBX, RDX, RCX, RAX})
          if (N v = pop(4); r != RSP) S.r[(size_t)r] = v;
        return true;
      case I_leave: S.r[RSP] = S.r[RBP], S.r[RBP] = pop(ps); return true;
      case I_enter: push(S.r[RBP]), S.r[RBP] = S.r[RSP], moveSp(-(i64)(u64)d.imm); return true;
      case I_and: {
        if (!d.isGpr() || d.reg.idx != RSP || !s.isImm()) return in.lock && lockFree(c);
        N r = g->bin(Op::And, z, rd(d), g->c((u64)s.imm, z));
        flagsReg() = mk(Fl::Logic, {r}), wr(d, r);
        return true;
      }
      case I_inc: case I_dec:
        if (in.lock && !lockFree(c)) return false;
        if (!in.lock) generic(c);
        setCarry(flagsReg(), g->flag(old, 2));
        return true;
      case I_sbb: {
        if (!d.isReg() || !s.isReg() || !(d.reg == s.reg)) return in.lock && lockFree(c);
        N a = rd(d), cy = g->flag(old, 2);
        wr(d, g->un(Op::Neg, z, g->zx(cy, z)));
        flagsReg() = mk(Fl::Sbb, {a, a, cy});
        return true;
      }
      case I_shl: case I_shr: case I_sar: {
        if (!plain(d) || !plain(s)) return false;
        N a = rd(d), n = g->bin(Op::And, 1, rd(s, 1), g->c(z == 8 ? 63 : 31, 1));
        const Op op = in.mn == I_shl ? Op::Shl : in.mn == I_shr ? Op::Shr : Op::Sar;
        N r = g->bin(op, z, a, n);
        wr(d, r);
        if (n->isC(0)) return true;
        N fl = mk(op == Op::Shl ? Fl::Shl : op == Op::Shr ? Fl::Shr : Fl::Sar, {r, a, n});
        flagsReg() = n->isC() ? fl : g->sel(g->eq(n, g->c(0, 1)), old, fl);
        return true;
      }
      case I_rol: case I_ror: {
        if (!plain(d) || !plain(s)) return false;
        N a = rd(d), n = g->bin(Op::And, 1, rd(s, 1), g->c(z == 8 ? 63 : 31, 1));
        N r = g->bin(in.mn == I_rol ? Op::Rol : Op::Ror, z, a, n);
        wr(d, r);
        if (n->isC(0)) return true;
        const int top = z * 8 - 1;
        N cf = in.mn == I_rol ? g->bitOf(r, 0) : g->bitOf(r, top);
        N of = in.mn == I_rol ? g->lxor(g->bitOf(r, top), cf) : g->lxor(cf, g->bitOf(r, top - 1));
        if (!n->isC()) {
          N zero = g->eq(n, g->c(0, 1));
          cf = g->sel(zero, g->flag(old, 2), cf), of = g->sel(zero, g->flag(old, 0), of);
        }
        setCarryOver(old, cf, of);
        return true;
      }
      case I_rcl: case I_rcr: {
        if (!plain(d) || !plain(s)) return false;
        N a = rd(d), cnt = g->bin(Op::And, 1, rd(s, 1), g->c(z == 8 ? 63 : 31, 1));
        if (!cnt->isC()) throw Fail{"rcl / rcr sayacı bilinmiyor"};
        const int w = z * 8, n = (int)cnt->val % (w + 1);
        N cf = g->flag(old, 2);
        if (!n) {
          wr(d, a);
          return true;
        }
        auto part = [&](Op op, int k) { return k >= w ? g->c(0, z) : g->bin(op, z, a, g->c((u64)k, 1)); };
        const bool left = in.mn == I_rcl;
        N r = g->bin(Op::Or, z, part(left ? Op::Shl : Op::Shr, n), g->bin(Op::Shl, z, g->zx(cf, z), g->c((u64)(left ? n - 1 : w - n), 1)));
        if (n > 1) r = g->bin(Op::Or, z, r, part(left ? Op::Shr : Op::Shl, w + 1 - n));
        N nc = g->bitOf(a, left ? w - n : n - 1);
        N of = left ? g->lxor(g->bitOf(r, w - 1), nc) : g->lxor(g->bitOf(r, w - 1), g->bitOf(r, w - 2));
        wr(d, r);
        setCarryOver(old, nc, of);
        return true;
      }
      case I_shld: case I_shrd: {
        const Operand& t = in.op[2];
        if (!plain(d) || !plain(s) || !plain(t)) return false;
        N a = rd(d), n = g->bin(Op::And, 1, rd(t, 1), g->c(z == 8 ? 63 : 31, 1));
        if (n->isC(0)) return true;
        generic(c);
        if (n->isC() && n->val <= (u64)z * 8) setCarry(flagsReg(), g->bitOf(a, in.mn == I_shld ? z * 8 - (int)n->val : (int)n->val - 1));
        return true;
      }
      case I_bt: case I_bts: case I_btr: case I_btc:
        if (in.lock && !lockFree(c)) return false;
        if (!in.lock) generic(c);
        setCarry(old, g->flag(flagsReg(), 2));
        return true;
      case I_clc: setCarry(old, g->c(0, 1)); return true;
      case I_stc: setCarry(old, g->c(1, 1)); return true;
      case I_cmc: setCarry(old, g->lnot(g->flag(old, 2))); return true;
      case I_cld: S.df = false; return true;
      case I_std: S.df = true; return true;
      case I_sahf: {
        N a = reg(RAX, 1, 1);
        bool fsw = false;
        for (N q = a; q->n; q = q->k[0]) fsw |= q->is(Op::Intrin) && !strcmp(q->name, "__fsw");
        if (fsw) return false;
        flagsReg() = mk(kMix, {mk(kPopf, {g->zx(a, 4)}), g->bitOf(a, 0), g->flag(old, 0)});
        return true;
      }
      case I_salc: setReg(RAX, g->un(Op::Neg, 1, g->flag(old, 2))); return true;
      case I_bsf: case I_bsr: {
        if (!plain(s)) return false;
        N a = rd(s);
        if (!a->isC(0)) return false;
        flagsReg() = mk(Fl::Zero, {a});
        return true;
      }
      case I_xchg: {
        const Operand &m = d.isMem() ? d : s, &r = d.isMem() ? s : d;
        if (!m.isMem()) return false;
        N a = addrOf(m);
        if (!mine(a)) return false;
        N v = rdMem(a, z);
        wrMem(a, rd(r)), wr(r, v);
        return true;
      }
      case I_cmpxchg: {
        if (!d.isMem() || !mine(addrOf(d))) return false;
        N a = addrOf(d), ax = reg(RAX, z), o = rdMem(a, z), q = g->eq(ax, o);
        flagsReg() = mk(Fl::Sub, {ax, o});
        wrMem(a, g->sel(q, rd(s, z), o));
        setReg(RAX, o);
        return true;
      }
      case I_add: case I_sub: case I_or: case I_xor: case I_adc: case I_xadd: case I_not: case I_neg: return in.lock && lockFree(c);
      case I_movs: case I_stos: case I_lods: case I_scas: case I_cmps: return strings(c);
      case I_nop: case I_pause: case I_lfence: case I_prefetch: case I_prefetchnta: case I_prefetcht0: case I_prefetcht1: case I_prefetcht2: case I_prefetchw: return true;
      default: return false;
    }
  }
  // Yalnız bizim izlediğimiz bellek mi (yığın, koruyucunun verisi)
  bool mine(N a) const { return a->isC() && (a->sp == 1 || inZone(a->val)); }
  // lock öneki izlenen bellekte anlamsızdır: komut öneksiz yürütülür
  bool lockFree(Code& c) {
    if (!c.in.op[0].isMem() || !mine(addrOf(c.in.op[0]))) return false;
    auto [it, fresh] = code.try_emplace(c.in.va | 1ull << 63);
    if (fresh) it->second.in = c.in, it->second.in.lock = false, it->second.ok = true;
    generic(it->second);
    return true;
  }
  bool strings(Code& c) {
    const Insn& in = c.in;
    const int size = in.op[0].isMem() ? in.op[0].size : in.op[1].size;
    const bool rep = in.rep || in.repne;
    N cnt = S.r[RCX];
    const bool src = in.mn == I_movs || in.mn == I_lods || in.mn == I_cmps, dst = in.mn != I_lods;
    if (rep && !cnt->isC()) {
      if (S.df) throw Fail{"geriye doğru, uzunluğu bilinmeyen dizi işlemi"};
      return false;
    }
    const u64 n = rep ? cnt->val : 1;
    // Uzun kopyalama tek işlem olarak kalır; kısa olanlar ve izlenen bellekte geçenler tek tek yürütülür
    const bool local = (!dst || mine(S.r[RDI])) && (!src || mine(S.r[RSI]));
    if (rep && (n > 0x4000 || (!local && n * (u64)size > 64))) return false;
    if (rep && !local && (in.mn == I_scas || in.mn == I_cmps)) return false;
    const i64 step = S.df ? -size : size;
    for (u64 i = 0; i < n; i++) {
      N di = S.r[RDI], si = S.r[RSI];
      switch (in.mn) {
        case I_movs: wrMem(di, rdMem(si, size)); break;
        case I_stos: wrMem(di, reg(RAX, size)); break;
        case I_lods: setReg(RAX, rdMem(si, size)); break;
        case I_scas: flagsReg() = mk(Fl::Sub, {reg(RAX, size), rdMem(di, size)}); break;
        default: flagsReg() = mk(Fl::Sub, {rdMem(si, size), rdMem(di, size)}); break;
      }
      if (src) S.r[RSI] = g->add(si, step);
      if (dst) S.r[RDI] = g->add(di, step);
      if (rep) S.r[RCX] = g->add(S.r[RCX], -1);
      if (rep && (in.mn == I_scas || in.mn == I_cmps)) {
        N zf = g->flag(flagsReg(), 4);
        if (!zf->isC()) throw Fail{"sonucu bilinmeyen dizi karşılaştırması"};
        if ((zf->val != 0) == in.repne) break;
      }
    }
    return true;
  }

#ifdef NESTER_IZLE
  // Geliştirme denetimi (NESTER_ESLE=1): yapraklara rastgele değer verilir, her komut emülatörde de yürütülür ve
  // yazmaçlarla yazılan bellek karşılaştırılır. Sembolik hesabın yanıldığı ilk komut böyle bulunur.
  struct Shadow : sym::NodeEval {
    Devirt& d;
    Emulator e;
    std::unordered_map<int, sym::V> val;
    std::unordered_map<N, bool> dirty;
    std::vector<u64> fill;
    u64 seed = 1, steps = 0;
    explicit Shadow(Devirt& x) : d(x), e(x.I) {}
    void room(u64 a, size_t n) {
      if (!e.mapped(a, n)) e.map((a & ~4095ull) - 4096, 4096 * 3);
    }
    sym::V leafValue(int id, int size) override {
      auto [it, fresh] = val.try_emplace(id);
      if (fresh) {
        const Leaf& l = d.leaves[(size_t)id];
        u64 r = mix(seed, (u64)id), q = mix(r, 77);
        if (l.kind == LK::Import) r = e.importCell((u32)l.loc), q = 0;
        else if (l.low != kNoStack && size == d.ps) r = (u64)l.low + (r & 3) * 16, q = 0;
        it->second = sym::cut({r, q}, size);
      }
      return it->second;
    }
    sym::V loadValue(u64 a, int size) override {
      sym::V v;
      room(a, (size_t)size);
      e.read(a, &v, (size_t)size);
      return v;
    }
    bool junky(N n) {
      if (!n->n) return d.isLeaf(n, LK::Junk);
      if (auto it = dirty.find(n); it != dirty.end()) return it->second;
      bool r = n->is(Op::Flags) && n->aux == (u16)Fl::Unknown;
      for (int i = 0; i < n->n && !r; i++) r = junky(n->k[i]);
      return dirty[n] = r;
    }
    void begin() {
      val.clear(), dirty.clear(), forget();
      seed = seed * 0x9E3779B97F4A7C15ull + 1;
      sync();
    }
    void sync() {
      miss = false;
      e.resetMemory(), e.resetCpu();
      const u64 low = d.winLo < d.S0 - 0x20000 ? d.S0 - 0x20000 : d.winLo;
      e.map(low, 0x22000);
      if (fill.empty())
        for (u64 i = 0, x = 88172645463325252ull; i < 0x22000 / 8; i++) x ^= x << 13, x ^= x >> 7, x ^= x << 17, fill.push_back(x);
      e.write(low, fill.data(), 0x22000);
      for (int i = 0; i < 16; i++) e.reg[i] = eval(d.S.r[(size_t)i]).lo;
      if (!d.x64)
        for (int i = 8; i < 16; i++) e.reg[i] = 0;
      for (int i = 0; i < 16; i++) {
        const sym::V v = eval(d.S.r[(size_t)(16 + i)]);
        e.xmm[i].q[0] = v.lo, e.xmm[i].q[1] = v.hi;
      }
      e.setFlags(eval(d.S.r[kFlagsReg]).lo | 0x202), e.df = d.S.df, e.af = false;
      for (auto& [a, k] : d.S.mem)
        for (u64 i = 0; i < 64; i++)
          if (const Cell& c = k->c[(size_t)i]; c.n) e.put(a + i, (u8)sym::shrV(eval(c.n), c.off * 8u).lo);
    }
    void loaded(int id, N a, int size) { val[id] = loadValue(eval(a).lo, size); }
    // Komutu emülatörde yürütür ve sembolik durumla karşılaştırır; next: motora göre sıradaki komut
    void step(const Insn& in, u64 next) {
      std::vector<std::pair<u64, int>> look;
      auto near_ = [&](u64 a, size_t n) { room(a - 256, 256), room(a, n + 256); };
      for (int i = 0; i < in.nops; i++) {
        const Operand& o = in.op[i];
        if (!o.isMem()) continue;
        u64 a = o.absMem() ? (u64)o.imm : (u64)o.disp + (o.base ? e.reg[o.base.idx] : 0) + (o.index ? e.reg[o.index.idx] * o.scale : 0);
        if (in.adsz < 8) a &= maskOf(in.adsz);
        room(a, o.size ? o.size : 8);
        if ((d.onStack(a) || d.inZone(a)) && o.size <= 16) look.push_back({a, o.size});
      }
      if (in.mn == I_movs || in.mn == I_stos || in.mn == I_lods || in.mn == I_scas || in.mn == I_cmps) near_(e.reg[RSI], 64), near_(e.reg[RDI], 64);
      e.ip = in.va;
      steps++;
      const Emulator::Stop r = e.run(1);
      e.af = false;
      if ((in.mn == I_rdtsc || in.mn == I_rdtscp) && d.inZone(in.va)) e.reg[RAX] = kTsc & 0xFFFFFFFF, e.reg[RDX] = kTsc >> 32;  // ev() ile aynı sabit
      if (in.mn == I_cpuid) return sync();  // sonucu sembolik tarafta rastgele değerli yaprak: emülatör ona uydurulur
      if (r != Emulator::Stop::Limit) {
        say("emülatör {:X} {} komutunda durdu: {} {}", in.va, x86::format(in), stopName(r), e.why);
        return sync();
      }
      if (d.onStack(e.reg[RSP])) look.push_back({e.reg[RSP], d.ps});
      if (e.ip != next) return bad_(in, std::format("sıradaki komut {:X}, emülatörde {:X}", next, e.ip));
      for (int i = 0; i < (d.x64 ? 16 : 8); i++) {
        N n = d.S.r[(size_t)i];
        const u64 v = eval(n).lo;
        if (v != (e.reg[i] & maskOf(d.ps)) && !miss && !junky(n)) return bad_(in, std::format("yazmaç {}: {:X}, emülatörde {:X}; {}", i, v, e.reg[i], d.show(n)));
      }
      for (int i = 0; i < 16; i++) {
        N n = d.S.r[(size_t)(16 + i)];
        const sym::V v = eval(n);
        if ((v.lo != e.xmm[i].q[0] || v.hi != e.xmm[i].q[1]) && !miss && !junky(n)) return bad_(in, std::format("xmm{}: {:X}:{:X}, emülatörde {:X}:{:X}; {}", i, v.hi, v.lo, e.xmm[i].q[1], e.xmm[i].q[0], d.show(n)));
      }
      for (auto& [a, n] : look)
        for (int i = 0; i < n; i++) {
          const Cell c = d.cell(d.S, a + (u64)i);
          if (!c.n || junky(c.n)) continue;
          const u8 v = (u8)sym::shrV(eval(c.n), c.off * 8u).lo, w = e.get<u8>(a + (u64)i);
          if (v != w && !miss) return bad_(in, std::format("bellek {:X} (+{}): {:X}, emülatörde {:X}; {}", a, i, v, w, d.show(c.n)));
        }
      if (miss) sync();
    }
    void bad_(const Insn& in, const std::string& t) {
      say("EŞLEŞMİYOR iz {} adım {}: {:X} {}: {}", d.cur, steps, in.va, x86::format(in), t);
      throw Fail{"emülatörle eşleşmiyor"};
    }
  };
  std::unique_ptr<Shadow> sh;
#endif

  // ---------------------------------------------------------------- izler
  std::deque<Trace> tr;
  std::set<std::pair<u64, int>> queue;
  struct Mark {
    int owner = -1, block = -1;  // block: burada başlayan iz
    u32 gen = 0;
  };
  // Yer -> iz tablosu. Her komutta bakıldığından açık adresli
  struct Marks {
    struct Slot {
      u64 key = 0;
      Mark m;
    };
    std::vector<Slot> v = std::vector<Slot>(1 << 14);
    size_t n = 0;
    void clear() { v.assign(1 << 14, {}), n = 0; }
    Slot* find(u64 key) {
      size_t i = key & (v.size() - 1);
      while (v[i].key && v[i].key != key) i = (i + 1) & (v.size() - 1);
      return &v[i];
    }
    Mark& operator[](u64 key) {
      key |= !key;
      Slot* s = find(key);
      if (s->key) return s->m;
      if (++n * 2 > v.size()) {
        std::vector<Slot> old(v.size() * 2);
        std::swap(v, old);
        for (auto& o : old)
          if (o.key) *find(o.key) = o;
        s = find(key);
      }
      s->key = key;
      return s->m;
    }
  } marks;
  u64 total = 0;
  std::unordered_map<u64, std::vector<std::pair<u64, int>>> places;  // adres -> denetim yerleri (yer, boy)
  std::set<std::pair<u64, int>> learned;                             // imleç olduğu bir kez anlaşılan yerler
  std::set<u64> keepers;                                             // hedefine gidildikten sonra da okunan imleç yerleri

  // Bu koşunun çıktısı
  std::vector<Out> outs;
  Trace next;  // term, forks, on, cases, end, why

  void reset() {
    g = std::make_unique<Graph>();
    g->window(winLo, winLo + winLen, ps);
    g->rom = [this](u64 a, int size, u64* o) { return rom(a, size, o) && P.importIndex(a) < 0; };
    leaves.clear(), leafIds.clear(), tr.clear(), queue.clear(), marks.clear();
#ifdef NESTER_IZLE
    if (getenv("NESTER_ESLE")) sh = std::make_unique<Shadow>(*this);
#endif
    total = 0, noting = nullptr, moved = false, shifted.clear();
    S = {};
    cur = 0, seq = 0;
    const auto& vars = L.func().vars;
    for (int i = 0; i < kRegs; i++) S.r[(size_t)i] = leaf(LK::Entry, vars[(size_t)i].size, -1, (u64)i);
    S.r[RSP] = address(S0 + (u64)(i64)f.F.entrySp);
    if (f.F.entryFpReg >= 0) S.r[(size_t)f.F.entryFpReg] = address(S0 + (u64)(i64)f.F.entryFp);
    N ra = leaf(LK::RetAddr, ps);
    for (int i = 0; i < ps; i++) cellRef(S, S0 + (u64)i) = {ra, (u8)i, 0};
    // İz 0: fonksiyona giriş
    tr.emplace_back();
    tr[0].ready = true, tr[0].dist = 0, tr[0].term = TK::Goto, tr[0].ip = tr[0].tail = f.F.va;
    const int t = newTrace(keyOf(f.F.va), f.F.va);
    marks[keyOf(f.F.va)].block = t;
    tr[0].out.push_back({t, S});
    tr[(size_t)t].pred.push_back(0), tr[(size_t)t].dist = 1;
    enqueue(t, false);
  }
  int newTrace(u64 key, u64 ip) {
    if (tr.size() > 20000) throw Fail{"çok fazla blok"};
    tr.emplace_back();
    tr.back().key = key, tr.back().ip = tr.back().tail = ip;
    return (int)tr.size() - 1;
  }
  void enqueue(int t, bool force) {
    Trace& b = tr[(size_t)t];
    b.force |= force;
    if (b.queued || b.dead) return;
    b.queued = true;
    queue.insert({b.dist, t});
  }
  u64 keyOf(u64 ip) const {
    u64 h = mix(mix(mix(0x51, ip), S.r[RSP]->val), S.ctx ^ (u64)(S.fp & 7) << 60);
    for (auto& c : S.calls) h = mix(mix(h, c.ret), c.sp);
    return h;
  }
  // Denetim yerlerinin buradaki değerlerinden bağlamı kurar
  bool enter(const Code& c, u64 ip, bool strong) {
    if (!c.vm) S.ctx = 0;
    // Koruyucu "call"u çoğu kez "push + jmp" yerine kullanır: dönüş adresi silinmiş çağrı artık çağrı değildir
    if (!S.calls.empty() && S.r[RSP]->isC())
      std::erase_if(S.calls, [&](auto& q) {
        if (q.sp < S.r[RSP]->val) return true;
        const Cell w = cell(S, q.sp);
        return !w.n || !w.n->isC(q.ret);
      });
    if (!c.place && !(strong && c.vm)) return false;
    u64 h = 0;
    bool any = false;
    auto old = [&](u64 loc) { return std::find(S.spent.begin(), S.spent.end(), loc) != S.spent.end(); };
    if (c.place)
      for (auto& [loc, size] : *c.place) {
        if (old(loc)) continue;
        N v = peek(S, loc, size);
        h = mix(mix(h, loc), v->isC() ? v->val : ~0ull), any = true;
      }
    if (strong && c.vm) {
      // İmleç hangi yazmaçta olursa olsun: bölgeyi gösteren bütün sabitler bağlama girer
      for (int r = 0; r < (x64 ? 16 : 8); r++)
        if (N v = S.r[(size_t)r]; v->isC() && !v->sp && v->val != ip && inZone(v->val)) h = mix(mix(h, (u64)r), v->val), any = true;
      for (auto& [loc, size] : learned)
        if (N v = loc < 64 || old(loc) ? nullptr : peek(S, loc, size); v && v->isC() && !v->sp && inZone(v->val) && v->val != ip) h = mix(mix(h, loc), v->val), any = true;
      // Sanal blok biterken yeni imleç sanal yığının tepesindedir, hiçbir yazmaçta durmaz
      for (int r = 0; r < (x64 ? 16 : 8); r++)
        if (N v = S.r[(size_t)r]; r != RSP && v->isC() && v->sp == 1 && v->val >= S.r[RSP]->val && v->val < S0)
          if (N q = piece(S, v->val, ps); q && q->isC() && !q->sp && inZone(q->val)) h = mix(mix(mix(h, (u64)r | 0x100), v->val), q->val), any = true;
    }
    if (any) S.ctx = mix(h, ip) | 1;
#ifdef NESTER_IZLE
    if (kSay && getenv("NESTER_BAGLAM") && strtoull(getenv("NESTER_BAGLAM"), nullptr, 16) == ip && strong && c.vm) {
      std::string z;
      if (c.place)
        for (auto& [loc, size] : *c.place) z += std::format(" p{:X}={}", loc, show(peek(S, loc, size)));
      for (int r = 0; r < 16; r++)
        if (N v = S.r[(size_t)r]; v->isC() && !v->sp && v->val != ip && inZone(v->val)) z += std::format(" r{}={:X}", r, v->val);
      for (auto& [loc, size] : learned)
        if (N v = loc < 64 ? nullptr : peek(S, loc, size); v && v->isC() && !v->sp && inZone(v->val) && v->val != ip) z += std::format(" L{:X}={:X}", loc - S0, v->val);
      for (int r = 0; r < 16; r++)
        if (N v = S.r[(size_t)r]; r != RSP && v->isC() && v->sp == 1 && v->val >= S.r[RSP]->val && v->val < S0)
          if (N q = piece(S, v->val, ps); q && q->isC() && !q->sp && inZone(q->val)) z += std::format(" t{}:{:X}={:X}", r, v->val - S0, q->val);
      say("   bağlam {:X}:{}", ip, z);
    }
#endif
    return c.place != nullptr;
  }

  static void tidy(std::vector<int>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
  }
  void solve() {
    while (!queue.empty()) {
      const int t = queue.begin()->second;
      queue.erase(queue.begin());
      Trace& b = tr[(size_t)t];
      b.queued = false;
      if (b.dead) continue;
      noting = &b.asked;
      State in = merged(t);
      noting = nullptr;
      if (b.ready && !b.force && same(in, b.in)) {
        tidy(b.asked);
        continue;
      }
      if (kSay && b.ready && b.runs > 5) tellDiff(t, in, b.in);
      b.in = std::move(in), b.ready = true, b.force = false;
      if (++b.runs > 400) throw Fail{"akış durulmadı"};
      if (kSay) {
        const std::string r = brief(b.in);
        say("== iz {} @{:X} koşu {} ctx {:X} öncül {} |{}", t, b.ip, b.runs, b.in.ctx, b.pred.size(), r);
      }
      noting = &b.asked;
      walk(t);
      noting = nullptr;
      tidy(b.asked);
      if (kSay) {
        static const char* const nm[] = {"goto", "dal", "seçim", "dön", "dur"};
        std::string to;
        for (auto& o : b.out) to += std::format(" {}@{:X}", o.to, tr[(size_t)o.to].ip);
        say("   -> {} {:X} {}{} | {}", nm[(int)b.term], b.tail, to, b.why, b.forks.empty() ? b.term == TK::Ret ? show(b.end.r[RAX]) : b.term == TK::Switch && b.on ? "değer " + show(b.on, -8) : "" : show(b.forks[0].q, getenv("NESTER_UZUN") ? -30 : 0));
      }
      if (queue.empty()) sweep();
    }
  }
  // Geliştirme: durumun denetimle ilgili yerleri
  std::string brief(const State& s) {
    std::string r;
    for (int i = 0; i < (x64 ? 16 : 8); i++)
      if (N v = s.r[(size_t)i]; v->isC() && (v->sp || inZone(v->val))) r += std::format(" {}={}", i, show(v));
    for (auto& [loc, size] : learned)
      if (N v = loc < 64 ? nullptr : peek(s, loc, size); v && v->isC() && !v->sp && inZone(v->val)) r += std::format(" [SP{:+X}]={}{}", (i64)(loc - S0), show(v), std::binary_search(s.spent.begin(), s.spent.end(), loc) ? "-" : "");
    if (getenv("NESTER_UZUN"))
      for (int i = 0; i < (x64 ? 16 : 8); i++) r += std::format("\n        {}: {}", i, show(s.r[(size_t)i], 2));
    for (auto& q : s.calls) r += std::format(" çağrı[{:X} SP{:+X}]", q.ret, (i64)(q.sp - S0));
    if (s.fp) r += std::format(" fp={}", s.fp);
    return r;
  }
  // Geliştirme: izin girişinde bir öncekine göre ne değişti
  void tellDiff(int t, const State& a, const State& b) {
    std::string r;
    int n = 0;
    for (int i = 0; i < kRegs; i++)
      if (a.r[(size_t)i] != b.r[(size_t)i] && n++ < 6) r += std::format("\n      r{}: {}  <-  {}", i, show(a.r[(size_t)i]), show(b.r[(size_t)i]));
    for (auto& [x, k] : a.mem)
      for (int i = 0; i < 64; i++)
        if (const Cell p = k->c[(size_t)i], q = cell(b, x + (u64)i); !(p == q) && n++ < 12) r += std::format("\n      SP{:+X}: {}+{} {}  <-  {}+{} {}", (i64)(x + (u64)i - S0), show(p.n), p.off, p.fl, show(q.n), q.off, q.fl);
    if (a.facts != b.facts) r += std::format("\n      koşullar {} <- {}", a.facts.size(), b.facts.size());
    if (a.esc != b.esc || a.above != b.above) r += std::format("\n      açık alan {:+X} <- {:+X}", a.esc == kNoStack ? 0 : a.esc - (i64)S0, b.esc == kNoStack ? 0 : b.esc - (i64)S0);
    if (a.spent != b.spent) r += "\n      eski imleçler";
    say("   iz {} girişi değişti ({} yer):{}", t, n, r);
  }
  // Girişten ulaşılamayan izler (bir önceki yürütmeden kalanlar) birleşmelere karışmasın
  void sweep() {
    std::vector<u8> seen(tr.size());
    std::vector<int> work{0};
    seen[0] = 1;
    while (!work.empty()) {
      const int t = work.back();
      work.pop_back();
      for (auto& o : tr[(size_t)t].out)
        if (!seen[(size_t)o.to]) seen[(size_t)o.to] = 1, work.push_back(o.to);
    }
    for (size_t i = 0; i < tr.size(); i++)
      if (!seen[i] && !tr[i].dead) kill((int)i);
  }
  void kill(int t) {
    Trace& b = tr[(size_t)t];
    if (b.dead || t == 0) return;
    b.dead = true, b.gen++;
    if (Mark& m = marks[b.key]; m.block == t) m.block = -1;
    auto out = std::move(b.out);
    b.out.clear();
    for (auto& o : out) unlink(t, o.to);
  }
  void unlink(int from, int to) {
    Trace& b = tr[(size_t)to];
    std::erase(b.pred, from);
    if (b.dead) return;
    if (b.pred.empty()) kill(to);
    else enqueue(to, false);
  }

  static bool same(const State& a, const State& b) {
    if (a.r != b.r || a.fp != b.fp || a.df != b.df || a.esc != b.esc || a.above != b.above || a.ctx != b.ctx || a.calls != b.calls || a.spent != b.spent || a.facts != b.facts || a.mem.size() != b.mem.size()) return false;
    for (size_t i = 0; i < a.mem.size(); i++)
      if (a.mem[i].first != b.mem[i].first || (a.mem[i].second != b.mem[i].second && a.mem[i].second->c != b.mem[i].second->c)) return false;
    return true;
  }

  bool moved = false;        // bir In yaprağının yığın bilgisi değişti
  std::vector<int> shifted;  // bilgisi değişen yapraklar
  N join(int t, u64 loc, int size, const std::vector<N>& v) {
    N self = nullptr;
    if (auto it = leafIds.find({(int)LK::In, t, loc, size}); it != leafIds.end()) self = g->leaf(it->second, size);
    N one = nullptr;
    bool diff = false;
    for (N x : v) {
      if (x == self) continue;
      if (!one) one = x;
      else diff |= one != x;
    }
    if (one && !diff) return one;
    if (std::all_of(v.begin(), v.end(), [&](N x) { return isLeaf(x, LK::Junk); })) return leaf(LK::Junk, size, t, loc | 1ull << 63);
    return lowest(leaf(LK::In, size, t, loc), v, self != nullptr);
  }
  // Birleşen değerin gösterebileceği en düşük yığın yeri
  N lowest(N n, const std::vector<N>& v, bool known) {
    const int size = n->size;
    i64 low = kNoStack, least = 0;
    for (N x : v) {
      if (x == n) continue;
      low = std::min(low, lowOf(x));
      if (x->isC() && !x->sp) least = std::min(least, signExt(x->val, size));
    }
    Leaf& l = leaves[(size_t)n->leaf];
    if (low < l.low) {
      if (l.low != kNoStack) moved = true, shifted.push_back(n->leaf);
      if (l.low != kNoStack && ++l.drops > 3) low = (i64)winLo;  // geriye doğru yürüyen işaretçi
      l.low = low;
    }
    if (least < l.least) {
      l.least = least;
      if (known) moved = true, shifted.push_back(n->leaf);
    }
    return n;
  }
  // Döngü başı birkaç kez yürütüldüyse bir kez birleşen yer birleşik kalır: döngü kenarı geçici olarak koptuğunda
  // değer sabite dönüp yolu değiştirmesin, yoksa akış iki biçim arasında gidip gelir
  static constexpr int kSettle = 6;
  void settle(int t, State& s) {
    const State& old = tr[(size_t)t].in;
    std::unordered_set<N> kept;
    auto ours = [&](N n, u64 loc) {
      const Leaf* l = n ? leafOf(n) : nullptr;
      return l && l->kind == LK::In && l->block == t && l->loc == loc;
    };
    for (int r = 0; r < kRegs; r++) {
      N p = old.r[(size_t)r], in = r == kFlagsReg && p->is(Op::Flags) && p->aux == kPopf ? p->k[0] : p;
      if (ours(in, (u64)r) && s.r[(size_t)r] != p) s.r[(size_t)r] = p, kept.insert(in);
    }
    for (auto& [a, k] : old.mem)
      for (int i = 0; i < 64; i++) {
        const Cell p = k->c[(size_t)i];
        if (!ours(p.n, a + (u64)i - p.off)) continue;
        const Cell q = cell(s, a + (u64)i);
        if ((q.fl & kReal) || (q.n == p.n && q.off == p.off)) continue;
        cellRef(s, a + (u64)i) = {p.n, p.off, (u8)(q.fl | (p.fl & kDirty))}, kept.insert(p.n);
      }
    for (N n : kept) lowest(n, incoming(Leaf(*leafOf(n))), true);
  }
  State merged(int t) {
    State s = joined(t);
    if (tr[(size_t)t].ready && tr[(size_t)t].runs > kSettle) settle(t, s);
    if (moved) {
      // Yalnız bu yaprakların sınırına bakmış izler eski bilgiyle yürüdü
      moved = false;
      std::sort(shifted.begin(), shifted.end());
      for (size_t i = 1; i < tr.size(); i++) {
        const auto& q = tr[i].asked;
        if ((int)i != t && tr[i].ready && std::any_of(q.begin(), q.end(), [&](int l) { return std::binary_search(shifted.begin(), shifted.end(), l); })) enqueue((int)i, true);
      }
      shifted.clear();
      tr[(size_t)t].force = true;
    }
    return s;
  }
  State joined(int t) {
    std::vector<const State*> in;
    for (int p : tr[(size_t)t].pred)
      for (auto& o : tr[(size_t)p].out)
        if (o.to == t) in.push_back(&o.st);
    if (in.empty()) throw Fail{"kopuk blok"};
    State s = *in[0];
    if (in.size() == 1) return s;
    std::vector<N> v(in.size());
    for (int r = 0; r < kRegs; r++) {
      bool eq = true;
      for (size_t i = 0; i < in.size(); i++) v[i] = in[i]->r[(size_t)r], eq &= v[i] == v[0];
      if (eq) continue;
      if (r == RSP) throw Fail{"yığın işaretçisi yollara göre değişiyor"};
      if (r == kFswReg) {
        s.r[(size_t)r] = leaf(LK::Junk, 1, t, (u64)r | 1ull << 63);
        continue;
      }
      if (r == kFlagsReg) {
        for (N& x : v) x = g->eflags(x, 4);
        s.r[(size_t)r] = mk(kPopf, {join(t, (u64)r, 4, v)});
        continue;
      }
      s.r[(size_t)r] = join(t, (u64)r, v[0]->size, v);
    }
    for (size_t i = 1; i < in.size(); i++) {
      s.esc = std::min(s.esc, in[i]->esc), s.above |= in[i]->above;
      std::erase_if(s.facts, [&](auto& q) { return std::find(in[i]->facts.begin(), in[i]->facts.end(), q) == in[i]->facts.end(); });
      std::erase_if(s.spent, [&](u64 q) { return !std::binary_search(in[i]->spent.begin(), in[i]->spent.end(), q); });
      if (in[i]->df != s.df) throw Fail{"yön bayrağı yollara göre değişiyor"};
    }
    // Bellek
    std::vector<u64> all;
    for (auto* q : in)
      for (auto& m : q->mem) all.push_back(m.first);
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    std::vector<std::pair<u64, ChunkP>> mem;
    for (u64 a : all) {
      ChunkP first;
      bool eq = true;
      for (size_t i = 0; i < in.size() && eq; i++) {
        auto it = std::lower_bound(in[i]->mem.begin(), in[i]->mem.end(), a, [](auto& p, u64 q) { return p.first < q; });
        ChunkP k = it != in[i]->mem.end() && it->first == a ? it->second : nullptr;
        if (!i) first = k;
        eq &= k && k == first;
      }
      if (eq) {
        mem.push_back({a, first});
        continue;
      }
      auto q = std::make_shared<Chunk>();
      std::vector<std::array<Cell, 64>> cs(in.size());
      for (size_t e = 0; e < in.size(); e++)
        for (int i = 0; i < 64; i++) cs[e][(size_t)i] = cell(*in[e], a + (u64)i);
      for (int i = 0; i < 64;) {
        u8 fl = 0;
        bool alike = true, real = false, none = false;
        for (auto& c : cs) {
          const Cell& x = c[(size_t)i];
          alike &= x.n == cs[0][(size_t)i].n && x.off == cs[0][(size_t)i].off;
          fl |= x.fl, real |= (x.fl & kReal) != 0, none |= !x.n;
        }
        if (real) {
          q->c[(size_t)i++] = {nullptr, 0, kReal};
          continue;
        }
        if (alike) {
          q->c[(size_t)i] = cs[0][(size_t)i], q->c[(size_t)i++].fl = fl;
          continue;
        }
        int z = 16;
        for (;; z /= 2) {
          if (i % z) continue;
          bool ok = true;
          for (size_t e = 0; e < in.size() && ok; e++) ok = (v[e] = piece(*in[e], a + (u64)i, z)) != nullptr;
          if (ok || z == 1) break;
        }
        N n = join(t, a + (u64)i, z, v);
        for (int j = 0; j < z; j++) q->c[(size_t)(i + j)] = {n, (u8)j, (u8)(fl | (none ? kDirty : 0))};
        i += z;
      }
      mem.push_back({a, std::move(q)});
    }
    s.mem = std::move(mem);
    return s;
  }

  // Koşulun doğru (yanlış) olduğu yolda değerler sadeleşir
  void assume(State& s, N q, bool v) {
    if (q->isC()) return;
    if (q->is(Op::LNot)) return assume(s, q->k[0], !v);
    if (q->is(v ? Op::LAnd : Op::LOr)) {
      N a = q->k[0], b = q->k[1];
      assume(s, a, v), assume(s, b, v);
      return;
    }
    s.facts.push_back({q, v});
    substitute(s, q, g->c(v, 1));
    if (q->is(Op::LAnd) || q->is(Op::LOr))  // !(a && b) başka yerde !a || !b diye duruyor olabilir
      if (N r = g->lnot(q); !r->is(Op::LNot)) substitute(s, r, g->c(!v, 1));
  }
  void substitute(State& s, N from, N to) {
    std::unordered_map<N, N> memo;
    for (N& n : s.r) n = g->subst(n, from, to, memo);
    for (auto& [a, k] : s.mem) {
      ChunkP w;
      for (size_t i = 0; i < 64; i++) {
        const Cell& c = k->c[i];
        if (!c.n || c.n->id < from->id) continue;
        N n = g->subst(c.n, from, to, memo);
        if (n == c.n) continue;
        if (!w) w = std::make_shared<Chunk>(*k);
        w->c[i].n = n;
      }
      if (w) k = std::move(w);
    }
  }

  // Yeni ize giden kenar. S yerine st kullanılır; yer daha önce başka bir izin içindeyse o iz bölünür
  void edge(State st, u64 ip) {
    std::swap(S, st);
    const Code& c = fetch(ip);
    enter(c, ip, true);
    const u64 key = keyOf(ip);
    Mark& m = marks[key];
    if (m.block < 0) {
      const bool inside = m.owner >= 0 && tr[(size_t)m.owner].gen == m.gen && !tr[(size_t)m.owner].dead;
      m.block = newTrace(key, ip);
      if (kSay) say("   yeni iz {} @{:X} ctx {:X} |{}", m.block, ip, S.ctx, brief(S));
      if (inside) enqueue(m.owner, true);
    }
    outs.push_back({m.block, std::move(S)});
    S = std::move(st);
  }
  void finish(int t, u64 n) {
    Trace& b = tr[(size_t)t];
    if (kSay && n > 20000) say("   uzun yürüyüş: iz {} @{:X}, {} komut", t, b.ip, n);
    std::vector<int> old;
    for (auto& o : b.out) old.push_back(o.to);
    b.eff = std::move(eff), b.out = std::move(outs), b.tail = at;
    b.term = next.term, b.forks = std::move(next.forks), b.on = next.on, b.cases = std::move(next.cases), b.end = std::move(next.end), b.why = std::move(next.why), b.tailCall = next.tailCall;
    for (auto& o : b.out) {
      Trace& to = tr[(size_t)o.to];
      if (std::find(to.pred.begin(), to.pred.end(), t) == to.pred.end()) to.pred.push_back(t);
      if (const u64 d = b.dist + n; d < to.dist) {
        if (to.queued) queue.erase({to.dist, o.to}), queue.insert({d, o.to});
        to.dist = d;
      }
      enqueue(o.to, false);
    }
    for (int o : old)
      if (std::none_of(b.out.begin(), b.out.end(), [&](auto& q) { return q.to == o; })) unlink(t, o);
  }

  void walk(int t) {
    Trace& b = tr[(size_t)t];
    cur = t, seq = 0, b.gen++;
    S = b.in;
    eff.clear(), outs.clear(), next = {};
    ESLE(begin());
    u64 ip = b.ip, n = 0;
    bool strong = false;  // dolaylı atlamayla gelindi: işleyici başı olabilir
    bool fell = false;    // bir önceki komuttan düşülerek gelindi
    std::unordered_map<u64, int> spin;
    for (;; n++) {
#ifdef NESTER_IZLE
      if (kSay) {
        thread_local std::unordered_map<u64, std::vector<std::tuple<u64, u64, u64, size_t>>> seenAt;
        if (n == 0) seenAt.clear();
        auto& v = seenAt[ip];
        if (v.size() < 4096) v.push_back({keyOf(ip), S.r[RSP]->val, S.ctx, S.calls.size()});
        if (n && n % 100000 == 0) {
          u64 best = 0;
          size_t most = 0;
          for (auto& [a, w] : seenAt)
            if (w.size() > most) most = w.size(), best = a;
          std::set<u64> ks, sps, cs;
          std::set<size_t> cl;
          for (auto& [k, sp, cx, nc] : seenAt[best]) ks.insert(k), sps.insert(sp), cs.insert(cx), cl.insert(nc);
          say("   örnek: iz {} {} komut; en sık {:X} {} kez: anahtar {}, rsp {}, ctx {}, çağrı sayısı {}..{}", t, n, best, most, ks.size(), sps.size(), cs.size(), *cl.begin(), *cl.rbegin());
        }
      }
#endif
      if (++total > kMostSteps || (!(total & 0xFFFF) && late())) {
        if (kSay) say("adım sınırı: iz {} @{:X}, bu yürüyüşte {} komut, ip {:X}, iz sayısı {}", t, b.ip, n, ip, tr.size());
        throw Fail{kTooLong};
      }
      if (n) {
        const Code& c = fetch(ip);
        const bool placed = enter(c, ip, strong);
        if (fell && S.ctx && !placed) goto step;  // yorumlayıcının içinde yollar yalnız atlama hedeflerinde birleşir
        const u64 key = keyOf(ip);
        Mark& m = marks[key];
        if (m.block < 0 && (strong || !S.ctx || placed) && m.owner >= 0 && tr[(size_t)m.owner].gen == m.gen && !tr[(size_t)m.owner].dead) {
          m.block = newTrace(key, ip);
          enqueue(m.owner, true);
          if (m.owner == t) return;  // bu iz orada bitecek biçimde yeniden yürütülecek
        }
        if (m.block >= 0) {
          next.term = TK::Goto;
          outs.push_back({m.block, std::move(S)});
          return finish(t, n);
        }
        m.owner = t, m.gen = b.gen;
      }
    step:
      Code& c = fetch(ip);
      at = ip, strong = false, dead = false;
      if (!c.ok) {
        next.term = TK::Stop, next.why = std::format("{:X} adresinde geçerli komut yok", ip);
        return finish(t, n);
      }
      if (!S.r[RSP]->isC() || S.r[RSP]->sp != 1) {
        if (kSay) say("yığın işaretçisi kayboldu: iz {} @{:X}, {:X}'e {:X} {} komutundan gelindi, rsp = {}", t, b.ip, ip, lastIp, lastIp ? x86::format(fetch(lastIp).in) : "", show(S.r[RSP], -10));
        if (kSay) {
          std::unordered_set<N> seen;
          const std::function<void(N, int)> tell = [&](N n, int d) {
            if (d > 8 || !seen.insert(n).second) return;
            if (isLeaf(n, LK::In)) {
              int k = 0;
              for (N v : incoming(*leafOf(n)))
                if (k++ < 200) say("    {} <- {}", show(n), show(v, 2));
            }
            for (int i = 0; i < n->n; i++) tell(n->k[i], d + 1);
          };
          tell(S.r[RSP], 0);
          const State& in = tr[(size_t)cur].in;
          for (int r = 0; r < 16; r++) {
            N v = in.r[(size_t)r];
            std::string w;
            if (isLeaf(v, LK::In)) {
              std::set<std::string> d;
              for (N x : incoming(*leafOf(v))) d.insert(show(x, 4));
              w = std::format(" ({} farklı:", d.size());
              int k = 0;
              for (auto& q : d)
                if (k++ < 6) w += " " + q.substr(0, 40);
              w += ")";
            }
            say("    giriş r{} = {}{}", r, show(v, 4).substr(0, 60), w);
          }
        }
        // Yollar birleşince sanal yığının imleci bilinmez olur: imlecin geldiği yer denetim yeri olarak öğrenilir
        if (promote(S.r[RSP])) throw Again{};
        throw Fail{std::format("{:X}: yığın işaretçisi izlenemedi", ip)};
      }
      lastIp = ip;
      adsz = c.in.adsz;
      const u64 from = ip;
      if (kSay > 1 && c.in.flow != Flow::Next) say("  {:X} {}   [sp] = {}", ip, x86::format(c.in), show(peek(S, S.r[RSP]->val, ps)));
      if (c.in.flow != Flow::Next && c.in.flow != Flow::Trap && c.in.flow != Flow::Halt) {
        const size_t before = eff.size();
        if (!branch(c, ip, strong)) return finish(t, n + 1);
        if (eff.size() != before && eff.back().k == Eff::Call) ESLE(sync());
        else ESLE(step(c.in, ip));
        if (S.ctx && !strong && ip <= from && ++spin[ip] > 64) strong = true;
        fell = false;
        continue;
      }
      if (kSay > 1) say("  {:X} {}", ip, x86::format(c.in));
      [[maybe_unused]] const size_t effBefore = eff.size();
      if (!special(c)) generic(c);
      if (kSay > 2) {
        std::string r;
        for (int i = 0; i < 16; i++) r += std::format(" {}={}", i, show(S.r[(size_t)i], 3));
        say("      {} F={}", r, show(flagsReg(), 3));
      }
      if (dead || c.in.flow == Flow::Halt) {
        next.term = TK::Stop;
        return finish(t, n + 1);
      }
      ip = c.in.next(), fell = true;
#ifdef NESTER_IZLE
      // Ortamdan okunan değer (gs/fs, cpuid, rdtsc) sembolik tarafta rastgele değerli yaprak: emülatör ona uydurulur
      if (sh && std::any_of(eff.begin() + (std::ptrdiff_t)std::min(effBefore, eff.size()), eff.end(), [](const Eff& e) { return e.k == Eff::Intrin; })) sh->sync();
      else ESLE(step(c.in, ip));
#endif
    }
  }

  // Dönüş: iz ip adresinden sürüyor mu
  bool branch(Code& c, u64& ip, bool& strong) {
    const Insn& in = c.in;
    if (in.flow == Flow::CondJump) {
      N q;
      if (in.mn == I_jcc) {
        q = g->cond(in.cc, flagsReg());
      } else {
        const int cs = in.adsz;
        if (in.mn != I_jcxz) setReg(RCX, g->add(reg(RCX, cs), -1));
        q = g->eq(reg(RCX, cs), g->c(0, cs));
        if (in.mn != I_jcxz) q = g->lnot(q);
        if (in.mn == I_loope || in.mn == I_loopne) q = g->land(q, g->cond(in.mn == I_loope ? 4 : 5, flagsReg()));
      }
      const u64 yes = in.target(), no = in.next();
      if (yes == no) return ip = no, true;
      if (q->isC()) return ip = q->val ? yes : no, true;
      if (c.vm && promote(q)) throw Again{};  // yorumlayıcının kendi denetimi: birleşme yüzünden bilinmiyor
      next.term = TK::Fork;
      next.forks.push_back({q, ~0, ~1});
      for (bool v : {true, false}) {
        State s = S;
        assume(s, q, v);
        edge(std::move(s), v ? yes : no);
      }
      return false;
    }
    if (in.flow == Flow::Jump) {
      if (const u64 a = in.target()) return go(address(a), ip, strong, true);
      return go(rd(in.op[0], ps), ip, strong, false);
    }
    if (in.flow == Flow::Ret) {
      N to = pop(ps);
      if (in.nops) moveSp(in.op[0].imm);
      return go(to, ip, strong, false);
    }
    // çağrı
    N to = in.target() ? address(in.target()) : rd(in.op[0], ps);
    if (to->isC() && !to->sp && enters(to->val)) {
      push(address(in.next()));
      if (!inZone(to->val)) S.calls.push_back({in.next(), S.r[RSP]->val, S.ctx});
      ip = to->val;
      return true;
    }
    call(to, &in, false);
    if (dead) return next.term = TK::Stop, false;
    ip = in.next();
    return true;
  }
  // Çağrının içine girilecek mi: koruyucunun kendi kodu ya da ev yapımı yorumlayıcı
  bool enters(u64 a) const { return P.isInterpreter(a) || (!native(a) && (inZone(a) || P.inZone(at) || f.F.virt)); }
  // Gerçek bir fonksiyonun başı mı? Korunan fonksiyonun eski yerinde kalan kod parçaları fonksiyon değildir
  bool native(u64 a) const {
    if (!I.apis.empty() && !I.contains(a, 1) && I.apiAt(a)) return true;
    const int i = P.functionIndex(a);
    return i >= 0 && (P.funcs[(size_t)i].virt || (!P.funcs[(size_t)i].guessed && !inZone(a)));
  }

  // Sanal makinenin kapısı: korunan fonksiyona girilirken bütün yazmaçlar yığına dizilir, ilk işleyiciye öyle gelinir.
  // Sanal kod kendini aynı düzeni kurup doğrudan buraya atlayarak çağırır (özyineleme)
  struct Door {
    int vsp = -1;                            // sanal yığının tepesini tutan yazmaç
    u64 ip = 0, depth = 0;                   // işleyici; dönüş adresinin sanal yığının tepesine uzaklığı
    std::vector<std::pair<int, u64>> zone;   // imleç: yazmaç, değer
    std::vector<std::pair<u64, int>> slots;  // yığındaki yer -> yazmaç
  } door;
  void seeDoor(u64 a) {
    if (door.vsp >= 0 || cur != 1) return;
    for (int r = 0; r < (x64 ? 16 : 8); r++) {
      N v = S.r[(size_t)r];
      if (r == RSP || !v->isC() || v->sp != 1 || v->val >= S0 || S0 - v->val > 0x200) continue;
      std::vector<std::pair<u64, int>> slots;
      for (u64 o = 0; v->val + o < S0; o += (u64)ps)
        if (N q = peek(S, v->val + o, ps); isLeaf(q, LK::Entry) && leafOf(q)->loc < 16) slots.push_back({o, (int)leafOf(q)->loc});
      if (slots.size() < (x64 ? 13u : 6u)) continue;
      door.vsp = r, door.ip = a, door.depth = S0 - v->val, door.slots = std::move(slots);
      for (int k = 0; k < (x64 ? 16 : 8); k++)
        if (N z = S.r[(size_t)k]; z->isC() && !z->sp && z->val != a && inZone(z->val)) door.zone.push_back({k, z->val});
      if (kSay) {
        std::string z;
        for (auto& [k, x] : door.zone) z += std::format(" r{}={:X}", k, x);
        for (u64 o = 0; v->val + o < S0 + 2 * (u64)ps; o += (u64)ps) z += std::format(" [{:X}]={}", o, show(peek(S, v->val + o, ps), 2));
        say("kapı {:X}: sanal yığın r{}, derinlik {:X}, {} yazmaç;{}", a, r, door.depth, door.slots.size(), z);
      }
      return;
    }
  }
  // Kapıya yeniden gelindiyse kendini çağırıyordur: yazmaçlar yığındaki yerlerinden alınır
  bool selfCall(u64 a, u64& ret) {
    if (door.vsp < 0 || a != door.ip) return false;
    N sp = S.r[(size_t)door.vsp];
    if (!sp->isC() || sp->sp != 1 || sp->val + door.depth >= S0) return false;
    if (kSay) {
      std::string z;
      for (auto& [r, v] : door.zone) z += std::format(" r{}={:X}/{}", r, v, show(S.r[(size_t)r], 2));
      for (u64 o = 0; o < door.depth + 4 * (u64)ps; o += (u64)ps) z += std::format(" [{:X}]={}", o, show(read(sp->val + o, ps), 2));
      say("kapıya dönüş @{:X}:{}", a, z);
    }
    // Aynı sanal makineyi paylaşan başka fonksiyonlar da bu kapıdan girer; işleyici tablosu gibi ortak sabitler eşleşir,
    // bayt kodu imleci eşleşmez. Kendini çağırmada imleç yazmaçlarının hepsi ilk girişteki değerindedir
    if (door.zone.empty() || !std::all_of(door.zone.begin(), door.zone.end(), [&](auto& z) { return S.r[(size_t)z.first]->isC(z.second); })) return false;
    const u64 top = sp->val + door.depth;
    N back = peek(S, top, ps);
    if (!isCodePtr(back)) return false;
    std::vector<std::pair<int, N>> v;
    for (auto& [o, r] : door.slots) v.push_back({r, read(sp->val + o, ps)});
    for (auto& [r, n] : v) S.r[(size_t)r] = n;
    S.r[RSP] = address(top), S.ctx = 0, S.calls.clear(), ret = back->val;
    return true;
  }
  bool isCodePtr(N n) const { return n->isC() && !n->sp && I.isCode(n->val); }
  // Tek bir bilinmeyen bite bağlı değer ((b - 1) & K gibi) o bit üzerinden iki sabit arasında seçime çevrilir
  N bitSelect(N e) {
    if (e->isC() || e->arms) return e;
    std::unordered_set<N> seen;
    N b = nullptr;
    int bit = -1;
    u64 one = 0;
    const std::function<void(N, int)> find = [&](N n, int d) {
      if (b || d > 24 || n->isC() || n->stk || !seen.insert(n).second) return;
      if (n->size <= 8) {
        const Graph::Known k = g->known(n);
        const u64 un = maskOf(n->size) & ~(k.zero | k.one);
        if (std::popcount(un) == 1) {
          b = n, bit = std::countr_zero(un), one = k.one;
          return;
        }
      }
      for (int i = 0; i < n->n; i++) find(n->k[i], d + 1);
    };
    find(e, 0);
    if (!b || b == e) return e;
    std::unordered_map<N, N> m0, m1;
    N no = g->subst(e, b, g->c(one, b->size), m0), yes = g->subst(e, b, g->c(one | 1ull << bit, b->size), m1);
    if (!no->isC() && !no->arms) return e;
    if (!yes->isC() && !yes->arms) return e;
    return g->sel(g->bitOf(b, bit), yes, no);
  }
  // Koruyucunun kendi çözdüğü API adresi: içe aktarma tablosunda aynı adlı hücre
  N apiLeaf(u64 v) {
    if (I.apis.empty() || I.contains(v, 1)) return nullptr;
    const Image::Api* a = I.apiAt(v);
    if (!a) return nullptr;
    int k = -1;
    for (size_t i = 0; i < I.imports.size(); i++) {
      const Import& m = I.imports[i];
      if (m.name != a->name) continue;
      std::string d = m.dll;
      for (char& c : d) c = (char)tolower((unsigned char)c);
      if (k < 0 || d == a->dll) k = (int)i;
    }
    if (kSay) say("   API {:X} = {}!{} -> içe aktarma {}", v, a->dll, a->name, k);
    return k < 0 ? nullptr : leaf(LK::Import, ps, -1, (u64)k);  // tabloda yoksa adresiyle çağrılır, adı yazarken bulunur
  }
  bool go(N to, u64& ip, bool& strong, bool direct) {
    if (to->isC() && !to->sp)
      if (N api = apiLeaf(to->val)) to = api;
#ifdef NESTER_IZLE
    if (kSay && getenv("NESTER_DONUS") && !to->isC()) {
      std::unordered_set<N> seen;
      bool ra = false;
      const std::function<void(N)> look = [&](N n) {
        if (ra || !seen.insert(n).second) return;
        ra |= isLeaf(n, LK::RetAddr);
        for (int i = 0; i < n->n; i++) look(n->k[i]);
      };
      look(to);
      if (ra) say("   dönüş hedefi {:X}: {}", at, show(to, -30));
    }
#endif
    if (isLeaf(to, LK::RetAddr)) {
      next.term = TK::Ret, next.end = S;
      return false;
    }
    // Koruyucu çağıranın dönüş adresindeki baytlara bakar (orada durma noktası var mı) ve sonuca göre dönüş adresine ya
    // sabit bir sapma ekler: temiz çalışmada sapma 0'dır, öbür kol bilerek bozuk bir adrese gider
    if (to->is(Op::Add) && to->n == 2)
      for (int i = 0; i < 2; i++)
        if (N d = isLeaf(to->k[i], LK::RetAddr) ? bitSelect(to->k[1 - i]) : nullptr; d && d->arms > 1 && cleanArm(S, d)) {
          next.term = TK::Ret, next.end = S;
          return false;
        }
    const u64 sp = S.r[RSP]->val;
    if (to->isC() && !to->sp) {
      const u64 a = to->val;
      if (!S.calls.empty() && S.calls.back().ret == a && S.calls.back().sp + (u64)ps == sp) {
        S.ctx = S.calls.back().ctx, S.calls.pop_back(), ip = a;
        return true;
      }
      if (native(a) && !(direct && a == f.F.va)) {
        N top = peek(S, sp, ps);
        if (isLeaf(top, LK::RetAddr) && sp == S0) return tail(to), false;
        if ((!direct || inZone(at)) && isCodePtr(top)) return over(to, top->val, ip);
      }
      ip = a, strong = !direct;
      if (strong && P.isVmCode(a)) {
        seeDoor(a);
        if (u64 ret; selfCall(a, ret)) return strong = false, over(address(f.F.va), ret, ip);
        if (N v = divided()) return fork(v, a), false;
      }
      return true;
    }
    if (!to->isC() && !to->arms) to = bitSelect(to);
    if (to->arms > 1) return fork(to), false;
    if (!isLeaf(to, LK::Import)) {
      if (enumerate(to)) return false;
      if (promote(to)) throw Again{};
    }
    N top = peek(S, sp, ps);
    if (isLeaf(top, LK::RetAddr) && sp == S0) return tail(to), false;
    if (isCodePtr(top)) return over(to, top->val, ip);
    if (kSay) {
      say("hedef: {}\n  yığının tepesi: {}", show(to, getenv("NESTER_UZUN") ? -30 : 0), show(top));
      std::unordered_set<N> seen;
      const std::function<void(N, int)> tell = [&](N n, int d) {
        if (d > 12 || !seen.insert(n).second) return;
        if (isLeaf(n, LK::In))
          for (N v : incoming(*leafOf(n))) say("    {} <- {}", show(n), show(v)), tell(v, d + 1);
        for (int i = 0; i < n->n; i++) tell(n->k[i], d + 1);
      };
      tell(to, 0);
    }
    next.term = TK::Stop, next.why = std::format("{:X}: atlamanın hedefi bulunamadı", at);
    return false;
  }
  // Dönüş adresini yığına koyup fonksiyona atlama: çağrıdır
  bool over(N to, u64 ret, u64& ip) {
    if (kSay) {
      std::string r;
      for (int i = 0; i < (x64 ? 16 : 8); i++) r += std::format(" {}={}", i, show(S.r[(size_t)i], 3));
      say("çağrı {:X} -> {} dönüş {:X}\n     {}", at, show(to), ret, r);
    }
    moveSp(ps);
    call(to, nullptr, false);
    if (dead) return next.term = TK::Stop, false;
    ip = ret;
    return true;
  }
  void tail(N to) {
    call(to, nullptr, true);
    next.term = dead ? TK::Stop : TK::Ret, next.tailCall = true, next.end = S;
  }
  // RSP: çağrı komutundan önceki değer (tail: dönüş adresini gösterir)
  void call(N to, const Insn* real, bool isTail) {
    Insn in;
    if (real) in = *real;
    else in.va = at, in.mn = isTail ? I_jmp : I_call, in.flow = isTail ? Flow::Jump : Flow::Call, in.nops = 1;
    Operand& o = in.op[0];
    const Leaf* l = leafOf(to);
    N keep = nullptr;
    if (to->isC() && !to->sp) {
      o = {}, o.type = OT::Rel, o.imm = (i64)to->val, o.size = (u16)ps;
    } else if (l && l->kind == LK::Import) {
      o = {}, o.type = OT::Mem, o.size = (u16)ps, o.imm = (i64)I.imports[(size_t)l->loc].iat;
    } else if (u64 cellAt = guardCell(to)) {
      o = {}, o.type = OT::Mem, o.size = (u16)ps, o.imm = (i64)cellAt;
    } else if (!real || !o.isMem()) {
      const int r = x64 ? R11 : RAX;
      keep = S.r[(size_t)r], S.r[(size_t)r] = to;
      o = {}, o.type = OT::Reg, o.size = (u16)ps, o.reg = {RC::Gpr, (u8)r};
    }
    std::vector<std::optional<i64>> pushed;
    if (!x64) {
      std::vector<std::optional<i64>> up;
      for (u64 a = S.r[RSP]->val + (isTail ? 4 : 0); a < S0 && up.size() < 32; a += 4) {
        const Cell q = cell(S, a);
        if (!q.n) break;
        N v = compose(S, a, 4);
        up.push_back(v->isC() ? std::optional<i64>((i64)(i32)v->val) : std::nullopt);
      }
      pushed.assign(up.rbegin(), up.rend());
    }
    std::vector<Stmt*> st;
    int fp = S.fp;
    bool d = false;
    L.call(in, isTail, std::move(pushed), fp, st, d);
    exec(st);
    (void)keep;
    S.fp = fp, dead = d;
  }
  u64 guardCell(N to) const {
    const Leaf* l = leafOf(to);
    if (!l || l->kind != LK::Tmp || l->block != cur) return 0;
    for (auto& e : eff)
      if (e.leaf == to->leaf && e.k == Eff::Load && e.addr->isC() && !e.addr->sp && (e.addr->val == I.guardCheckPtr || e.addr->val == I.guardDispatchPtr)) return e.addr->val;
    return 0;
  }

  // İmleç koşula göre iki yerden birini gösteriyor (sanal koşullu atlama): yollar burada ayrılmalı
  N divided() const {
    for (int r = 0; r < (x64 ? 16 : 8); r++) {
      N v = S.r[(size_t)r];
      if (!v->is(Op::Select) || v->arms < 2 || v->arms > 8) continue;
      bool all = true;
      const std::function<void(N)> look = [&](N n) {
        if (n->is(Op::Select)) return look(n->k[1]), look(n->k[2]);
        all &= n->isC() && !n->sp && inZone(n->val);
      };
      look(v);
      if (all) return v;
    }
    return nullptr;
  }
  // Hedef, koşula göre sabitlerden biri. fixed: hedef belli, yalnız durum to'ya göre ikiye ayrılıyor
  // Uçları sabit seçim ağacında 0'a giden yol varsa onun koşulları s'ye eklenir
  bool cleanArm(State& s, N n) {
    if (!n->is(Op::Select)) return n->isC() && !n->sp && !n->val;
    for (bool v : {true, false}) {
      State t = s;
      assume(t, n->k[0], v);
      if (cleanArm(t, n->k[v ? 1 : 2])) return s = std::move(t), true;
    }
    return false;
  }
  void fork(N to, u64 fixed = 0) {
    next.term = TK::Fork;
    const std::function<int(N, State)> split = [&](N n, State s) -> int {
      if (!n->is(Op::Select)) {
        if (!n->isC() || n->sp) throw Fail{std::format("{:X}: atlamanın hedeflerinden biri bilinmiyor", at)};
        edge(std::move(s), fixed ? fixed : n->val);
        return ~((int)outs.size() - 1);
      }
      const size_t k = next.forks.size();
      next.forks.push_back({n->k[0], 0, 0});
      State a = s;
      assume(a, n->k[0], true), assume(s, n->k[0], false);
      const int y = split(n->k[1], std::move(a)), z = split(n->k[2], std::move(s));
      next.forks[k].yes = y, next.forks[k].no = z;
      return (int)k;
    };
    if (split(to, S) < 0) next.term = TK::Goto, next.forks.clear();
  }

  // Değerin üst sınırı biliniyorsa (switch) bütün hedefler tek tek hesaplanır
  bool enumerate(N to) {
    std::vector<N> cand;
    std::unordered_set<N> seen;
    bool vm = false;  // hedef, koruyucunun verisinden okunuyor
    const std::function<void(N)> look = [&](N n) {
      if (n->isC() || !seen.insert(n).second || cand.size() > 400) return;
      if (n->is(Op::Load)) vm |= pinned(n->k[0]);
      else if (N a = loadedFrom(n)) {  // sanal makine işlem kodunu bayt kodundan okudu
        const bool p = pinned(a);
        if (kSay) {
          say("   numaralama: {} şuradan okundu {} -> {}", show(n), show(a, -6), p);
          static int once = 0;
          if (!p && once++ < 3) {
            std::unordered_set<N> seen;
            const std::function<void(N, int)> tell = [&](N q, int d) {
              if (d > 14 || q->isC() || !seen.insert(q).second) return;
              if (const Leaf* l = leafOf(q); l && l->kind == LK::In) {
                int k = 0;
                for (N v : incoming(*l)) {
                  if (k++ < 4) say("     {}{} [iz {} @{:X} vm {}] <- {}", std::string((size_t)d, ' '), show(q), l->block, tr[(size_t)l->block].ip, P.isVmCode(tr[(size_t)l->block].ip), show(v, 2));
                  tell(v, d + 1);
                }
              }
              if (N b2 = loadedFrom(q)) say("     {}{} okuma <- {}", std::string((size_t)d, ' '), show(q), show(b2, 2)), tell(b2, d + 1);
              for (int i = 0; i < q->n; i++) tell(q->k[i], d + 1);
            };
            tell(a, 0);
          }
        }
        vm |= p;
      }
      if (n->size <= 8 && !n->is(Op::Flags) && mostOf(n) < 1024) cand.push_back(n);
      for (int i = 0; i < n->n; i++) look(n->k[i]);
    };
    look(to);
    if (vm) return false;
    // Aralığı en dar olan önce: sanal makine switch tablosundan yeni bayt kodu adresini okuyunca hedef, tablodan çözülen
    // işlem kodu baytına da (256 değer) bağlıdır; asıl seçici ise sınırı denetlenmiş indekstir (a1 < 7)
    std::stable_sort(cand.begin(), cand.end(), [&](N a, N b) { return mostOf(a) < mostOf(b); });
    for (N x : cand) {
      const u64 n = mostOf(x) + 1;
      std::vector<u64> t;
      for (u64 i = 0; i < n; i++) {
        std::unordered_map<N, N> memo;
        N v = g->subst(to, x, g->c(i, x->size), memo);
        if (!v->isC() || v->sp || !I.isCode(v->val)) break;
        t.push_back(v->val);
      }
      if (t.size() != n) continue;
      // x'e bağlı bütün yerler
      next.term = TK::Switch, next.on = x;
      std::map<std::vector<u64>, int> group;
      std::vector<std::pair<u64, N>> dep;
      std::unordered_set<N> has, no;
      const std::function<bool(N)> uses = [&](N q) -> bool {
        if (q == x) return true;
        if (!q->n || q->id < x->id || no.count(q)) return false;
        if (has.count(q)) return true;
        bool r = false;
        for (int i = 0; i < q->n && !r; i++) r = uses(q->k[i]);
        (r ? has : no).insert(q);
        return r;
      };
      for (int r = 0; r < kRegs; r++)
        if (r != kFlagsReg && uses(S.r[(size_t)r])) dep.push_back({(u64)r, S.r[(size_t)r]});
      for (auto& [a, k] : S.mem)
        for (int i = 0; i < 64; i += 4)
          if (const Cell& q = k->c[(size_t)i]; q.n && uses(q.n)) dep.push_back({a + (u64)i, q.n});
      for (u64 i = 0; i < n; i++) {
        std::unordered_map<N, N> memo;
        N val = g->c(i, x->size);
        std::vector<u64> key{t[i]};
        for (auto& [loc, d] : dep)
          if (N v = g->subst(d, x, val, memo); v->isC()) key.push_back(loc), key.push_back(v->val);
        auto [it, fresh] = group.try_emplace(key, (int)outs.size());
        if (kSay) {
          std::string z;
          for (auto& [loc, d] : dep) {
            std::unordered_map<N, N> m2;
            z += std::format(" {}={}", loc < 64 ? std::format("r{}", loc) : std::format("SP{:+X}", (i64)(loc - S0)), show(g->subst(d, x, val, m2), 2));
          }
          say("   dal {} -> {:X}:{}", i, t[i], z);
        }
        if (fresh) {
          State s = S;
          substitute(s, x, val);
          // Yalnız sabite inen yerler değişir, kalanı x cinsinden durur
          State keep = S;
          for (int r = 0; r < kRegs; r++)
            if (s.r[(size_t)r] != S.r[(size_t)r] && s.r[(size_t)r]->isC() && S.r[(size_t)r]->stk == s.r[(size_t)r]->stk) keep.r[(size_t)r] = s.r[(size_t)r];
          for (auto& [a, k] : s.mem)
            for (int j = 0; j < 64; j++)
              if (const Cell& q = k->c[(size_t)j]; q.n && q.n->isC() && cell(S, a + (u64)j).n != q.n) cellRef(keep, a + (u64)j) = q;
          edge(std::move(keep), t[i]);
        }
        next.cases.push_back({(i64)i, it->second});
      }
      return true;
    }
    return false;
  }
  // Değer, birleşmede kaybolmuş bir sabite mi dayanıyor
  bool pinned(N n) {
    std::unordered_set<N> seen;
    std::set<int> leavesSeen;
    bool hit = false;
    const std::function<void(N)> look = [&](N q) {
      if (hit || q->isC() || !seen.insert(q).second) return;
      if (const Leaf* l = leafOf(q); l && l->kind == LK::In && leavesSeen.insert(q->leaf).second)
        for (N v : incoming(*l)) v->isC() ? (void)(hit |= P.isVmCode(tr[(size_t)l->block].ip)) : look(v);
      if (N a = loadedFrom(q)) look(a);  // değer bellekten okundu: okunan yerin adresi (şifreli imleç gibi)
      for (int i = q->is(Op::Select) ? 1 : 0; i < q->n; i++) look(q->k[i]);
    };
    look(n);
    return hit;
  }
  std::vector<N> incoming(const Leaf& l) {
    std::vector<N> v;
    const int b = l.block;
    const u64 loc = l.loc;
    const int size = l.size;
    for (int p : tr[(size_t)b].pred)
      for (auto& o : tr[(size_t)p].out)
        if (o.to == b) v.push_back(peek(o.st, loc, size));
    return v;
  }
  bool promote(N to) {
    std::unordered_set<N> seen;
    std::vector<std::tuple<u64, u64, int>> found;
    std::set<int> done;
    bool zone = false;
    std::vector<bool> ptr;
    const std::function<void(N, bool)> look = [&](N n, bool deep) {
      if (n->isC() || !seen.insert(n).second) return;
      if (n->is(Op::Var)) {
        const Leaf l = leaves[(size_t)n->leaf];
        if (l.kind == LK::Tmp) {  // bellekten okunan değer: okunan yerin adresine bakılır
          if (N a = loadedFrom(n)) look(a, true);
          return;
        }
        if (l.kind != LK::In || !done.insert(n->leaf).second) return;
        bool hit = false, zp = false;
        for (N v : incoming(l)) {
          if (!v->isC()) look(v, deep);
          else if (deep || inZone(v->val) || P.functionIndex(v->val) < 0) hit = true, zp |= !v->sp && inZone(v->val);
        }
        if (hit) found.push_back({tr[(size_t)l.block].ip, l.loc, l.size}), ptr.push_back(zp);
        zone |= zp;
        return;
      }
      for (int i = n->is(Op::Select) ? 1 : 0; i < n->n; i++) look(n->k[i], deep || n->is(Op::Load) || !n->is(Op::Var));
    };
    look(to, false);
    bool added = false;
    for (size_t i = 0; i < found.size(); i++) {
      auto [ip, loc, size] = found[i];
      auto& v = places[ip];
      if (std::find(v.begin(), v.end(), std::pair{loc, size}) != v.end()) {
        if (loc >= 64 && learned.count({loc, size}) && keepers.insert(loc).second) added = true;
        continue;
      }
      v.push_back({loc, size}), added = true;
      code[ip].place = &v;
      if (kSay) say("denetim yeri {:X}: {} ({} bayt){}  <- {:X} hedef {}", ip, loc < 64 ? std::format("r{}", loc) : std::format("SP{:+X}", (i64)(loc - S0)), size, ptr[i] ? " imleç" : "", at, show(to));
      if (ptr[i]) learned.insert({loc, size});
    }
    return added;
  }

  // ---------------------------------------------------------------- ara dile yazma
  std::vector<u8> need;
  std::vector<u8> used;  // bir ifade ya da etki kullanıyor (yalnız döngü birleşmesine akan değer kullanılmış sayılmaz)
  std::vector<u32> refs;
  std::vector<int> place, tempOf;
  std::vector<N> order;                       // gereken düğümler
  std::map<int, std::pair<int, int>> effOf;   // Tmp yaprağı -> iz, sıra
  std::map<int, int> inVar;                   // gereken In yaprağı -> değişken
  std::vector<std::vector<int>> inOf;         // iz -> gereken In yaprakları
  std::vector<std::vector<N>> homes;          // blok -> burada hesaplanacak ortak değerler
  Dom dom;
  int at_ = 0;  // yazılan blok

  void grow(N n) {
    if (need.size() <= n->id) {
      const size_t z = std::max<size_t>(n->id + 1, g->count() + 1024);
      need.resize(z), used.resize(z), refs.resize(z), place.resize(z, -1), tempOf.resize(z, -1);
    }
  }
  // Gereken düğümler. used: gerçek bir kullanıma (etki, dal, depo) birleşmeden geçmeden varan düğüm; döngü birleşmesine
  // yalnız akan değer (bir sonraki turun girdisi) kullanılmış sayılmaz
  void mark(N root) {
    std::vector<std::pair<N, bool>> work{{root, true}};
    while (!work.empty()) {
      auto [n, real] = work.back();
      work.pop_back();
      grow(n);
      if (need[n->id] && (used[n->id] || !real)) continue;
      const bool first = !need[n->id];
      if (first) need[n->id] = 1, order.push_back(n);
      if (real) used[n->id] = 1;
      for (int i = 0; i < n->n; i++) work.push_back({n->k[i], real});
      if (!n->is(Op::Var)) continue;
      const Leaf l = leaves[(size_t)n->leaf];
      if (l.kind == LK::Tmp) {
        auto it = effOf.find(n->leaf);
        if (it == effOf.end()) throw Fail{"değerin kaynağı kayboldu"};
        Eff& e = tr[(size_t)it->second.first].eff[(size_t)it->second.second];
        e.need = true;
        if (e.addr) work.push_back({e.addr, real});
        for (N a : e.args) work.push_back({a, real});
      } else if (l.kind == LK::In && first) {
        inOf[(size_t)l.block].push_back(n->leaf);
        for (N v : incoming(l)) work.push_back({v, false});
      }
    }
  }
  std::set<int> asking;
  // Değer bilinmeyen içerikten mi oluşuyor (low: yalnız alt baytlar tanımlıysa kaç bayt)
  int defined(N n, int reg) {
    if (isLeaf(n, LK::Junk)) return 0;
    if (const Leaf* q = leafOf(n); q && q->kind == LK::In) {  // birleşen değer: yolların en genişi
      const Leaf l = *q;
      if (!asking.insert(n->leaf).second) return 0;
      int w = 0;
      for (N v : incoming(l)) w = std::max(w, defined(v, reg));
      asking.erase(n->leaf);
      return w;
    }
    if (const Leaf* l = leafOf(n); l && l->kind == LK::Entry && l->loc == (u64)reg) return 0;
    if (n->is(Op::Insert) && !n->aux && !defined(n->k[0], reg)) return defined(n->k[1], -1) ? n->k[1]->size : 0;
    if (n->is(Op::Insert) && !defined(n->k[0], reg)) return 0;
    if (n->is(Op::Extract) && isLeaf(n->k[0], LK::Junk)) return 0;
    if (n->is(Op::ZExt)) return defined(n->k[0], -1) ? std::max<int>(4, n->k[0]->size) : 0;
    if (n->isC()) return n->size <= 8 && (n->val <= 0xFFFFFFFF && !n->sp) ? std::min<int>(4, n->size) : n->size;
    return n->size;
  }
  // Değer, bir yolda girişteki yazmaç olduğu gibi mi kalıyor (o yolda fonksiyon yazmaca hiç yazmamış)
  bool keepsEntry(N n, int reg, int depth = 0) {
    while (n->is(Op::ZExt) || (n->is(Op::Extract) && !n->aux)) n = n->k[0];
    if (const Leaf* q = leafOf(n)) {
      if (q->kind == LK::Entry) return q->loc == (u64)reg;
      if (q->kind != LK::In || depth > 16 || !asking.insert(n->leaf).second) return false;
      const Leaf l = *q;
      bool r = false;
      for (N v : incoming(l)) r = r || keepsEntry(v, reg, depth + 1);
      asking.erase(n->leaf);
      return r;
    }
    return false;
  }
  bool fresh(N n) const {
    if (n->isC()) return true;
    while (n->is(Op::ZExt) || (n->is(Op::Insert) && !n->aux)) n = n->k[n->is(Op::Insert) ? 1 : 0];
    return n->isC() || n->id >= need.size() || !need[n->id] || !used[n->id];
  }
  void returns(const std::vector<int>& live) {
    Signature& g0 = f.sig;
    if (g0.known) return;
    int ends = 0, ints = 0, floats = 0, isz = 0, fsz = 0, freshI = 0, freshF = 0;
    for (int t : live) {
      const Trace& b = tr[(size_t)t];
      if (b.term != TK::Ret) continue;
      ends++;
      N a = b.end.r[RAX], x = b.end.r[16];
      if (kSay) {
        std::string w;
        if (const Leaf* q = leafOf(a); q && q->kind == LK::In)
          for (N v : incoming(*q)) w += " <- " + show(v, 4);
        say("dönüş: iz {} rax {} giriş {} taze {} = {}{}", t, defined(a, RAX), keepsEntry(a, RAX), fresh(a), show(a, 4), w);
      }
      // x64'te rax hiçbir zaman argüman değildir: bir yolda çağıranın rax'ı dönüyorsa fonksiyon değer döndürmüyordur
      if (const int s = x64 && keepsEntry(a, RAX) ? 0 : defined(a, RAX)) ints++, isz = std::max(isz, s), freshI += fresh(a);
      if (x64)
        if (const int s = defined(x, 16)) floats++, fsz = std::max(fsz, std::min(s, 8)), freshF += fresh(x);
    }
    g0.retSize = 0, g0.retFloat = false, g0.guessed = false, g0.retCode.clear(), g0.retType.clear();
    if (!ends) return;
    if (floats == ends && freshF && !(ints == ends && freshI)) g0.retSize = (u8)(fsz == 4 ? 4 : 8), g0.retFloat = true;
    else if (ints == ends && freshI) g0.retSize = (u8)(isz <= 1 ? 1 : isz <= 4 ? 4 : ps);
  }
  // Kullanılan giriş yazmaçlarından ve yığın argümanlarından parametre listesi
  void params(const std::vector<int>& live) {
    Signature& s = f.sig;
    if (s.known) return;
    s.params.clear();
    static const int kArg[4] = {RCX, RDX, R8, R9};
    std::map<int, int> regs, stack;  // sıra / uzaklık -> boy
    std::unordered_map<N, int> width;
    for (N n : order)
      for (int i = 0; i < n->n; i++)
        if (n->k[i]->is(Op::Var)) width[n->k[i]] = std::max(width[n->k[i]], n->is(Op::Extract) ? n->aux + n->size : 32);
    const auto whole = [&](N n) {  // olduğu gibi kullanılan değer (çağrı argümanı, yazılan değer): bütün genişliği gerekir
      if (n && n->is(Op::Var)) width[n] = 32;
    };
    for (int t : live) {
      const Trace& b = tr[(size_t)t];
      for (auto& e : b.eff)
        if (e.need) {
          whole(e.addr), whole(e.val);
          for (N a : e.args) whole(a);
        }
      for (auto& q : b.forks) whole(q.q);
      whole(b.on);
    }
    for (N n : order) {
      const Leaf* l = leafOf(n);
      if (l && l->kind == LK::Entry) regs[(int)l->loc] = width.count(n) ? std::min<int>(width[n], l->size) : l->size;
    }
    for (int t : live)
      for (auto& e : tr[(size_t)t].eff)
        if (e.k == Eff::Load && e.need && e.addr->isC() && e.addr->sp == 1 && e.addr->val >= S0 + (x64 ? 0x28 : 4) && e.addr->val < S0 + 0x400) {
          int& z = stack[(int)(e.addr->val - S0)];
          z = std::max<int>(z, e.size);
        }
    auto put = [&](ParamInfo::Kind k, i32 where, int size, bool fl, bool fill = false) {
      ParamInfo p;
      p.kind = k, p.where = where, p.size = (u8)size, p.isFloat = fl, p.filler = fill;
      s.params.push_back(p);
    };
    if (kSay) {
      std::string t;
      for (auto& [r, z] : regs) t += std::format(" r{}:{}", r, z);
      for (auto& [o, z] : stack) t += std::format(" [{:X}]:{}", o, z);
      say("parametreler:{}", t);
      for (N n : order)
        for (int i = 0; i < n->n; i++)
          if (const Leaf* l = leafOf(n->k[i]); l && l->kind == LK::Entry && (l->loc == R8 || l->loc == 16 || l->loc == RBX)) say("   r{} kullanan: {}", l->loc, show(n, 3));
      for (int t2 : live)
        for (auto& e : tr[(size_t)t2].eff)
          if (e.need) {
            std::string a;
            for (N q : e.args) a += " " + show(q, 2);
            say("   iz {} etki {} {:X}: adr {} değer {} arg{}", t2, (int)e.k, e.va, e.addr ? show(e.addr, 2) : "-", e.val ? show(e.val, 2) : "-", a);
          }
    }
    if (x64) {
      int top = stack.empty() ? 0 : 4;
      for (int i = 0; i < 4; i++)
        if (regs.count(kArg[i]) || regs.count(16 + i)) top = std::max(top, i + 1);
      for (int i = 0; i < top; i++) {
        const auto r = regs.find(kArg[i]), x = regs.find(16 + i);
        if (r != regs.end()) put(ParamInfo::Gpr, kArg[i], r->second > 4 ? 8 : r->second > 2 ? 4 : r->second, false);
        else if (x != regs.end()) put(ParamInfo::Xmm, i, x->second > 4 ? 8 : 4, true);
        else put(ParamInfo::Gpr, kArg[i], 8, false, true);
      }
      int off = 0x28;
      for (auto& [o, z] : stack) {
        const int slot = o & ~7;
        for (; off < slot; off += 8) put(ParamInfo::Stack, off, 8, false, true);
        if (off == slot) put(ParamInfo::Stack, slot, z, false), off += 8;
      }
      s.conv = 'x';
    } else {
      if (regs.count(RCX)) put(ParamInfo::Gpr, RCX, 4, false);
      if (regs.count(RDX)) put(ParamInfo::Gpr, RDX, 4, false);
      int off = 4;
      for (auto& [o, z] : stack) {
        const int slot = o & ~3;
        for (; off < slot; off += 4) put(ParamInfo::Stack, off, 4, false, true);
        if (off == slot) put(ParamInfo::Stack, slot, z, false), off += std::max(4, z);
      }
      for (int t : live)
        if (tr[(size_t)t].term == TK::Ret && !tr[(size_t)t].tailCall) s.pops = (u32)(tr[(size_t)t].end.r[RSP]->val - S0 - 4);
      s.conv = regs.count(RDX) ? 'f' : regs.count(RCX) ? 't' : s.pops ? 's' : 'c';
    }
  }

  int ncd(int a, int b) const {
    if (a < 0 || b < 0) return std::max(a, b);
    while (a != b) {
      while (dom.order[(size_t)a] > dom.order[(size_t)b]) a = dom.idom[(size_t)a];
      while (dom.order[(size_t)b] > dom.order[(size_t)a]) b = dom.idom[(size_t)b];
    }
    return a;
  }
  void useAt(N n, int block) {
    grow(n);
    refs[n->id]++, place[n->id] = ncd(place[n->id], block);
  }
  static bool simple(N n) {  // değişken, sabit ya da genişletilip ölçeklenmiş değişken
    while ((n->is(Op::ZExt) || n->is(Op::SExt) || n->is(Op::Extract)) && n->n == 1) n = n->k[0];
    if (n->is(Op::Var) || n->isC()) return true;
    if (!(n->is(Op::Mul) || n->is(Op::Shl)) || n->n != 2 || !n->k[1]->isC()) return false;
    for (n = n->k[0]; (n->is(Op::ZExt) || n->is(Op::SExt)) && n->n == 1;) n = n->k[0];
    return n->is(Op::Var);
  }
  static bool light(N n) {  // yinelenmesi ortak değişkenden iyi
    // taban + sıra: okuma ve yazmada adres olduğu gibi yinelenir (a1[i] = a1[i] ^ k), taban göstergenin türünü alır
    if (n->is(Op::Add) && n->n == 2 && n->size >= 4 && (n->k[0]->is(Op::Var) || n->k[1]->is(Op::Var)) && simple(n->k[0]) && simple(n->k[1])) return true;
    for (; n->n; n = n->k[0])
      if (!(n->is(Op::ZExt) || n->is(Op::SExt) || n->is(Op::Extract) || n->is(Op::LNot))) return n->n == 2 && n->k[0]->is(Op::Var) && n->k[1]->isC() && n->size <= 8 && (n->is(Op::Add) || Graph::isB(n));
    return true;
  }

  Stmt* stmt(Stmt::K k, u64 va) {
    Stmt* s = new (f.alloc(sizeof(Stmt))) Stmt();
    s->k = k, s->va = va;
    f.bl[(size_t)at_].st.push_back(s);
    return s;
  }
  u64 stmtVa = 0;
  E use(N n) {
    if (n->is(Op::Var) || n->isC()) return build(n);
    if (n->id < tempOf.size() && tempOf[n->id] == -2) {  // ortak değer, ilk kullanım
      E e = build(n);
      const int v = f.newVar(VK::Temp, n->size);
      Stmt* s = stmt(Stmt::Set, stmtVa);
      s->dst = v, s->e = e;
      tempOf[n->id] = v;
    }
    if (n->id < tempOf.size() && tempOf[n->id] >= 0) return f.v(tempOf[n->id]);
    if (n->is(Op::Load)) {
      E e = build(n);
      const int v = f.newVar(VK::Temp, n->size);
      Stmt* s = stmt(Stmt::Set, stmtVa);
      s->dst = v, s->e = e;
      return f.v(v);
    }
    return build(n);
  }
  static i64 sg(N c) { return signExt(c->val, c->size); }
  E build(N n) {
    const int s = n->size;
    if (n->isC()) {
      if (n->sp == 1 && s == ps) return f.stack(x64 ? (i64)(n->val - S0) : (i64)(i32)(u32)(n->val - S0));
      if (n->sp == -1 && s == ps) return f.un(Op::Neg, s, f.stack(x64 ? (i64)(0 - n->val - S0) : (i64)(i32)(u32)(0 - n->val - S0)));
      E e = f.c(n->val, s);
      if (s > 8) e->hi = n->hi;
      return e;
    }
    if (n->is(Op::Var)) {
      const Leaf& l = leaves[(size_t)n->leaf];
      switch (l.kind) {
        case LK::Entry: return l.loc < 32 ? f.v((int)l.loc) : f.undef(s);
        case LK::Import: return use1(f.un(Op::Load, s, f.c(I.imports[(size_t)l.loc].iat, ps)));
        case LK::Tmp: return f.v(tmpVar(n->leaf));
        case LK::In: return f.v(inVar.at(n->leaf));
        default: return f.undef(s);
      }
    }
    if (n->is(kBits)) {
      E r = nullptr;
      for (int i = 0; i < n->n; i++) {
        const int pos = (int)(n->hi >> (i * 6) & 63);
        E b = f.zx(use(n->k[i]), s);
        if (pos) b = f.bin(Op::Shl, s, b, f.c((u64)pos, 1));
        r = r ? f.bin(Op::Or, s, r, b) : b;
      }
      return n->val ? f.bin(Op::Or, s, r, f.c(n->val, s)) : r;
    }
    const auto& k = n->k;
    switch (n->op) {
      case Op::Cond: {
        E e = f.raw(Op::Cond, 1, 1);
        e->aux = n->aux;
        if (!k[0]->is(Op::Flags) || k[0]->aux >= kPopf) return f.undef(1);
        E fl = f.raw(Op::Flags, 1, k[0]->n);
        fl->aux = k[0]->aux;
        for (int i = 0; i < k[0]->n; i++) fl->k[(size_t)i] = use(k[0]->k[i]);
        e->k[0] = fl;
        return e;
      }
      case Op::Flags: return f.undef(1);
      case Op::Mul:
        if (k[1]->isC() && sg(k[1]) < 0 && sg(k[1]) != INT64_MIN && s <= 8) {
          const u64 m = (u64)-sg(k[1]);
          E x = use(k[0]);
          return f.un(Op::Neg, s, m == 1 ? x : times(x, m, s));
        }
        if (k[1]->isC() && s <= 8) return times(use(k[0]), k[1]->val, s);
        break;
      case Op::Add: {
        auto minus = [&](N x) { return x->is(Op::Mul) && x->k[1]->isC() && sg(x->k[1]) < 0 && sg(x->k[1]) != INT64_MIN && !(x->id < tempOf.size() && tempOf[x->id] != -1); };
        auto pos = [&](N x) {
          const u64 m = (u64)-sg(x->k[1]);
          E y = use(x->k[0]);
          return m == 1 ? y : times(y, m, s);
        };
        if (k[1]->isC() && k[1]->sp == -1 && s == ps) {
          E a = use(k[0]), b = build(k[1]);
          return f.bin(Op::Sub, s, a, b->k[0]);
        }
        if (minus(k[1])) {
          E a = use(k[0]), b = pos(k[1]);
          return f.bin(Op::Sub, s, a, b);
        }
        if (minus(k[0])) {
          E a = pos(k[0]), b = use(k[1]);
          return f.bin(Op::Sub, s, b, a);
        }
        break;
      }
      default: break;
    }
    E a[5];
    for (int i = 0; i < n->n; i++) a[i] = use(k[i]);
    E e = f.raw(n->op, s, n->n);
    e->aux = n->aux;
    if (n->is(Op::Intrin)) e->name = f.str(n->name);
    for (int i = 0; i < n->n; i++) e->k[(size_t)i] = a[i];
    return e;
  }
  E times(E x, u64 m, int s) {
    if (pow2(m) && m > 8) return f.bin(Op::Shl, s, x, f.c((u64)std::countr_zero(m), 1));
    return f.bin(Op::Mul, s, x, f.c(m, s));
  }
  E use1(E e) {  // bellekten okuma kendi deyiminde durur
    const int v = f.newVar(VK::Temp, e->size);
    Stmt* s = stmt(Stmt::Set, stmtVa);
    s->dst = v, s->e = e;
    return f.v(v);
  }
  std::unordered_map<int, int> tmpVars;
  int tmpVar(int leafId) {
    auto [it, fr] = tmpVars.try_emplace(leafId, -1);
    if (fr) it->second = f.newVar(VK::Temp, leaves[(size_t)leafId].size);
    return it->second;
  }

  static bool alike(const Signature& a, const Signature& b) {
    return a.retSize == b.retSize && a.retFloat == b.retFloat && a.pops == b.pops &&
           std::equal(a.params.begin(), a.params.end(), b.params.begin(), b.params.end(), [](auto& x, auto& y) { return x.kind == y.kind && x.where == y.where && x.size == y.size && x.isFloat == y.isFloat && x.filler == y.filler; });
  }
  // Fonksiyon kendini çağırıyorsa ve imzası sanılandan başkaysa yeni imzayla baştan
  void learn(const std::vector<int>& live) {
    if (given.known || lessons >= 4 || alike(f.sig, taught)) return;
    for (int t : live)
      for (auto& e : tr[(size_t)t].eff)
        if (e.k == Eff::Call && e.ci->func == f.F.va) {
          lessons++, taught = f.sig, L.teach(f.F.va, taught), f.sig = given, f.dv.unsolved.clear();
          throw Again{};
        }
  }

  // Değer yalnız ortamdan mı geliyor (cpuid, PEB/TEB alanları, sabitler)? Programın girdisine bağlı değil
  bool envOnly(N n, std::unordered_map<N, bool>& memo, int depth = 0) {
    if (n->isC()) return !n->sp;
    if (depth > 48) return false;
    if (auto it = memo.find(n); it != memo.end()) return it->second;
    memo[n] = false;  // döngüye karşı
    bool ok = false;
    if (const Leaf* l = leafOf(n)) {
      if (l->kind == LK::Tmp && l->block >= 0) {
        for (const Eff& e : tr[(size_t)l->block].eff) {
          if (e.leaf != n->leaf && e.leaf2 != n->leaf) continue;
          if (e.k == Eff::Intrin) ok = !strncmp(e.name, "__cpuid", 7) || !strncmp(e.name, "__readgs", 8) || !strncmp(e.name, "__readfs", 8);
          else if (e.k == Eff::Load) ok = envOnly(e.addr, memo, depth + 1);
          break;
        }
      } else if (l->kind == LK::In) {
        int k = 0;
        ok = true;
        for (N v : incoming(*l))
          if (++k > 64 || !envOnly(v, memo, depth + 1)) {
            ok = false;
            break;
          }
        ok &= k > 0;
      }
    } else {
      ok = n->n > 0;
      for (int i = 0; ok && i < n->n; i++) ok = envOnly(n->k[i], memo, depth + 1);
    }
    return memo[n] = ok;
  }
  // Koruyucunun ortam denetimi (cpuid ve PEB'den hesaplanan bir eşitlik): tutmayan kol bilerek bozuk bir adrese gider ve
  // hiçbir yerde dönmez. Temiz çalışmada tek yol öbür koldur; denetim çıktıdan atılır
  void prune(std::vector<int>& live) {
    std::vector<char> good(tr.size(), 0);
    for (bool ch = true; ch;) {
      ch = false;
      for (int t : live) {
        if (good[(size_t)t]) continue;
        const Trace& b = tr[(size_t)t];
        bool ok = b.term == TK::Ret;
        for (const Out& o : b.out) ok |= o.to >= 0 && good[(size_t)o.to];
        if (ok) good[(size_t)t] = 1, ch = true;
      }
    }
    std::unordered_map<N, bool> memo;
    bool cut = false;
    for (int t : live) {
      Trace& b = tr[(size_t)t];
      if (b.term != TK::Fork || b.forks.size() != 1 || b.forks[0].yes >= 0 || b.forks[0].no >= 0) continue;
      const int ky = ~b.forks[0].yes, kn = ~b.forks[0].no;
      if ((size_t)ky >= b.out.size() || (size_t)kn >= b.out.size()) continue;
      const bool gy = good[(size_t)b.out[(size_t)ky].to], gn = good[(size_t)b.out[(size_t)kn].to];
      if (gy == gn || !envOnly(b.forks[0].q, memo)) continue;
      if (kSay) say("ortam denetimi atıldı: iz {} @{:X}, {}", t, b.ip, show(b.forks[0].q, 3));
      Out keep = std::move(b.out[(size_t)(gy ? ky : kn)]);
      b.out.clear(), b.out.push_back(std::move(keep));
      b.forks.clear(), b.term = TK::Goto, cut = true;
    }
    if (!cut) return;
    std::vector<char> seen(tr.size(), 0);
    std::vector<int> work{0};
    seen[0] = 1;
    while (!work.empty()) {
      const int t = work.back();
      work.pop_back();
      for (const Out& o : tr[(size_t)t].out)
        if (o.to >= 0 && !seen[(size_t)o.to] && !tr[(size_t)o.to].dead) seen[(size_t)o.to] = 1, work.push_back(o.to);
    }
    std::erase_if(live, [&](int t) { return !seen[(size_t)t]; });
  }
  void emit() {
    need.clear(), refs.clear(), place.clear(), tempOf.clear(), order.clear(), effOf.clear(), inVar.clear(), homes.clear(), tmpVars.clear();
    std::vector<int> live;
    std::vector<int> blockOf(tr.size(), -1);
    for (size_t i = 0; i < tr.size(); i++)
      if (!tr[i].dead) live.push_back((int)i);
    prune(live);
    inOf.assign(tr.size(), {});
    for (int t : live)
      for (size_t i = 0; i < tr[(size_t)t].eff.size(); i++) {
        const Eff& e = tr[(size_t)t].eff[i];
        if (e.leaf >= 0) effOf[e.leaf] = {t, (int)i};
        if (e.leaf2 >= 0) effOf[e.leaf2] = {t, (int)i};
      }
    // Kenarda belleğe yazılması gerekenler: hedefte yalnız gerçek bellekte duran, burada henüz yazılmamış değerler
    struct Edge {
      int from, k, to, block = -1;
      std::vector<std::pair<u64, N>> store;
      std::vector<std::pair<int, N>> set;
    };
    std::vector<Edge> edges;
    for (int t : live)
      for (size_t k = 0; k < tr[(size_t)t].out.size(); k++) {
        const Out& o = tr[(size_t)t].out[k];
        Edge e{t, (int)k, o.to, -1, {}, {}};
        for (auto& [a, c] : tr[(size_t)o.to].in.mem)
          for (int i = 0; i < 64; i++) {
            if (!(c->c[(size_t)i].fl & kReal)) continue;
            const Cell q = cell(o.st, a + (u64)i);
            if (!q.n || !(q.fl & kDirty) || aside(q.n)) continue;
            int z = 8;
            for (; z > 1; z /= 2) {
              bool ok = i % z == 0;
              for (int j = 0; j < z && ok; j++) ok = (c->c[(size_t)(i + j)].fl & kReal) != 0;
              if (ok && piece(o.st, a + (u64)i, z)) break;
            }
            e.store.push_back({a + (u64)i, piece(o.st, a + (u64)i, z)});
            i += z - 1;
          }
        edges.push_back(std::move(e));
      }
    // Gerekenler
    for (int t : live) {
      Trace& b = tr[(size_t)t];
      for (auto& e : b.eff) {
        if (e.need || e.k == Eff::Load || (e.k == Eff::Intrin && (intrinKind(e.name) != 2 || !strncmp(e.name, "__cpuid", 7)))) continue;
        e.need = true;
        if (e.addr) mark(e.addr);
        if (e.val) mark(e.val);
        for (N a : e.args) mark(a);
      }
      for (auto& q : b.forks) mark(q.q);
      if (b.on) mark(b.on);
      if (!b.why.empty()) f.dv.unsolved.push_back(b.why);
    }
    for (auto& e : edges)
      for (auto& s : e.store) mark(s.second);
    returns(live);
    auto result = [&](const Trace& b) -> N {
      const Signature& s = f.sig;
      if (!s.retSize) return nullptr;
      if (s.retFloat) return x64 ? g->ext(b.end.r[16], 0, s.retSize) : b.end.r[(size_t)(kX87 + ((b.end.fp - 1) & 7))];
      if (!x64 && s.retSize == 8) return g->bin(Op::Concat, 8, b.end.r[RDX], b.end.r[RAX]);
      return g->ext(b.end.r[RAX], 0, s.retSize);
    };
    for (int t : live)
      if (tr[(size_t)t].term == TK::Ret)
        if (N r = result(tr[(size_t)t])) mark(r);
    params(live);
    learn(live);

    // Bloklar
    initRegs(f, xs);
    f.bl.clear();
    std::set<u64> labels;
    auto block = [&](u64 va, u64 tva) {
      while (!labels.insert(va).second) va++;
      Block b;
      b.va = va, b.tva = tva;
      f.bl.push_back(std::move(b));
      return (int)f.bl.size() - 1;
    };
    for (int t : live) blockOf[(size_t)t] = block(tr[(size_t)t].ip, tr[(size_t)t].tail);
    std::map<std::pair<int, int>, int> forkBlock;
    for (int t : live)
      for (size_t k = 1; k < tr[(size_t)t].forks.size(); k++) forkBlock[{t, (int)k}] = block(tr[(size_t)t].tail, tr[(size_t)t].tail);
    std::map<std::pair<int, int>, int> entryOf;  // (iz, çıkış) -> atlanacak blok
    for (auto& e : edges) {
      for (int l : inOf[(size_t)e.to]) {
        const Leaf& q = leaves[(size_t)l];
        N v = peek(tr[(size_t)e.from].out[(size_t)e.k].st, q.loc, q.size);
        if (!isLeaf(v, LK::Junk) && !(v->is(Op::Var) && v->leaf == l)) e.set.push_back({l, v});
      }
      const bool alone = tr[(size_t)e.from].out.size() == 1;
      if (alone) e.block = blockOf[(size_t)e.from];
      else if (!e.set.empty() || !e.store.empty()) {
        e.block = block(tr[(size_t)e.to].ip, tr[(size_t)e.from].tail);
        f.bl[(size_t)e.block].succ = {blockOf[(size_t)e.to]};
        entryOf[{e.from, e.k}] = e.block;
        continue;
      }
      entryOf[{e.from, e.k}] = blockOf[(size_t)e.to];
    }
    for (int t : live) {
      const Trace& b = tr[(size_t)t];
      Block& q = f.bl[(size_t)blockOf[(size_t)t]];
      switch (b.term) {
        case TK::Goto: q.term = Term::Goto, q.succ = {entryOf.at({t, 0})}; break;
        case TK::Ret: q.term = Term::Ret; break;
        case TK::Stop: q.term = Term::Stop; break;
        case TK::Fork:
          for (size_t k = 0; k < b.forks.size(); k++) {
            Block& w = k ? f.bl[(size_t)forkBlock.at({t, (int)k})] : q;
            auto to = [&](int x) { return x < 0 ? entryOf.at({t, ~x}) : forkBlock.at({t, x}); };
            w.term = Term::If, w.succ = {to(b.forks[k].yes), to(b.forks[k].no)};
          }
          break;
        case TK::Switch:
          q.term = Term::Switch;
          for (size_t k = 0; k < b.out.size(); k++) q.succ.push_back(entryOf.at({t, (int)k}));
          for (auto& c : b.cases) q.cases.push_back(c);
          break;
      }
    }
    rebuildPreds(f);
    dom = dominators(f);

    // Ortak değerlerin yeri: bütün kullanımları kapsayan en yakın blok
    for (int t : live) {
      const Trace& b = tr[(size_t)t];
      const int q = blockOf[(size_t)t];
      for (auto& e : b.eff) {
        if (!e.need) continue;
        if (e.addr) useAt(e.addr, q);
        if (e.val) useAt(e.val, q);
        for (N a : e.args) useAt(a, q);
      }
      for (size_t k = 0; k < b.forks.size(); k++) useAt(b.forks[k].q, k ? forkBlock.at({t, (int)k}) : q);
      if (b.on) useAt(b.on, q);
      if (b.term == TK::Ret)
        if (N r = result(b)) useAt(r, q);
    }
    for (auto& e : edges) {
      for (auto& s : e.store) useAt(s.second, e.block);
      for (auto& s : e.set) useAt(s.second, e.block);
    }
    std::sort(order.begin(), order.end(), [](N a, N b) { return a->id > b->id; });
    homes.assign(f.bl.size(), {});
    for (N n : order) {
      if (!refs[n->id] || n->is(Op::Var) || n->isC()) continue;
      const bool share = !n->is(Op::Flags) && refs[n->id] > 1 && !light(n);
      if (share) tempOf[n->id] = -2, homes[(size_t)place[n->id]].push_back(n);
      const u32 w = share ? 1 : std::min<u32>(refs[n->id], 1000);
      for (int i = 0; i < n->n; i++) {
        N c = n->k[i];
        refs[c->id] += w, place[c->id] = ncd(place[c->id], place[n->id]);
      }
    }
    // Birleşme değişkenleri art arda dursun
    f.dv.lo = (int)f.vars.size();
    for (int t : live)
      for (int l : inOf[(size_t)t]) inVar[l] = f.newVar(VK::Temp, leaves[(size_t)l].size);
    f.dv.hi = (int)f.vars.size();

    std::vector<int> traceOf(f.bl.size(), -1);
    for (int t : live) traceOf[(size_t)blockOf[(size_t)t]] = t;
    std::vector<std::vector<const Edge*>> edgeOf(f.bl.size());
    for (auto& e : edges)
      if (e.block >= 0) edgeOf[(size_t)e.block].push_back(&e);
    std::vector<std::pair<int, int>> forkOf(f.bl.size(), {-1, 0});
    for (auto& [k, v] : forkBlock) forkOf[(size_t)v] = k;
    for (int bi : dom.rpo) {
      at_ = bi;
      const int t = traceOf[(size_t)bi];
      stmtVa = f.bl[(size_t)bi].tva;
      if (t >= 0)
        for (auto& e : tr[(size_t)t].eff)
          if (e.need) stmtVa = e.va, emitEff(e);
      stmtVa = f.bl[(size_t)bi].tva;
      auto& h = homes[(size_t)bi];
      std::sort(h.begin(), h.end(), [](N a, N b) { return a->id < b->id; });
      E cond = nullptr;
      if (t >= 0) {
        const Trace& b = tr[(size_t)t];
        if (b.term == TK::Fork) cond = use(b.forks[0].q);
        if (b.term == TK::Switch) cond = use(b.on);
        if (b.term == TK::Ret)
          if (N r = result(b)) cond = use(r);
      } else if (forkOf[(size_t)bi].first >= 0) {
        cond = use(tr[(size_t)forkOf[(size_t)bi].first].forks[(size_t)forkOf[(size_t)bi].second].q);
      }
      for (N n : h)
        if (tempOf[n->id] == -2) use(n);
      for (const Edge* e : edgeOf[(size_t)bi]) {
        for (auto& [a, v] : e->store) {
          E x = use(v);
          Stmt* s = stmt(Stmt::Store, stmtVa);
          s->addr = f.stack(x64 ? (i64)(a - S0) : (i64)(i32)(u32)(a - S0)), s->e = x;
        }
        std::vector<std::pair<int, E>> set;
        for (auto& [l, v] : e->set) {
          E x = use(v);
          if (e->set.size() > 1 && !x->isC()) {
            const int w = f.newVar(VK::Temp, x->size);
            Stmt* s = stmt(Stmt::Set, stmtVa);
            s->dst = w, s->e = x;
            x = f.v(w);
          }
          set.push_back({inVar.at(l), x});
        }
        for (auto& [v, x] : set) {
          Stmt* s = stmt(Stmt::Set, stmtVa);
          s->dst = v, s->e = x;
        }
      }
      f.bl[(size_t)bi].cond = cond;
    }
  }
  void emitEff(const Eff& e) {
    switch (e.k) {
      case Eff::Load: {
        E x = f.un(Op::Load, e.size, use(e.addr));
        Stmt* s = stmt(Stmt::Set, e.va);
        s->dst = tmpVar(e.leaf), s->e = x;
        return;
      }
      case Eff::Store: {
        E a = use(e.addr), v = use(e.val);
        Stmt* s = stmt(Stmt::Store, e.va);
        s->addr = a, s->e = v;
        return;
      }
      case Eff::Call: case Eff::Intrin: {
        std::vector<E> a;
        for (N x : e.args) a.push_back(use(x));
        E x = f.raw(e.k == Eff::Call ? Op::Call : Op::Intrin, e.size, (u32)a.size());
        for (u32 i = 0; i < x->n; i++) x->k[i] = a[i];
        if (e.k == Eff::Call) {
          f.calls.push_back(std::make_unique<CallInfo>(*e.ci));
          x->call = f.calls.back().get(), x->call->at = e.va;
        } else {
          x->name = f.str(e.name);
        }
        Stmt* s = stmt(e.leaf >= 0 ? Stmt::Set : Stmt::Eval, e.va);
        s->e = x;
        if (e.leaf >= 0) s->dst = tmpVar(e.leaf);
        if (e.leaf2 >= 0) s->dst2 = tmpVar(e.leaf2);
        return;
      }
    }
  }
};
}  // namespace

thread_local double devirtSeconds = 0;
bool devirtualize(Func& f, std::string& err) {
  for (int xs : {16, 32}) {
    Devirt d(f, xs);
    if (d.run(err)) return true;
    if (!d.ymm) return false;
  }
  return false;
}

}  // namespace nester::ir
