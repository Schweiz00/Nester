// Emülatörün hızlı yolu. Düz akan kod parçaları (doğrudan jmp ve call'lar izlenerek) küçük işlemlere derlenir; sonucu
// okunmayan bayraklar hesaplanmaz. Karşılığı olmayan komutlar ağır yoldaki step() ile yürütülür.
// Parçanın sonunda yazmaçlar, bayraklar ve bellek ağır yolla birebir aynıdır (tests/emu_check "hiz" bunu sınar).
#include "emupage.h"

#include <intrin.h>

namespace nester {
using namespace x86;

namespace {
constexpr size_t kMaxTrace = 128;
constexpr u8 CF = 1, PF = 2, AF = 4, ZF = 8, SF = 16, OF = 32, ALL = 63;
constexpr std::array<bool, 256> kParity = [] {
  std::array<bool, 256> t{};
  for (int i = 0; i < 256; i++) {
    int n = 0;
    for (int k = i; k; k >>= 1) n += k & 1;
    t[(size_t)i] = !(n & 1);
  }
  return t;
}();
constexpr u8 kCond[8] = {OF, CF, ZF, CF | ZF, SF, PF, SF | OF, ZF | SF | OF};

template <int Z>
using T = std::conditional_t<Z == 1, u8, std::conditional_t<Z == 2, u16, std::conditional_t<Z == 4, u32, u64>>>;
template <int Z>
using S = std::make_signed_t<T<Z>>;

enum Alu { Add, Adc, Sub, Sbb, Cmp, And, Or, Xor, Test, kAlu };
enum Una { Not, Neg, Inc, Dec, kUna };
enum Shift { Shl, Shr, Sar, Rol, Ror, Rcl, Rcr, kShift };
enum Bit { Bt, Bts, Btr, Btc, kBit };
enum Form { RR, RI, RM, MR, MI, kForm };
}  // namespace

struct Emulator::Fast {
  using E = Emulator;
  using Fn = Op::Fn;
  enum : u32 { Go, Exit, Leave, Fault, End };  // sürdür, dallandı, sonraki komuttan yeniden başla, hata, parça bitti

  // ---- yazmaç ve bellek ----
  template <int Z>
  static T<Z> r(const E& e, u16 k) { return *(const T<Z>*)((const u8*)e.reg + k); }
  template <int Z>
  static void w(E& e, u16 k, T<Z> v) {
    if constexpr (Z == 4) *(u64*)((u8*)e.reg + k) = v;
    else *(T<Z>*)((u8*)e.reg + k) = v;
  }
  static u64 ea(const E& e, const Op& o) {
    const u64 a = r<8>(e, o.base) + (r<8>(e, o.index) << o.shift) + (u64)o.disp;
    return o.narrow ? (u32)a : a;
  }
  template <int Z>
  static bool ld(E& e, u64 va, T<Z>& v) {
    const u64 k = va >> 12;
    const Tlb& t = e.tlb_[k & (kTlb - 1)];
    const size_t at = va & 4095;
    if (t.tag == k && at <= 4096 - Z) return std::memcpy(&v, t.p->b + at, Z), true;
    if (e.read(va, &v, Z)) return true;
    return e.stop(Stop::BadMemory);
  }
  template <int Z>
  static u32 st(E& e, u64 va, T<Z> v) {
    const u64 k = va >> 12;
    const Tlb& t = e.tlb_[k & (kTlb - 1)];
    const size_t at = va & 4095;
    if (t.tag == k && at <= 4096 - Z) {
      Page& p = *t.p;
      std::memcpy(p.b + at, &v, Z);
      const size_t b = at & 63;
      constexpr u64 m = Z == 8 ? 0xFF : (1u << Z) - 1;
      p.mark[at >> 6] |= m << b;
      if constexpr (Z > 1)
        if (b + Z > 64) p.mark[(at >> 6) + 1] |= m >> (64 - b);
      p.dirty = true;
      if (p.code & Page::lines(at, Z)) return p.ver++, p.code = 0, e.codeVer_++, Leave;
      return Go;
    }
    const u32 was = e.codeVer_;
    if (!e.write(va, &v, Z)) return e.stop(Stop::BadMemory), Fault;
    return e.codeVer_ != was ? Leave : Go;
  }

