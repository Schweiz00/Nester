#include "golang.h"
#include "helpers.h"

#include <bit>
#include <cmath>
#include <map>

#include "nester/emu.h"

namespace nester {
using namespace x86;

namespace {
struct MathFn {
  const char* name;
  double (*one)(double);
  double (*two)(double, double);
};
const MathFn kMath[] = {
    {"sqrt", [](double a) { return std::sqrt(a); }, nullptr}, {"sin", [](double a) { return std::sin(a); }, nullptr}, {"cos", [](double a) { return std::cos(a); }, nullptr},
    {"tan", [](double a) { return std::tan(a); }, nullptr}, {"asin", [](double a) { return std::asin(a); }, nullptr}, {"acos", [](double a) { return std::acos(a); }, nullptr},
    {"atan", [](double a) { return std::atan(a); }, nullptr}, {"exp", [](double a) { return std::exp(a); }, nullptr}, {"log", [](double a) { return std::log(a); }, nullptr},
    {"log10", [](double a) { return std::log10(a); }, nullptr}, {"log2", [](double a) { return std::log2(a); }, nullptr}, {"floor", [](double a) { return std::floor(a); }, nullptr},
    {"ceil", [](double a) { return std::ceil(a); }, nullptr}, {"sinh", [](double a) { return std::sinh(a); }, nullptr}, {"cosh", [](double a) { return std::cosh(a); }, nullptr},
    {"tanh", [](double a) { return std::tanh(a); }, nullptr}, {"pow", nullptr, [](double a, double b) { return std::pow(a, b); }}, {"atan2", nullptr, [](double a, double b) { return std::atan2(a, b); }},
    {"fmod", nullptr, [](double a, double b) { return std::fmod(a, b); }}, {"fabs", [](double a) { return std::fabs(a); }, nullptr}};
}  // namespace

static Helper byName(std::string n) {
  if (n.rfind("j_", 0) == 0) n = n.substr(2);
  size_t k = n.find_first_not_of('_');
  if (k == n.npos) return Helper::None;
  std::string s = n.substr(k);
  static const std::unordered_map<std::string, Helper> m = {
      {"security_check_cookie", Helper::Nop}, {"security_check_cookie@4", Helper::Nop}, {"CheckForDebuggerJustMyCode", Helper::Nop}, {"guard_check_icall", Helper::Nop},
      {"guard_check_icall_nop", Helper::Nop}, {"RTC_CheckEsp", Helper::Nop}, {"RTC_CheckStackVars", Helper::Nop}, {"chkstk", Helper::Chkstk}, {"alloca_probe", Helper::Chkstk},
      {"alloca_probe_16", Helper::Chkstk}, {"alloca_probe_8", Helper::Chkstk}, {"guard_dispatch_icall", Helper::GuardDispatch}, {"guard_xfg_dispatch_icall", Helper::GuardDispatch},
      {"guard_dispatch_icall_nop", Helper::GuardDispatch}, {"SEH_prolog4", Helper::SehProlog}, {"SEH_prolog4_GS", Helper::SehProlog}, {"SEH_prolog", Helper::SehProlog},
      {"EH_prolog", Helper::EhProlog}, {"EH_prolog3", Helper::SehProlog}, {"EH_prolog3_GS", Helper::SehProlog}, {"EH_prolog3_catch", Helper::SehProlog}, {"EH_prolog3_catch_GS", Helper::SehProlog},
      {"SEH_epilog4", Helper::SehEpilog}, {"SEH_epilog4_GS", Helper::SehEpilog}, {"SEH_epilog", Helper::SehEpilog}, {"EH_epilog3", Helper::SehEpilog}, {"EH_epilog3_GS", Helper::SehEpilog},
      {"EH_epilog3_catch", Helper::SehEpilog}, {"EH_epilog3_catch_GS", Helper::SehEpilog}, {"ftol2", Helper::Ftol}, {"ftol2_sse", Helper::Ftol}, {"ftol", Helper::Ftol}, {"ftol3", Helper::Ftol},
      {"alldiv", Helper::LDiv}, {"allrem", Helper::LRem}, {"allmul", Helper::LMul}, {"aulldiv", Helper::ULDiv}, {"aullrem", Helper::ULRem}, {"allshl", Helper::LShl}, {"allshr", Helper::LShr},
      {"aullshr", Helper::ULShr}, {"alldvrm", Helper::LDivRem}, {"aulldvrm", Helper::ULDivRem}, {"ltod3", Helper::LToD}, {"ultod3", Helper::ULToD}, {"dtol3", Helper::DToL}, {"dtoul3", Helper::DToUL},
      {"dtoui3", Helper::DToUI}};
  if (s.starts_with("CI"))
    for (auto& f : kMath)
      if (s.compare(2, s.npos, f.name) == 0) return Helper::MathSt;
  auto it = m.find(s);
  return it == m.end() ? Helper::None : it->second;
}

// Adı bilinmeyen (statik bağlanmış) yardımcıları gövdesinden tanır.
static Helper byBody(const Program& p, const Function& f) {
  if (f.blocks.empty() || f.blocks.size() > 16) return Helper::None;
  const Image& I = *p.img;
  std::vector<Insn> v;
  Insn in;
  for (u64 a = f.va; v.size() < 12 && p.decode(a, in); a = in.next()) {
    v.push_back(in);
    if (in.flow == Flow::Ret) break;
  }
  if (v.empty()) return Helper::None;
  auto mem = [&](const Insn& x, int o, u8 seg) { return x.nops > o && x.op[o].isMem() && x.op[o].seg == seg; };
  // GCC, ___chkstk_ms: push rcx ; push rax ; cmp rax, 1000h ; lea rcx, [rsp+18h]. Yazmaçları korur, yığını çağıran ayırır ("sub rsp, rax")
  if (v.size() > 4 && v[0].mn == I_push && v[1].mn == I_push && v[2].mn == I_cmp && v[2].op[1].isImm() && v[2].op[1].imm == 0x1000 && v[3].mn == I_lea && v[0].op[0].isGpr() &&
      v[0].op[0].reg.idx == RCX && v[1].op[0].isGpr() && v[1].op[0].reg.idx == RAX)
    return I.x64 ? Helper::Chkstk : Helper::Nop;
  if (I.x64) {
    // sub rsp,10h ; mov [rsp],r10 ; mov [rsp+8],r11 ; ... ; gs:[10h]
    if (v[0].mn == I_sub && v[0].op[1].isImm() && v[0].op[1].imm == 0x10)
      for (auto& x : v)
        if (x.mn == I_mov && mem(x, 1, SegGS) && x.op[1].disp == 0x10) return Helper::Chkstk;
    // cmp rcx, [__security_cookie]
    if (v[0].mn == I_cmp && v[0].op[0].isGpr() && v[0].op[0].reg.idx == RCX && v[0].op[1].absMem() && I.securityCookie && (u64)v[0].op[1].imm == I.securityCookie) return Helper::Nop;
    if (v[0].mn == I_jmp && v[0].op[0].isReg() && v[0].op[0].reg.idx == RAX) return Helper::GuardDispatch;
    if (v[0].mn == I_jmp && v[0].op[0].absMem() && I.guardDispatchPtr && (u64)v[0].op[0].imm == I.guardDispatchPtr) return Helper::GuardDispatch;
  } else {
    if (v[0].mn == I_cmp && v[0].op[0].isGpr() && v[0].op[0].reg.idx == RCX && v[0].op[1].absMem() && I.securityCookie && (u64)v[0].op[1].imm == I.securityCookie) return Helper::Nop;
    // push ecx ; lea ecx,[esp+4] ; sub ecx,eax ; sbb eax,eax ; not eax
    if (v.size() > 4 && v[0].mn == I_push && v[1].mn == I_lea && v[2].mn == I_sub && v[3].mn == I_sbb && v[4].mn == I_not) return Helper::Chkstk;
    if (v.size() > 3 && v[0].mn == I_push && v[1].mn == I_cmp && v[1].op[1].isImm() && v[1].op[1].imm == 0x1000 && v[2].mn == I_lea) return Helper::Chkstk;
    // push handler ; push fs:[0] ; mov eax,[esp+10h] ; mov [esp+10h],ebp ; lea ebp,[esp+10h] ; sub esp,eax
    if (v.size() > 5 && v[0].mn == I_push && v[1].mn == I_push && mem(v[1], 0, SegFS)) {
      bool lea = false, sub = false;
      for (auto& x : v) {
        lea |= x.mn == I_lea && x.op[0].reg.idx == RBP;
        sub |= x.mn == I_sub && x.op[0].isGpr() && x.op[0].reg.idx == RSP;
      }
      if (lea && sub) return Helper::SehProlog;
      if (sub && v[2].mn == I_lea) return Helper::SehProlog;
    }
    // mov ecx,[ebp-10h] ; mov fs:[0],ecx ; ... ; mov esp,ebp ; pop ebp ; push ecx ; ret
    if (v[0].mn == I_mov && v[0].op[1].isMem() && v[0].op[1].base.cls == RC::Gpr && v[0].op[1].base.idx == RBP && v.size() > 5 && v[1].mn == I_mov && mem(v[1], 0, SegFS))
      for (size_t i = 2; i + 1 < v.size(); i++)
        if (v[i].mn == I_mov && v[i].op[0].isGpr() && v[i].op[0].reg.idx == RSP && v[i].op[1].isGpr() && v[i].op[1].reg.idx == RBP) return Helper::SehEpilog;
  }
  return Helper::None;
}

Helper classifyHelper(const Program& p, u64 func, i32 import, const Insn& call) {
  const Image& I = *p.img;
  if (import >= 0) return byName(I.imports[(size_t)import].name);
  if (!func) {
    if (call.nops && call.op[0].absMem()) {
      u64 cell = (u64)call.op[0].imm;
      if (I.guardDispatchPtr && cell == I.guardDispatchPtr) return Helper::GuardDispatch;
      if (I.guardCheckPtr && cell == I.guardCheckPtr) return Helper::Nop;
      std::string s = p.symbol(cell);
      if (s.find("guard_dispatch_icall") != s.npos || s.find("guard_xfg_dispatch") != s.npos) return Helper::GuardDispatch;
      if (s.find("guard_check_icall") != s.npos) return Helper::Nop;
    }
    return Helper::None;
  }
  const Function* f = p.functionAt(func);
  if (f && f->helper) return (Helper)f->helper;
  if (f && f->go) return Helper::None;
  if (!f)
    if (const Helper h = go::helperOf(p, func); h != Helper::None) return h;
  std::string s = p.symbol(func);
  if (!s.empty())
    if (Helper h = byName(s); h != Helper::None) return h;
  return Helper::None;
}

i32 cleanedAfter(const Program& p, const Insn& call, u64 end) {
  Insn in;
  u64 a = call.next();
  for (int k = 0; k < 16 && a < end && p.decode(a, in); k++, a = in.next()) {
    if (in.mn == I_add && in.op[0].isGpr() && in.op[0].reg.idx == RSP) return in.op[1].isImm() && in.op[1].imm > 0 ? (i32)in.op[1].imm : -1;
    if (in.flow != Flow::Next || in.mn == I_push || in.mn == I_pop || (regEffects(in, false).write & gprBit(RSP))) return -1;
  }
  return -1;
}

bool fallsInto(const Program& p, const Function&, const Block& b, Insn& in) {
  if (!b.succ.empty() || in.next() != b.end || (in.flow != Flow::Next && in.flow != Flow::Call) || p.functionIndex(b.end) < 0) return false;
  if (in.flow == Flow::Call) {  // çağrıdan dönülüyor mu?
    const int k = in.target() ? p.functionIndex(in.target()) : -1;
    if (k >= 0 ? p.funcs[(size_t)k].noreturn || p.funcs[(size_t)k].thunk : !(b.end & 15)) return false;
  }
  Insn j;
  j.va = in.va, j.len = in.len, j.mn = I_jmp, j.nops = 1, j.flow = Flow::Jump;
  j.op[0].type = OT::Rel, j.op[0].imm = (i64)b.end;
  in = j;
  return true;
}

// ---- davranışından tanıma ----
// Fonksiyon emülatörde birkaç girdiyle çalıştırılır; sonuçlar yalnız bir işleme uyuyorsa fonksiyon odur.
// Adı silinmiş programlarda, başka derleyici sürümlerinde ve değiştirilmiş kopyalarda da işler.
namespace {

struct Prober {
  Emulator e;
  u64 fn = 0;
  explicit Prober(const Image& i) : e(i) {}

