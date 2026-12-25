// Decompiler ara dili: ifade ağaçları, deyimler, bloklar. Yalnız çekirdek içinde kullanılır.
#pragma once
#include <intrin.h>

#include "helpers.h"
#include "nester/decompiler.h"

namespace nester::ir {

enum class Op : u8 {
  // yapraklar
  Const,  // val (16 baytlıkta hi:val)
  Stack,  // girişteki sp + (i64)val adresi. "dizi[i - 1]" gibi erişimlerde adres nesnenin dışına düşebilir: nesne val + hi'dedir
  Var, Undef,
  // bellek
  Load,  // [k0]
  // tekli
  Neg, Not, LNot, ZExt, SExt,
  Extract,  // k0'ın aux. baytından başlayan size bayt
  Bswap,
  FNeg, FAbs, FSqrt,
  I2F, U2F, F2I, F2F,
  // ikili
  Add, Sub, Mul, MulHU, MulHS, UDiv, SDiv, UMod, SMod, And, Or, Xor, Shl, Shr, Sar, Rol, Ror,
  Concat,  // k0 üst, k1 alt parça
  Eq, Ne, ULt, ULe, SLt, SLe,
  FEq, FNe, FLt, FLe,
  LAnd, LOr,
  FAdd, FSub, FMul, FDiv,
  Select,  // k0 ? k1 : k2
  Insert,  // k0'ın aux. baytına k1 yazılmış hâli
  Flags,   // aux = Fl
  Cond,    // aux = koşul kodu, k0 = bayraklar
  Call, Intrin,
  Result,  // k0: çağrının ilk sonucu (değişken), aux: Signature::more sırası, call: o çağrı. Çağrının hemen ardında durur
  Tuple,   // birden çok değerli dönüş; boyu ilk değerinki
};

// Bayrakları üreten işlem
enum class Fl : u8 { Sub, Add, Logic, Inc, Dec, Shl, Shr, Sar, MulU, MulS, Fcmp, Bt, Zero, Adc, Sbb, Fsw, Unknown };

struct Expr;
using E = Expr*;

struct CallInfo {
  u64 func = 0;
  i32 import = -1;
  bool indirect = false;  // k0 hedef ifadesi
  bool tail = false;
  u64 at = 0;  // çağrı komutunun adresi
  Signature sig;
  std::string name;  // bilinen ad (yazdırırken)
  int fixed = -1;    // bundan sonraki argümanlar adaydır (hedefi bilinmeyen / değişken argümanlı çağrı); -1: hepsi kesin
  u64 table = 0;     // hedef sabit bir adresten okunuyor: "tablo[i](...)" ya da "(*genel)(...)"
  u32 step = 0;      // tablo adımı; 0: tek hücre
  const char* why = nullptr;
};

struct Expr {
  Op op = Op::Undef;
  u8 size = 0;
  u16 aux = 0;
  i32 var = -1;
  u32 n = 0;
  u64 val = 0;
  union {
    u64 hi;            // 16 baytlık sabitin üst yarısı
    CallInfo* call;    // Call, Result
    const char* name;  // Intrin
  };
  E* k = nullptr;
  Expr() : hi(0) {}
  E& operator[](size_t i) const { return k[i]; }
  bool is(Op o) const { return op == o; }
  bool isC() const { return op == Op::Const; }
  bool isC(u64 v) const { return op == Op::Const && val == v && (size <= 8 || hi == 0); }
};

struct Stmt {
  enum K : u8 { Set, Store, Eval };
  K k = Set;
  bool dead = false;
  int dst = -1, dst2 = -1;
  E e = nullptr;
  E addr = nullptr;
  u64 va = 0;
  x86::RegSet clob = 0;  // çağrının bozduğu yazmaçlar (SSA kurulana kadar)
  int bl = -1, ix = 0;   // yeri (index() doldurur)
};

struct Phi {
  int dst = -1;
  std::vector<int> args;  // pred sırasıyla; -1: tanımsız
  bool dead = false;
};

enum class Term : u8 { Goto, If, Switch, Ret, Stop };

struct Block {
  u64 va = 0, tva = 0;  // başlangıç ve son komut
  std::vector<Stmt*> st;
  std::vector<Phi> phi;
  Term term = Term::Goto;
  E cond = nullptr;  // If: koşul, Switch: indeks, Ret: değer
  std::vector<int> succ, pred;  // If: succ[0] doğruysa, succ[1] değilse
  std::vector<std::pair<i64, int>> cases;  // Switch: değer -> succ indeksi
  int dflt = -1;                           // Switch: default'un succ indeksi
  int sw = -1;                             // Function::switches indeksi
};

enum class VK : u8 { Reg, Temp, Param, Entry, Slot };

struct Var {
  VK kind = VK::Temp;
  u8 size = 8;
  i16 reg = -1;    // geldiği yazmaç (0-15 gpr, 16-31 xmm, 32 bayrak, 34-41 x87)
  bool own = false;  // hesaplanan adresi ayrı bir nesneyi gösterir (PE başlığı gibi)
  i32 slot = 0;    // yığın yeri (Slot) ya da parametre sırası (Param)
  Stmt* def = nullptr;
  int block = -1;  // tanımlandığı blok
  int phi = -1;    // blok içindeki phi sırası; değilse -1
  int uses = 0;
  bool dead = false;
};

inline constexpr int kFlagsReg = 32, kFswReg = 33, kX87 = 34, kRegs = 42;

struct Func {
  const Program& P;
  const Image& I;
  const Signatures& S;
  const ClassMap* C;
  const Function& F;
  const bool x64;
  const int ps;
  Signature sig;
  std::vector<Var> vars;
  std::vector<Block> bl;
  std::vector<std::string> warnings;
  int asmCount = 0;
  int checks = 0;  // Go: yazılmayan sınır denetimleri
  u8 stIn = 0;     // x86: girişte x87 yığınında beklenen değerler (bit k: st(k)); çağıran bırakır
  std::shared_ptr<const Overrides> ov;  // kullanıcının tipleri ve adları
  std::vector<std::string> key;         // değişkenlerin kalıcı adları (nameKeys)
  int entryVars[kRegs];  // giriş değerleri (istendikçe açılır)
  std::vector<int> paramVars;
  std::vector<std::pair<std::string, bool>> lits;  // kodun içinde kurulan metinler (UTF-8, geniş mi) — __lit(sıra)
  std::vector<std::pair<u64, size_t>> litAt;       // metni kuran komutun adresi -> lits sırası
  bool exact = false;  // yalnız okunurluk için yapılan sadeleştirmeler atlanır
  bool check = false;  // her adımdan sonra ara dilin tutarlılığı denetlenir
  std::string broken;  // ilk bozan adım ve bozulan yer
  u64 sehHandler = 0;  // x86: kaydedilen istisna işleyicisi
  bool wholeFrame = false;  // nesneler ayrılamadı: yerel alan tek bir bayt dizisidir
  bool anchored = false;  // yığın nesneleri ayrıldı: Stack düğümleri ait oldukları nesneyi (val + hi) taşır
  std::vector<std::pair<i64, i64>> frame;  // bellekte kalan yığın nesneleri [lo, hi) (promoteStack doldurur)
  struct Devirtualized {  // sanal kod çözücünün sonucu
    int lo = 0, hi = 0;  // birden çok kez atanan geçici değişkenler [lo, hi)
    int rounds = 0, traces = 0;
    u64 insns = 0;  // yürütülen makine komutu
    size_t nodes = 0;
    std::vector<std::string> unsolved;
  } dv;