  // ---- bayraklar ----
  template <int Z>
  static void szp(E& e, T<Z> v) { e.zf = !v, e.sf = (S<Z>)v < 0, e.pf = kParity[(u8)v]; }
  template <int C>
  static bool cc(const E& e) {
    bool v;
    if constexpr (C >> 1 == 0) v = e.of;
    else if constexpr (C >> 1 == 1) v = e.cf;
    else if constexpr (C >> 1 == 2) v = e.zf;
    else if constexpr (C >> 1 == 3) v = e.cf | e.zf;
    else if constexpr (C >> 1 == 4) v = e.sf;
    else if constexpr (C >> 1 == 5) v = e.pf;
    else if constexpr (C >> 1 == 6) v = e.sf != e.of;
    else v = e.zf | (e.sf != e.of);
    return v != (bool)(C & 1);
  }
  template <int K, int Z, bool F>
  static T<Z> alu(E& e, T<Z> a, T<Z> b) {
    using V = T<Z>;
    constexpr int top = Z * 8 - 1;
    V v;
    if constexpr (K == Add || K == Adc) {
      const bool c = K == Adc && e.cf;
      v = (V)(a + b + c);
      if constexpr (F) e.cf = c ? v <= a : v < a, e.of = ((a ^ v) & (b ^ v)) >> top & 1, e.af = (a ^ b ^ v) >> 4 & 1;
    } else if constexpr (K == Sub || K == Sbb || K == Cmp) {
      const bool c = K == Sbb && e.cf;
      v = (V)(a - b - c);
      if constexpr (F) e.cf = c ? a <= b : a < b, e.of = ((a ^ b) & (a ^ v)) >> top & 1, e.af = (a ^ b ^ v) >> 4 & 1;
    } else {
      v = K == Or ? (V)(a | b) : K == Xor ? (V)(a ^ b) : (V)(a & b);
      if constexpr (F) e.cf = e.of = e.af = false;
    }
    if constexpr (F) szp<Z>(e, v);
    return v;
  }

  // ---- komutlar ----
  static u32 nop(E&, const Op&) { return Go; }
  static u32 end(E& e, const Op& o) { return e.ip = o.imm, End; }

  template <int Z, int M>
  static u32 mov(E& e, const Op& o) {
    if constexpr (M == RR) return w<Z>(e, o.d, r<Z>(e, o.s)), Go;
    if constexpr (M == RI) return w<Z>(e, o.d, (T<Z>)o.imm), Go;
    if constexpr (M == RM) {
      T<Z> v;
      if (!ld<Z>(e, ea(e, o), v)) return Fault;
      return w<Z>(e, o.d, v), Go;
    }
    if constexpr (M == MR) return st<Z>(e, ea(e, o), r<Z>(e, o.s));
    if constexpr (M == MI) return st<Z>(e, ea(e, o), (T<Z>)o.imm);
  }
  template <int Z, int Q, bool Sign, bool Mem>
  static u32 ext(E& e, const Op& o) {
    T<Q> v;
    if constexpr (Mem) {
      if (!ld<Q>(e, ea(e, o), v)) return Fault;
    } else v = r<Q>(e, o.s);
    if constexpr (Sign) w<Z>(e, o.d, (T<Z>)(S<Z>)(S<Q>)v);
    else w<Z>(e, o.d, (T<Z>)v);
    return Go;
  }
  template <int Z>
  static u32 lea(E& e, const Op& o) { return w<Z>(e, o.d, (T<Z>)ea(e, o)), Go; }

  template <int P>
  static u32 push(E& e, T<P> v) {
    const u64 sp = (T<P>)(e.reg[RSP] - P);
    const u32 k = st<P>(e, sp, v);
    if (k != Fault) e.reg[RSP] = sp;
    return k;
  }
  template <int P>
  static u32 pushR(E& e, const Op& o) { return push<P>(e, r<P>(e, o.d)); }
  template <int P>
  static u32 pushI(E& e, const Op& o) { return push<P>(e, (T<P>)o.imm); }
  template <int P>
  static u32 pushM(E& e, const Op& o) {
    T<P> v;
    return ld<P>(e, ea(e, o), v) ? push<P>(e, v) : (u32)Fault;
  }
  template <int P>
  static u32 pushF(E& e, const Op&) { return push<P>(e, (T<P>)e.flags()); }
  template <int P>
  static u32 popR(E& e, const Op& o) {
    T<P> v;
    if (!ld<P>(e, e.reg[RSP], v)) return Fault;
    e.reg[RSP] = (T<P>)(e.reg[RSP] + P);
    return w<P>(e, o.d, v), Go;
  }
  template <int P>
  static u32 popM(E& e, const Op& o) {
    T<P> v;
    const u64 sp = e.reg[RSP];
    if (!ld<P>(e, sp, v)) return Fault;
    e.reg[RSP] = (T<P>)(sp + P);  // adres artmış yığın işaretçisiyle hesaplanır
    const u32 k = st<P>(e, ea(e, o), v);
    if (k == Fault) e.reg[RSP] = sp;
    return k;
  }
  template <int P>
  static u32 popF(E& e, const Op&) {
    T<P> v;
    if (!ld<P>(e, e.reg[RSP], v)) return Fault;
    e.reg[RSP] = (T<P>)(e.reg[RSP] + P);
    e.setFlags(v);
    if (v >> 8 & 1) return e.trap_ = true, Leave;
    return Go;
  }
  template <int P>
  static u32 leave(E& e, const Op&) {
    T<P> v;
    if (!ld<P>(e, e.reg[RBP], v)) return Fault;
    e.reg[RSP] = (T<P>)(e.reg[RBP] + P), e.reg[RBP] = v;
    return Go;
  }