  // Yazmaçlar hazırlandıktan sonra çalıştırır; kurallara uymayan (yazmaç bozan, belleğe yazan) fonksiyon elenir
  bool go(std::span<const u64> stack, bool keepBx = true) {
    static const u64 mark[] = {0x11112222, 0x33334444, 0x55556666, 0x77778888};
    static const int kept[] = {RBX, RSI, RDI, RBP};
    for (int i = 0; i < 4; i++) e.reg[kept[i]] = mark[i];
    const u64 sp = e.reg[RSP];
    if (e.call(fn, stack, 4000) != Emulator::Stop::Return) return false;
    for (int i = keepBx ? 0 : 1; i < 4; i++)
      if (e.reg[kept[i]] != mark[i]) return false;
    popped = (i64)(e.reg[RSP] - ((sp - 0x40) & ~0xFull)) + (i64)stack.size() * 4;
    return e.written().empty();
  }
  i64 popped = 0;
  u64 ax() const { return e.reg[RAX] | e.reg[RDX] << 32; }

  Helper arith(bool& tried) {  // iki 64 bit değer yığında, "ret 10h"
    static const u64 t[][2] = {{0x123456789ABCDEF0, 0x0000000001234567}, {(u64)-1000003, 7}, {0xFFFFFFFFFFFFFFF0, 3}, {0x7234567890ABCDEF, 0xFEDCBA9876543211}, {1000000007, (u64)-31}, {0x8765432187654321, 0x100000001}};
    u8 can = 0x7F;
    for (auto& v : t) {
      e.resetCpu();
      const u64 st[] = {v[0] & 0xFFFFFFFF, v[0] >> 32, v[1] & 0xFFFFFFFF, v[1] >> 32};
      const u64 a = v[0], b = v[1];
      if (!go(st, false) || popped != 16) return tried = false, Helper::None;
      const u64 r = ax(), m = e.reg[RCX] | e.reg[RBX] << 32;
      const bool bx = e.reg[RBX] == 0x11112222;
      const u64 want[] = {a * b, (u64)((i64)a / (i64)b), (u64)((i64)a % (i64)b), a / b, a % b, (u64)((i64)a / (i64)b), a / b};
      for (int i = 0; i < 7; i++) {
        bool ok = r == want[i];
        if (i < 5) ok &= bx;
        else ok &= m == (i == 5 ? (u64)((i64)a % (i64)b) : a % b);
        if (!ok) can &= (u8)~(1 << i);
      }
      if (!can) return Helper::None;
    }
    static const Helper h[] = {Helper::LMul, Helper::LDiv, Helper::LRem, Helper::ULDiv, Helper::ULRem, Helper::LDivRem, Helper::ULDivRem};
    return h[std::countr_zero(can)];
  }
  Helper shift() {  // edx:eax, cl
    static const int by[] = {0, 1, 13, 31, 32, 45, 63};
    u8 can = 7;
    for (int n : by) {
      const u64 a = 0x9234567890ABCDE1;
      e.resetCpu();
      e.reg[RAX] = a & 0xFFFFFFFF, e.reg[RDX] = a >> 32, e.reg[RCX] = (u64)n;
      if (!go({}) || popped) return Helper::None;
      const u64 r = ax();
      if (r != a << n) can &= 6;
      if (r != (u64)((i64)a >> n)) can &= 5;
      if (r != a >> n) can &= 3;
      if (!can) return Helper::None;
    }
    return can & 1 ? Helper::LShl : can & 2 ? Helper::LShr : Helper::ULShr;
  }
  Helper toFloat(u8& arg) {  // edx:ecx -> xmm0
    static const u64 t[] = {7, (u64)-31, 0x8000000000000401, 0x123456789ABCDEF, 0xFFFFFFFF, 0xFEDCBA9876543210};
    u8 can = 15;
    for (u64 a : t) {
      e.resetCpu();
      e.reg[RCX] = a & 0xFFFFFFFF, e.reg[RDX] = a >> 32;
      e.xmm[0].q[0] = e.xmm[0].q[1] = 0x4141414141414141;
      if (!go({}) || popped) return Helper::None;
      const double d = e.xmm[0].lf[0];
      const float f = e.xmm[0].f[0];
      if (d != (double)(i64)a) can &= 14;
      if (d != (double)a) can &= 13;
      if (f != (float)(i64)a) can &= 11;
      if (f != (float)a) can &= 7;
      if (!can) return Helper::None;
    }
    arg = can & 3 ? 8 : 4;
    return can & 5 ? Helper::LToD : Helper::ULToD;
  }
  Helper toInt(u8& arg) {  // xmm0 -> edx:eax / eax
    for (int z : {8, 4}) {
      u8 can = 7;
      static const double t[] = {3.75, 4000000000.0, 0.25, 2147483904.0, 1099511627776.0, -5.5, 13835058055282163712.0};
      for (double v : t) {
        if (v < 0 || v > 5e9) can &= 3;
        e.resetCpu();
        if (z == 8) e.xmm[0].lf[0] = v;
        else e.xmm[0].f[0] = (float)v;
        const u8 keep = can;
        if (!go({}) || popped) return Helper::None;
        const u64 r = ax();
        if (v >= 0 && v < 5e9 && (u32)r != (u32)(i64)v) can &= 3;
        if (v < 9e18 && r != (u64)(i64)v) can &= 6;
        if (v >= 0 && r != (u64)v) can &= 5;
        if (v < 0 || v > 5e9) can |= keep & 4;
        if (v > 9e18 && r == (u64)v) can &= 6;
        if (!can) break;
      }
      if (can) {
        arg = (u8)z;
        return can & 1 ? Helper::DToL : can & 2 ? Helper::DToUL : Helper::DToUI;
      }
    }
    return Helper::None;
  }
  Helper ftol() {  // st0 -> edx:eax
    static const double t[] = {3.75, -5.5, 4000000000.0, -1099511627776.5};
    for (double v : t) {
      e.resetCpu();
      e.st[0] = v, e.fdepth = 1;
      if (!go({}) || popped || e.fdepth || ax() != (u64)(i64)v) return Helper::None;
    }
    return Helper::Ftol;
  }
  // Matematik fonksiyonları. Değerler nerede: Xmm: xmm0, xmm1; Double / Single: yığın; St: st0; St2: st1, st0. Son dördünde sonuç st0'dadır
  enum class In { Xmm, Double, Single, St, St2 };
  bool math(In how, u8& arg) {
    auto run = [&](double a, double b, double& r) {
      e.resetCpu();
      u64 st[4] = {};
      size_t n = 0;
      if (how == In::Xmm) {
        e.xmm[0].lf[0] = a, e.xmm[1].lf[0] = b;
      } else if (how == In::Double) {
        const u64 x = std::bit_cast<u64>(a), y = std::bit_cast<u64>(b);
        st[0] = x & 0xFFFFFFFF, st[1] = x >> 32, st[2] = y & 0xFFFFFFFF, st[3] = y >> 32, n = 4;
      } else if (how == In::Single) {
        st[0] = std::bit_cast<u32>((float)a), st[1] = std::bit_cast<u32>((float)b), n = 2;
      } else {
        e.st[0] = how == In::St2 ? b : a, e.st[1] = a, e.fdepth = how == In::St2 ? 2 : 1;
      }
      if (!go({st, n}) || popped || (how != In::Xmm && e.fdepth != 1)) return false;
      r = how == In::Xmm ? e.xmm[0].lf[0] : e.st[0];
      return true;
    };
    const double eps = how == In::Xmm ? 1e-14 : how == In::Single ? 2e-7 : 1e-12;
    auto want = [&](size_t i, double a, double b) { return kMath[i].one ? kMath[i].one(a) : kMath[i].two(a, b); };
    auto same = [&](double r, double w) { return std::fabs(r - w) <= std::fabs(w) * eps; };
    static const double t[][2] = {{0.625, 1.75}, {0.3125, 3.5}, {0.9375, 0.40625}};
    u32 can = (1u << std::size(kMath)) - 1;
    for (auto& v : t) {
      double r;
      if (!run(v[0], v[1], r)) return false;
      for (size_t i = 0; i < std::size(kMath); i++)
        if (!same(r, want(i, v[0], v[1]))) can &= ~(1u << i);
      if (!can) return false;
    }
    // Aynı değeri geri veren ya da sabit döndüren fonksiyon fabs, floor, ceil sanılmasın
    static const double t2[][2] = {{-2.75, 3.0}, {7.25, -2.0}, {-0.375, 2.0}, {1234.5, 0.5}};
    for (size_t i = 0; i < std::size(kMath); i++) {
      if (!(can >> i & 1)) continue;
      bool ok = true;
      for (auto& v : t2) {
        const double w = want(i, v[0], v[1]);
        double r;
        if (ok && std::isfinite(w)) ok = run(v[0], v[1], r) && same(r, w);
      }
      if (ok) return arg = (u8)i, true;
    }
    return false;
  }
};

}  // namespace

const char* mathName(const Program& p, u64 func, i32 import) {
  const Function* f = import < 0 ? p.functionAt(func) : nullptr;
  if (f && (f->helper == (u8)Helper::Math || f->helper == (u8)Helper::MathSt)) return kMath[f->helperArg].name;
  const std::string s = import >= 0 ? p.img->imports[(size_t)import].name : p.symbol(func);
  if (const size_t k = s.find("CI"); k != s.npos)
    for (auto& m : kMath)
      if (s.compare(k + 2, s.npos, m.name) == 0) return m.name;
  return "";
}
bool mathTwoArgs(const char* name) {
  for (auto& m : kMath)
    if (!strcmp(m.name, name)) return m.two != nullptr;
  return false;
}

void findHelpers(Program& p) {
  const bool x64 = p.img->x64;
  // x87 kullanan fonksiyonlar ve içlerinden ya da sonlarından onlara geçenler
  std::vector<u8> x87(x64 ? 0 : p.funcs.size(), 0), math(x87.size(), 0), mathArg(x87.size(), 0);
  if (!x64)
    parallelFor(p.funcs.size(), [&](size_t i) {
      Insn in;
      for (auto& b : p.funcs[i].blocks)
        for (u64 a = b.start; a < b.end && !x87[i] && p.decode(a, in); a = in.next()) x87[i] = in.mn >= I_fabs && in.mn <= I_f2xm1;
    });
  auto nearX87 = [&](size_t i) {
    const Function& f = p.funcs[i];
    if (x87[i]) return true;
    if (f.insns > 200) return false;
    Insn in;
    auto has = [&](int k) { return k >= 0 && x87[(size_t)k]; };
    for (auto& b : f.blocks) {
      for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next())
        if (in.target() && in.flow != Flow::Next && has(p.functionContaining(in.target()))) return true;
      if (b.succ.empty() && has(p.functionIndex(b.end))) return true;
    }
    return false;
  };
  parallelFor(p.funcs.size(), [&](size_t i) {
    Function& f = p.funcs[i];
    if (f.thunk || f.blocks.empty() || f.go) return;
    Helper h = byBody(p, f);
    if (h == Helper::None && !x64 && f.insns >= 4 && f.insns < 3000 && !f.badCode && f.apis.empty()) {
      // Ön eleme: ilk komutlarda hangi girdiler okunuyor?
      RegSet used = 0, set = 0;
      bool wide = false, fp = false, stackArg = false;
      i64 pops = -1;
      Insn in;
      int n = 0;
      for (auto& b : f.blocks) {
        for (u64 a = b.start; a < b.end && n < 200 && p.decode(a, in); a = in.next(), n++) {
          if (n < 24 && in.mn >= I_fabs && in.mn <= I_f2xm1) fp |= !(set & 1) && (in.mn == I_fst || in.mn == I_fstp || in.mn == I_fist || in.mn == I_fistp || in.mn == I_fld || in.mn == I_fisttp || in.mn == I_fxch);
          if (n < 24) {
            const RegEffects fx = regEffects(in, false);
            if (in.mn != I_push) used |= fx.read & ~set;
            set |= fx.write;
          }
          wide |= in.mn == I_mul || in.mn == I_div || in.mn == I_shld || in.mn == I_shrd;
          for (int k = 0; k < in.nops; k++) stackArg |= in.op[k].isMem() && in.op[k].base.cls == RC::Gpr && in.op[k].base.idx == RSP && in.op[k].disp > 0;
          if (in.flow == Flow::Ret) pops = in.nops ? in.op[0].imm : 0;
        }
      }
      const bool leaf = f.callees.empty() && !f.indirectCall;
      const bool cx = used & gprBit(RCX), dx = used & gprBit(RDX), ax = used & gprBit(RAX), x0 = used & xmmBit(0);
      Prober pr(*p.img);
      pr.fn = f.va;
      u8 arg = 0;
      bool ran = true;
      if (leaf && wide && stackArg && pops == 16 && f.insns < 200) h = pr.arith(ran);
      else if (leaf && wide && cx && !stackArg && !pops && f.insns < 60) h = pr.shift();
      if (h == Helper::None && leaf && !pops && cx && !ax && !x0 && f.insns < 60 && (dx || n < 60)) h = pr.toFloat(arg);
      if (h == Helper::None && !pops && x0 && !cx && !dx && !ax) {
        if (f.callees.size() < 3 && f.insns < 90) h = pr.toInt(arg);
        if (h == Helper::None && pr.math(Prober::In::Xmm, arg)) h = Helper::Math;
      }
      if (h == Helper::None && leaf && fp && !pops && !x0 && !cx && !dx && f.insns < 90) h = pr.ftol();
      f.helperArg = arg;
    }
    if (h == Helper::None && !x64 && !f.badCode && f.apis.empty() && f.insns < 1500 && nearX87(i)) {
      Prober pr(*p.img);
      pr.fn = f.va;
      u8 arg = 0;
      if (pr.math(Prober::In::St, arg) || pr.math(Prober::In::St2, arg)) h = Helper::MathSt, f.helperArg = arg;
      else if (pr.math(Prober::In::Double, arg)) math[i] = 1, mathArg[i] = arg;
      else if (pr.math(Prober::In::Single, arg)) math[i] = 2, mathArg[i] = arg;
    }
    f.helper = (u8)h;
  });
  static const char* const names[] = {"", "", "", "", "", "", "", "", "", "", "", "_ftol", "_alldiv", "_allrem", "_allmul", "_aulldiv", "_aullrem", "_allshl", "_allshr", "_aullshr", "_alldvrm", "_aulldvrm", "_ltod3", "_ultod3", "_dtol3", "_dtoul3", "_dtoui3"};
  static_assert((int)Helper::Ftol == 11);
  for (auto& f : p.funcs) {
    if (f.helper == (u8)Helper::Math) p.setAutoName(f.va, std::string("__libm_") + kMath[f.helperArg].name);
    else if (f.helper == (u8)Helper::MathSt) p.setAutoName(f.va, std::string("_CI") + kMath[f.helperArg].name), f.library = true;
    else if (f.helper < std::size(names) && names[f.helper][0]) p.setAutoName(f.va, names[f.helper]);
  }
  // Aynı işi yapan birkaç fonksiyondan (sin'i çağıran sarmalayıcılar) en çok kullanılanı adını alır
  std::map<std::pair<u8, u8>, size_t> best;
  for (size_t i = 0; i < math.size(); i++) {
    if (!math[i]) continue;
    auto [it, fresh] = best.try_emplace({math[i], mathArg[i]}, i);
    if (!fresh && p.xrefsTo(p.funcs[i].va).size() > p.xrefsTo(p.funcs[it->second].va).size()) it->second = i;
  }
  for (auto& [k, i] : best) {
    p.setAutoName(p.funcs[i].va, std::string(kMath[k.second].name) + (k.first == 2 ? "f" : ""));
    if (k.first == 1) p.funcs[i].library = true;
  }
}