  Func(const Program& p, const Signatures& s, const ClassMap* c, const Function& f)
      : P(p), I(*p.img), S(s), C(c), F(f), x64(p.img->x64), ps(p.img->ptrSize()), sig(s.of(f.va)), ov(p.overrides()) {
    std::fill(std::begin(entryVars), std::end(entryVars), -1);
  }

  // ---- bellek havuzu ----
  std::vector<std::unique_ptr<u8[]>> pool;
  size_t left = 0;
  u8* cur = nullptr;
  void* alloc(size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (n > left) {
      size_t c = std::max<size_t>(n, 64 << 10);
      pool.emplace_back(new u8[c]);
      cur = pool.back().get(), left = c;
    }
    void* p = cur;
    cur += n, left -= n;
    return p;
  }
  std::vector<std::unique_ptr<CallInfo>> calls;

  // ---- ifade kurma ----
  E raw(Op op, int size, u32 n) {
    E e = new (alloc(sizeof(Expr))) Expr();
    e->op = op, e->size = (u8)size, e->n = n;
    if (n) {
      e->k = (E*)alloc(n * sizeof(E));
      for (u32 i = 0; i < n; i++) e->k[i] = nullptr;
    }
    return e;
  }
  E c(u64 v, int size) {
    E e = raw(Op::Const, size, 0);
    e->val = v & maskOf(size);
    return e;
  }
  E v(int id) {
    E e = raw(Op::Var, vars[(size_t)id].size, 0);
    e->var = id;
    return e;
  }
  E undef(int size) { return raw(Op::Undef, size, 0); }
  E stack(i64 off) {
    E e = raw(Op::Stack, ps, 0);
    e->val = (u64)off;
    return e;
  }
  E un(Op op, int size, E a) {
    E e = raw(op, size, 1);
    e->k[0] = a;
    return e;
  }
  E bin(Op op, int size, E a, E b) {
    E e = raw(op, size, 2);
    e->k[0] = a, e->k[1] = b;
    return e;
  }
  E sel(E c0, E a, E b) {
    E e = raw(Op::Select, a->size, 3);
    e->k[0] = c0, e->k[1] = a, e->k[2] = b;
    return e;
  }
  E ext(E a, int off, int size) {
    if (off == 0 && a->size == size) return a;
    E e = un(Op::Extract, size, a);
    e->aux = (u16)off;
    return e;
  }
  E ins(E base, E val, int off) {
    if (off == 0 && base->size == val->size) return val;
    E e = bin(Op::Insert, base->size, base, val);
    e->aux = (u16)off;
    return e;
  }
  E zx(E a, int size) { return a->size >= size ? ext(a, 0, size) : un(Op::ZExt, size, a); }
  E sx(E a, int size) { return a->size >= size ? ext(a, 0, size) : un(Op::SExt, size, a); }
  E intrin(const char* name, int size, std::initializer_list<E> a) {
    E e = raw(Op::Intrin, size, (u32)a.size());
    e->name = name;
    u32 i = 0;
    for (E x : a) e->k[i++] = x;
    return e;
  }
  E clone(E a) {
    E e = raw(a->op, a->size, a->n);
    e->aux = a->aux, e->var = a->var, e->val = a->val, e->hi = a->hi;
    for (u32 i = 0; i < a->n; i++) e->k[i] = clone(a->k[i]);
    return e;
  }
  const char* str(const std::string& s) {
    char* p = (char*)alloc(s.size() + 1);
    memcpy(p, s.c_str(), s.size() + 1);
    return p;
  }