  template <int K, int Z, int M, bool F>
  static u32 aluOp(E& e, const Op& o) {
    T<Z> a, b;
    u64 va = 0;
    if constexpr (M == RR || M == RI || M == RM) a = r<Z>(e, o.d);
    else if (va = ea(e, o); !ld<Z>(e, va, a)) return Fault;
    if constexpr (M == RR || M == MR) b = r<Z>(e, o.s);
    else if constexpr (M == RI || M == MI) b = (T<Z>)o.imm;
    else if (!ld<Z>(e, ea(e, o), b)) return Fault;
    const T<Z> v = alu<K, Z, F>(e, a, b);
    if constexpr (K == Cmp || K == Test) return Go;
    else if constexpr (M == MR || M == MI) return st<Z>(e, va, v);
    else return w<Z>(e, o.d, v), Go;
  }
  template <int K, int Z, bool Mem, bool F>
  static u32 una(E& e, const Op& o) {
    T<Z> a, v;
    u64 va = 0;
    if constexpr (Mem) {
      if (va = ea(e, o); !ld<Z>(e, va, a)) return Fault;
    } else a = r<Z>(e, o.d);
    if constexpr (K == Not) v = (T<Z>)~a;
    else if constexpr (K == Neg) v = alu<Sub, Z, F>(e, 0, a);
    else {
      const bool c = e.cf;
      v = alu<K == Inc ? (int)Add : (int)Sub, Z, F>(e, a, 1);
      if constexpr (F) e.cf = c;
    }
    if constexpr (Mem) return st<Z>(e, va, v);
    else return w<Z>(e, o.d, v), Go;
  }
  template <int K, int Z, bool Cl, bool F>
  static u32 shift(E& e, const Op& o) {
    constexpr u32 bits = Z * 8;
    const u32 n = (Cl ? (u8)e.reg[RCX] : (u8)o.imm) & (Z == 8 ? 63 : 31);
    const u64 a = r<Z>(e, o.d);
    if (!n) {
      if constexpr (Z == 4) w<Z>(e, o.d, (T<Z>)a);
      return Go;
    }
    u64 v;
    if constexpr (K == Shl) {
      v = a << n;
      if constexpr (F) e.cf = n <= bits && (a >> (bits - n) & 1), e.of = (bool)(v >> (bits - 1) & 1) != e.cf;
    } else if constexpr (K == Shr) {
      v = a >> n;
      if constexpr (F) e.cf = a >> (n - 1) & 1, e.of = a >> (bits - 1) & 1;
    } else if constexpr (K == Sar) {
      const i64 q = (S<Z>)a;
      v = (u64)(q >> n);
      if constexpr (F) e.cf = q >> (n - 1) & 1, e.of = false;
    } else if constexpr (K == Rol || K == Ror) {
      const T<Z> q = (T<Z>)a;
      if constexpr (K == Rol) {
        v = std::rotl(q, (int)(n % bits));
        if constexpr (F) e.cf = v & 1, e.of = (bool)(v >> (bits - 1) & 1) != e.cf;
      } else {
        v = std::rotr(q, (int)(n % bits));
        if constexpr (F) e.cf = v >> (bits - 1) & 1, e.of = (v >> (bits - 1) & 1) != (v >> (bits - 2) & 1);
      }
      return w<Z>(e, o.d, (T<Z>)v), Go;
    } else {
      const u32 k = n % (bits + 1);
      if (!k) return Go;
      const u64 c = e.cf;
      if constexpr (K == Rcl) {
        v = (k == 64 ? 0 : a << k) | c << (k - 1) | (k == 1 ? 0 : a >> (bits + 1 - k));
        e.cf = a >> (bits - k) & 1;
        if constexpr (F) e.of = (bool)(v >> (bits - 1) & 1) != e.cf;
      } else {
        v = (k == 64 ? 0 : a >> k) | c << (bits - k) | (k == 1 ? 0 : a << (bits + 1 - k));
        e.cf = a >> (k - 1) & 1;
        if constexpr (F) e.of = (v >> (bits - 1) & 1) != (v >> (bits - 2) & 1);
      }
      return w<Z>(e, o.d, (T<Z>)v), Go;
    }
    if constexpr (F) szp<Z>(e, (T<Z>)v);
    return w<Z>(e, o.d, (T<Z>)v), Go;
  }
  template <bool Left, int Z, bool Cl, bool F>
  static u32 pair(E& e, const Op& o) {  // shld / shrd
    constexpr u32 bits = Z * 8;
    const u32 n = (Cl ? (u8)e.reg[RCX] : (u8)o.imm) & (Z == 8 ? 63 : 31);
    const T<Z> a = r<Z>(e, o.d), b = r<Z>(e, o.s);
    if (!n) return w<Z>(e, o.d, a), Go;
    const T<Z> v = Left ? (T<Z>)(a << n | b >> (bits - n)) : (T<Z>)(a >> n | b << (bits - n));
    if constexpr (F) e.cf = Left ? a >> (bits - n) & 1 : a >> (n - 1) & 1, e.of = (a ^ v) >> (bits - 1) & 1, szp<Z>(e, v);
    return w<Z>(e, o.d, v), Go;
  }
  template <int K, int Z, bool Im>
  static u32 bit(E& e, const Op& o) {
    const T<Z> a = r<Z>(e, o.d), b = (T<Z>)((T<Z>)1 << ((Im ? (u32)o.imm : (u32)r<Z>(e, o.s)) & (Z * 8 - 1)));
    e.cf = (a & b) != 0;
    if constexpr (K == Bts) w<Z>(e, o.d, (T<Z>)(a | b));
    if constexpr (K == Btr) w<Z>(e, o.d, (T<Z>)(a & ~b));
    if constexpr (K == Btc) w<Z>(e, o.d, (T<Z>)(a ^ b));
    return Go;
  }
  template <int Z, bool Mem>
  static u32 xchg(E& e, const Op& o) {
    const T<Z> b = r<Z>(e, o.s);
    if constexpr (Mem) {
      T<Z> a;
      const u64 va = ea(e, o);
      if (!ld<Z>(e, va, a)) return Fault;
      const u32 k = st<Z>(e, va, b);
      if (k != Fault) w<Z>(e, o.s, a);
      return k;
    } else {
      const T<Z> a = r<Z>(e, o.d);
      return w<Z>(e, o.d, b), w<Z>(e, o.s, a), Go;
    }
  }
  template <int Z>
  static u32 swap(E& e, const Op& o) {
    if constexpr (Z == 8) w<8>(e, o.d, _byteswap_uint64(r<8>(e, o.d)));
    else w<4>(e, o.d, _byteswap_ulong(r<4>(e, o.d)));
    return Go;
  }
  template <int Z, int M, bool F>  // M: RR iki işlenen, RM bellekten; o.cc: üçüncü işlenen sabit
  static u32 imul(E& e, const Op& o) {
    T<Z> a, b;
    if constexpr (M == RM) {
      if (!ld<Z>(e, ea(e, o), a)) return Fault;
    } else a = r<Z>(e, o.s);
    b = o.cc ? (T<Z>)o.imm : r<Z>(e, o.d);
    i64 hi;
    const i64 lo = _mul128((S<Z>)a, (S<Z>)b, &hi);
    if constexpr (F) e.cf = e.of = Z == 8 ? hi != lo >> 63 : lo != (S<Z>)lo, szp<Z>(e, (T<Z>)lo);
    return w<Z>(e, o.d, (T<Z>)lo), Go;
  }
  template <int C>
  static u32 setcc(E& e, const Op& o) { return w<1>(e, o.d, (u8)cc<C>(e)), Go; }
  template <int C, int Z, bool Mem>
  static u32 cmov(E& e, const Op& o) {
    T<Z> v;
    if constexpr (Mem) {
      if (!ld<Z>(e, ea(e, o), v)) return Fault;
    } else v = r<Z>(e, o.s);
    return w<Z>(e, o.d, cc<C>(e) ? v : r<Z>(e, o.d)), Go;
  }
  template <int K>
  static u32 carry(E& e, const Op&) { return e.cf = K == 0 ? false : K == 1 ? true : !e.cf, Go; }
  template <bool V>
  static u32 direction(E& e, const Op&) { return e.df = V, Go; }
  template <int Z>
  static u32 widen(E& e, const Op&) { return w<Z>(e, 0, (T<Z>)(S<Z>)(S<Z / 2>)r<Z / 2>(e, 0)), Go; }
  template <int Z>
  static u32 spread(E& e, const Op&) { return w<Z>(e, RDX * 8, (T<Z>)((S<Z>)r<Z>(e, 0) >> (Z * 8 - 1))), Go; }

