// Emülatörün vektör komutları: SSE - SSE4.2, AVX/AVX2'nin sık kullanılan kısmı, AES, SHA, FMA.
#include <immintrin.h>
#include <intrin.h>

#include <bit>
#include <cmath>

#include "emupage.h"

namespace nester {
using namespace x86;
using Vec = Emulator::Vec;

Emulator::Vec Emulator::rv(const Operand& o, int z) {
  Vec v{};
  if (o.isMem()) {
    if (!read(ea(o), v.b, (size_t)(o.size && o.size < z ? o.size : z))) stop(Stop::BadMemory);
  } else if (o.isXmm()) {
    if (o.reg.idx > 15) stop(Stop::Unsupported);
    else std::memcpy(v.b, xmm[o.reg.idx].b, (size_t)std::min(z, 32));
  } else {
    v.q[0] = rd(o, std::min(z, 8));
  }
  return v;
}
void Emulator::wv(const Operand& o, const Vec& v, int z, bool vex) {
  if (stop_ != Stop::None) return;
  if (o.isMem()) {
    if (!write(ea(o), v.b, (size_t)(o.size && o.size < z ? o.size : z))) stop(Stop::BadMemory);
  } else if (o.isXmm()) {
    if (o.reg.idx > 15) {
      stop(Stop::Unsupported);
      return;
    }
    Vec& d = xmm[o.reg.idx];
    std::memcpy(d.b, v.b, (size_t)z);
    if (vex && z < 32) std::memset(d.b + z, 0, (size_t)(32 - z));
  } else if (o.isReg() && o.reg.cls == RC::Mmx) {
    mm[o.reg.idx & 7] = v.q[0];
  } else {
    wr(o, v.q[0]);
  }
}

static bool cmpF(double a, double b, int p) {
  const bool un = std::isnan(a) || std::isnan(b);
  bool v;
  switch (p & 7) {
    case 0: v = !un && a == b; break;
    case 1: v = !un && a < b; break;
    case 2: v = !un && a <= b; break;
    case 3: v = un; break;
    case 4: v = un || a != b; break;
    case 5: v = un || !(a < b); break;
    case 6: v = un || !(a <= b); break;
    default: v = !un; break;
  }
  if (!(p & 8)) return v;
  switch (p & 7) {
    case 0: return un || a == b;
    case 1: return un || a < b;
    case 2: return un || a <= b;
    case 3: return false;
    case 4: return !un && a != b;
    case 5: return !un && a >= b;
    case 6: return !un && a > b;
    default: return true;
  }
}

template <class T>
static T satur(i64 v) {
  const i64 lo = std::numeric_limits<T>::min(), hi = std::numeric_limits<T>::max();
  return (T)std::clamp(v, lo, hi);
}
static i32 toI32(double v) { return v >= -2147483648.0 && v < 2147483648.0 ? (i32)v : INT32_MIN; }
static i64 toI64(double v) { return v >= -9223372036854775808.0 && v < 9223372036854775808.0 ? (i64)v : INT64_MIN; }

struct HostCpu {
  bool aes = false, sha = false, clmul = false;
  HostCpu() {
    int o[4];
    __cpuid(o, 1);
    aes = o[2] >> 25 & 1, clmul = o[2] >> 1 & 1;
    __cpuidex(o, 7, 0);
    sha = o[1] >> 29 & 1;
  }
};

bool Emulator::vec(const Insn& in) {
  static const HostCpu host;
  const Operand &d = in.op[0], &s = in.op[1], &t = in.op[2];
  if (in.mask || in.bcast) return false;
  for (int i = 0; i < in.nops; i++)
    if (in.op[i].isReg() && in.op[i].reg.cls == RC::Zmm) return false;
  const bool v3 = in.vex && in.nops >= 3, v4 = in.vex && in.nops >= 4;
  const bool mmx = d.isReg() && d.reg.cls == RC::Mmx;
  const int z = d.isXmm() ? std::max<int>(16, d.size) : mmx ? 8 : d.size;
  const int imm = in.nops && in.op[in.nops - 1].isImm() ? (int)(in.op[in.nops - 1].imm & 0xFF) : 0;
  auto out = [&](const Vec& v) {
    wv(d, v, z, in.vex);
    return true;
  };
  auto A = [&](bool three) { return rv(three ? s : d, z); };
  auto B = [&](bool three) { return rv(three ? t : s, z); };
  // Skaler işlemler: üst kısım ilk kaynaktan (VEX) ya da hedeften kalır
  auto low = [&](auto v) {
    Vec r = rv(v3 ? s : d, 16);
    std::memcpy(r.b, &v, sizeof v);
    wv(d, r, 16, in.vex);
    return true;
  };
  auto f1 = [&](const Operand& o) { return std::bit_cast<float>((u32)rv(o, 4).d[0]); };
  auto d1 = [&](const Operand& o) { return rv(o, 8).lf[0]; };
  auto scF = [&](auto f) { return low((float)f(f1(v3 ? s : d), f1(v3 ? t : s))); };
  auto scD = [&](auto f) { return low((double)f(d1(v3 ? s : d), d1(v3 ? t : s))); };
  // Paketli: eleman eleman
  auto bin = [&](auto tag, auto f) {
    using T = decltype(tag);
    const Vec a = A(v3), b = B(v3);
    Vec r{};
    const T *x1 = (const T*)a.b, *y1 = (const T*)b.b;
    T* o = (T*)r.b;
    for (int i = 0; i < z / (int)sizeof(T); i++) o[i] = (T)f(x1[i], y1[i]);
    return out(r);
  };
  auto un = [&](auto tag, auto f) {
    using T = decltype(tag);
    const Vec a = rv(s, z);
    Vec r{};
    for (int i = 0; i < z / (int)sizeof(T); i++) ((T*)r.b)[i] = (T)f(((const T*)a.b)[i]);
    return out(r);
  };
  auto shift = [&](auto tag, bool left, bool arith) {
    using T = decltype(tag);
    const int w = (int)sizeof(T) * 8;
    const bool sep = in.nops == 3;
    const Vec a = rv(sep ? s : d, z);
    const Operand& c = sep ? t : s;
    u64 n = c.isImm() ? (u64)c.imm & 0xFF : rv(c, 8).q[0];
    Vec r{};
    for (int i = 0; i < z / (int)sizeof(T); i++) {
      const T v = ((const T*)a.b)[i];
      if (arith) ((T*)r.b)[i] = (T)((std::make_signed_t<T>)v >> (n > (u64)w - 1 ? w - 1 : (int)n));
      else ((T*)r.b)[i] = n >= (u64)w ? T(0) : left ? (T)(v << n) : (T)(v >> n);
    }
    return out(r);
  };
  auto unpack = [&](auto tag, bool high) {
    using T = decltype(tag);
    const Vec a = A(v3), b = B(v3);
    Vec r{};
    const int lane = std::min(z, 16), n = lane / (int)sizeof(T);
    for (int l = 0; l < z; l += lane)
      for (int i = 0; i < n / 2; i++) {
        const int k = i + (high ? n / 2 : 0);
        ((T*)(r.b + l))[i * 2] = ((const T*)(a.b + l))[k];
        ((T*)(r.b + l))[i * 2 + 1] = ((const T*)(b.b + l))[k];
      }
    return out(r);
  };
  auto pack = [&](auto from, auto to) {
    using F = decltype(from);
    using T = decltype(to);
    const Vec a = A(v3), b = B(v3);
    Vec r{};
    const int lane = std::min(z, 16), n = lane / (int)sizeof(F);
    for (int l = 0; l < z; l += lane)
      for (int i = 0; i < n; i++) {
        ((T*)(r.b + l))[i] = satur<T>(((const F*)(a.b + l))[i]);
        ((T*)(r.b + l))[i + n] = satur<T>(((const F*)(b.b + l))[i]);
      }
    return out(r);
  };
  auto widen = [&](auto from, auto to) {
    using F = decltype(from);
    using T = decltype(to);
    const int n = z / (int)sizeof(T);
    const Vec a = rv(s, n * (int)sizeof(F));
    Vec r{};
    for (int i = 0; i < n; i++) ((T*)r.b)[i] = (T)((const F*)a.b)[i];
    return out(r);
  };
  auto horiz = [&](auto tag, auto f) {
    using T = decltype(tag);
    const Vec a = A(v3), b = B(v3);
    Vec r{};
    const int lane = std::min(z, 16), n = lane / (int)sizeof(T);
    for (int l = 0; l < z; l += lane)
      for (int i = 0; i < n / 2; i++) {
        const T *p = (const T*)(a.b + l), *q = (const T*)(b.b + l);
        ((T*)(r.b + l))[i] = (T)f(p[i * 2], p[i * 2 + 1]);
        ((T*)(r.b + l))[i + n / 2] = (T)f(q[i * 2], q[i * 2 + 1]);
      }
    return out(r);
  };
  auto shuffle32 = [&](const Vec& a, const Vec& b) {
    Vec r{};
    for (int l = 0; l < z / 4; l += 4)
      for (int i = 0; i < 4; i++) r.d[l + i] = (i < 2 ? a : b).d[l + (imm >> (i * 2) & 3)];
    return out(r);
  };
  auto ordered = [&](double a, double b) {
    const bool u = std::isnan(a) || std::isnan(b);
    zf = u || a == b, pf = u, cf = u || a < b, of = sf = af = false;
    return true;
  };
  const int rm = mxcsr >> 13 & 3;
  auto minF = [](auto a, auto b) { return a < b ? a : b; };
  auto maxF = [](auto a, auto b) { return a > b ? a : b; };
  auto host2 = [&](bool have, auto f) {
    if (!have || z != 16) return false;
    const Vec a = A(v3), b = B(v3);
    Vec r{};
    _mm_storeu_si128((__m128i*)r.b, f(_mm_loadu_si128((const __m128i*)a.b), _mm_loadu_si128((const __m128i*)b.b)));
    return out(r);
  };

  switch (in.mn) {
    // ---- taşıma ----
    case I_movaps: case I_movups: case I_movapd: case I_movupd: case I_movdqa: case I_movdqu: case I_lddqu: case I_movntdq: case I_movntdqa: case I_movntps: case I_movntpd: case I_movntq:
      return out(rv(s, z));
    case I_movss: case I_movsd: {
      const int n = in.mn == I_movss ? 4 : 8;
      if (d.isMem()) { wr(d, rv(s, n).q[0]); return true; }
      if (s.isMem()) { wv(d, rv(s, n), 16, in.vex); return true; }
      Vec r = rv(v3 ? s : d, 16);
      const Vec b = rv(v3 ? t : s, n);
      std::memcpy(r.b, b.b, (size_t)n);
      wv(d, r, 16, in.vex);
      return true;
    }
    case I_movd: case I_movq: {
      Vec r{};
      r.q[0] = rd(s, std::min<int>(d.isXmm() || mmx ? s.isXmm() || (s.isReg() && s.reg.cls == RC::Mmx) ? 8 : s.size : d.size, 8));
      if (d.isXmm()) wv(d, r, 16, in.vex);
      else wr(d, r.q[0]);
      return true;
    }
    case I_movlps: case I_movlpd:
      if (d.isMem()) wr(d, rv(s, 8).q[0]);
      else {
        Vec r = rv(v3 ? s : d, 16);
        r.q[0] = rv(v3 ? t : s, 8).q[0];
        wv(d, r, 16, in.vex);
      }
      return true;
    case I_movhps: case I_movhpd:
      if (d.isMem()) wr(d, rv(s, 16).q[1]);
      else {
        Vec r = rv(v3 ? s : d, 16);
        r.q[1] = rv(v3 ? t : s, 8).q[0];
        wv(d, r, 16, in.vex);
      }
      return true;
    case I_movhlps: { Vec r = A(v3); r.q[0] = B(v3).q[1]; return out(r); }
    case I_movlhps: { Vec r = A(v3); r.q[1] = B(v3).q[0]; return out(r); }
    case I_movddup: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 8; i += 2) r.q[i] = r.q[i + 1] = a.q[i]; return out(r); }
    case I_movshdup: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 4; i += 2) r.d[i] = r.d[i + 1] = a.d[i + 1]; return out(r); }
    case I_movsldup: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 4; i += 2) r.d[i] = r.d[i + 1] = a.d[i]; return out(r); }
    case I_movmskps: { const int n = std::max<int>(16, s.size); const Vec a = rv(s, n); u64 v = 0; for (int i = 0; i < n / 4; i++) v |= (u64)(a.d[i] >> 31) << i; wr(d, v); return true; }
    case I_movmskpd: { const int n = std::max<int>(16, s.size); const Vec a = rv(s, n); u64 v = 0; for (int i = 0; i < n / 8; i++) v |= (a.q[i] >> 63) << i; wr(d, v); return true; }
    case I_pmovmskb: { const int n = s.reg.cls == RC::Mmx ? 8 : std::max<int>(16, s.size); const Vec a = rv(s, n); u64 v = 0; for (int i = 0; i < n; i++) v |= (u64)(a.b[i] >> 7) << i; wr(d, v); return true; }
    case I_vzeroupper: for (auto& v : xmm) v.q[2] = v.q[3] = 0; return true;
    case I_vzeroall: for (auto& v : xmm) v = {}; return true;

    // ---- skaler ondalık ----
    case I_addss: return scF([](float a, float b) { return a + b; });
    case I_subss: return scF([](float a, float b) { return a - b; });
    case I_mulss: return scF([](float a, float b) { return a * b; });
    case I_divss: return scF([](float a, float b) { return a / b; });
    case I_minss: return scF(minF);
    case I_maxss: return scF(maxF);
    case I_sqrtss: return scF([](float, float b) { return std::sqrt(b); });
    case I_addsd: return scD([](double a, double b) { return a + b; });
    case I_subsd: return scD([](double a, double b) { return a - b; });
    case I_mulsd: return scD([](double a, double b) { return a * b; });
    case I_divsd: return scD([](double a, double b) { return a / b; });
    case I_minsd: return scD(minF);
    case I_maxsd: return scD(maxF);
    case I_sqrtsd: return scD([](double, double b) { return std::sqrt(b); });
    case I_rcpss: case I_rsqrtss: {
      const __m128 v = _mm_set_ss(f1(v3 ? t : s));
      return low(_mm_cvtss_f32(in.mn == I_rcpss ? _mm_rcp_ss(v) : _mm_rsqrt_ss(v)));
    }
    case I_roundss: { const float v = f1(v4 ? t : s); Vec r = rv(v4 ? s : d, 16); r.f[0] = (float)round(v, imm & 4 ? rm : imm); wv(d, r, 16, in.vex); return true; }
    case I_roundsd: { const double v = d1(v4 ? t : s); Vec r = rv(v4 ? s : d, 16); r.lf[0] = round(v, imm & 4 ? rm : imm); wv(d, r, 16, in.vex); return true; }
    case I_cvtsi2ss: { const Operand& o = v3 ? t : s; return low((float)signExt(rd(o), o.size)); }
    case I_cvtsi2sd: { const Operand& o = v3 ? t : s; return low((double)signExt(rd(o), o.size)); }
    case I_cvttss2si: case I_cvtss2si: case I_cvttsd2si: case I_cvtsd2si: {
      double v = in.mn == I_cvttss2si || in.mn == I_cvtss2si ? (double)f1(s) : d1(s);
      if (in.mn == I_cvtss2si || in.mn == I_cvtsd2si) v = round(v, rm);
      wr(d, d.size == 8 ? (u64)toI64(v) : (u64)(u32)toI32(v));
      return true;
    }
    case I_cvtss2sd: return low((double)f1(v3 ? t : s));
    case I_cvtsd2ss: return low((float)d1(v3 ? t : s));
    case I_ucomiss: case I_comiss: { const float a = f1(d); return ordered(a, f1(s)); }
    case I_ucomisd: case I_comisd: { const double a = d1(d); return ordered(a, d1(s)); }
    case I_cmpss: { if (in.nops < 3) return false; const bool v = cmpF(f1(v4 ? s : d), f1(v4 ? t : s), imm); Vec r = rv(v4 ? s : d, 16); r.d[0] = v ? ~0u : 0; wv(d, r, 16, in.vex); return true; }
    case I_cmpsd: { if (in.nops < 3) return false; const bool v = cmpF(d1(v4 ? s : d), d1(v4 ? t : s), imm); Vec r = rv(v4 ? s : d, 16); r.q[0] = v ? ~0ull : 0; wv(d, r, 16, in.vex); return true; }

    // ---- paketli ondalık ----
    case I_addps: return bin(0.0f, [](float a, float b) { return a + b; });
    case I_subps: return bin(0.0f, [](float a, float b) { return a - b; });
    case I_mulps: return bin(0.0f, [](float a, float b) { return a * b; });
    case I_divps: return bin(0.0f, [](float a, float b) { return a / b; });
    case I_minps: return bin(0.0f, minF);
    case I_maxps: return bin(0.0f, maxF);
    case I_addpd: return bin(0.0, [](double a, double b) { return a + b; });
    case I_subpd: return bin(0.0, [](double a, double b) { return a - b; });
    case I_mulpd: return bin(0.0, [](double a, double b) { return a * b; });
    case I_divpd: return bin(0.0, [](double a, double b) { return a / b; });
    case I_minpd: return bin(0.0, minF);
    case I_maxpd: return bin(0.0, maxF);
    case I_sqrtps: return un(0.0f, [](float a) { return std::sqrt(a); });
    case I_sqrtpd: return un(0.0, [](double a) { return std::sqrt(a); });
    case I_rcpps: return un(0.0f, [](float a) { return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(a))); });
    case I_rsqrtps: return un(0.0f, [](float a) { return _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(a))); });
    case I_roundps: return un(0.0f, [&](float a) { return (float)round(a, imm & 4 ? rm : imm); });
    case I_roundpd: return un(0.0, [&](double a) { return round(a, imm & 4 ? rm : imm); });
    case I_haddps: return horiz(0.0f, [](float a, float b) { return a + b; });
    case I_haddpd: return horiz(0.0, [](double a, double b) { return a + b; });
    case I_hsubps: return horiz(0.0f, [](float a, float b) { return a - b; });
    case I_hsubpd: return horiz(0.0, [](double a, double b) { return a - b; });
    case I_addsubps: { const Vec a = A(v3), b = B(v3); Vec r{}; for (int i = 0; i < z / 4; i++) r.f[i] = i & 1 ? a.f[i] + b.f[i] : a.f[i] - b.f[i]; return out(r); }
    case I_addsubpd: { const Vec a = A(v3), b = B(v3); Vec r{}; for (int i = 0; i < z / 8; i++) r.lf[i] = i & 1 ? a.lf[i] + b.lf[i] : a.lf[i] - b.lf[i]; return out(r); }
    case I_cmpps: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int i = 0; i < z / 4; i++) r.d[i] = cmpF(a.f[i], b.f[i], imm) ? ~0u : 0; return out(r); }
    case I_cmppd: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int i = 0; i < z / 8; i++) r.q[i] = cmpF(a.lf[i], b.lf[i], imm) ? ~0ull : 0; return out(r); }
    case I_cvtdq2ps: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 4; i++) r.f[i] = (float)a.sd[i]; return out(r); }
    case I_cvtdq2pd: { const Vec a = rv(s, z / 2); Vec r{}; for (int i = 0; i < z / 8; i++) r.lf[i] = a.sd[i]; return out(r); }
    case I_cvtps2dq: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 4; i++) r.sd[i] = toI32(round(a.f[i], rm)); return out(r); }
    case I_cvttps2dq: { const Vec a = rv(s, z); Vec r{}; for (int i = 0; i < z / 4; i++) r.sd[i] = toI32(a.f[i]); return out(r); }
    case I_cvtps2pd: { const Vec a = rv(s, z / 2); Vec r{}; for (int i = 0; i < z / 8; i++) r.lf[i] = a.f[i]; return out(r); }
    case I_cvtpd2ps: case I_cvtpd2dq: case I_cvttpd2dq: {
      const int n = std::max<int>(16, s.size);
      const Vec a = rv(s, n);
      Vec r{};
      for (int i = 0; i < n / 8; i++) {
        if (in.mn == I_cvtpd2ps) r.f[i] = (float)a.lf[i];
        else r.sd[i] = toI32(in.mn == I_cvtpd2dq ? round(a.lf[i], rm) : a.lf[i]);
      }
      return out(r);
    }
    case I_shufps: { const Vec a = A(v4); return shuffle32(a, B(v4)); }
    case I_shufpd: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int l = 0; l < z / 8; l += 2) r.q[l] = a.q[l + (imm >> l & 1)], r.q[l + 1] = b.q[l + (imm >> (l + 1) & 1)]; return out(r); }
    case I_unpcklps: case I_punpckldq: return unpack(u32{}, false);
    case I_unpckhps: case I_punpckhdq: return unpack(u32{}, true);
    case I_unpcklpd: case I_punpcklqdq: return unpack(u64{}, false);
    case I_unpckhpd: case I_punpckhqdq: return unpack(u64{}, true);
    case I_blendps: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int i = 0; i < z / 4; i++) r.d[i] = (imm >> i & 1 ? b : a).d[i]; return out(r); }
    case I_blendpd: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int i = 0; i < z / 8; i++) r.q[i] = (imm >> i & 1 ? b : a).q[i]; return out(r); }
    case I_pblendw: { const Vec a = A(v4), b = B(v4); Vec r{}; for (int i = 0; i < z / 2; i++) r.w[i] = (imm >> (i & 7) & 1 ? b : a).w[i]; return out(r); }
    case I_blendvps: case I_blendvpd: case I_pblendvb: {
      const Vec a = A(v4), b = B(v4), m = in.nops >= 3 ? rv(in.op[in.nops - 1], z) : xmm[0];
      Vec r{};
      const int n = in.mn == I_blendvps ? 4 : in.mn == I_blendvpd ? 8 : 1;
      for (int i = 0; i < z; i++) r.b[i] = (m.b[i / n * n + n - 1] >> 7 ? b : a).b[i];
      return out(r);
    }
    case I_dpps: case I_dppd: {
      const Vec a = A(v4), b = B(v4);
      Vec r{};
      for (int l = 0; l < z; l += 16) {
        if (in.mn == I_dpps) {
          float p[4], sum;
          for (int i = 0; i < 4; i++) p[i] = imm >> (4 + i) & 1 ? a.f[l / 4 + i] * b.f[l / 4 + i] : 0.0f;
          sum = (p[0] + p[1]) + (p[2] + p[3]);
          for (int i = 0; i < 4; i++) r.f[l / 4 + i] = imm >> i & 1 ? sum : 0.0f;
        } else {
          const double sum = (imm & 16 ? a.lf[l / 8] * b.lf[l / 8] : 0.0) + (imm & 32 ? a.lf[l / 8 + 1] * b.lf[l / 8 + 1] : 0.0);
          for (int i = 0; i < 2; i++) r.lf[l / 8 + i] = imm >> i & 1 ? sum : 0.0;
        }
      }
      return out(r);
    }
    case I_insertps: {
      const Operand& c = v4 ? t : s;
      Vec r = rv(v4 ? s : d, 16);
      const u32 v = c.isMem() ? (u32)rd(c, 4) : rv(c, 16).d[imm >> 6 & 3];
      r.d[imm >> 4 & 3] = v;
      for (int i = 0; i < 4; i++)
        if (imm >> i & 1) r.d[i] = 0;
      return out(r);
    }
    case I_extractps: wr(d, rv(s, 16).d[imm & 3]); return true;

    // ---- mantık ----
    case I_andps: case I_andpd: case I_pand: return bin(u64{}, [](u64 a, u64 b) { return a & b; });
    case I_andnps: case I_andnpd: case I_pandn: return bin(u64{}, [](u64 a, u64 b) { return ~a & b; });
    case I_orps: case I_orpd: case I_por: return bin(u64{}, [](u64 a, u64 b) { return a | b; });
    case I_xorps: case I_xorpd: case I_pxor: case I_vpxord: case I_vpxorq: return bin(u64{}, [](u64 a, u64 b) { return a ^ b; });
    case I_ptest: {
      const int n = std::max<int>(16, d.size);
      const Vec a = rv(d, n), b = rv(s, n);
      bool zz = true, cc = true;
      for (int i = 0; i < n / 8; i++) zz &= !(a.q[i] & b.q[i]), cc &= !(~a.q[i] & b.q[i]);
      zf = zz, cf = cc, of = sf = pf = af = false;
      return true;
    }

    // ---- tam sayı aritmetiği ----
    case I_paddb: return bin(u8{}, [](u8 a, u8 b) { return a + b; });
    case I_paddw: return bin(u16{}, [](u16 a, u16 b) { return a + b; });
    case I_paddd: return bin(u32{}, [](u32 a, u32 b) { return a + b; });
    case I_paddq: return bin(u64{}, [](u64 a, u64 b) { return a + b; });
    case I_psubb: return bin(u8{}, [](u8 a, u8 b) { return a - b; });
    case I_psubw: return bin(u16{}, [](u16 a, u16 b) { return a - b; });
    case I_psubd: return bin(u32{}, [](u32 a, u32 b) { return a - b; });
    case I_psubq: return bin(u64{}, [](u64 a, u64 b) { return a - b; });
    case I_paddsb: return bin(i8{}, [](int a, int b) { return satur<i8>(a + b); });
    case I_paddsw: return bin(i16{}, [](int a, int b) { return satur<i16>(a + b); });
    case I_paddusb: return bin(u8{}, [](int a, int b) { return satur<u8>(a + b); });
    case I_paddusw: return bin(u16{}, [](int a, int b) { return satur<u16>(a + b); });
    case I_psubsb: return bin(i8{}, [](int a, int b) { return satur<i8>(a - b); });
    case I_psubsw: return bin(i16{}, [](int a, int b) { return satur<i16>(a - b); });
    case I_psubusb: return bin(u8{}, [](int a, int b) { return satur<u8>(a - b); });
    case I_psubusw: return bin(u16{}, [](int a, int b) { return satur<u16>(a - b); });
    case I_pavgb: return bin(u8{}, [](int a, int b) { return (a + b + 1) >> 1; });
    case I_pavgw: return bin(u16{}, [](int a, int b) { return (a + b + 1) >> 1; });
    case I_pminsb: return bin(i8{}, minF);
    case I_pminsw: return bin(i16{}, minF);
    case I_pminsd: return bin(i32{}, minF);
    case I_pminub: return bin(u8{}, minF);
    case I_pminuw: return bin(u16{}, minF);
    case I_pminud: return bin(u32{}, minF);
    case I_pmaxsb: return bin(i8{}, maxF);
    case I_pmaxsw: return bin(i16{}, maxF);
    case I_pmaxsd: return bin(i32{}, maxF);
    case I_pmaxub: return bin(u8{}, maxF);
    case I_pmaxuw: return bin(u16{}, maxF);
    case I_pmaxud: return bin(u32{}, maxF);
    case I_pcmpeqb: return bin(u8{}, [](u8 a, u8 b) { return a == b ? 0xFF : 0; });
    case I_pcmpeqw: return bin(u16{}, [](u16 a, u16 b) { return a == b ? 0xFFFF : 0; });
    case I_pcmpeqd: return bin(u32{}, [](u32 a, u32 b) { return a == b ? ~0u : 0; });
    case I_pcmpeqq: return bin(u64{}, [](u64 a, u64 b) { return a == b ? ~0ull : 0; });
    case I_pcmpgtb: return bin(i8{}, [](i8 a, i8 b) { return a > b ? -1 : 0; });
    case I_pcmpgtw: return bin(i16{}, [](i16 a, i16 b) { return a > b ? -1 : 0; });
    case I_pcmpgtd: return bin(i32{}, [](i32 a, i32 b) { return a > b ? -1 : 0; });
    case I_pcmpgtq: return bin(i64{}, [](i64 a, i64 b) { return a > b ? -1 : 0; });
    case I_pmullw: return bin(i16{}, [](int a, int b) { return a * b; });
    case I_pmulld: return bin(u32{}, [](u32 a, u32 b) { return a * b; });
    case I_pmulhw: return bin(i16{}, [](int a, int b) { return (a * b) >> 16; });
    case I_pmulhuw: return bin(u16{}, [](u32 a, u32 b) { return (a * b) >> 16; });
    case I_pmulhrsw: return bin(i16{}, [](int a, int b) { return ((a * b >> 14) + 1) >> 1; });
    case I_pmuludq: return bin(u64{}, [](u64 a, u64 b) { return (a & 0xFFFFFFFF) * (b & 0xFFFFFFFF); });
    case I_pmuldq: return bin(i64{}, [](i64 a, i64 b) { return (i64)(i32)a * (i32)b; });
    case I_pabsb: return un(i8{}, [](int a) { return a < 0 ? -a : a; });
    case I_pabsw: return un(i16{}, [](int a) { return a < 0 ? -a : a; });
    case I_pabsd: return un(i32{}, [](i64 a) { return a < 0 ? -a : a; });
    case I_psignb: return bin(i8{}, [](int a, int b) { return b < 0 ? -a : b ? a : 0; });
    case I_psignw: return bin(i16{}, [](int a, int b) { return b < 0 ? -a : b ? a : 0; });
    case I_psignd: return bin(i32{}, [](i64 a, i64 b) { return b < 0 ? -a : b ? a : 0; });
    case I_phaddw: return horiz(i16{}, [](int a, int b) { return a + b; });
    case I_phaddd: return horiz(i32{}, [](i64 a, i64 b) { return a + b; });
    case I_phaddsw: return horiz(i16{}, [](int a, int b) { return satur<i16>(a + b); });
    case I_phsubw: return horiz(i16{}, [](int a, int b) { return a - b; });
    case I_phsubd: return horiz(i32{}, [](i64 a, i64 b) { return a - b; });
    case I_phsubsw: return horiz(i16{}, [](int a, int b) { return satur<i16>(a - b); });
    case I_pmaddwd: { const Vec a = A(v3), b = B(v3); Vec r{}; for (int i = 0; i < z / 4; i++) r.sd[i] = (i32)((i64)a.sw[i * 2] * b.sw[i * 2] + (i64)a.sw[i * 2 + 1] * b.sw[i * 2 + 1]); return out(r); }
    case I_pmaddubsw: { const Vec a = A(v3), b = B(v3); Vec r{}; for (int i = 0; i < z / 2; i++) r.sw[i] = satur<i16>((i64)a.b[i * 2] * b.sb[i * 2] + (i64)a.b[i * 2 + 1] * b.sb[i * 2 + 1]); return out(r); }
    case I_psadbw: { const Vec a = A(v3), b = B(v3); Vec r{}; for (int i = 0; i < z; i++) r.q[i / 8] += (u64)std::abs(a.b[i] - b.b[i]); return out(r); }
    case I_mpsadbw: {
      const Vec a = A(v4), b = B(v4);
      Vec r{};
      for (int l = 0; l < z; l += 16) {
        const int k = l ? imm >> 3 : imm, ao = (k >> 2 & 1) * 4, bo = (k & 3) * 4;
        for (int i = 0; i < 8; i++)
          for (int j = 0; j < 4; j++) r.w[l / 2 + i] = (u16)(r.w[l / 2 + i] + std::abs(a.b[l + ao + i + j] - b.b[l + bo + j]));
      }
      return out(r);
    }

    // ---- kaydırma ----
    case I_psllw: return shift(u16{}, true, false);
    case I_pslld: return shift(u32{}, true, false);
    case I_psllq: return shift(u64{}, true, false);
    case I_psrlw: return shift(u16{}, false, false);
    case I_psrld: return shift(u32{}, false, false);
    case I_psrlq: return shift(u64{}, false, false);
    case I_psraw: return shift(u16{}, false, true);
    case I_psrad: return shift(u32{}, false, true);
    case I_pslldq: case I_psrldq: {
      const Vec a = rv(in.nops == 3 ? s : d, z);
      Vec r{};
      for (int l = 0; l < z; l += 16)
        for (int i = 0; i < 16; i++) {
          const int k = in.mn == I_pslldq ? i - imm : i + imm;
          r.b[l + i] = k >= 0 && k < 16 ? a.b[l + k] : 0;
        }
      return out(r);
    }
    case I_vpsllvd: return bin(u32{}, [](u32 a, u32 b) { return b > 31 ? 0 : a << b; });
    case I_vpsllvq: return bin(u64{}, [](u64 a, u64 b) { return b > 63 ? 0 : a << b; });
    case I_vpsrlvd: return bin(u32{}, [](u32 a, u32 b) { return b > 31 ? 0 : a >> b; });
    case I_vpsrlvq: return bin(u64{}, [](u64 a, u64 b) { return b > 63 ? 0 : a >> b; });
    case I_vpsravd: return bin(u32{}, [](u32 a, u32 b) { return (i32)a >> (b > 31 ? 31 : b); });

    // ---- yer değiştirme ----
    case I_pshufd: { const Vec a = rv(s, z); return shuffle32(a, a); }
    case I_pshuflw: case I_pshufhw: {
      Vec r = rv(s, z);
      const Vec a = r;
      const int o = in.mn == I_pshufhw ? 4 : 0;
      for (int l = 0; l < z / 2; l += 8)
        for (int i = 0; i < 4; i++) r.w[l + o + i] = a.w[l + o + (imm >> (i * 2) & 3)];
      return out(r);
    }
    case I_pshufb: {
      const Vec a = A(v3), b = B(v3);
      Vec r{};
      const int lane = std::min(z, 16);
      for (int i = 0; i < z; i++) r.b[i] = b.b[i] & 0x80 ? 0 : a.b[i / lane * lane + (b.b[i] & (lane - 1))];
      return out(r);
    }
    case I_palignr: {
      const Vec a = A(v4), b = B(v4);
      Vec r{};
      const int lane = std::min(z, 16);
      for (int l = 0; l < z; l += lane)
        for (int i = 0; i < lane; i++) {
          const int k = i + imm;
          r.b[l + i] = k < lane ? b.b[l + k] : k < lane * 2 ? a.b[l + k - lane] : 0;
        }
      return out(r);
    }
    case I_punpcklbw: return unpack(u8{}, false);
    case I_punpckhbw: return unpack(u8{}, true);
    case I_punpcklwd: return unpack(u16{}, false);
    case I_punpckhwd: return unpack(u16{}, true);
    case I_packsswb: return pack(i16{}, i8{});
    case I_packuswb: return pack(i16{}, u8{});
    case I_packssdw: return pack(i32{}, i16{});
    case I_packusdw: return pack(i32{}, u16{});
    case I_pmovsxbw: return widen(i8{}, i16{});
    case I_pmovsxbd: return widen(i8{}, i32{});
    case I_pmovsxbq: return widen(i8{}, i64{});
    case I_pmovsxwd: return widen(i16{}, i32{});
    case I_pmovsxwq: return widen(i16{}, i64{});
    case I_pmovsxdq: return widen(i32{}, i64{});
    case I_pmovzxbw: return widen(u8{}, u16{});
    case I_pmovzxbd: return widen(u8{}, u32{});
    case I_pmovzxbq: return widen(u8{}, u64{});
    case I_pmovzxwd: return widen(u16{}, u32{});
    case I_pmovzxwq: return widen(u16{}, u64{});
    case I_pmovzxdq: return widen(u32{}, u64{});
    case I_pextrb: wr(d, rv(s, 16).b[imm & 15]); return true;
    case I_pextrw: wr(d, rv(s, 16).w[imm & (s.isReg() && s.reg.cls == RC::Mmx ? 3 : 7)]); return true;
    case I_pextrd: case I_pextrq: {
      const Vec a = rv(s, 16);
      wr(d, in.mn == I_pextrq || in.opsz == 8 ? a.q[imm & 1] : a.d[imm & 3]);
      return true;
    }
    case I_pinsrb: case I_pinsrw: case I_pinsrd: case I_pinsrq: {
      Vec r = rv(v4 ? s : d, 16);
      const int n = in.mn == I_pinsrb ? 1 : in.mn == I_pinsrw ? 2 : in.mn == I_pinsrq || in.opsz == 8 ? 8 : 4;
      const u64 v = rd(v4 ? t : s, n);
      std::memcpy(r.b + ((imm * n) & (mmx ? 7 : 15)), &v, (size_t)n);
      return out(r);
    }
    case I_vbroadcastss: case I_vpbroadcastd: { const u32 v = rv(s, 4).d[0]; Vec r{}; for (int i = 0; i < z / 4; i++) r.d[i] = v; return out(r); }
    case I_vbroadcastsd: case I_vpbroadcastq: { const u64 v = rv(s, 8).q[0]; Vec r{}; for (int i = 0; i < z / 8; i++) r.q[i] = v; return out(r); }
    case I_vpbroadcastb: { const u8 v = rv(s, 1).b[0]; Vec r{}; for (int i = 0; i < z; i++) r.b[i] = v; return out(r); }
    case I_vpbroadcastw: { const u16 v = rv(s, 2).w[0]; Vec r{}; for (int i = 0; i < z / 2; i++) r.w[i] = v; return out(r); }
    case I_vbroadcastf128: case I_vbroadcasti128: { Vec r = rv(s, 16); r.q[2] = r.q[0], r.q[3] = r.q[1]; return out(r); }
    case I_vextractf128: case I_vextracti128: { const Vec a = rv(s, 32); Vec r{}; r.q[0] = a.q[(imm & 1) * 2], r.q[1] = a.q[(imm & 1) * 2 + 1]; wv(d, r, 16, true); return true; }
    case I_vinsertf128: case I_vinserti128: { Vec r = rv(s, 32); const Vec b = rv(t, 16); r.q[(imm & 1) * 2] = b.q[0], r.q[(imm & 1) * 2 + 1] = b.q[1]; return out(r); }
    case I_vperm2f128: case I_vperm2i128: {
      const Vec a = rv(s, 32), b = rv(t, 32);
      Vec r{};
      for (int i = 0; i < 2; i++) {
        const int k = imm >> (i * 4);
        if (k & 8) continue;
        const Vec& f = k & 2 ? b : a;
        r.q[i * 2] = f.q[(k & 1) * 2], r.q[i * 2 + 1] = f.q[(k & 1) * 2 + 1];
      }
      return out(r);
    }
    case I_vpermq: { if (!t.isImm()) return false; const Vec a = rv(s, 32); Vec r{}; for (int i = 0; i < 4; i++) r.q[i] = a.q[imm >> (i * 2) & 3]; return out(r); }
    case I_vpermd: { const Vec k = rv(s, 32), a = rv(t, 32); Vec r{}; for (int i = 0; i < 8; i++) r.d[i] = a.d[k.d[i] & 7]; return out(r); }
    case I_vpermilps: {
      const Vec a = rv(s, z);
      if (t.isImm()) return shuffle32(a, a);
      const Vec k = rv(t, z);
      Vec r{};
      for (int i = 0; i < z / 4; i++) r.d[i] = a.d[(i & ~3) + (k.d[i] & 3)];
      return out(r);
    }
    case I_vpermilpd: {
      const Vec a = rv(s, z), k = t.isImm() ? Vec{} : rv(t, z);
      Vec r{};
      for (int i = 0; i < z / 8; i++) r.q[i] = a.q[(i & ~1) + (t.isImm() ? imm >> i & 1 : (int)(k.q[i] >> 1 & 1))];
      return out(r);
    }

    // ---- şifreleme ----
    case I_aesenc: return host2(host.aes, [](__m128i a, __m128i b) { return _mm_aesenc_si128(a, b); });
    case I_aesenclast: return host2(host.aes, [](__m128i a, __m128i b) { return _mm_aesenclast_si128(a, b); });
    case I_aesdec: return host2(host.aes, [](__m128i a, __m128i b) { return _mm_aesdec_si128(a, b); });
    case I_aesdeclast: return host2(host.aes, [](__m128i a, __m128i b) { return _mm_aesdeclast_si128(a, b); });
    case I_aesimc: return host2(host.aes, [](__m128i, __m128i b) { return _mm_aesimc_si128(b); });
    case I_aeskeygenassist: {
      if (!host.aes) return false;
      // Rcon sonuca yalnız XOR ile girer
      const Vec a = rv(s, 16);
      Vec r{};
      _mm_storeu_si128((__m128i*)r.b, _mm_aeskeygenassist_si128(_mm_loadu_si128((const __m128i*)a.b), 0));
      r.d[1] ^= (u32)imm, r.d[3] ^= (u32)imm;
      return out(r);
    }
    case I_pclmulqdq: {
      const u64 a = A(v4).q[imm & 1], b = B(v4).q[imm >> 4 & 1];
      Vec r{};
      for (int i = 0; i < 64; i++)
        if (b >> i & 1) r.q[0] ^= a << i, r.q[1] ^= i ? a >> (64 - i) : 0;
      return out(r);
    }
    case I_sha256msg1: return host2(host.sha, [](__m128i a, __m128i b) { return _mm_sha256msg1_epu32(a, b); });
    case I_sha256msg2: return host2(host.sha, [](__m128i a, __m128i b) { return _mm_sha256msg2_epu32(a, b); });
    case I_sha256rnds2: { const __m128i k = _mm_loadu_si128((const __m128i*)xmm[0].b); return host2(host.sha, [&](__m128i a, __m128i b) { return _mm_sha256rnds2_epu32(a, b, k); }); }
    case I_sha1nexte: return host2(host.sha, [](__m128i a, __m128i b) { return _mm_sha1nexte_epu32(a, b); });
    case I_sha1msg1: return host2(host.sha, [](__m128i a, __m128i b) { return _mm_sha1msg1_epu32(a, b); });
    case I_sha1msg2: return host2(host.sha, [](__m128i a, __m128i b) { return _mm_sha1msg2_epu32(a, b); });
    case I_sha1rnds4:
      return host2(host.sha, [&](__m128i a, __m128i b) {
        switch (imm & 3) {
          case 0: return _mm_sha1rnds4_epu32(a, b, 0);
          case 1: return _mm_sha1rnds4_epu32(a, b, 1);
          case 2: return _mm_sha1rnds4_epu32(a, b, 2);
          default: return _mm_sha1rnds4_epu32(a, b, 3);
        }
      });
    default: break;
  }
  // vfmadd213sd ve benzerleri
  if (in.mn >= I_vfmadd132ss && in.mn <= I_vfmsub231sd) {
    const std::string n = mnemonicName(in.mn);
    const char o = n[n.find_first_of("123")];
    const bool packed = n[n.size() - 2] == 'p', dbl = n.back() == 'd', negM = n.starts_with("vfnm"), negC = n.starts_with("vfmsub");
    const Vec a = rv(d, z), b = rv(s, z), c = rv(t, z);
    Vec r = a;
    for (int i = 0; i < (packed ? z / (dbl ? 8 : 4) : 1); i++) {
      auto f = [&](auto p, auto q, auto w) {  // 132: a = a * c + b   213: a = b * a + c   231: a = b * c + a
        auto m1 = o == '1' ? p : q, m2 = o == '2' ? p : w, k = o == '1' ? q : o == '2' ? w : p;
        return std::fma(negM ? -m1 : m1, m2, negC ? -k : k);
      };
      if (dbl) r.lf[i] = f(a.lf[i], b.lf[i], c.lf[i]);
      else r.f[i] = f(a.f[i], b.f[i], c.f[i]);
    }
    return out(r);
  }
  return false;
}

}  // namespace nester