  int newVar(VK k, int size, int reg = -1) {
    Var x;
    x.kind = k, x.size = (u8)size, x.reg = (i16)reg;
    vars.push_back(x);
    return (int)vars.size() - 1;
  }
};

// 128/256 bitlik işlemler: C karşılığı ve parça parça anlamı
struct Packed {
  x86::Mn mn;
  const char* name;   // _mm_... (256 bitte _mm256_...)
  char form;          // b: ikili, u: tekli, i: ikili + anlık, v: tekli + anlık, s: kaydırma
  u8 lane;            // parça boyutu (0: parçalanamaz)
  Op op;              // parça işlemi (Undef: yalnız ad)
  char type;          // sonuç tipi: s float, d double, i tamsayı
};
const Packed* packedOf(x86::Mn m);
const Packed* packedByName(const char* name);
// Karıştırma komutunda sonucun off uzaklığındaki 4 baytının kaynağı: işlenen no, uzaklık (-1: karıştırma değil)
std::pair<int, int> shuffleSource(E e, int off);

// İki sabitle tamsayı işlemi; ok: tanımlı mı (sıfıra bölme gibi)
inline u64 evalBin(Op o, int s, u64 a, u64 b, bool& ok) {
  const u64 m = maskOf(s);
  const int w = s * 8;
  a &= m, b &= m;
  i64 sa = signExt(a, s), sb = signExt(b, s);
  switch (o) {
    case Op::Add: return (a + b) & m;
    case Op::Sub: return (a - b) & m;
    case Op::Mul: return (a * b) & m;
    case Op::And: return a & b;
    case Op::Or: return a | b;
    case Op::Xor: return a ^ b;
    case Op::Shl: return b >= (u64)w ? 0 : (a << b) & m;
    case Op::Shr: return b >= (u64)w ? 0 : a >> b;
    case Op::Sar: return (u64)(sa >> std::min<u64>(b, w - 1)) & m;
    case Op::Rol: b %= w; return b ? ((a << b) | (a >> (w - b))) & m : a;
    case Op::Ror: b %= w; return b ? ((a >> b) | (a << (w - b))) & m : a;
    case Op::UDiv: ok = b != 0; return ok ? a / b : 0;
    case Op::UMod: ok = b != 0; return ok ? a % b : 0;
    case Op::SDiv: ok = b != 0 && !(sb == -1 && a == (m >> 1) + 1); return ok ? (u64)(sa / sb) & m : 0;
    case Op::SMod: ok = b != 0 && !(sb == -1 && a == (m >> 1) + 1); return ok ? (u64)(sa % sb) & m : 0;
    case Op::MulHU: return s == 8 ? __umulh(a, b) : (a * b) >> w;
    case Op::MulHS: return s == 8 ? (u64)__mulh((i64)a, (i64)b) : (u64)((sa * sb) >> w) & m;
    default: ok = false; return 0;
  }
}
inline bool evalCmp(Op o, int s, u64 a, u64 b) {
  i64 sa = signExt(a, s), sb = signExt(b, s);
  switch (o) {
    case Op::Eq: return a == b;
    case Op::Ne: return a != b;
    case Op::ULt: return a < b;
    case Op::ULe: return a <= b;
    case Op::SLt: return sa < sb;
    default: return sa <= sb;
  }
}

// Yazmaç değişkenlerini kurar: vars[0..kRegs); xs: xmm değişkenlerinin genişliği
void initRegs(Func& f, int xs);

// Tek tek komutları ara dile çevirir (sanal kod çözücü için). Deyimler ve geçici değişkenler kendi Func'ında yaşar.
class InsnLifter {
 public:
  InsnLifter(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, int xs);
  ~InsnLifter();
  Func& func();
  // fp: x87 yığın derinliği (girişte ve çıkışta); dead: ardından akış sürmez
  std::vector<Stmt*> insn(const x86::Insn& in, int& fp, bool& dead);
  // pushed: x86'da çağrıdan önce yığına konmuş sözcükler, son konan en sonda (bilinmeyen değer: nullopt).
  // Dönüş: gerçek bir çağrı mı (derleyici yardımcılarının kendisi yerine işi üretilir)
  bool call(const x86::Insn& in, bool tail, std::vector<std::optional<i64>> pushed, int& fp, std::vector<Stmt*>& st, bool& dead);
  void teach(u64 func, const Signature& s);  // bu fonksiyona yapılan çağrılarda kullanılacak imza

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

// Adımlar
bool lift(Func& f, std::string& err);      // komutlar -> bloklar (yazmaçlar vars[0..kRegs))
extern thread_local double devirtSeconds;  // 0 değilse bu iş parçacığında sanal çözümün süre sınırı (sn)
bool devirtualize(Func& f, std::string& err);  // sanallaştırılmış ya da mutasyona uğramış kod -> bloklar (lift'in yerine)
bool toSSA(Func& f);                       // yazmaçlar -> tek atamalı değişkenler
void renameVars(Func& f, int lo, int hi);  // birden çok kez atanan geçici değişkenler [lo, hi) -> tek atamalı
void optimize(Func& f);                    // yayılım, yığın değişkenleri, sadeleştirme
std::vector<u8> idleParams(const Func& f);  // optimize() ardından: hiç okunmayan ya da yalnız çağrılanın okumadığı yere geçirilen parametreler
int countNodes(E e, int limit);
bool formatArgs(const std::string& s, bool wide, std::vector<const char*>& out);  // printf biçimi -> tip kodları
int untangle(Func& f, std::unordered_set<u64>& tried);  // karışık matematik (mixed.cpp); dönüş: kısalan ifade sayısı
E fold(Func& f, E e);                      // tek düğüm sadeleştirme (çocukları sade)
E simplify(Func& f, E e);                  // bütün ağaç
bool sameExpr(E a, E b);
bool isBool(E e);
bool pure(E e);                            // yan etkisiz ve bellek okumayan
bool hasLoad(E e);
bool hasEffect(E e);
bool mathIntrin(std::string_view n);        // double alıp double döndüren C matematik fonksiyonu mu
int intrinKind(const char* name);           // 0 saf, 1 bellek/durum okur, 2 etkili
template <class Fn>
void walk(E e, Fn fn) {
  if (!e) return;
  fn(e);
  for (u32 i = 0; i < e->n; i++) walk(e->k[i], fn);
}
std::string dump(const Func& f);           // geliştirirken bakmak için

// Kullanıcının düzenlemeleri (useredit.cpp)
void nameKeys(Func& f);                                       // SSA'dan çıktıktan sonra
std::string regionKey(i64 off);                               // yığın nesnesinin kalıcı adı
const Overrides::Local* userLocal(const Func& f, int v);      // değişkenin düzenlemesi; yoksa nullptr
const Overrides::Local* userRegion(const Func& f, size_t k);  // f.frame[k]

// CFG yardımcıları
struct Dom {
  std::vector<int> rpo, order;  // order[b] = rpo sırası, ulaşılamazsa -1
  std::vector<int> idom;
  std::vector<std::vector<int>> kids;
  std::vector<int> tin, tout;
  bool dominates(int a, int b) const { return tin[(size_t)a] <= tin[(size_t)b] && tout[(size_t)b] <= tout[(size_t)a]; }
};
Dom dominators(const Func& f);

// Tek atamalı ara dilin tutarlılığı: her okunan değişkenin baskın bir tanımı var mı, phi'ler öncüllerle uyumlu mu,
// işlenen boyları tutuyor mu, her düğümün tek sahibi mi var? Sorun yoksa boş.
std::string verify(const Func& f);

// Son aşama: bloklar -> C metni
void emitC(Func& f, Decompiled& out, const DecompileOptions& o);

}  // namespace nester::ir