  // ---- dallar ----
  static u32 jump(E& e, const Op& o) { return e.ip = o.imm, Exit; }
  template <int P>
  static u32 jumpR(E& e, const Op& o) { return e.ip = r<P>(e, o.d), Exit; }
  template <int P>
  static u32 jumpM(E& e, const Op& o) {
    T<P> v;
    if (!ld<P>(e, ea(e, o), v)) return Fault;
    return e.ip = v, Exit;
  }
  template <int C>
  static u32 jcc(E& e, const Op& o) { return e.ip = cc<C>(e) ? o.imm : (u64)o.disp, Exit; }
  template <int P, int M>  // RI: hedef sabit, dönüş adresi disp'te; RR ve RM: dönüş adresi imm'de
  static u32 call(E& e, const Op& o) {
    T<P> to = (T<P>)o.imm;
    if constexpr (M == RR) to = r<P>(e, o.d);
    if constexpr (M == RM)
      if (!ld<P>(e, ea(e, o), to)) return Fault;
    if (push<P>(e, (T<P>)(M == RI ? (u64)o.disp : o.imm)) == Fault) return Fault;
    return e.ip = to, Exit;
  }
  template <int P>
  static u32 ret(E& e, const Op& o) {
    T<P> v;
    if (!ld<P>(e, e.reg[RSP], v)) return Fault;
    e.reg[RSP] = (T<P>)(e.reg[RSP] + P + o.imm);
    return e.ip = v, Exit;
  }