std::unordered_map<u64, i32> importCalls(const Program& p, const Function& f) {
  std::unordered_map<u64, i32> r;
  const bool x64 = p.img->x64;
  // Hızlı ön eleme: hem "mov r, [iat]" hem "call/jmp r" olmalı
  bool ld = false, use = false;
  Insn in;
  for (auto& b : f.blocks)
    for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
      if (in.mn == I_mov && in.op[0].isGpr() && in.op[1].absMem() && p.importIndex((u64)in.op[1].imm) >= 0) ld = true;
      if ((in.flow == Flow::Call || in.flow == Flow::Jump) && in.nops && in.op[0].isGpr()) use = true;
    }
  if (!ld || !use) return r;
  using State = std::array<i32, 16>;  // -1: bilinmiyor, -2: henüz ulaşılmadı
  const size_t n = f.blocks.size();
  std::vector<State> st(n);
  for (auto& s : st) s.fill(-2);
  st[0].fill(-1);
  std::vector<u32> work{0};
  const RegSet vol = x64 ? 0x0F07 : 0x07;
  auto run = [&](size_t b, bool record) {
    State s = st[b];
    for (u64 a = f.blocks[b].start; a < f.blocks[b].end && p.decode(a, in); a = in.next()) {
      if ((in.flow == Flow::Call || in.flow == Flow::Jump) && in.nops && in.op[0].isGpr() && record)
        if (i32 k = s[in.op[0].reg.idx & 15]; k >= 0) r[a] = k;
      if (in.flow == Flow::Call) {
        for (int i = 0; i < 16; i++)
          if (vol >> i & 1) s[(size_t)i] = -1;
        continue;
      }
      i32 v = -1;
      const bool mov = in.mn == I_mov && in.op[0].isGpr() && in.op[0].size == p.img->ptrSize();
      if (mov && in.op[1].absMem()) v = p.importIndex((u64)in.op[1].imm);
      if (mov && in.op[1].isGpr()) v = s[in.op[1].reg.idx & 15];
      RegEffects e = regEffects(in, x64);
      for (int i = 0; i < 16; i++)
        if (e.write >> i & 1) s[(size_t)i] = -1;
      if (mov) s[in.op[0].reg.idx & 15] = v;
    }
    return s;
  };
  while (!work.empty()) {
    u32 b = work.back();
    work.pop_back();
    State o = run(b, false);
    for (u32 t : f.blocks[b].succ) {
      bool ch = false;
      for (size_t i = 0; i < 16; i++) {
        i32 v = st[t][i] == -2 ? o[i] : st[t][i] == o[i] ? o[i] : -1;
        if (v != st[t][i]) st[t][i] = v, ch = true;
      }
      if (ch) work.push_back(t);
    }
  }
  for (size_t b = 0; b < n; b++)
    if (st[b][0] != -2) run(b, true);
  return r;
}

}  // namespace nester