  // ---- ağır yol ----
  static u32 slow(E& e, const Op& o) {
    const Insn& in = *o.in;
    const u64 base = e.base_, was = base + o.k + 1;
    const u32 epoch = e.epoch_, ver = e.codeVer_;
    e.count = was, e.ip = in.next(), e.adsz_ = in.adsz;
    const bool undo = e.onFault && !in.rep && !in.repne;
    u64 old[16];
    if (undo) std::memcpy(old, e.reg, sizeof old);
    if (!e.step(in) && e.stop_ == Stop::None) e.stop(Stop::Unsupported, fullMnemonic(in));
    e.base_ = base + (e.count - was);  // rep'li komutlar ve geri çağrılar sayacı kendileri ilerletir
    if (e.stop_ != Stop::None) {
      if (undo && e.stop_ == Stop::BadMemory) std::memcpy(e.reg, old, sizeof old);
      return Fault;
    }
    if (e.ip != in.next()) return Exit;
    return e.trap_ || e.flush_ || e.epoch_ != epoch || e.codeVer_ != ver ? Leave : Go;
  }

  // ---- derleme ----
  struct Draft {
    Op o;
    Fn bare = nullptr;             // bayraksız biçimi
    u8 uses = 0, must = 0, may = 0;  // okuduğu, kesin yazdığı, yazabileceği bayraklar
  };
  template <int N, class F>
  static Fn pick(int v, F f) {
    Fn q = nullptr;
    [&]<int... I>(std::integer_sequence<int, I...>) { ((v == I ? (void)(q = f.template operator()<I>()) : (void)0), ...); }(std::make_integer_sequence<int, N>{});
    return q;
  }
  template <class F>
  static Fn sized(int z, F f) {
    switch (z) {
      case 1: return f.template operator()<1>();
      case 2: return f.template operator()<2>();
      case 4: return f.template operator()<4>();
      case 8: return f.template operator()<8>();
      default: return nullptr;
    }
  }
  template <class F>
  static Fn wide(int z, F f) {  // yalnız 32 ve 64 bit
    return z == 4 ? f.template operator()<4>() : z == 8 ? f.template operator()<8>() : nullptr;
  }

  static bool make(E& e, const Insn& in, Draft& q);
};

// Komutun hızlı karşılığını kurar; yoksa false
bool Emulator::Fast::make(E& e, const Insn& in, Draft& q) {
  const Operand &d = in.op[0], &s = in.op[1], &t = in.op[2];
  Op& o = q.o;
  const int P = e.ptr();
  const int z = std::min<int>(d.size ? d.size : in.opsz, 8);
  const bool x64 = e.x64_;
  o.base = o.index = (u16)((const u8*)&e.none_ - (const u8*)e.reg);
  auto gpr = [](const Operand& p) { return p.type == OT::Reg && (p.reg.cls == RC::Gpr || (p.reg.cls == RC::GprHi && p.size == 1)); };
  auto off = [](const Operand& p) { return (u16)(p.reg.cls == RC::GprHi ? (p.reg.idx & 3) * 8 + 1 : (p.reg.idx & 15) * 8); };
  // Bellek işleneni: fs/gs'li ve 16 bit adresli olanlar ağır yola
  auto mem = [&](const Operand& p) {
    if (!p.isMem() || (p.seg == SegFS || p.seg == SegGS) || in.adsz == 2) return false;
    o.narrow = !x64;
    if (p.absMem()) o.disp = p.imm;
    else {
      o.narrow |= in.adsz < 8;
      o.disp = p.disp;
      if (p.base.cls == RC::Gpr) o.base = (u16)((p.base.idx & 15) * 8);
      else if (p.base) return false;
      if (p.index.cls == RC::Gpr) o.index = (u16)((p.index.idx & 15) * 8), o.shift = (u8)std::countr_zero((u32)p.scale);
      else if (p.index) return false;
    }
    return true;
  };
  // İki işlenenli biçim; -1: hızlı karşılığı yok
  auto form = [&](const Operand& a, const Operand& b) {
    if (gpr(a)) {
      o.d = off(a);
      if (gpr(b)) return o.s = off(b), (int)RR;
      if (b.isImm()) return o.imm = (u64)b.imm, (int)RI;
      return mem(b) ? (int)RM : -1;
    }
    if (!mem(a)) return -1;
    if (gpr(b)) return o.s = off(b), (int)MR;
    if (b.isImm()) return o.imm = (u64)b.imm, (int)MI;
    return -1;
  };
  auto both = [&](auto f) { o.fn = f.template operator()<true>(), q.bare = f.template operator()<false>(); return o.fn != nullptr; };
  auto one = [&](Fn f) { return o.fn = f, f != nullptr; };

  switch (in.mn) {
    case I_nop: case I_endbr32: case I_endbr64: case I_pause: case I_prefetch: case I_prefetchnta: case I_prefetcht0: case I_prefetcht1: case I_prefetcht2: case I_prefetchw:
    case I_lfence: case I_mfence: case I_sfence: case I_wait: case I_emms: return one(nop);
    case I_mov: {
      const int m = form(d, s);
      if (m < 0) return false;
      return one(sized(z, [&]<int Z>() { return pick<kForm>(m, [&]<int M>() -> Fn { return &mov<Z, M>; }); }));
    }
    case I_movzx: case I_movsx: case I_movsxd: {
      if (!gpr(d) || z == 1 || s.size > z || (s.size != 1 && s.size != 2 && s.size != 4)) return false;
      o.d = off(d);
      const bool m = s.isMem(), g = in.mn != I_movzx;
      if (m ? !mem(s) : !gpr(s)) return false;
      if (!m) o.s = off(s);
      return one(sized(z, [&]<int Z>() -> Fn {
        return sized(s.size, [&]<int Q>() -> Fn {
          if constexpr (Q < Z || (Q == 4 && Z == 4)) return g ? (m ? &ext<Z, Q, true, true> : &ext<Z, Q, true, false>) : (m ? &ext<Z, Q, false, true> : &ext<Z, Q, false, false>);
          else return nullptr;
        });
      }));
    }
    case I_lea: {
      if (!gpr(d) || !s.isMem() || in.adsz == 2 || z == 1) return false;
      Operand p = s;
      p.seg = SegNone;
      if (!mem(p)) return false;
      o.d = off(d);
      return one(sized(z, [&]<int Z>() -> Fn { return &lea<Z>; }));
    }
    case I_push:
      if (in.opsz == 2) return false;
      if (d.isImm()) return o.imm = (u64)d.imm, one(x64 ? &pushI<8> : &pushI<4>);
      if (d.size != P) return false;
      if (gpr(d)) return o.d = off(d), one(x64 ? &pushR<8> : &pushR<4>);
      return mem(d) && one(x64 ? &pushM<8> : &pushM<4>);
    case I_pop:
      if (d.size != P) return false;
      if (gpr(d)) return o.d = off(d), one(x64 ? &popR<8> : &popR<4>);
      return mem(d) && one(x64 ? &popM<8> : &popM<4>);
    case I_pushf: q.uses = ALL; return one(x64 ? &pushF<8> : &pushF<4>);
    case I_popf: q.must = ALL; return one(x64 ? &popF<8> : &popF<4>);
    case I_leave: return one(x64 ? &leave<8> : &leave<4>);
    case I_add: case I_adc: case I_sub: case I_sbb: case I_cmp: case I_and: case I_or: case I_xor: case I_test: {
      const int m = form(d, s);
      if (m < 0) return false;
      const int k = in.mn == I_add ? Add : in.mn == I_adc ? Adc : in.mn == I_sub ? Sub : in.mn == I_sbb ? Sbb : in.mn == I_cmp ? Cmp : in.mn == I_and ? And : in.mn == I_or ? Or : in.mn == I_xor ? Xor : Test;
      q.uses = k == Adc || k == Sbb ? CF : 0, q.must = q.may = ALL;
      return both([&]<bool F>() { return pick<kAlu>(k, [&]<int K>() { return sized(z, [&]<int Z>() { return pick<kForm>(m, [&]<int M>() -> Fn { return &aluOp<K, Z, M, F>; }); }); }); });
    }
    case I_not: case I_neg: case I_inc: case I_dec: {
      const bool m = d.isMem();
      if (m ? !mem(d) : !gpr(d)) return false;
      if (!m) o.d = off(d);
      const int k = in.mn == I_not ? Not : in.mn == I_neg ? Neg : in.mn == I_inc ? Inc : Dec;
      if (k == Neg) q.must = q.may = ALL;
      if (k == Inc || k == Dec) q.must = q.may = ALL & ~CF;
      return both([&]<bool F>() { return pick<kUna>(k, [&]<int K>() { return sized(z, [&]<int Z>() -> Fn { return m ? &una<K, Z, true, F> : &una<K, Z, false, F>; }); }); });
    }
    case I_shl: case I_shr: case I_sar: case I_rol: case I_ror: case I_rcl: case I_rcr: {
      if (!gpr(d) || (!s.isImm() && !(gpr(s) && s.reg == Reg{RC::Gpr, RCX}))) return false;
      o.d = off(d), o.imm = (u64)s.imm;
      const bool cl = !s.isImm();
      const int k = in.mn == I_shl ? Shl : in.mn == I_shr ? Shr : in.mn == I_sar ? Sar : in.mn == I_rol ? Rol : in.mn == I_ror ? Ror : in.mn == I_rcl ? Rcl : Rcr;
      const u32 n = (u32)s.imm & (z == 8 ? 63 : 31);
      const bool sure = !cl && (k >= Rcl ? n % ((u32)z * 8 + 1) != 0 : n != 0);
      q.may = k <= Sar ? ALL & ~AF : CF | OF, q.must = sure ? q.may : 0;
      if (k >= Rcl) q.uses = CF, q.may = OF, q.must &= OF;  // elde her iki biçimde de hesaplanır
      return both([&]<bool F>() { return pick<kShift>(k, [&]<int K>() { return sized(z, [&]<int Z>() -> Fn { return cl ? &shift<K, Z, true, F> : &shift<K, Z, false, F>; }); }); });
    }
    case I_shld: case I_shrd: {
      if (!gpr(d) || !gpr(s) || z < 4 || (!t.isImm() && !(gpr(t) && t.reg == Reg{RC::Gpr, RCX}))) return false;
      o.d = off(d), o.s = off(s), o.imm = (u64)t.imm;
      const bool cl = !t.isImm(), left = in.mn == I_shld;
      q.may = ALL & ~AF, q.must = !cl && ((u32)t.imm & (z == 8 ? 63 : 31)) ? q.may : 0;
      return both([&]<bool F>() {
        return wide(z, [&]<int Z>() -> Fn { return left ? (cl ? &pair<true, Z, true, F> : &pair<true, Z, false, F>) : cl ? &pair<false, Z, true, F> : &pair<false, Z, false, F>; });
      });
    }
    case I_bt: case I_bts: case I_btr: case I_btc: {
      if (!gpr(d) || z == 1 || (!s.isImm() && !gpr(s))) return false;
      o.d = off(d);
      const bool im = s.isImm();
      if (im) o.imm = (u64)s.imm;
      else o.s = off(s);
      const int k = in.mn == I_bt ? Bt : in.mn == I_bts ? Bts : in.mn == I_btr ? Btr : Btc;
      q.may = q.must = CF;
      return one(pick<kBit>(k, [&]<int K>() { return sized(z, [&]<int Z>() -> Fn { return im ? &bit<K, Z, true> : &bit<K, Z, false>; }); }));
    }
    case I_xchg: {
      const Operand &a = s.isMem() ? s : d, &b = s.isMem() ? d : s;
      if (!gpr(b)) return false;
      const bool m = a.isMem();
      if (m ? !mem(a) : !gpr(a)) return false;
      if (!m) o.d = off(a);
      o.s = off(b);
      return one(sized(z, [&]<int Z>() -> Fn { return m ? &xchg<Z, true> : &xchg<Z, false>; }));
    }
    case I_bswap:
      if (!gpr(d) || z < 4) return false;
      return o.d = off(d), one(z == 8 ? &swap<8> : &swap<4>);
    case I_imul: {
      if (in.nops < 2 || !gpr(d) || z == 1 || (in.nops == 3 && !t.isImm())) return false;
      const bool im = in.nops == 3 || s.isImm();
      const Operand& a = s.isImm() ? d : s;
      const bool m = a.isMem();
      if (m ? !mem(a) : !gpr(a)) return false;
      o.d = off(d), o.cc = im;
      if (!m) o.s = off(a);
      if (im) o.imm = (u64)(in.nops == 3 ? t.imm : s.imm);
      q.may = q.must = ALL & ~AF;
      return both([&]<bool F>() { return sized(z, [&]<int Z>() -> Fn { return m ? &imul<Z, RM, F> : &imul<Z, RR, F>; }); });
    }
    case I_setcc:
      if (!gpr(d)) return false;
      return o.d = off(d), q.uses = kCond[in.cc >> 1 & 7], one(pick<16>(in.cc, [&]<int C>() -> Fn { return &setcc<C>; }));
    case I_cmovcc: {
      const bool m = s.isMem();
      if (!gpr(d) || z == 1 || (m ? !mem(s) : !gpr(s))) return false;
      o.d = off(d), q.uses = kCond[in.cc >> 1 & 7];
      if (!m) o.s = off(s);
      return one(pick<16>(in.cc, [&]<int C>() { return sized(z, [&]<int Z>() -> Fn { return m ? &cmov<C, Z, true> : &cmov<C, Z, false>; }); }));
    }
    case I_clc: q.must = CF; return one(&carry<0>);
    case I_stc: q.must = CF; return one(&carry<1>);
    case I_cmc: q.uses = q.must = CF; return one(&carry<2>);
    case I_cld: return one(&direction<false>);
    case I_std: return one(&direction<true>);
    case I_cbw: return one(in.opsz == 8 ? &widen<8> : in.opsz == 4 ? &widen<4> : &widen<2>);
    case I_cwd: return one(in.opsz == 8 ? &spread<8> : in.opsz == 4 ? &spread<4> : &spread<2>);
    case I_jmp:
      q.uses = ALL;
      if (in.target()) return o.imm = in.target(), one(jump);
      if (d.size != P) return false;
      if (gpr(d)) return o.d = off(d), one(x64 ? &jumpR<8> : &jumpR<4>);
      return mem(d) && one(x64 ? &jumpM<8> : &jumpM<4>);
    case I_jcc: q.uses = ALL; return o.imm = in.target(), o.disp = (i64)in.next(), one(pick<16>(in.cc, [&]<int C>() -> Fn { return &jcc<C>; }));
    case I_call:
      q.uses = ALL;
      if (in.target()) return o.imm = in.target(), o.disp = (i64)in.next(), one(x64 ? &call<8, RI> : &call<4, RI>);
      if (d.size != P) return false;
      o.imm = in.next();
      if (gpr(d)) return o.d = off(d), one(x64 ? &call<8, RR> : &call<4, RR>);
      return mem(d) && one(x64 ? &call<8, RM> : &call<4, RM>);
    case I_ret:
      if (in.opsz == 2) return false;
      q.uses = ALL, o.imm = in.nops ? (u64)d.imm : 0;
      return one(x64 ? &ret<8> : &ret<4>);
    default: return false;
  }
}

bool Emulator::Trace::good(u32 v) {
  if (seen == v) return true;
  for (auto& [p, ver] : pages)
    if (p->ver != ver) return false;
  return seen = v, true;
}

// ip'den başlayan parçayı bulur ya da derler. nullptr: ağır yol yürütsün (ya da geri çağrı durdurdu / ip'yi değiştirdi)
Emulator::Trace* Emulator::trace(u64 at) {
  if (hops_.empty()) hops_.resize(1 << 14);
  Hop& h = hops_[(at ^ at >> 14) & (hops_.size() - 1)];
  if (h.ip == at && h.t->good(codeVer_)) return h.t;
  auto& slot = traces_[at];
  if (!slot || !slot->good(codeVer_)) {
    auto shut = [&](u64 a) { return !prot_.empty() && prot_.count(a >> 12) != 0; };
    if (shut(at)) return nullptr;
    if (onFresh && wasWritten(at)) {
      onFresh(*this, at, last);
      if (stop_ != Stop::None || ip != at) return nullptr;
    }
    thread_local std::vector<Fast::Draft> list;
    list.clear();
    auto n = std::make_unique<Trace>();
    n->base = at;
    auto hold = [&](Page* p, size_t from, size_t len) {
      p->code |= Page::lines(from, len);
      for (auto& q : n->pages)
        if (q.first == p) return;
      n->pages.push_back({p, p->ver});
    };
    u64 a = at;
    bool closed = false, jumped = false;  // jumped: son işlem her durumda dallanır, ardına bitiş konmaz
    while (list.size() < kMaxTrace && !closed) {
      if ((i64)(a - at) != (i32)(a - at) || (a != at && shut(a))) break;
      Page *p = page(a), *p2 = nullptr;
      if (!p) break;
      const size_t o = a & 4095;
      size_t k = std::min<size_t>(16, 4096 - o);
      u8 buf[16];
      std::memcpy(buf, p->b + o, k);
      const size_t here = k;
      if (k < 16 && !shut(a + k) && (p2 = page(a + k)) != nullptr) std::memcpy(buf + k, p2->b, 16 - k), k = 16;
      Insn in;
      if (!decode(buf, k, a, x64_, in)) break;
      hold(p, o, std::min<size_t>(in.len, here));
      if (in.len > here) hold(p2, 0, in.len - here);
      list.emplace_back();
      Fast::Draft& q = list.back();
      q.o.at = (i32)(a - at), q.o.k = (u32)(list.size() - 1);
      u64 next = in.next();
      // Doğrudan dalların hedefi aynı parçada sürdürülür
      const u64 to = in.flow == Flow::Jump || in.flow == Flow::Call ? in.target() : 0;
      const bool follow = to && !(to >= modLow_ && to < modHigh_) && !shut(to) && !(onFresh && wasWritten(to)) && (i64)(to - at) == (i32)(to - at) && list.size() + 1 < kMaxTrace;
      if (follow) {
        if (in.flow == Flow::Call) q.o.imm = next, q.o.fn = x64_ ? &Fast::pushI<8> : &Fast::pushI<4>;
        else q.o.fn = &Fast::nop;
        next = to;
      } else if (Fast::make(*this, in, q)) {
        closed = jumped = in.flow != Flow::Next;
      } else {
        q.o = Op{};
        q.o.at = (i32)(a - at), q.o.k = (u32)(list.size() - 1);
        q.o.fn = &Fast::slow, q.uses = ALL, q.must = q.may = 0, q.bare = nullptr;
        q.o.disp = (i64)n->heavy.size(), n->heavy.push_back(in);
        closed = in.flow != Flow::Next;
      }
      q.o.next = (i32)(next - at);
      a = next;
    }
    if (list.empty()) return nullptr;
    // Sondan başa: yazdığı bayraklar okunmadan eziliyorsa bayraksız biçimi seçilir
    u8 live = ALL;
    for (size_t i = list.size(); i-- > 0;) {
      Fast::Draft& q = list[i];
      if (q.bare && !(live & q.may)) q.o.fn = q.bare;
      live = (u8)((live & ~q.must) | q.uses);
    }
    n->ops.reserve(list.size() + 1);
    for (auto& q : list) {
      if (q.o.fn == &Fast::slow) q.o.in = &n->heavy[(size_t)q.o.disp];
      n->ops.push_back(q.o);
    }
    if (!jumped) {
      Op o{};
      o.fn = &Fast::end, o.imm = a, o.at = o.next = (i32)(a - at);
      n->ops.push_back(o);
    }
    n->seen = codeVer_;
    if (slot && depth_ > 1) oldTraces_.push_back(std::move(slot));  // dıştaki koşu yürütüyor olabilir
    slot = std::move(n);
  }
  h.ip = at, h.t = slot.get();
  return h.t;
}

// Parçayı yürütür. Hata olduysa stop_ kuruludur ve hatalı komutun adresi döner.
u64 Emulator::runTrace(const Trace& t) {
  const Op* const first = t.ops.data();
  const Op* o = first;
  const u64 base = t.base;
  base_ = count;
  u32 r;
  while (!(r = o->fn(*this, *o))) ++o;
  count = base_ + (u64)(o - first) + (r != Fast::End);
  if (r == Fast::Exit) {
    if (ip != base + (u64)(i64)o->next) last = base + (u64)(i64)o->at;
  } else if (r == Fast::Leave) {
    ip = base + (u64)(i64)o->next;
  }
  return base + (u64)(i64)o->at;
}

}  // namespace nester
