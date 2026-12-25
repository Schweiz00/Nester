// Fonksiyon keşfi, blok grafiği, switch tabloları, referanslar ve string'ler.
#include <windows.h>

#include <dbghelp.h>

#include "golang.h"
#include "gcc.h"
#include "helpers.h"
#include "nester/libsig.h"
#include "nester/protect.h"
#include "nester/program.h"
#include "nester/overrides.h"
#include "nester/toolchain.h"

namespace nester {
using namespace x86;

const char* xrefKindName(XrefKind k) {
  static const char* const n[] = {"çağrı", "atlama", "okuma", "yazma", "adres", "işaretçi"};
  return n[(int)k];
}

bool isNoReturnApi(const std::string& n) {
  static const std::unordered_set<std::string> s = {
      "ExitProcess", "ExitThread", "FatalExit", "FatalAppExitA", "FatalAppExitW", "RtlExitUserProcess", "RtlExitUserThread",
      "FreeLibraryAndExitThread", "RaiseFailFastException", "exit", "_exit", "_Exit", "quick_exit", "abort", "terminate", "?terminate@@YAXXZ",
      "_CxxThrowException", "_invalid_parameter_noinfo_noreturn", "_invoke_watson", "__std_terminate", "_o_exit", "_o_abort",
      "_o_terminate", "longjmp", "__longjmp_chk", "RtlRaiseStatus", "RtlFailFast", "?_Xlength_error@std@@YAXPEBD@Z",
      "?_Xlength_error@std@@YAXPBD@Z", "?_Xout_of_range@std@@YAXPEBD@Z", "?_Xout_of_range@std@@YAXPBD@Z", "?_Xbad_alloc@std@@YAXXZ",
      "?_Xinvalid_argument@std@@YAXPEBD@Z", "?_Xinvalid_argument@std@@YAXPBD@Z", "?_Xbad_function_call@std@@YAXXZ",
      "?_Throw_Cpp_error@std@@YAXH@Z", "?_Throw_C_error@std@@YAXH@Z", "?_Xruntime_error@std@@YAXPEBD@Z", "KeBugCheck", "KeBugCheckEx",
      "PostQuitMessageAndExit", "RtlUnwindEx", "__report_rangecheckfailure", "ExRaiseAccessViolation", "ExRaiseDatatypeMisalignment", "ExRaiseStatus", "RpcRaiseException", "__crtExitProcess", "___crtExitProcess",
      "__raise_securityfailure", "___raise_securityfailure", "___report_rangecheckfailure", "?_Xregex_error@std@@YAXW4error_type@regex_constants@1@@Z", "?_Xoverflow_error@std@@YAXPEBD@Z", "?_Xoverflow_error@std@@YAXPBD@Z",
      "__CxxThrowException@8",
      // GCC ve Rust'ın çalışma zamanı; listeler Ghidra'nın *FunctionsThatDoNotReturn dosyalarından genişletildi
      "__cxa_throw", "__cxa_rethrow", "__cxa_bad_cast", "__cxa_bad_typeid", "__cxa_throw_bad_array_new_length", "__cxa_throw_bad_array_length", "__cxa_call_unexpected", "__cxa_call_terminate", "__cxa_pure_virtual",
      "__cxa_deleted_virtual", "__cxa_terminate", "_Unwind_Resume", "_Unwind_SjLj_Resume", "__stack_chk_fail", "__fortify_fail", "__chk_fail", "__assert_fail", "__assert_rtn", "_assert", "_wassert", "siglongjmp", "pthread_exit",
      "_ZSt9terminatev", "_ZSt10unexpectedv", "_ZN10__cxxabiv111__terminateEPFvvE", "_ZN10__cxxabiv112__unexpectedEPFvvE", "_ZSt11__terminatePFvvE", "_ZSt12__unexpectedPFvvE", "__clang_call_terminate", "std::terminate", "std::unexpected",
      "__cxxabiv1::__terminate", "__cxxabiv1::__unexpected", "core::option::expect_failed", "core::option::unwrap_failed", "core::result::unwrap_failed", "core::str::slice_error_fail", "core::cell::panic_already_borrowed",
      "core::cell::panic_already_mutably_borrowed", "alloc::alloc::handle_alloc_error", "alloc::raw_vec::capacity_overflow", "alloc::raw_vec::handle_error", "std::alloc::rust_oom", "std::process::exit", "std::process::abort",
      "std::sys_common::backtrace::__rust_end_short_backtrace", "std::sys::backtrace::__rust_end_short_backtrace", "std::panicking::begin_panic", "std::panicking::begin_panic_handler", "std::panicking::rust_panic",
      "std::panicking::rust_panic_with_hook", "std::panicking::resume_unwind", "rust_panic", "rust_begin_unwind", "rust_oom", "__rust_start_panic", "__rust_drop_panic", "__rust_foreign_exception", "__rg_oom"};
  if (s.count(n)) return true;
  // std::__throw_length_error, core::panicking::panic_fmt, core::slice::index::slice_end_index_len_fail
  if (n.size() < 12) return false;
  if (n.starts_with("_Z")) return (n.starts_with("_ZSt") || n.starts_with("_ZN9__gnu_cxx") || n.starts_with("_ZNKSt3__1")) && n.find("__throw_") != n.npos;
  return n.starts_with("std::__throw_") || n.starts_with("__gnu_cxx::__throw_") || n.starts_with("core::panicking::") || (n.starts_with("core::slice::index::slice_") && n.find("_fail") != n.npos);
}

int Function::blockAt(u64 a) const {
  if (blocks.empty()) return -1;
  if (a >= blocks[0].start && a < blocks[0].end) return 0;
  auto it = std::upper_bound(blocks.begin() + 1, blocks.end(), a, [](u64 v, const Block& b) { return v < b.start; });
  if (it == blocks.begin() + 1) return -1;
  --it;
  return a < it->end ? (int)(it - blocks.begin()) : -1;
}

// ---------------------------------------------------------------- keşif

struct Explored {
  Function fn;
  std::vector<u64> starts;    // çağrı ve kuyruk çağrısı hedefleri
  std::vector<u64> codePtrs;  // adresi alınan kod
  std::vector<Xref> refs;
  std::vector<std::pair<u64, u64>> tables;  // koda gömülü tablo aralıkları
  std::vector<u64> tails;                   // doğrudan kuyruk çağrıları
  std::vector<u64> falls;                   // atlamadan, komut akışıyla düştüğü başka başlangıçlar
  std::vector<std::pair<u64, u8>> calls;    // doğrudan çağrılar; ikinci alan: 1 = ardında int3 var, 3 = ayrıca kod burada bitiyor
  bool returns = false;                     // ret ya da bilinmeyen hedefe kuyruk çağrısı var
  bool junk = false;                        // normal programda görülmeyen komutlar içeriyor (veri olabilir)
};

class Analyzer {
 public:
  Program& P;
  const Image& I;
  const Program::Progress& progress;
  const std::atomic<bool>* cancel;
  std::unordered_set<u64> starts;
  std::unordered_set<u64> hard;  // yalnızca bir atlamanın hedefi olmayan başlangıçlar: çağrılan, dışa verilen, adresi alınan
  std::unordered_set<u64> noret;
  std::unordered_set<u64> shared;  // iki fonksiyonun ortak kullandığı kodun başı; başlangıç sayılmaz

  Analyzer(Program& p, const Program::Progress& pr, const std::atomic<bool>* c) : P(p), I(*p.img), progress(pr), cancel(c) {}

  // ---- kullanıcının düzeltmeleri ----
  bool isData(u64 va) const { return !P.notCode.empty() && Program::within(P.notCode, va, 1); }
  bool inner(u64 va) const {
    const Fix* f = P.fixAt(va);
    return f && f->place == Fix::Inner;
  }
  bool mayStart(u64 va) const { return P.isCode(va) && !inner(va); }
  u64 endOf(u64 start) const {
    const Fix* f = P.fixAt(start);
    return f && f->place == Fix::Func && f->size ? start + f->size : 0;
  }
  bool comesBack(u64 va) const {  // kullanıcı "geri döner" dedi
    const Fix* f = P.fixAt(va);
    return f && f->returns == 1;
  }
  bool stops(u64 va) { return !comesBack(va) && noret.insert(va).second; }

  bool stopped() const { return cancel && cancel->load(std::memory_order_relaxed); }
  void step(float f, const char* t) const {
    if (progress) progress(f, t);
  }

  bool decodeAt(u64 va, Insn& in) const {
    const u8* p = I.at(va);
    return p && decode(p, I.available(va), va, I.x64, in) && (fixed_.empty() || !misfit(in, p));
  }
  // 32 bit: yer değiştirme kaydı komutun adres ya da sabit alanına oturur; oturmuyorsa orası kod değil, bölüme gömülü veridir
  std::vector<u64> fixed_;  // bit: bu rva'da kayıt var
  void markFixed() {
    if (I.x64 || I.relocs.empty()) return;
    fixed_.assign(I.mem.size() / 64 + 1, 0);
    for (u32 r : I.relocs)
      if (r / 64 < fixed_.size()) fixed_[r / 64] |= 1ull << (r % 64);
  }
  bool misfit(const Insn& in, const u8* p) const {
    const u64 r = in.va - I.base;
    for (u64 i = 0; i < in.len; i++) {
      if ((r + i) / 64 >= fixed_.size() || !(fixed_[(r + i) / 64] >> ((r + i) % 64) & 1)) continue;
      if (!i || i + 4 > in.len) return true;
      u32 v;
      std::memcpy(&v, p + i, 4);
      bool ok = false;
      for (int k = 0; k < in.nops; k++) ok |= (in.op[k].isMem() && ((u32)in.op[k].disp == v || (u32)in.op[k].imm == v)) || (in.op[k].isImm() && (u32)in.op[k].imm == v);
      if (!ok) return true;
    }
    return false;
  }
  // Kod bölümünde duran metin: yeterince uzun ve sıfırla bitiyor
  bool textAt(u64 va) const {
    const u8* p = I.at(va, 8);
    if (!p) return false;
    const size_t n = std::min<size_t>(I.available(va), 64);
    auto plain = [](u8 c) { return (c >= 0x20 && c < 0x7F) || c == '\t' || c == '\r' || c == '\n'; };
    size_t k = 0;
    if (!p[1]) {
      while (k + 1 < n && plain(p[k]) && !p[k + 1]) k += 2;
      return k >= 6;
    }
    while (k < n && plain(p[k])) k++;
    return k >= 6 && (k == n || !p[k]);
  }

  // Adresin ait olduğu fonksiyonun .pdata'daki başı; kayıt yoksa 0.
  u64 pdataRoot(u64 va) const {
    if (I.unwind.empty()) return 0;
    const UnwindEntry* u = I.unwindAt(va);
    return u ? I.base + u->root : 0;
  }

  bool relocIn(u64 va, int len) const {
    if (va < I.base || va - I.base > 0xFFFFFFFFull) return false;
    auto it = std::lower_bound(I.relocs.begin(), I.relocs.end(), (u32)(va - I.base));
    return it != I.relocs.end() && *it < (va - I.base) + (u32)len;
  }

  // ---- switch tablosu çözümü ----
  // Komut dizisini "sabit + katsayı * bilinmeyen" biçiminde yürütür.
  struct Lin {
    i64 c = 0, s = 0;
    int v = -1;
    bool isConst() const { return v < 0 || s == 0; }
  };
  struct Val {
    bool load = false;
    Lin addr;
    int size = 0;
    bool sx = false;
  };
  struct Bound {
    Lin x;
    u64 max;
    bool soft = false;  // "and x, 15": tablo daha kısa olabilir
  };

  // Keşif sırasında yol boyunca bilinen sabit yazmaç değerleri.
  struct Consts {
    std::array<u64, 16> v{};
    u16 known = 0;
    i8 less = -1;  // "cmp r, N / jb" ile gelinen yolun başında bu yazmaç en çok most
    u64 most = 0;
    i64 less0 = 0;  // "sub r, N / jb": yazmaç less0 .. less0 + most arasında (eksi dizinli tablo)
  };
  void track(Consts& c, const Insn& in) const {
    const Operand &d = in.op[0], &s = in.op[1];
    if (in.nops >= 2 && d.isReg() && d.reg.cls == RC::Gpr && d.size >= 4 && d.reg.idx < 16) {
      std::optional<u64> v;
      if (in.mn == I_mov && s.isImm()) v = (u64)s.imm;
      else if (in.mn == I_mov && s.isReg() && s.reg.cls == RC::Gpr && s.reg.idx < 16 && (c.known >> s.reg.idx & 1)) v = c.v[s.reg.idx];
      else if (in.mn == I_lea && s.absMem()) v = (u64)s.imm;
      else if (in.mn == I_xor && s.isReg() && s.reg == d.reg) v = 0;
      if (v) {
        c.v[d.reg.idx] = *v & maskOf(d.size);
        c.known |= (u16)(1u << d.reg.idx);
        return;
      }
    }
    if (!c.known) return;
    RegSet w = regEffects(in, I.x64).write;
    if (in.flow == Flow::Call) w |= I.x64 ? 0x0F07 : 0x07;
    c.known &= (u16)~w;
  }

  // x64: "lea r, [rip+x]" ile adresi alınan yerler. Sınırı yazılmamış bir tablo, yanındaki tablonun başında biter.
  std::vector<u64> leas_;
  void findLeas() {
    if (!I.x64) return;
    for (auto& s : I.sections) {
      if (!s.exec() || s.vsize < 8) continue;
      const u8* p = I.mem.data() + s.rva;
      const size_t n = std::min<size_t>(s.vsize, I.mem.size() - s.rva);
      for (size_t i = 0; i + 7 <= n; i++) {
        if ((p[i] & 0xF8) != 0x48 || p[i + 1] != 0x8D || (p[i + 2] & 0xC7) != 5) continue;
        i32 d;
        std::memcpy(&d, p + i + 3, 4);
        const u64 t = I.base + s.rva + i + 7 + (i64)d;
        if (I.contains(t)) leas_.push_back(t);
      }
    }
    std::sort(leas_.begin(), leas_.end());
    leas_.erase(std::unique(leas_.begin(), leas_.end()), leas_.end());
  }

  enum class Sw { None, Table, Ok };  // None: tabloyla ilgisi yok; Table: tablo gibi ama çözülemedi

  Sw resolveSwitch(const std::vector<Insn>& run, const Consts& init, u64 root, SwitchTable& sw) const {
    std::vector<Val> vals;
    std::array<Lin, 16> r;
    std::map<std::pair<int, i64>, Lin> slots;  // [rsp+x], [rbp+x]
    std::vector<Bound> bounds;
    auto fresh = [&](Val v = {}) {
      vals.push_back(v);
      return Lin{0, 1, (int)vals.size() - 1};
    };
    const bool whole = run.size() <= 4000;
    for (int g = 0; g < 16; g++) r[g] = whole && (init.known >> g & 1) ? Lin{(i64)init.v[g], 0, -1} : fresh();
    if (whole && init.less >= 0) r[init.less] = fresh(), bounds.push_back({r[init.less], init.most}), r[init.less].c = init.less0;
    std::vector<Lin> stk;  // push ile saklananlar
    auto combine = [&](Lin a, Lin b, i64 k) -> std::optional<Lin> {  // a + b*k
      b.c *= k, b.s *= k;
      if (a.isConst()) return Lin{a.c + b.c, b.s, b.v};
      if (b.isConst()) return Lin{a.c + b.c, a.s, a.v};
      if (a.v == b.v) return Lin{a.c + b.c, a.s + b.s, a.v};
      return std::nullopt;
    };
    auto addrOf = [&](const Operand& o) -> std::optional<Lin> {
      Lin a{o.ripRel ? o.imm : I.x64 ? o.disp : (i64)(u32)o.disp, 0, -1};
      if (o.base && o.base.cls == RC::Gpr) {
        auto t = combine(a, r[o.base.idx & 15], 1);
        if (!t) return std::nullopt;
        a = *t;
      }
      if (o.index) {
        auto t = combine(a, r[o.index.idx & 15], o.scale);
        if (!t) return std::nullopt;
        a = *t;
      }
      if (!I.x64) a.c = (i64)(u32)a.c;
      return a;
    };
    auto slotKey = [&](const Operand& o) -> std::optional<std::pair<int, i64>> {
      if (o.isMem() && o.base.cls == RC::Gpr && (o.base.idx == RSP || o.base.idx == RBP) && !o.index) return std::pair{(int)o.base.idx, o.disp};
      return std::nullopt;
    };
    auto value = [&](const Operand& o, bool sx) -> Lin {
      if (o.isImm()) return {o.imm, 0, -1};
      if (o.isReg() && o.reg.cls == RC::Gpr) return r[o.reg.idx & 15];
      if (o.isMem()) {
        if (auto k = slotKey(o)) {
          auto [it, isNew] = slots.try_emplace(*k);
          if (isNew) it->second = fresh();
          return it->second;
        }
        if (auto a = addrOf(o)) return fresh({true, *a, o.size, sx});
      }
      return fresh();
    };

    std::optional<Bound> cmp;
    auto dropStackSlots = [&] {
      for (auto it = slots.begin(); it != slots.end();) it = it->first.first == RSP ? slots.erase(it) : std::next(it);
    };
    for (size_t i = whole ? 0 : run.size() - 4000; i + 1 < run.size(); i++) {
      const Insn& in = run[i];
      const Operand &d = in.op[0], &s = in.op[1];
      bool toReg = d.isReg() && d.reg.cls == RC::Gpr && d.size >= 4;
      switch (in.mn) {
        case I_mov:
          if (toReg) { r[d.reg.idx & 15] = value(s, false); continue; }
          if (auto k = slotKey(d); k && d.size >= 4) { slots[*k] = value(s, false); continue; }
          break;
        case I_movsxd: case I_movsx:
          if (toReg) { r[d.reg.idx & 15] = value(s, true); continue; }
          break;
        case I_movzx:
          if (toReg) { r[d.reg.idx & 15] = value(s, false); continue; }
          break;
        case I_cbw: continue;
        case I_push:
          stk.push_back(value(d, false));
          dropStackSlots();
          continue;
        case I_pop:
          if (toReg) {
            r[d.reg.idx & 15] = stk.empty() ? fresh() : stk.back();
            if (!stk.empty()) stk.pop_back();
            dropStackSlots();
            continue;
          }
          break;
        case I_lea:
          if (toReg) {
            auto a = addrOf(s);
            r[d.reg.idx & 15] = a ? *a : fresh();
            continue;
          }
          break;
        case I_add: case I_sub:
          if (toReg) {
            auto t = combine(r[d.reg.idx & 15], value(s, false), in.mn == I_add ? 1 : -1);
            r[d.reg.idx & 15] = t ? *t : fresh();
            cmp.reset();
            if (d.reg.idx == RSP) stk.clear(), dropStackSlots();
            continue;
          }
          break;
        case I_inc: case I_dec:
          if (toReg) { r[d.reg.idx & 15].c += in.mn == I_inc ? 1 : -1; cmp.reset(); continue; }
          break;
        case I_neg:
          if (toReg) { Lin& x = r[d.reg.idx & 15]; x.c = -x.c, x.s = -x.s; cmp.reset(); continue; }
          break;
        case I_shl:
          if (toReg && s.isImm() && s.imm < 8) {
            Lin& x = r[d.reg.idx & 15];
            x.c <<= s.imm, x.s <<= s.imm;
            cmp.reset();
            continue;
          }
          break;
        case I_and:
          if (toReg && s.isImm() && s.imm > 0 && s.imm < 0x10000) {
            r[d.reg.idx & 15] = fresh();
            bounds.push_back({r[d.reg.idx & 15], (u64)s.imm, true});
            cmp.reset();
            continue;
          }
          break;
        case I_cmp:
          cmp.reset();
          if (Lin k = value(s, false); k.isConst()) cmp = Bound{value(d, false), (u64)(u32)k.c};
          continue;
        case I_cmovcc:  // "x < N ? x : K" ya da tersi: dallanmasız sınır
          if (toReg) {
            const Lin a = r[d.reg.idx & 15], c = value(s, false);
            auto same = [&](const Lin& q) { return cmp && q.v >= 0 && q.v == cmp->x.v && q.c == cmp->x.c && q.s == cmp->x.s; };
            const bool keep = same(a) && c.isConst() && (in.cc == 3 || in.cc == 7), take = same(c) && a.isConst() && (in.cc == 2 || in.cc == 6);
            r[d.reg.idx & 15] = fresh();
            if ((keep || take) && cmp->max && cmp->max < 8192 && (u64)(keep ? c.c : a.c) < 8192)
              bounds.push_back({r[d.reg.idx & 15], std::max(cmp->max - (in.cc < 6), (u64)(keep ? c.c : a.c))});
            continue;
          }
          break;
        case I_jcc:
          if (cmp && in.cc == 7) bounds.push_back(*cmp);                                              // ja
          if (cmp && in.cc == 3 && cmp->max) bounds.push_back({cmp->x, cmp->max - 1});               // jae
          if (cmp && in.cc == 15) bounds.push_back(*cmp);                                             // jg
          if (cmp && in.cc == 2 && cmp->max >= 0xFFFFF000 && cmp->max <= 0xFFFFFFFF && !cmp->x.isConst())  // jb: x -N..-1 arasında
            bounds.push_back({Lin{cmp->x.c + (i64)(0x100000000ull - cmp->max), cmp->x.s, cmp->x.v}, 0xFFFFFFFFull - cmp->max});
          continue;
        default: break;
      }
      RegSet w = regEffects(in, I.x64).write;
      if (w & kFlagsBit) cmp.reset();
      if (in.flow == Flow::Call) {
        w |= I.x64 ? 0x0F07 : 0x07;
        slots.clear();
        stk.clear();
        cmp.reset();
      }
      if (d.isMem() && (d.acc & AccW))
        if (auto k = slotKey(d)) slots.erase(*k);
      for (int g = 0; g < 16; g++)
        if (w >> g & 1) r[g] = fresh();
    }

    // Son komutlarda ölçekli indeksle okuma varsa bu bir tablodur; yoksa dolaylı kuyruk çağrısı.
    Sw fail = Sw::None;
    for (size_t i = run.size() > 8 ? run.size() - 8 : 0; i < run.size(); i++)
      for (int o = 0; o < run[i].nops; o++) {
        const Operand& m = run[i].op[o];
        if (run[i].mn != I_lea && m.isMem() && m.index && (m.size == 4 || m.size == 8) && m.scale == m.size) fail = Sw::Table;
      }

    const Insn& j = run.back();
    Lin t = value(j.op[0], false);
    if (t.isConst() || t.s != 1 || !vals[t.v].load) return fail;
    const Val ent = vals[t.v];
    const int es = ent.size;
    if (es != 4 && es != 8) return fail;
    Lin a = ent.addr;
    if (a.isConst() && fail == Sw::Table && I.contains((u64)a.c, (size_t)es) && !I.isCode((u64)a.c)) {  // dizin bu yolda sabit: tek hedef
      a.s = es, a.v = 0;
      vals[0] = {};
      bounds.push_back({Lin{0, 1, 0}, 0});
    }
    if (a.s == -es) {  // "neg ecx / jmp [ecx*4+tablo]": tablo adresten geriye doğru okunur
      const Bound* k = nullptr;
      for (size_t i = bounds.size(); i-- && !k;)
        if (bounds[i].x.v == a.v && bounds[i].x.s == 1) k = &bounds[i];
      if (!k || k->max > 255) return fail;
      const u64 max = k->max;
      const i64 lowest = a.c - es * ((i64)max - k->x.c);
      a = fresh(), a.c = lowest, a.s = es;
      bounds.push_back({Lin{0, 1, a.v}, max});
    }
    if (a.isConst() || a.s != es) return fail;
    auto boundOf = [&](int v) -> const Bound* {
      for (size_t i = bounds.size(); i--;)
        if (bounds[i].x.v == v && bounds[i].x.s == 1) return &bounds[i];
      return nullptr;
    };
    const Bound* bd = boundOf(a.v);
    bool two = false;
    Lin b;
    if (const Val& ix = vals[a.v]; !bd && ix.load && ix.size == 1 && !ix.addr.isConst() && ix.addr.s == 1)
      if (const Bound* b2 = boundOf(ix.addr.v)) two = true, b = ix.addr, bd = b2;
    if (bd && bd->max > 8191) return fail;

    const u64 mask = I.x64 ? ~0ull : 0xFFFFFFFFull;
    auto targetAt = [&](u64 cell, bool strict) -> u64 {
      u64 raw = 0;
      if (es == 4) {
        u32 v = 0;
        if (!I.read(cell, v)) return 0;
        raw = I.x64 && ent.sx ? (u64)(i64)(i32)v : v;
      } else if (!I.read(cell, raw)) {
        return 0;
      }
      u64 to = ((u64)t.c + raw) & mask;
      if (I.x64 && !ent.sx && es == 4 && !I.contains(to)) to = (u64)t.c + (u64)(i64)(i32)(u32)raw;
      if (!I.isCode(to) || (root && pdataRoot(to) != root)) return 0;
      if (strict && !I.x64 && !I.relocs.empty() && !I.isRelocated(cell)) return 0;
      return to;
    };
    // Sınır denetimi yoksa (derleyici aralığı biliyorsa) tablonun başı ilk geçerli hücredir.
    i64 low = bd ? -bd->x.c : 0;
    if (!bd)
      while (low < 64 && !targetAt((u64)(a.c + es * low) & mask, true)) low++;
    const size_t n = bd ? (size_t)bd->max + 1 : 1024;
    sw.jump = j.va;
    sw.low = low;
    sw.entrySize = (u8)es;
    sw.table = (u64)(a.c + (two ? 0 : es * low)) & mask;
    sw.byteTable = two ? (u64)(b.c + low) & mask : 0;
    size_t dead = 0;
    for (size_t i = 0; i < n; i++) {
      u64 cell = sw.table + i * es;
      if ((!bd || bd->soft) && i && std::binary_search(leas_.begin(), leas_.end(), cell)) break;
      if (two) {
        u8 k = 0;
        if (!I.read(sw.byteTable + i, k)) return fail;
        cell = sw.table + (u64)k * es;
      }
      u64 to = targetAt(cell, !bd);
      if (!to && !bd) break;
      dead += !to;
      sw.targets.push_back(to);  // 0: derleyicinin ulaşılamaz saydığı case
    }
    return sw.targets.size() >= (bd ? 1u : 2u) && dead * 2 <= sw.targets.size() ? Sw::Ok : fail;
  }

  // Çağrıdan sonra ne geliyor? 0: normal akış, 1: int3, 2: hizalı başka bir fonksiyon, 3: int3 ve ardından fonksiyon sonu.
  u8 callTail(u64 next, u64 root) const {
    if (root && pdataRoot(next) != root) return 3;
    const u8* p = I.at(next);
    if (!p) return 3;
    if (*p != 0xCC) {
      u64 q = next;
      for (Insn x; (q & 15) && decodeAt(q, x) && idle(q, x);) q = x.next();
      return !(q & 15) && (q == next ? hard.count(q) : starts.count(q)) ? 2 : 0;
    }
    u64 q = next;
    while ((p = I.at(q)) != nullptr && *p == 0xCC) q++;
    if (!p || starts.count(q) || (root && pdataRoot(q) != root) || (!root && !(q & 15))) return 3;
    return 1;
  }

  // ---- tek fonksiyonun gövdesi ----
  // Fonksiyonun girişi koruyucunun bölgesine mi gidiyor? Arada çöp komutlar, sahte çağrılar ve atlamalar olabilir.
  // Hizalı ve önü dolgu ya da başka bir fonksiyonun sonu: derleyicinin koyduğu bir fonksiyon başı
  bool padded(u64 t) const {
    if (t & 15) return false;
    const u8* p = I.at(t - 6, 6);
    return !p || p[5] == 0xCC || p[5] == 0xC3 || p[5] == 0x90 || !p[5] || p[1] == 0xE9 || p[4] == 0xEB || p[3] == 0xC2 || (p[0] == 0xFF && p[1] == 0x25);
  }
  bool leavesToZone(u64 start) const {
    if (P.zones.empty()) return false;
    std::vector<u64> work{start};
    std::unordered_set<u64> seen;
    while (!work.empty() && seen.size() < 120) {
      u64 a = work.back();
      work.pop_back();
      for (Insn in; seen.size() < 120; a = in.next()) {
        if (P.inZone(a)) return true;
        if (!seen.insert(a).second || !I.isCode(a) || !decodeAt(a, in)) break;
        const u64 t = in.target();
        if (in.flow == Flow::Call) {
          if (!t) break;
          if (P.inZone(t)) return true;
          // Gerçek bir fonksiyona çağrı: burada olağan kod çalışıyor
          const UnwindEntry* u = I.unwindAt(t);
          if (t != in.next() && (starts.count(t) || (u ? I.base + u->begin == t : padded(t)))) break;
          work.push_back(t);
          break;
        }
        if (in.flow == Flow::CondJump) work.push_back(t);
        else if (in.flow == Flow::Jump) {
          if (t) work.push_back(t);
          break;
        } else if (in.flow != Flow::Next) {
          break;
        }
      }
    }
    return false;
  }

  // Gövdesi koruyucunun bölgesine taşınmış bir fonksiyonun eski yeri mi (başı dışında)
  bool leftover(u64 a) const {
    if (P.zones.empty()) return false;
    const UnwindEntry* u = I.unwindAt(a);
    return u && I.base + u->root != a && leavesToZone(I.base + u->root);
  }

  // Her bloğun başında kesin bilinen sabitler: derleyici tablonun yerini döngüden önce yükler
  std::unordered_map<u64, Consts> lasting(const Function& f) const {
    const size_t n = f.blocks.size();
    std::vector<std::optional<Consts>> at(n);
    if (n) at[0] = Consts{};
    std::vector<u32> work{0};
    while (n && !work.empty()) {
      const u32 b = work.back();
      work.pop_back();
      Consts c = *at[b];
      Insn in;
      for (u64 a = f.blocks[b].start; a < f.blocks[b].end && decodeAt(a, in); a = in.next()) track(c, in);
      for (u32 t : f.blocks[b].succ) {
        if (!at[t]) { at[t] = c, work.push_back(t); continue; }
        u16 keep = at[t]->known & c.known;
        for (int g = 0; g < 16; g++)
          if ((keep >> g & 1) && at[t]->v[g] != c.v[g]) keep &= (u16)~(1u << g);
        if (keep != at[t]->known) at[t]->known = keep, work.push_back(t);
      }
    }
    std::unordered_map<u64, Consts> r;
    for (size_t b = 0; b < n; b++)
      if (at[b] && at[b]->known) r[f.blocks[b].start] = *at[b];
    return r;
  }

  void explore(u64 start, Explored& out, bool collect) const {
    exploreWith(start, out, collect, nullptr);
    if (!out.fn.unresolvedJump) return;
    for (int round = 0; round < 4 && out.fn.unresolvedJump; round++) {  // çözülen tablo yeni kod gösterir
      const auto c = lasting(out.fn);
      Explored again;
      exploreWith(start, again, collect, &c);
      if (again.fn.unresolvedJump && again.fn.switches.size() <= out.fn.switches.size()) return;
      out = std::move(again);
    }
  }

  void exploreWith(u64 start, Explored& out, bool collect, const std::unordered_map<u64, Consts>* fixed) const {
    if (leavesToZone(start)) {  // gövdesi sanal: yalnız giriş kodu gösterilir
      Function& F = out.fn;
      F.va = start, F.virt = true, out.returns = true;
      Block b;
      b.start = b.end = start;
      for (Insn in; b.insns < 32 && I.isCode(b.end) && decodeAt(b.end, in);) {
        b.end = in.next(), b.insns++;
        if (in.flow != Flow::Next) {
          if (collect && in.target()) out.refs.push_back({in.va, in.target(), in.flow == Flow::Call ? XrefKind::Call : XrefKind::Jump});
          break;
        }
      }
      if (!b.insns) return void(F.badCode = true);
      F.bytes = (u32)(b.end - b.start), F.insns = b.insns;
      F.blocks.push_back(std::move(b));
      return;
    }
    struct Lite {
      u64 va, target;
      u8 len;
      Flow flow;
      bool stop, tail;  // stop: bir sonraki komuta düşmez; tail: hedef fonksiyon dışında
      i32 sw;
    };
    Function& F = out.fn;
    F.va = start;
    std::vector<Lite> code;
    std::unordered_map<u64, u32> at;
    std::unordered_set<u64> leaders{start};
    struct Work {
      u64 va;
      Consts con;
    };
    std::vector<Work> work{{start, {}}};
    std::vector<Insn> run;
    Consts con, runCon;
    const u64 root = pdataRoot(start), limit = endOf(start);
    const bool sealed = root != 0;
    auto past = [&](u64 t) { return limit && (t < start || t >= limit); };  // kullanıcının verdiği sınırın dışı

    // Başka bir fonksiyonun ortası (elle yazılmış strcat'in strcpy'nin içine atlaması gibi): ortak koddur, fonksiyon başı değil
    auto middle = [&](u64 t) {
      if (t == start || starts.count(t) || P.inZone(t)) return false;
      if (shared.count(t)) return true;
      const UnwindEntry* u = I.unwind.empty() ? nullptr : I.unwindAt(t);
      return u && I.base + u->root != root && (I.base + u->begin != t || u->root != u->begin);
    };
    auto foreign = [&](u64 t) {  // t başka bir fonksiyona mı ait?
      if (t == start) return false;
      if (past(t) || starts.count(t) || P.inZone(t)) return true;
      if (inner(t) || middle(t)) return false;
      if (!I.unwind.empty()) {
        u64 rt = pdataRoot(t);
        if (sealed || rt) return rt != root;
      }
      return false;
    };
    auto ref = [&](u64 from, u64 to, XrefKind k) {
      if (collect) out.refs.push_back({from, to, k});
    };

    // Dolgu baytlarından sonra gelen hizalı adres, komşu bir fonksiyonun başıdır.
    auto padded = [&](u64 t) {
      if (t == start || (t & 15) || I.unwindAt(t)) return false;
      const u8* q = I.at(t - 1);
      return q && *q == 0xCC;
    };

    // Bağlayıcının "jmp hedef" köprüsü: derleyici kendi içinde jmp'ye atlayan jmp üretmez.
    auto bridge = [&](u64 t, u64 from) {
      const u8* q = I.at(t, 5);
      return q && *q == 0xE9 && !I.unwindAt(t) && (t > from ? t - from : from - t) > 0x1000;
    };

    // Bir çağrının ardından anlamsız baytlar geliyorsa çağrı geri dönmüyordur (ardında tablo ya da veri vardır):
    // o çağrıya kadar olan duruma geri sarılır.
    struct Mark {
      size_t code = 0, refs = 0, starts = 0, ptrs = 0, tails = 0, calls = 0, work = 0, tables = 0, switches = 0;
      bool junk = false, indirect = false, returns = false, unresolved = false;
    } mark;
    auto rewind = [&]() -> bool {
      if (!mark.code || code.size() - mark.code > 24) return false;
      for (size_t i = mark.code; i < code.size(); i++) at.erase(code[i].va);
      code.resize(mark.code);
      code.back().stop = true;
      out.refs.resize(mark.refs), out.starts.resize(mark.starts), out.codePtrs.resize(mark.ptrs), out.tails.resize(mark.tails);
      out.calls.resize(mark.calls), out.tables.resize(mark.tables), F.switches.resize(mark.switches);
      while (work.size() > mark.work) work.pop_back();
      out.junk = mark.junk, F.indirectCall = mark.indirect, out.returns = mark.returns, F.unresolvedJump = mark.unresolved;
      if (code.back().target && !out.calls.empty()) out.calls.back().second = 3;
      mark.code = 0;
      return true;
    };

    while (!work.empty()) {
      mark.code = 0;
      u64 a = work.back().va;
      con = runCon = work.back().con;
      work.pop_back();
      run.clear();
      for (;;) {
        if (at.count(a)) {
          leaders.insert(a);
          break;
        }
        if (foreign(a)) {  // komut akışı komşu fonksiyona düşüyor
          // Dolguya akılmaz: buraya gelen son çağrı geri dönmüyordur, ardında fonksiyon yoktur
          if (const u8* pad = I.at(a); pad && *pad == 0xCC && !code.empty() && !hard.count(a) && !P.inZone(a)) {
            code.back().stop = true;
            break;
          }
          if (!code.empty()) code.back().tail = true, code.back().target = a;
          for (size_t i = run.size(); i--;) {
            if (run[i].mn == I_nop) continue;
            if (run[i].flow != Flow::Call) out.falls.push_back(a);
            break;
          }
          out.tails.push_back(a);
          out.starts.push_back(a);
          break;
        }
        if (isData(a)) {
          if (run.empty()) F.badCode = true;
          else code.back().stop = true;
          break;
        }
        Insn in;
        if (!I.isCode(a) || !decodeAt(a, in)) {
          if (!rewind()) F.badCode = true;
          break;
        }
        if (unusual(in) || (in.len == 2 && in.mn == I_add && *I.at(a) == 0 && *I.at(a + 1) == 0)) {
          if (rewind()) break;
          out.junk = true;
        }
        run.push_back(in);
        at.emplace(a, (u32)code.size());
        track(con, in);
        Lite L{a, 0, in.len, in.flow, false, false, -1};
        const u64 next = in.next();

        // Veri ve kod referansları
        for (int i = 0; i < in.nops; i++) {
          const Operand& o = in.op[i];
          if (o.isMem()) {
            u64 t = 0;
            if (o.absMem() && o.seg != SegFS && o.seg != SegGS) t = (u64)o.imm;
            else if (!I.x64 && (o.base || o.index) && (I.relocs.empty() ? I.sectionAt((u32)o.disp) != nullptr : relocIn(a, in.len))) t = (u32)o.disp;
            if (!t || !I.contains(t) || t < I.base + 0x1000) continue;
            bool lea = in.mn == I_lea;
            if (lea && I.isCode(t)) out.codePtrs.push_back(t);
            if (in.flow == Flow::Call || in.flow == Flow::Jump) {
              ref(a, t, P.importIndex(t) >= 0 ? (in.flow == Flow::Call ? XrefKind::Call : XrefKind::Jump) : XrefKind::Read);
            } else {
              ref(a, t, lea ? XrefKind::Address : (o.acc & AccW) ? XrefKind::Write : XrefKind::Read);
            }
          } else if (o.isImm() && o.size >= 4) {
            u64 v = (u64)o.imm & maskOf(I.x64 ? 8 : 4);
            if (v < I.base + 0x1000 || !I.contains(v)) continue;
            if (!(relocIn(a, in.len) || (I.relocs.empty() && I.sectionAt(v)))) continue;
            if (I.isCode(v)) out.codePtrs.push_back(v);
            ref(a, v, XrefKind::Address);
          }
        }

        switch (in.flow) {
          case Flow::Next: break;
          case Flow::Call: {
            u64 t = in.target();
            bool back = false;
            if (t) {
              L.target = t, back = comesBack(t);
              if (t != next && I.isCode(t)) {
                out.starts.push_back(t);
                ref(a, t, XrefKind::Call);
                if (noret.count(t)) L.stop = true;
                if (const UnwindEntry* u = I.unwindAt(t); u && I.base + u->begin != t) out.junk = true;  // fonksiyon ortasına çağrı
                out.calls.push_back({t, callTail(next, pdataRoot(a))});
              }
            } else {
              int im = in.op[0].absMem() ? P.importIndex((u64)in.op[0].imm) : -1;
              if (im >= 0) L.stop = P.importStops(im), back = comesBack(I.imports[(size_t)im].iat);
              else F.indirectCall = true;
            }
            if (!L.stop && !back && callTail(next, pdataRoot(a)) >= 2) L.stop = true;
            break;
          }
          case Flow::CondJump: {
            u64 t = in.target();
            L.target = t;
            ref(a, t, XrefKind::Jump);
            if (!I.isCode(t)) {
              F.badCode = true;
            } else if (isData(t)) {
              L.tail = true;
            } else if (foreign(t)) {
              L.tail = true;
              out.tails.push_back(t);
              out.starts.push_back(t);
            } else {
              leaders.insert(t);
              Consts c = con;
              c.less = -1;
              if (in.cc == 2 || in.cc == 6)
                for (size_t k = run.size() - 1; k-- && run.size() - k < 6;) {
                  const Insn& q = run[k];
                  if ((q.mn == I_cmp || (q.mn == I_sub && in.cc == 2 && !I.x64)) && q.op[0].isGpr() && q.op[0].size >= 4 && q.op[1].isImm() && q.op[1].imm > 0 && q.op[1].imm < 8192)
                    c.less = (i8)(q.op[0].reg.idx & 15), c.most = (u64)q.op[1].imm - (in.cc == 2), c.less0 = q.mn == I_sub ? -q.op[1].imm : 0, c.known &= (u16)~(1u << c.less);
                  if (regEffects(q, I.x64).write & (kFlagsBit | (c.less >= 0 ? gprBit(c.less) : 0))) break;
                }
              work.push_back({t, c});
            }
            leaders.insert(next);
            break;
          }
          case Flow::Jump: {
            L.stop = true;
            u64 t = in.target();
            if (t) {
              L.target = t;
              ref(a, t, XrefKind::Jump);
              if (!I.isCode(t)) {
                F.badCode = true;
              } else if (isData(t)) {
                L.tail = true;
              } else if (past(t) || (!inner(t) && !middle(t) && (foreign(t) || padded(t) || (!sealed && t < start) || bridge(t, a)))) {
                L.tail = true;
                out.tails.push_back(t);
                out.starts.push_back(t);
              } else {
                leaders.insert(t);
                work.push_back({t, con});
              }
              break;
            }
            int im = in.nops && in.op[0].absMem() ? P.importIndex((u64)in.op[0].imm) : -1;
            if (im >= 0) {
              if (!P.importStops(im)) out.returns = true;
              break;
            }
            SwitchTable sw;
            Sw found = resolveSwitch(run, runCon, pdataRoot(a), sw);
            // Bu yolda sabit olan bir yazmaç başka yolda dizin olabilir
            if (found != Sw::Ok && runCon.known) {
              Consts c = runCon;
              c.known = 0;
              sw = {}, found = resolveSwitch(run, c, pdataRoot(a), sw);
            }
            if (found != Sw::Ok && fixed)
              if (const auto it = fixed->find(run[0].va); it != fixed->end()) {
                Consts c = it->second;
                c.less = runCon.less, c.most = runCon.most, c.less0 = runCon.less0;
                sw = {}, found = resolveSwitch(run, c, pdataRoot(a), sw);
              }
            if (found == Sw::Ok) {
              L.sw = (i32)F.switches.size();
              std::set<u64> uniq(sw.targets.begin(), sw.targets.end());
              uniq.erase(0);
              for (u64 x : uniq) {
                leaders.insert(x);
                work.push_back({x, con});
                ref(a, x, XrefKind::Jump);
              }
              u64 cells = sw.targets.size();
              if (sw.byteTable) {
                out.tables.push_back({sw.byteTable, sw.byteTable + sw.targets.size()});
                u8 mx = 0, k = 0;
                for (size_t i = 0; i < sw.targets.size(); i++)
                  if (I.read(sw.byteTable + i, k)) mx = std::max(mx, k);
                cells = (u64)mx + 1;
              }
              out.tables.push_back({sw.table, sw.table + cells * sw.entrySize});
              F.switches.push_back(std::move(sw));
            } else {
              F.unresolvedJump = found == Sw::Table;
              F.indirectCall = true;
              out.returns = true;
            }
            break;
          }
          case Flow::Ret:
            L.stop = true;
            out.returns = true;
            break;
          case Flow::Trap: {
            // __debugbreak() kodun ortasında olabilir; dolgu ise akış burada biter.
            const u8* nx = I.at(next);
            if (!nx || *nx == 0xCC || run.size() == 1 || foreign(next) || pdataRoot(next) != pdataRoot(a)) L.stop = true;
            break;
          }
          case Flow::Halt: {
            const u8* nx = I.at(next);
            if (!resumes_ || in.mn == I_int || !nx || *nx == 0xCC || *nx == 0x90 || !*nx || foreign(next) || pdataRoot(next) != pdataRoot(a)) L.stop = true;
            break;
          }
        }
        code.push_back(L);
        a = next;
        if (L.stop) break;
        if (L.flow == Flow::Call) {
          for (auto& t : out.tables)
            if (a >= t.first && a < t.second) L.stop = true;
          if (L.stop) {
            code.back().stop = true;
            if (L.target && !out.calls.empty()) out.calls.back().second = 3;
            break;
          }
          mark = {code.size(), out.refs.size(), out.starts.size(), out.codePtrs.size(), out.tails.size(), out.calls.size(), work.size(),
                  out.tables.size(), F.switches.size(), out.junk, F.indirectCall, out.returns, F.unresolvedJump};
        }
        if (code.size() > 400000) {
          F.badCode = true;
          return;
        }
      }
    }

    // Blokları kur: önce giriş, sonra adres sırası.
    std::vector<u64> lead;
    for (u64 l : leaders)
      if (at.count(l)) lead.push_back(l);
    std::sort(lead.begin(), lead.end(), [&](u64 x, u64 y) { return (x == start) != (y == start) ? x == start : x < y; });
    std::unordered_map<u64, u32> blockOf;
    for (u32 i = 0; i < lead.size(); i++) blockOf[lead[i]] = i;
    F.blocks.resize(lead.size());
    for (u32 i = 0; i < lead.size(); i++) {
      Block& b = F.blocks[i];
      b.start = lead[i];
      u64 a = lead[i];
      auto link = [&](u64 t) {
        if (auto it = blockOf.find(t); it != blockOf.end()) b.succ.push_back(it->second);
      };
      for (;;) {
        const Lite& L = code[at[a]];
        b.insns++;
        a += L.len;
        b.end = a;
        bool endBlock = L.stop || L.flow == Flow::CondJump;
        if (endBlock) {
          if (L.sw >= 0) {
            std::set<u32> seen;
            for (u64 t : F.switches[(size_t)L.sw].targets)
              if (auto it = blockOf.find(t); it != blockOf.end() && seen.insert(it->second).second) b.succ.push_back(it->second);
          } else if (L.flow == Flow::CondJump) {
            if (!L.tail) link(L.target);
            link(a);
          } else if (L.flow == Flow::Jump && L.target && !L.tail) {
            link(L.target);
          }
          break;
        }
        if (blockOf.count(a)) {
          link(a);
          break;
        }
        if (!at.count(a)) break;
      }
      F.bytes += (u32)(b.end - b.start);
      F.insns += b.insns;
    }
    for (u32 i = 0; i < F.blocks.size(); i++)
      for (u32 s : F.blocks[i].succ) F.blocks[s].pred.push_back(i);

    if (code.size() == 1 && code[0].flow == Flow::Jump) {
      const Insn& j = run.back();
      if (code[0].target) F.thunk = true, F.thunkTarget = code[0].target;
      else if (j.op[0].absMem())
        if (int im = P.importIndex((u64)j.op[0].imm); im >= 0) F.thunk = true, F.thunkImport = im;
    }
  }

  // Normal kullanıcı programlarında görülmeyen, veriyi komut sanınca çıkan komutlar
  static bool unusual(const Insn& in) {
    switch (in.mn) {
      case I_in: case I_out: case I_ins: case I_outs: case I_hlt: case I_cli: case I_sti: case I_retf: case I_iret: case I_into: case I_salc:
      case I_jmpf: case I_callf: case I_aaa: case I_aas: case I_aam: case I_aad: case I_daa: case I_das: case I_int1: return true;
      default: return false;
    }
  }

  // Adresi alınmış bir yer gerçekten fonksiyon başı olabilir mi?
  bool plausible(u64 va) const {
    if (!mayStart(va) || P.inZone(va)) return false;
    if (const UnwindEntry* u = I.unwindAt(va)) return I.base + u->begin == va && u->root == u->begin;
    if (textAt(va)) return false;
    const u8* p = I.at(va, 2);
    if (!p || (p[0] == 0 && p[1] == 0) || p[0] == 0xCC) return false;
    if (va & 15) {
      const u8* q = va > I.base + 3 ? I.at(va - 3, 3) : nullptr;
      if (!q || !(q[2] == 0xCC || q[2] == 0xC3 || q[2] == 0x90 || (q[0] == 0xC2 && q[2] == 0))) return false;
    }
    u64 a = va;
    for (int i = 0; i < 12; i++) {
      Insn in;
      if (!decodeAt(a, in)) return false;
      if (in.flow == Flow::Ret || in.flow == Flow::Jump || in.flow == Flow::Halt) return true;
      a = in.next();
    }
    return true;
  }

  std::vector<std::pair<u64, u64>> merged(std::vector<std::pair<u64, u64>> v) const {
    std::sort(v.begin(), v.end());
    std::vector<std::pair<u64, u64>> r;
    for (auto& x : v)
      if (!r.empty() && x.first <= r.back().second) r.back().second = std::max(r.back().second, x.second);
      else r.push_back(x);
    return r;
  }

  // Kendi istisna işleyicisini kuran programda ud2 ve hlt tuzak olabilir: işleyici, ardındaki komuttan sürdürür.
  // GCC, Rust ve Go bu komutları gelinmeyecek yerlere koyar.
  bool resumes_ = false;

  bool run() {
    resumes_ = P.build->lang == BuildInfo::Other && !I.rich.empty() &&
               std::any_of(I.imports.begin(), I.imports.end(), [](const Import& m) { return m.name == "AddVectoredExceptionHandler" || m.name == "RtlAddVectoredExceptionHandler"; });
    // 1) Kesin başlangıçlar
    step(0.02f, "Başlangıç noktaları toplanıyor");
    markFixed();
    findLeas();
    std::vector<u64> frontier;
    std::unordered_set<u64> tentative, rejected;  // tahminle eklenenler; bozuk çıkarsa geri alınır
    // __except gövdesi sahibinin yığınını kullanır: kendi başına fonksiyon değildir, sonda ayrıca eklenir
    P.eh = readExceptionBlocks(I);
    std::unordered_set<u64> bodies;
    for (auto& b : P.eh)
      if (b.kind == EhBlock::Except || b.pad) bodies.insert(b.handler);
    auto seed = [&](u64 va) {
      if (mayStart(va) && !bodies.count(va) && starts.insert(va).second) frontier.push_back(va);
    };
    auto guess = [&](u64 va) {
      if (bodies.count(va) || !mayStart(va)) return;
      hard.insert(va);
      if (starts.count(va) || rejected.count(va)) return;
      tentative.insert(va);
      seed(va);
    };
    for (auto& [rva, f] : P.fixes) {
      if (f.place == Fix::Func) seed(I.base + rva);
      if (!f.returns) stops(I.base + rva);
    }
    if (I.entryRva) seed(I.entry());
    for (u64 t : I.tlsCallbacks) seed(t);
    for (auto& u : I.unwind)
      if (u.root == u.begin && !P.inZone(I.base + u.begin)) seed(I.base + u.begin);
    for (auto& e : I.exports)
      if (e.forwarder.empty() && I.isCode(e.va)) {
        if (leavesToZone(e.va)) hard.insert(e.va), seed(e.va);
        else if (!I.unwindAt(e.va) || I.unwindAt(e.va)->begin == e.va - I.base) guess(e.va);
      }
    for (u32 g : I.guardFunctions)
      if (plausible(I.base + g)) seed(I.base + g);
    for (u64 t : importBridges()) seed(t);
    for (auto& s : P.build->symbols)
      if (s.func && (P.build->lang == BuildInfo::Go || plausible(s.va))) seed(s.va);
    for (auto& b : P.eh)
      if (b.kind != EhBlock::Except && !b.pad) seed(b.handler);
    for (auto& s : P.build->symbols)
      if (s.func && isNoReturnApi(s.name)) stops(s.va);
    for (auto& e : I.exports)
      if (e.forwarder.empty() && I.isCode(e.va) && isNoReturnApi(e.name)) stops(e.va);
    hard.insert(starts.begin(), starts.end());
    for (u64 b : bodies) frontier.push_back(b);

    // 2) Çağrıları izleyerek kapanış
    std::vector<u64> ptrs;
    std::vector<std::pair<u64, u64>> covered, tables;
    auto absorb = [&](Explored& e) {
      for (auto& b : e.fn.blocks) covered.push_back({b.start, b.end});
      tables.insert(tables.end(), e.tables.begin(), e.tables.end());
      ptrs.insert(ptrs.end(), e.codePtrs.begin(), e.codePtrs.end());
      for (auto& c : e.calls) hard.insert(c.first);
      for (u64 s : e.starts) seed(s);
    };
    auto close = [&]() -> bool {
      while (!frontier.empty()) {
        if (stopped()) return false;
        std::vector<Explored> res(frontier.size());
        parallelFor(frontier.size(), [&](size_t i) {
          if (!stopped()) explore(frontier[i], res[i], false);
        });
        frontier.clear();
        for (auto& e : res) {
          if (!I.driver && (e.fn.badCode || e.junk) && tentative.count(e.fn.va)) {
            starts.erase(e.fn.va);
            rejected.insert(e.fn.va);
            continue;
          }
          absorb(e);
        }
        std::sort(frontier.begin(), frontier.end());
      }
      return true;
    };
    step(0.08f, "Fonksiyonlar izleniyor");
    if (!close()) return false;

    auto inside = [](const std::vector<std::pair<u64, u64>>& v, u64 a) {
      auto it = std::upper_bound(v.begin(), v.end(), a, [](u64 x, auto& p) { return x < p.first; });
      return it != v.begin() && a < std::prev(it)->second;
    };

    // 3) Veri içindeki kod işaretçileri (sanal tablolar, geri çağrılar) ve lea ile alınan adresler
    step(0.30f, "Kod işaretçileri aranıyor");
    for (int round = 0; round < 8; round++) {
      covered = merged(std::move(covered));
      tables = merged(std::move(tables));
      if (round == 0) {
        for (u32 r : I.relocs) {
          u64 cell = I.base + r, v = 0;
          if (P.isCode(cell) || !I.readPtr(cell, v) || !I.isCode(v)) continue;
          ptrs.push_back(v);
        }
      }
      std::sort(ptrs.begin(), ptrs.end());
      ptrs.erase(std::unique(ptrs.begin(), ptrs.end()), ptrs.end());
      for (u64 p : ptrs)
        if (starts.count(p)) hard.insert(p);
        else if (!inside(covered, p) && !inside(tables, p) && plausible(p)) guess(p);
      ptrs.clear();
      if (frontier.empty()) break;
      if (!close()) return false;
    }

    // 4) Kapsanmayan boşluklarda hiç çağrılmayan fonksiyonlar
    step(0.42f, "Boşluklar taranıyor");
    for (int round = 0; round < 8; round++) {
      covered = merged(std::move(covered));
      tables = merged(std::move(tables));
      auto busy = covered;
      busy.insert(busy.end(), tables.begin(), tables.end());
      busy.insert(busy.end(), P.notCode.begin(), P.notCode.end());
      busy = merged(std::move(busy));
      std::vector<std::pair<u64, u64>> gaps;
      for (auto& s : I.sections) {
        if (!s.exec() || P.inZone(I.base + s.rva)) continue;
        u64 a = I.base + s.rva, e = std::min<u64>(a + s.vsize, I.end());
        for (auto it = std::lower_bound(busy.begin(), busy.end(), std::pair<u64, u64>{a, 0}); a < e; ++it) {
          u64 b = it == busy.end() ? e : std::min(e, it->first);
          if (a < b) gaps.push_back({a, b});
          if (it == busy.end()) break;
          a = std::max(a, it->second);
        }
      }
      std::vector<std::vector<Explored>> found(gaps.size());
      parallelFor(gaps.size(), [&](size_t i) {
        if (!stopped()) scanGap(gaps[i].first, gaps[i].second, found[i]);
      });
      bool any = false;
      for (auto& v : found)
        for (auto& e : v) {
          // Kimsenin çağırmadığı ve koruyucunun koduna giden parça, korunan bir fonksiyonun eski yerindeki artıktır
          if (e.fn.virt || leftover(e.fn.va)) continue;
          if (starts.insert(e.fn.va).second) any = true, tentative.insert(e.fn.va), absorb(e);
        }
      std::sort(frontier.begin(), frontier.end());
      if (!any) break;
      if (!close()) return false;
    }

    // 5) Son geçiş: bütün başlangıçlar biliniyor. Dönmeyen fonksiyonlar değiştikçe yinelenir.
    std::vector<u64> all(starts.begin(), starts.end());
    std::sort(all.begin(), all.end());
    std::vector<Explored> res;
    for (u64 t : throwers(all)) stops(t), P.setAutoName(t, "_CxxThrowException");
    for (int pass = 0; pass < 4; pass++) {
      if (stopped()) return false;
      step(0.50f + 0.08f * pass, "Akış grafikleri kuruluyor");
      res.assign(all.size(), {});
      parallelFor(all.size(), [&](size_t i) {
        if (!stopped()) explore(all[i], res[i], true);
      });
      // Yalnızca atlamayla ulaşılan ve gerçek bir fonksiyonun içinden akıp geçtiği yer fonksiyon başı değildir
      bool cut = false;
      for (auto& e : res)
        if (hard.count(e.fn.va))
          for (u64 t : e.falls)
            if (!hard.count(t) && starts.erase(t)) shared.insert(t), cut = true;
      if (cut) {
        all.assign(starts.begin(), starts.end());
        std::sort(all.begin(), all.end());
        pass--;
        continue;
      }
      if (!propagateNoReturn(all, res)) break;
    }
    if (stopped()) return false;
    addBodies(all, res);

    // 6) Sonuçları birleştir
    step(0.84f, "Referanslar birleştiriliyor");
    P.funcs.clear();
    P.funcs.reserve(all.size());
    size_t nx = 0;
    for (auto& e : res) nx += e.refs.size();
    P.xrefs.reserve(nx);
    for (size_t i = 0; i < all.size(); i++) {
      Explored& e = res[i];
      if (e.fn.blocks.empty()) continue;
      Function& f = e.fn;
      f.noreturn = noret.count(f.va) != 0;
      f.guessed = !hard.count(f.va) && !f.ehOwner;
      std::set<u64> cal(e.tails.begin(), e.tails.end());
      std::set<u32> api;
      for (auto& x : e.refs) {
        if (x.kind == XrefKind::Call && I.isCode(x.to)) cal.insert(x.to);
        if (int im = P.importIndex(x.to); im >= 0) api.insert((u32)im);
      }
      cal.erase(f.va);
      f.callees.assign(cal.begin(), cal.end());
      f.apis.assign(api.begin(), api.end());
      P.xrefs.insert(P.xrefs.end(), e.refs.begin(), e.refs.end());
      P.funcs.push_back(std::move(f));
      e.refs = {};
    }
    // Veri bölümlerindeki işaretçiler
    for (u32 r : I.relocs) {
      u64 cell = I.base + r, v = 0;
      if (P.isCode(cell)) continue;
      if (I.readPtr(cell, v) && v >= I.base + 0x1000 && I.contains(v)) P.xrefs.push_back({cell, v, XrefKind::Pointer});
    }
    auto key = [](const Xref& x) { return std::tuple(x.to, x.from, x.kind); };
    std::sort(P.xrefs.begin(), P.xrefs.end(), [&](auto& a, auto& b) { return key(a) < key(b); });
    P.xrefs.erase(std::unique(P.xrefs.begin(), P.xrefs.end(), [&](auto& a, auto& b) { return key(a) == key(b); }), P.xrefs.end());
    P.xrefByFrom_.resize(P.xrefs.size());
    for (u32 i = 0; i < P.xrefByFrom_.size(); i++) P.xrefByFrom_[i] = i;
    std::sort(P.xrefByFrom_.begin(), P.xrefByFrom_.end(), [&](u32 a, u32 b) { return P.xrefs[a].from < P.xrefs[b].from; });
    for (u32 i = 0; i < P.funcs.size(); i++) {
      P.funcIndex_[P.funcs[i].va] = i;
      for (auto& b : P.funcs[i].blocks) P.spans_.push_back({b.start, b.end, i});
    }
    std::sort(P.spans_.begin(), P.spans_.end(), [](auto& a, auto& b) { return a.start < b.start; });
    return true;
  }

  // İstisna bloklarının sahiplerini bulur; sahibinin akışında yer almayan __except gövdelerini ayrı fonksiyon olarak ekler
  void addBodies(std::vector<u64>& all, std::vector<Explored>& res) {
    if (P.eh.empty()) return;
    std::unordered_map<u64, size_t> ix;
    for (size_t i = 0; i < all.size(); i++) ix[all[i]] = i;
    if (!I.x64) {
      // Tabloyu gösteren kod: ya doğrudan sahibi ya da "mov eax, tablo ; jmp __CxxFrameHandler" köprüsü
      std::unordered_map<u64, std::vector<u64>> users;  // adres -> onu alan fonksiyonlar
      std::unordered_set<u64> want;
      for (auto& b : P.eh) want.insert(b.anchor);
      auto collect = [&] {
        for (size_t i = 0; i < all.size(); i++)
          for (auto& r : res[i].refs)
            if (r.kind == XrefKind::Address && want.count(r.to)) users[r.to].push_back(all[i]);
      };
      collect();
      want.clear();
      for (auto& [a, v] : users)
        for (u64 f : v) want.insert(f);
      std::unordered_map<u64, std::vector<u64>> direct = std::move(users);
      users.clear();
      collect();
      for (auto& b : P.eh) {
        auto it = direct.find(b.anchor);
        if (it == direct.end()) continue;
        b.func = it->second[0];
        if (b.kind == EhBlock::Catch || b.kind == EhBlock::Cleanup)
          if (auto q = users.find(b.func); q != users.end()) b.func = q->second[0];
      }
    }
    std::erase_if(P.eh, [](const EhBlock& b) { return !b.func; });
    std::stable_sort(P.eh.begin(), P.eh.end(), [](auto& a, auto& b) { return a.func < b.func; });
    std::map<u64, EhBlock*> extra;
    for (auto& b : P.eh) {
      if (b.kind != EhBlock::Except && !b.pad) continue;
      auto it = ix.find(b.func);
      b.inside = it != ix.end() && res[it->second].fn.blockAt(b.handler) >= 0;
      if (!b.inside && !ix.count(b.handler)) extra.try_emplace(b.handler, &b);
    }
    for (auto& [va, b] : extra) {
      Explored e;
      explore(va, e, true);
      if (e.fn.blocks.empty() || e.fn.badCode) continue;
      Function& f = e.fn;
      f.entrySp = 0, f.ehFrame = true;
      if (b->pad) {
        f.ehPad = true, f.entrySp = b->frame.sp;
        if (b->frame.reg >= 0) f.entryFpReg = (i8)b->frame.reg, f.entryFp = b->frame.regOff;
        if (!I.x64 && b->frame.reg >= 0) f.entrySp = std::min(f.entrySp, prologueDepth(b->func));
      } else if (I.x64) {
        const UnwindFrame u = unwindFrame(I, (u32)(b->func - I.base));
        f.entrySp = u.sp;
        if (u.reg >= 0) f.entryFpReg = (i8)u.reg, f.entryFp = u.regOff;
      } else {
        f.entryFpReg = RBP, f.entryFp = -4;
        f.entrySp = frameDepth(b->func);
      }
      all.push_back(va);
      res.push_back(std::move(e));
      ix[va] = all.size() - 1;
    }
    for (auto& b : P.eh)
      if (auto it = ix.find(b.handler); it != ix.end() && !b.inside && !res[it->second].fn.ehOwner) res[it->second].fn.ehOwner = b.func, res[it->second].fn.ehKind = b.kind;
    // x86'da catch, finally ve süzgeçler de sahibinin ebp'siyle çalışır; birkaç sahibin ortak kullandığı gövde dışarıda kalır
    if (!I.x64) {
      std::map<u64, std::set<u64>> owners;
      for (auto& b : P.eh) {
        if (!b.inside) owners[b.handler].insert(b.func);
        if (b.filter) owners[b.filter].insert(b.func);
      }
      for (auto& [va, own] : owners) {
        const auto it = ix.find(va);
        if (own.size() != 1 || it == ix.end()) continue;
        Function& f = res[it->second].fn;
        if (!f.ehOwner || f.ehFrame || f.ehOwner != *own.begin()) continue;
        f.ehFrame = true, f.entryFpReg = RBP, f.entryFp = handlerFrame(f.ehOwner), f.entrySp = frameDepth(f.ehOwner) - 0x40;
      }
    }
    // Adrese göre yeniden sırala
    std::vector<size_t> ord(all.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
    std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return all[a] < all[b]; });
    std::vector<u64> all2;
    std::vector<Explored> res2;
    for (size_t i : ord) all2.push_back(all[i]), res2.push_back(std::move(res[i]));
    all = std::move(all2), res = std::move(res2);
  }

  // x86: istisna gövdesi çalışırken ebp'nin gösterdiği yer. Çalışma zamanı onu kayıt düğümünün 12 bayt üstüne koyar;
  // "push ebp / mov ebp, esp" ile başlayan sahipte bu, onun kendi ebp'sidir.
  i32 handlerFrame(u64 f) const {
    i32 sp = 0;
    Insn in;
    for (u64 a = f; a < f + 80 && decodeAt(a, in) && in.flow == Flow::Next; a = in.next()) {
      const Operand &d = in.op[0], &s = in.op[1];
      if (in.mn == I_push) sp -= 4;
      else if (in.mn == I_pop) sp += 4;
      else if (in.mn == I_sub && d.isGpr() && d.reg.idx == RSP && s.isImm()) sp -= (i32)s.imm;
      else if (in.mn == I_mov && d.isMem() && d.seg == SegFS && s.isGpr() && s.reg.idx == RSP) return sp + 12;
      else if (in.mn == I_mov && d.isGpr() && d.reg.idx == RBP) return sp;
    }
    return -4;
  }

  // x86: giriş kodunun açtığı yığın
  i32 prologueDepth(u64 f) const {
    i32 sp = 0;
    Insn in;
    for (u64 a = f; a < f + 60 && decodeAt(a, in) && in.flow == Flow::Next; a = in.next()) {
      if (in.mn == I_push) sp -= 4;
      else if (in.mn == I_pop) break;
      else if (in.mn == I_sub && in.op[0].isGpr() && in.op[0].reg.idx == RSP && in.op[1].isImm()) return sp - (i32)in.op[1].imm;
    }
    return sp;
  }
  // x86: "mov [ebp-18h], esp" anındaki yığın derinliği
  i32 frameDepth(u64 f) const {
    i32 sp = 0;
    std::vector<i32> pushed;
    Insn in;
    for (u64 a = f; a < f + 200 && decodeAt(a, in); a = in.next()) {
      const Operand &d = in.op[0], &s = in.op[1];
      if (in.mn == I_push) sp -= 4, pushed.push_back(d.isImm() ? (i32)d.imm : 0);
      else if (in.mn == I_pop) sp += 4;
      else if (in.mn == I_sub && d.isGpr() && d.reg.idx == RSP && s.isImm()) sp -= (i32)s.imm;
      else if (in.mn == I_add && d.isGpr() && d.reg.idx == RSP && s.isImm()) sp += (i32)s.imm;
      else if (in.mn == I_mov && d.isMem() && d.base.cls == RC::Gpr && d.base.idx == RBP && s.isGpr() && s.reg.idx == RSP) return sp;
      else if (in.flow == Flow::Call && a < f + 24 && pushed.size() >= 2) return -4 - 0x20 - pushed[pushed.size() - 2];  // __SEH_prolog4(boyut, tablo)
      else if (in.flow != Flow::Next) break;
    }
    return sp;
  }

  // a'dan hemen önce akış bitiyor mu (dolgu, ret, jmp)?
  bool flowEndsBefore(u64 a) const {
    const u8* q = I.at(a - 1);
    if (!q || *q == 0xCC || *q == 0xC3 || *q == 0x90) return true;
    if (*q == 0 && (q = I.at(a - 3, 3)) != nullptr && q[0] == 0xC2) return true;
    Insn in;
    if ((q = I.at(a - 5, 5)) != nullptr && q[0] == 0xE9 && decodeAt(a - 5, in) && I.isCode(in.target())) return true;
    // Çok baytlı nop ile hizalama
    for (int n = 3; n <= 9; n++)
      if (I.at(a - n, (size_t)n) && decodeAt(a - n, in) && in.mn == I_nop && in.len == n) return true;
    return false;
  }

  // x86'da döngü başını hizalayan etkisiz komut mu (mov edi, edi; lea ecx, [ecx+0]; lea esp, [esp+0])?
  bool idle(u64 a, const Insn& in) const {
    if (in.mn == I_nop) return true;
    const u8* p = I.x64 || in.len < 2 ? nullptr : I.at(a, (size_t)in.len);
    if (!p) return false;
    const u8 mod = p[1] >> 6, reg = p[1] >> 3 & 7, rm = p[1] & 7;
    if (p[0] == 0x8B) return mod == 3 && reg == rm;
    if (p[0] != 0x8D || reg != rm || (mod != 1 && mod != 2)) return false;
    size_t q = 2;
    if (rm == 4 && p[q++] != 0x24) return false;
    for (; q < in.len; q++)
      if (p[q]) return false;
    return true;
  }

  // x86: a'da yakındaki koda giden adreslerden oluşan bir tablo varsa sonu, yoksa a
  u64 tableAt(u64 a) const {
    if (I.x64) return a;
    u64 e = a;
    for (const u8* p; (p = I.at(e, 4)) != nullptr; e += 4) {
      u32 t;
      std::memcpy(&t, p, 4);
      if (!I.isCode(t) || t + 0x10000ull < a || t > a + 0x10000ull) break;
    }
    return e >= a + 8 ? e : a;
  }

  // Hiçbir yerden ulaşılamayan [a, lim) aralığında peş peşe duran fonksiyonları bulur.
  void scanGap(u64 a, u64 lim, std::vector<Explored>& out) const {
    std::map<u64, u64> busy;  // bu aralıkta bulunan bloklar ve tablolar
    const u64 first = a;
    while (a < lim && !stopped()) {
      if (auto it = busy.upper_bound(a); it != busy.begin() && a < std::prev(it)->second) {
        a = std::prev(it)->second;
        continue;
      }
      const u8* p = I.at(a);
      if (!p) return;
      if (*p == 0xCC || *p == 0) {  // tek adımda: bozuk dosyada boş alan yüzlerce MB olabilir
        const u8* const e = p + std::min<u64>(lim - a, I.available(a));
        const u8* const q = std::find_if(p, e, [](u8 c) { return c != 0xCC && c != 0; });
        a += (u64)(q - p);
        continue;
      }
      if (const UnwindEntry* u = I.unwindAt(a)) { a = I.base + u->end; continue; }
      Insn in;
      if (!decodeAt(a, in)) { a = (a & ~15ull) + 16; continue; }
      // Hizalı adreste, int3 dolgusunun hemen ardındaki nop dolgu olamaz: fonksiyonun ilk komutudur (/hotpatch)
      if (in.mn == I_nop && ((a & 15) || in.len != 2 || a == first || *I.at(a - 1) != 0xCC)) { a = in.next(); continue; }
      u64 pad = a;  // geriye yalnızca hizalama dolgusu kaldıysa burada fonksiyon yoktur
      for (Insn x; pad < lim && decodeAt(pad, x) && idle(pad, x);) pad = x.next();
      if (pad >= lim) return;
      if (pad > a) {  // dolgunun ardında atlama tablosu duruyor: önceki fonksiyonun verisidir
        if (auto it = busy.upper_bound(pad); it != busy.begin() && pad < std::prev(it)->second) {
          a = std::prev(it)->second;
          continue;
        }
        if (const u64 e = tableAt(pad); e > pad) {
          a = e;
          continue;
        }
      }
      if ((a == first && !(a & 15)) || flowEndsBefore(a)) {
        Explored e;
        explore(a, e, false);
        if (!e.fn.badCode && !e.junk) {
          u64 end = a;
          for (auto& b : e.fn.blocks) {
            busy[b.start] = std::max(busy[b.start], b.end);
            if (b.start == a) end = b.end;
          }
          for (auto& t : e.tables) busy[t.first] = std::max(busy[t.first], t.second);
          if (mayStart(a)) out.push_back(std::move(e));
          a = end;
          continue;
        }
      }
      a = (a & ~15ull) + 16;
    }
  }

  // Peş peşe duran "jmp [içe aktarma]" köprüleri: çağrılmayanları da fonksiyondur, aralarına hizalı bir başlangıç düşmesin
  std::vector<u64> importBridges() const {
    std::vector<u64> r;
    for (auto& s : I.sections) {
      if (!s.exec() || s.vsize < 12) continue;
      const u8* p = I.mem.data() + s.rva;
      const size_t n = std::min<size_t>(s.vsize, I.mem.size() - s.rva);
      auto is = [&](size_t i) {
        if (i + 6 > n || p[i] != 0xFF || p[i + 1] != 0x25) return false;
        i32 d;
        std::memcpy(&d, p + i + 2, 4);
        return P.importIndex(I.x64 ? I.base + s.rva + i + 6 + (i64)d : (u64)(u32)d) >= 0;
      };
      for (size_t i = 0; i + 12 <= n; i++) {
        if (p[i] != 0xFF || p[i + 1] != 0x25 || !is(i) || !is(i + 6)) continue;
        for (; is(i); i += 6) r.push_back(I.base + s.rva + i);
        i--;
      }
    }
    return r;
  }

  // MSVC'nin _CxxThrowException'ı: istisna kodu 0xE06D7363 ile RaiseException çağıran küçük fonksiyon; geri dönmez
  std::vector<u64> throwers(const std::vector<u64>& all) const {
    std::vector<u64> r;
    u64 cell = 0;
    for (auto& m : I.imports)
      if (m.name == "RaiseException") cell = m.iat;
    if (!cell) return r;
    for (u64 va : all) {
      bool code = false, raise = false;
      Insn in;
      u64 a = va;
      for (int k = 0; k < 60 && decodeAt(a, in) && in.flow != Flow::Ret && in.flow != Flow::Jump; k++, a = in.next()) {
        if (in.flow == Flow::Call) {
          if (in.op[0].absMem() && (u64)in.op[0].imm == cell) raise = true;
          else break;
        }
        for (int i = 0; i < in.nops; i++) {
          const Operand& o = in.op[i];
          const u64 v = o.isImm() ? (u64)o.imm : o.isMem() && o.absMem() ? (u64)o.imm : 0;
          u32 w = 0;
          code |= o.isImm() && (u32)v == 0xE06D7363;
          if (v && I.contains(v, 4) && !I.isCode(v)) code |= I.read(v, w) && w == 0xE06D7363;
        }
        if (raise) break;
      }
      if (code && raise) r.push_back(va);
    }
    return r;
  }

  // true: küme büyüdü, grafikler yeniden kurulmalı
  bool propagateNoReturn(const std::vector<u64>& all, const std::vector<Explored>& res) {
    std::unordered_map<u64, size_t> ix;
    for (size_t i = 0; i < all.size(); i++) ix[all[i]] = i;
    size_t before = noret.size();
    // Derleyici, dönmeyeceğini bildiği çağrıların ardına int3 koyar.
    struct Vote {
      u32 total = 0, trap = 0, end = 0, last = 0;  // last: çağrı fonksiyonun son komutu
    };
    std::unordered_map<u64, Vote> votes;
    for (auto& e : res)
      for (auto& [t, k] : e.calls) {
        Vote& v = votes[t];
        v.total++, v.trap += k & 1, v.end += k == 3, v.last += k == 2;
      }
    for (auto& [t, v] : votes)
      if (v.end && v.trap * 10 >= v.total * 9) stops(t);
    // Fonksiyonun son komutu olan bir çağrı (ardında dolgusuz başka bir fonksiyon) dönmez. Aynı fonksiyona yapılan öteki
    // çağrıların ardındaki koda yalnız atlamayla geliniyorsa bu kesindir; düz devam eden bir yer varsa sınır yanlıştır.
    std::unordered_map<u64, u32> against;
    for (auto& [t, v] : votes)
      if (v.last && !noret.count(t)) against[t] = 0;
    if (!against.empty())
      for (auto& e : res) {
        if (std::none_of(e.calls.begin(), e.calls.end(), [&](auto& c) { return against.count(c.first) != 0; })) continue;
        Insn in;
        for (auto& b : e.fn.blocks)
          for (u64 a = b.start; a < b.end && decodeAt(a, in); a = in.next())
            if (in.flow == Flow::Call && in.next() < b.end)
              if (const auto it = against.find(in.target()); it != against.end()) it->second++;
      }
    for (auto& [t, k] : against)
      if (!k) stops(t);
    for (bool changed = true; changed;) {
      changed = false;
      for (size_t i = 0; i < all.size(); i++) {
        const Explored& e = res[i];
        if (e.returns || noret.count(all[i]) || e.fn.blocks.empty() || e.fn.badCode) continue;
        bool ret = false;
        for (u64 t : e.tails)
          if (!noret.count(t)) ret = true;
        if (!ret && stops(all[i])) changed = true;
      }
    }
    return noret.size() != before;
  }

  // ---------------------------------------------------------------- string'ler

  static bool textChar(u32 c) { return (c >= 0x20 && c < 0x7F) || c == '\t' || c == '\n' || c == '\r'; }
  // UTF-16 metinde kabul edilen harf aralıkları (Latin, Yunan, Kiril, genel noktalama)
  static bool wideChar(u32 c) {
    return textChar(c) || (c >= 0xA0 && c <= 0x24F) || (c >= 0x370 && c <= 0x4FF) || (c >= 0x2010 && c <= 0x2026) || c == 0x20AC;
  }

  void findStrings() {
    std::vector<std::vector<StringItem>> per(I.sections.size());
    parallelFor(I.sections.size(), [&](size_t si) {
      const Section& s = I.sections[si];
      u64 a = I.base + s.rva, e = std::min<u64>(a + s.vsize, I.end());
      if (!I.contains(a)) return;
      const u8* m = I.mem.data();
      // Kod bölümünde: dallanma hedefi olan komutların baytları metin sanılmasın
      auto referenced = [&](u64 va) { return !P.xrefsTo(va).empty() && (!s.exec() || P.functionContaining(va) < 0); };
      // Yükleyicinin tablolarındaki baytlar metin değildir
      std::vector<std::pair<u64, u64>> tables;
      for (int d : {3 /*istisna*/, 5 /*yeniden yerleştirme*/, 12 /*IAT*/})
        if (const auto [rva, size] = I.directory(d); rva && size) tables.push_back({I.base + rva, I.base + rva + size});
      const auto cells = [&](u64 from, u64 to) {  // [from, to) içindeki işaretçi hücresinin sonu; yoksa 0
        const auto it = std::lower_bound(I.relocs.begin(), I.relocs.end(), (u32)(from - I.base));
        return it != I.relocs.end() && I.base + *it < to ? I.base + *it + I.ptrSize() : u64{0};
      };
      while (a < e) {
        size_t o = (size_t)(a - I.base), lim = (size_t)(e - I.base);
        u8 c = m[o];
        if (c == 0) { a = I.skipZeros(a, e); continue; }
        if (const auto t = std::find_if(tables.begin(), tables.end(), [&](auto& x) { return a >= x.first && a < x.second; }); t != tables.end()) { a = t->second; continue; }
        // UTF-16
        if (!(a & 1) && o + 4 <= lim) {
          size_t p = o;
          std::wstring w;
          int ascii = 0;
          while (p + 2 <= lim) {
            u16 v = (u16)(m[p] | m[p + 1] << 8);
            if (!wideChar(v)) break;
            ascii += v < 0x80;
            w += (wchar_t)v;
            p += 2;
          }
          bool term = p + 2 <= lim && !m[p] && !m[p + 1];
          size_t need = referenced(a) ? 2 : 5;
          if (term && w.size() >= need && ascii * 2 >= (int)w.size() && (!s.exec() || referenced(a) || isData(a)) && !cells(a, I.base + p)) {
            per[si].push_back({a, (u32)(p - o), true, toUtf8(w)});
            a = I.base + p + 2;
            continue;
          }
        }
        // ASCII / UTF-8
        size_t p = o;
        size_t chars = 0;
        while (p < lim) {
          u8 b = m[p];
          if (textChar(b)) { p++, chars++; continue; }
          int n = (b & 0xE0) == 0xC0 && b >= 0xC2 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 && b <= 0xF4 ? 3 : 0;
          if (!n || p + n >= lim) break;
          bool good = true;
          for (int k = 1; k <= n; k++) good = good && (m[p + k] & 0xC0) == 0x80;
          if (!good) break;
          p += (size_t)n + 1, chars++;
        }
        bool term = p < lim && m[p] == 0;
        bool rf = referenced(a);
        // Önündeki ilgisiz bayt da harfe benziyorsa UTF-16 metnin ilk harfi buraya katılır: L"Software" -> "xS", "oftware"
        const size_t q = p - 1;
        const auto wideAt = [&](size_t k) { return k + 2 <= lim ? (u32)(m[k] | m[k + 1] << 8) : 0u; };
        if (term && p > o + 1 && !(q & 1) && m[q + 1] == 0 && textChar(wideAt(q + 2)) && textChar(wideAt(q + 4)) && (chars < 5 || referenced(I.base + q))) {
          a = I.base + q;
          continue;
        }
        if (const u64 next = cells(a, I.base + std::max(p, o + 1))) {
          a = next;
        } else if (term && chars >= (rf ? 3u : 5u) && (!s.exec() || rf || isData(a))) {
          per[si].push_back({a, (u32)(p - o), false, std::string((const char*)m + o, p - o)});
          a = I.base + p + 1;
        } else {
          a++;
          if (p > o + 1 && !rf) a = I.base + std::max(p, o + 1);
        }
      }
    });
    for (auto& v : per) P.strings.insert(P.strings.end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
    std::sort(P.strings.begin(), P.strings.end(), [](auto& a, auto& b) { return a.va < b.va; });
    if (P.build->lang != BuildInfo::Other) splitStrings();
  }

  // Go ve Rust metinleri sıfırla bitmez, arka arkaya durur; boyları ayrı tutulur: veride {adres, uzunluk} çiftlerinde,
  // kodda "lea r, [metin]" yakınındaki sabitte. Bilinen metinler kesilip çıkarılır, aralarda kalanlar ayrıca listelenir.
  struct Cut {
    u64 at;
    u32 n;      // 0: boyu bilinmiyor, sıradaki metne ya da sıfıra dek
    bool sure;  // adresin yanındaki sabit gerçekten boyu
    bool operator==(const Cut&) const = default;
    auto operator<=>(const Cut&) const = default;
  };

  // i. komut metnin adresini bir yazmaca yüklüyor. Adres belleğe yazılıyorsa boyu hemen yanına yazılan sabittir (ya da metnin
  // sonunu gösteren ikinci adresten çıkar); yazmaçta kalıyorsa sıradaki argüman yazmacına konan sabittir. Bulunamazsa 0
  u32 lengthBeside(const std::vector<Insn>& v, size_t i, u64 p) const {
    const u8 r = v[i].op[0].reg.idx;
    const int ps = I.ptrSize();
    auto fits = [&](i64 n) { return n > 0 && n <= 0x40000 && I.contains(p, (size_t)n) && readableText(I.at(p), (size_t)n); };
    auto sets = [](const Insn& y, int reg) { return y.nops && y.op[0].isGpr() && y.op[0].reg.idx == reg && (y.op[0].acc & AccW); };
    auto constant = [](const Insn& y) { return y.mn == I_mov && y.nops == 2 && y.op[1].isImm() && y.op[0].size >= 4; };
    // Bloğun i'yi içeren, çağrısız parçası
    size_t from = i, to = i;
    while (from && i - from < 12 && v[from - 1].flow == Flow::Next) from--;
    while (to + 1 < v.size() && to - i < 16 && v[to].flow == Flow::Next) to++;
    for (size_t k = i + 1; k <= to; k++) {
      const Insn& s = v[k];
      if (s.mn == I_mov && s.nops == 2 && s.op[0].isMem() && s.op[1].isGpr() && s.op[1].reg.idx == r && s.op[1].size == ps) {
        const Operand& a = s.op[0];
        for (size_t q = from; q <= to; q++) {
          const Insn& y = v[q];
          const Operand& c = y.op[0];
          if (y.mn != I_mov || y.nops != 2 || !c.isMem() || c.base != a.base || c.index != a.index || c.scale != a.scale || c.disp != a.disp + ps || c.size < 4) continue;
          if (y.op[1].isImm()) return fits(y.op[1].imm) ? (u32)y.op[1].imm : 0;
          if (!y.op[1].isGpr()) continue;
          for (size_t z = q; z-- > from;) {  // boyu ya da sonunun adresi önce yazmaca konmuş
            const Insn& t = v[z];
            if (!sets(t, y.op[1].reg.idx)) continue;
            const u64 at = t.nops == 2 && ((t.mn == I_lea && t.op[1].absMem()) || constant(t)) ? (u64)t.op[1].imm : 0;
            if (at > p && fits((i64)(at - p))) return (u32)(at - p);
            return constant(t) && fits(t.op[1].imm) ? (u32)t.op[1].imm : 0;
          }
        }
        return 0;
      }
      if (sets(s, r)) return 0;
    }
    static const std::vector<u8> win = {RCX, RDX, R8, R9}, go = {RAX, RBX, RCX, RDI, RSI, R8, R9, R10, R11}, fast = {RCX, RDX};
    const auto& order = !I.x64 ? fast : P.build->lang == BuildInfo::Go ? go : win;
    int next = -1;
    for (size_t k = 0; k + 1 < order.size(); k++)
      if (order[k] == r) next = order[k + 1];
    if (next < 0 && r == RAX) next = RDX;  // metin döndüren fonksiyon
    if (next < 0) return 0;
    // Çağrıdan önceki son değeri: ardındakilerden sonuncusu, yoksa önündekilerden en yakını
    const Insn* def = nullptr;
    for (size_t k = i + 1; k <= to; k++)
      if (v[k].flow == Flow::Next && sets(v[k], next)) def = &v[k];
    for (size_t k = i; !def && k-- > from;)
      if (sets(v[k], next)) def = &v[k];
    return def && constant(*def) && fits(def->op[1].imm) ? (u32)def->op[1].imm : 0;
  }

  void splitStrings() {
    std::vector<std::vector<Cut>> per(P.funcs.size());
    parallelFor(P.funcs.size(), [&](size_t fi) {
      std::vector<Insn> v;
      for (auto& b : P.funcs[fi].blocks) {
        v.clear();
        Insn in;
        for (u64 a = b.start; a < b.end && decodeAt(a, in); a = in.next()) v.push_back(in);
        for (size_t i = 0; i < v.size(); i++) {
          const Insn& x = v[i];
          if (x.nops != 2 || !x.op[0].isReg()) continue;
          const bool lea = x.mn == I_lea && x.op[1].absMem(), imm = !I.x64 && x.mn == I_mov && x.op[1].isImm() && x.op[1].size == 4;
          if (!lea && !imm) continue;
          const u64 p = (u64)x.op[1].imm;
          const Section* s = I.sectionAt(p);
          if (!s || s->exec() || s->write()) continue;
          if (const u32 n = lengthBeside(v, i, p)) {
            per[fi].push_back({p, n, true});
            continue;
          }
          // Yoksa en yakın sabit, tahmin olarak: önce ardındaki, sonra önündeki komutlar. Küçük sayılar çoğu kez başka şeydir,
          // bir sözcüğün ortasında biten metin de olmaz
          auto length = [&](const Insn& y) -> u32 {
            if (y.mn != I_mov || y.nops != 2 || !y.op[1].isImm() || y.op[0].size < 4) return 0;
            const u64 n = (u64)y.op[1].imm;
            if (n < 4 || n > 0x40000 || !I.contains(p, (size_t)n + 1) || !readableText(I.at(p), (size_t)n)) return 0;
            const u8* t = I.at(p) + n;
            return islower(t[-1]) && islower(t[0]) ? 0 : (u32)n;
          };
          u32 n = 0;
          for (size_t k = 1; k <= 5 && !n; k++) {
            if (i + k < v.size() && v[i + k - 1].flow == Flow::Next) n = length(v[i + k]);
            if (!n && k <= 3 && i >= k && v[i - k].flow == Flow::Next) n = length(v[i - k]);
          }
          per[fi].push_back({p, n, false});
        }
      }
    });
    std::vector<Cut> known;
    for (auto& [a, n] : P.build->texts) known.push_back({a, n, true});
    for (auto& v : per) known.insert(known.end(), v.begin(), v.end());
    // Boyu bulunamasa da gösterilen her yer bir metnin başıdır
    for (auto& s : P.strings) {
      if (s.wide) continue;
      const u64 end = s.va + s.bytes;
      auto it = std::upper_bound(P.xrefs.begin(), P.xrefs.end(), s.va, [](u64 v, const Xref& x) { return v < x.to; });
      for (; it != P.xrefs.end() && it->to < end; ++it)
        if (it->kind == XrefKind::Address || it->kind == XrefKind::Pointer)  // okumalar metnin ortasını da gösterir
          if (const Cut c{it->to, 0, false}; known.empty() || known.back() != c) known.push_back(c);
    }
    std::sort(known.begin(), known.end());
    // Aynı adresten başlayanlardan kesin olanı, yoksa en çok kullanılanı
    std::vector<std::pair<u64, u32>> pick;
    for (size_t i = 0; i < known.size();) {
      size_t j = i, best = 0;
      u32 len = 0;
      while (j < known.size() && known[j].at == known[i].at) {
        size_t k = j;
        while (k < known.size() && known[k] == known[j]) k++;
        if (const size_t w = !known[j].n ? 0 : (k - j) + (known[j].sure ? 1u << 30 : 0); w >= best && known[j].n) best = w, len = known[j].n;
        j = k;
      }
      pick.push_back({known[i].at, len}), i = j;
    }
    // Yeni Rust, biçimsiz iletilerin boyunu 2n+1 olarak saklar: "capacity overflow" 17 değil 35
    if (P.build->lang == BuildInfo::Rust) {
      const auto begins = [&](u64 a) { const auto it = std::lower_bound(pick.begin(), pick.end(), a, [](auto& x, u64 v) { return x.first < v; }); return it != pick.end() && it->first == a; };
      for (auto& [a, n] : pick)
        if (n > 3 && n % 2 && !begins(a + n) && begins(a + n / 2)) n /= 2;
    }
    std::vector<StringItem> out;
    size_t room = I.mem.size() * 2 + (16u << 20);  // iç içe geçmiş binlerce uzun metin belleği doldurmasın
    auto put = [&](u64 a, u64 b) {
      if (b - a > room) return;
      room -= (size_t)(b - a), out.push_back({a, (u32)(b - a), false, std::string((const char*)I.at(a), (size_t)(b - a))});
    };
    size_t at = 0;
    u64 done = 0;  // buraya kadarı bilinen metinlerle kaplı
    for (auto& s : P.strings) {
      const u64 end = s.va + s.bytes;
      for (; at < pick.size() && pick[at].first < s.va; at++)
        if (pick[at].second) put(pick[at].first, pick[at].first + pick[at].second), done = std::max(done, pick[at].first + pick[at].second);
      if (s.wide || at >= pick.size() || pick[at].first >= end) {
        if (s.va >= done) out.push_back(std::move(s));
        continue;
      }
      u64 a = std::max(s.va, done);
      for (; at < pick.size() && pick[at].first < end; at++) {
        const u64 p = pick[at].first;
        u32 n = pick[at].second;
        if (!n) {
          if (p < a) continue;  // bilinen bir metnin ortası
          n = (u32)((at + 1 < pick.size() ? std::min(pick[at + 1].first, end) : end) - p);
        }
        if (p > a && p - a >= (P.xrefsTo(a).empty() ? 5u : 3u)) put(a, p);
        put(p, p + n), a = std::max(a, p + n);
      }
      done = std::max(done, a);
      if (end > a && end - a >= 5) put(a, end);
    }
    for (; at < pick.size(); at++)
      if (pick[at].second) put(pick[at].first, pick[at].first + pick[at].second);
    // Kesilen yer bir harfin ortasına denk gelmişse görünür kısmı kalsın
    for (auto& s : out)
      if (!s.wide)
        while (!s.text.empty() && ((u8)s.text[0] & 0xC0) == 0x80) s.text.erase(0, 1);
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.va < b.va; });
    out.erase(std::unique(out.begin(), out.end(), [](auto& a, auto& b) { return a.va == b.va; }), out.end());
    P.strings = std::move(out);
  }

  // ---------------------------------------------------------------- isimler

  // Derleyicinin bıraktığı semboller: Go'nun fonksiyon tablosu, MinGW'nin COFF sembolleri
  void nameSymbols() {
    const BuildInfo& B = *P.build;
    for (auto& s : B.symbols) {
      P.setAutoName(s.va, s.name);
      const int k = s.func ? P.functionIndex(s.va) : -1;
      if (k < 0) continue;
      if (B.lang == BuildInfo::Go) P.funcs[(size_t)k].library = s.library;
      else if (I.kind != Image::Pe) P.funcs[(size_t)k].library = s.library;  // nesnenin kendi kodu tanınsa da kendi kodudur
      if (I.kind != Image::Pe && !P.mainVa && (s.name == "main" || s.name == "wmain" || s.name == "WinMain" || s.name == "wWinMain")) P.mainVa = s.va, mainName_ = s.name;
      if (!s.library && !s.file.empty()) P.setNote(s.va, "kaynak: " + s.file);
    }
    if (B.lang == BuildInfo::Go) {
      for (auto& s : B.symbols)
        if (s.name == "main.main") P.mainVa = s.va;
      for (auto& f : P.funcs)  // tabloda olmayanlar çalışma zamanının derleyici parçalarıdır
        if (!B.symbol(f.va) && !f.thunk) f.library = true;
      for (auto& t : B.goTypes) P.setAutoName(t.va, "type:" + t.name);
    }
    for (auto& p : B.places)
      for (auto& x : P.xrefsTo(p.va))
        if (I.isCode(x.from)) P.setNote(x.from, p.text);
  }

  // C'nin main'i Rust'ın başlatıcısına programın kendi main'ini verir
  void rustMain() {
    if (P.build->lang != BuildInfo::Rust || !P.mainVa) return;
    const Function* f = P.functionAt(P.mainVa);
    if (!f || f->blocks.size() != 1) return;
    Insn in;
    for (u64 a = f->va; a < f->blocks[0].end && decodeAt(a, in); a = in.next())
      if (in.mn == I_lea && in.op[1].absMem() && P.functionIndex((u64)in.op[1].imm) >= 0) {
        P.names_[P.mainVa] = "c_main";  // kitaplık imzaları ona "main" demiş olabilir
        P.mainVa = (u64)in.op[1].imm, mainName_ = "main";
        return;
      }
  }

  void nameThings() {
    if (I.entryRva) P.setAutoName(I.entry(), I.dll ? "DllEntryPoint" : "start");
    for (size_t i = 0; i < I.tlsCallbacks.size(); i++) P.setAutoName(I.tlsCallbacks[i], std::format("TlsCallback_{}", i));
    if (I.securityCookie) P.setAutoName(I.securityCookie, "__security_cookie");
    if (I.guardCheckPtr) P.setAutoName(I.guardCheckPtr, "__guard_check_icall_fptr");
    if (I.guardDispatchPtr) P.setAutoName(I.guardDispatchPtr, "__guard_dispatch_icall_fptr");
    for (auto& f : P.funcs) {
      if (f.thunkImport >= 0) P.setAutoName(f.va, demangle(I.imports[(size_t)f.thunkImport].name));
    }
    u64 was = 0;
    for (auto& x : P.xrefs) {  // hedefe göre sıralı
      if (x.to == was || (x.to & 3)) continue;
      was = x.to;
      const u8* p = I.at(x.to, 16);
      if (!p || (p[8] & 0xC0) < 0x80 || (I.isCode(x.to) && P.functionContaining(x.to) >= 0)) continue;
      if (const std::string& n = guidName(p); !n.empty()) P.setAutoName(x.to, n);
    }
    if (const Function* m = P.functionAt(P.mainVa); m && m->thunkImport >= 0) P.mainVa = 0;  // kitaplıkta: main başka dosyada
    if (!P.mainVa) findMain();
    rustMain();
    if (P.mainVa) {
      // Başlangıç kodunun istediği argümanlar geniş harfliyse wmain / wWinMain
      for (auto& m : I.imports)
        if (m.name.find("__wgetmainargs") != m.name.npos || m.name.find("_configure_wide_argv") != m.name.npos || m.name.find("_get_wide_winmain") != m.name.npos || m.name == "_wcmdln" || m.name == "__p__wcmdln") {
          mainName_ = mainName_ == "WinMain" ? "wWinMain" : "wmain";
          break;
        }
      P.setAutoName(P.mainVa, mainName_);
    }
    std::map<std::pair<u64, int>, int> count;
    std::unordered_map<u64, std::set<u64>> owners;  // noexcept fonksiyonların ortak temizliği kimseye ait değildir
    for (auto& b : P.eh) owners[b.handler].insert(b.func);
    for (auto& b : P.eh) {
      if (b.inside || P.functionIndex(b.handler) < 0 || P.derived_.count(b.handler)) continue;
      if (owners[b.handler].size() > 1) {
        const Function* h = P.functionAt(b.handler);
        if (h && h->insns <= 3 && h->callees.size() == 1 && P.symbol(h->callees[0]) == "terminate") P.setAutoName(b.handler, "__std_terminate");
        else P.setAutoName(b.handler, std::format("ortak_temizlik_{:X}", b.handler));
        continue;
      }
      static const char* const suffix[] = {"$catch", "$unwind", "$filter", "$except", "$finally"};
      P.derived_[b.handler] = {b.func, std::format("{}{}", suffix[b.kind], count[{b.func, b.kind}]++)};
    }
    for (auto& f : P.funcs)
      if (f.thunk && f.thunkTarget) {
        std::string n = P.symbol(f.thunkTarget);
        if (!n.empty()) P.setAutoName(f.va, "j_" + n);
      }
  }

  std::string mainName_ = "main";

  // CRT başlangıç kodu main'i çağırıp hemen ardından "yönetilen uygulama mı" denetimini yapar:
  //   call main ; mov ebx, eax ; call __scrt_is_managed_app ; test al, al
  void findMain() {
    if (I.dll || I.driver || !I.entryRva) return;
    std::vector<u64> cand;
    auto add = [&](u64 va) {
      if (std::find(cand.begin(), cand.end(), va) == cand.end()) cand.push_back(va);
    };
    add(I.entry());
    for (size_t i = 0; i < cand.size() && cand.size() < 40; i++)
      if (const Function* f = P.functionAt(cand[i]))
        for (u64 c : f->callees) add(c);
    auto body = [&](const Block& b) {
      std::vector<Insn> v;
      Insn in;
      for (u64 a = b.start; a < b.end && decodeAt(a, in); a = in.next()) v.push_back(in);
      return v;
    };
    // WinMain'e ilk argüman olarak modül adresi verilir. main bir atlama köprüsüyse asıl gövdeye gidilir.
    auto found = [&](const std::vector<Insn>& v, size_t i) {
      P.mainVa = v[i].target();
      for (size_t q = i > 8 ? i - 8 : 0; q < i; q++)
        for (int o = 0; o < v[q].nops; o++)
          if (((v[q].mn == I_lea && v[q].op[o].absMem()) || (v[q].mn == I_push && v[q].op[o].isImm())) && ((u64)v[q].op[o].imm & maskOf(I.ptrSize())) == I.base) mainName_ = "WinMain";
      for (int h = 0; h < 4; h++) {
        const Function* m = P.functionAt(P.mainVa);
        if (!m || !m->thunk || !m->thunkTarget) break;
        P.mainVa = m->thunkTarget;
      }
    };
    for (u64 va : cand) {
      const Function* f = P.functionAt(va);
      if (!f || f->blocks.size() < 4) continue;
      for (auto& b : f->blocks) {
        const std::vector<Insn> v = body(b);
        for (size_t i = 0; i + 3 < v.size(); i++) {
          if (v[i].flow != Flow::Call || !v[i].target()) continue;
          size_t k = i + 1;
          if (v[k].mn == I_add && v[k].op[0].isReg() && v[k].op[0].reg.idx == RSP) k++;
          if (k + 2 >= v.size()) continue;
          bool mv = v[k].mn == I_mov && v[k].op[0].isReg() && v[k].op[1].isReg() && v[k].op[1].reg.idx == RAX;
          bool chk = v[k + 1].flow == Flow::Call && v[k + 2].mn == I_test && v[k + 2].op[0].isReg() && v[k + 2].op[0].size == 1;
          if (!mv || !chk) continue;
          return found(v, i);
        }
      }
    }
    // msvcrt.dll kullanan eski programlar ve MinGW: _initterm'i çağıran başlangıç kodu
    // main'in sonucunu bir değişkene yazar, sonra exit'e verir.
    auto calls = [&](const Function& f, std::initializer_list<const char*> names) {
      for (auto& b : f.blocks)
        for (auto& in : body(b)) {
          if (in.flow != Flow::Call) continue;
          std::string n;
          if (const u64 t = in.target()) {
            const Function* c = P.functionAt(t);
            n = c && c->thunkImport >= 0 ? I.imports[(size_t)c->thunkImport].name : P.symbol(t);
          } else if (in.op[0].absMem()) {
            if (const Import* m = P.importAt((u64)in.op[0].imm)) n = m->name;
          }
          for (const char* w : names)
            if (n == w) return true;
        }
      return false;
    };
    for (u64 va : cand) {
      const Function* f = P.functionAt(va);
      if (!f || f->blocks.size() < 6 || !calls(*f, {"_initterm", "_initterm_e"}) || !calls(*f, {"exit", "_cexit"})) continue;
      for (auto& b : f->blocks) {
        const std::vector<Insn> v = body(b);
        for (size_t i = 0; i + 1 < v.size(); i++) {
          const u64 t = v[i].flow == Flow::Call ? v[i].target() : 0;
          if (!t) continue;
          const Function* c = P.functionAt(t);
          if (!c || c->thunkImport >= 0) continue;
          size_t k = i + 1;
          if (v[k].mn == I_add && v[k].op[0].isReg() && v[k].op[0].reg.idx == RSP && k + 1 < v.size()) k++;
          if (v[k].mn != I_mov || !v[k].op[0].isMem() || v[k].op[0].size != 4 || !v[k].op[1].isReg() || v[k].op[1].reg.idx != RAX) continue;
          if (!v[k].op[0].absMem() && v[k].op[0].base.idx != RBP) continue;
          return found(v, i);
        }
      }
    }
  }

  // Yanında PDB varsa sembolleri yükler. Dosyanın içindeki PDB yolu bilerek kullanılmaz:
  // zararlı bir dosya oraya uzak bir sunucu yazıp bağlantı kurdurabilir.
  void loadPdb() {
    if (I.path.empty() || I.pdbPath.empty()) return;
    size_t k = I.path.find_last_of(L"\\/");
    std::wstring dir = k == std::wstring::npos ? L"." : I.path.substr(0, k);
    static std::mutex m;
    std::lock_guard lk(m);
    HANDLE h = (HANDLE)this;
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_IGNORE_CVREC | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS | SYMOPT_IGNORE_NT_SYMPATH | SYMOPT_EXACT_SYMBOLS);
    if (!SymInitializeW(h, dir.c_str(), FALSE)) return;
    DWORD64 b = SymLoadModuleExW(h, nullptr, I.path.c_str(), nullptr, I.base, (DWORD)I.mem.size(), nullptr, 0);
    IMAGEHLP_MODULEW64 mi{};
    mi.SizeOfStruct = sizeof mi;
    if (b && SymGetModuleInfoW64(h, b, &mi) && mi.SymType == SymPdb) {
      P.hasPdb = true;
      SymEnumSymbolsW(
          h, b, L"*",
          [](PSYMBOL_INFOW s, ULONG, PVOID c) -> BOOL {
            auto* self = (Analyzer*)c;
            if (s->NameLen && s->Address) self->P.setAutoName(s->Address, prettyName(toUtf8({s->Name, wcsnlen(s->Name, s->NameLen)})));
            return TRUE;
          },
          this);
    }
    SymCleanup(h);
  }
};

// ---------------------------------------------------------------- Program

// Korunan fonksiyonun boşalan yeri: koruyucu oraya kendi kodunu ve bayt kodunu koyar, yani o da koruyucunun bölgesidir
static void addOldBodies(Program& P) {
  if (P.zones.empty()) return;
  const Image& I = *P.img;
  std::vector<u64> heads;
  for (auto& f : P.funcs)
    if (!f.guessed && !P.inZone(f.va)) heads.push_back(f.va);
  std::sort(heads.begin(), heads.end());
  std::vector<std::pair<u64, u64>> add;
  for (auto& f : P.funcs) {
    if (!f.virt || P.inZone(f.va) || f.blocks.empty()) continue;
    const Section* s = I.sectionAt(f.va);
    if (!s) continue;
    const auto next = std::upper_bound(heads.begin(), heads.end(), f.va);
    u64 lo = f.blocks[0].end, hi = std::min(next == heads.end() ? ~0ull : *next, I.base + s->rva + s->vsize);
    if (const UnwindEntry* u = I.unwindAt(f.va); u && I.base + u->root == f.va) {
      for (auto& e : I.unwind)
        if (e.root == u->root && e.begin != u->begin && !P.inZone(I.base + e.begin)) add.push_back({I.base + e.begin, I.base + e.end});
      hi = std::min(hi, I.base + u->end);
    }
    if (lo < hi) add.push_back({lo, hi});
  }
  P.zones.insert(P.zones.end(), add.begin(), add.end());
  std::sort(P.zones.begin(), P.zones.end());
  std::vector<std::pair<u64, u64>> out;
  for (auto& z : P.zones)
    if (!out.empty() && z.first <= out.back().second) out.back().second = std::max(out.back().second, z.second);
    else out.push_back(z);
  P.zones = std::move(out);
}

std::unique_ptr<Program> Program::analyze(std::shared_ptr<const Image> image, const Progress& progress, const std::atomic<bool>* cancel, const Fixes& fixes) {
  auto p = std::make_unique<Program>();
  p->img = std::move(image);
  p->fixes = fixes;
  for (auto& [rva, f] : fixes)
    if (const u64 a = p->img->base + rva; f.place == Fix::Data) {
      auto& v = p->notCode;
      if (!v.empty() && a <= v.back().second) v.back().second = std::max(v.back().second, a + f.size);
      else v.push_back({a, a + f.size});
    }
  for (u32 i = 0; i < p->img->imports.size(); i++) p->importIndex_.emplace(p->img->imports[i].iat, i);
  p->zones = protectorZones(*p->img);
  p->build = readBuildInfo(*p->img);
  Analyzer an(*p, progress, cancel);
  if (!an.run()) return nullptr;
  addOldBodies(*p);
  for (auto& e : p->img->exports)
    if (e.forwarder.empty()) {
      if (!e.name.empty()) p->setAutoName(e.va, demangle(e.name));
      if (int i = p->functionIndex(e.va); i >= 0) p->funcs[(size_t)i].exported = true;
    }
  an.step(0.88f, "Semboller okunuyor");
  an.loadPdb();
  if (!getenv("NESTER_IMZASIZ") && p->build->lang != BuildInfo::Go) nameLibrary(*p);
  an.nameSymbols();
  an.nameThings();
  go::mark(*p);
  findHelpers(*p);
  gcc::findStackGuard(*p);
  an.step(0.92f, "String'ler toplanıyor");
  an.findStrings();
  if (an.stopped()) return nullptr;
  an.step(1.0f, "Analiz bitti");
  return p;
}

bool Program::importStops(int import) const {
  const Import& m = img->imports[(size_t)import];
  const Fix* f = fixAt(m.iat);
  return f && f->returns >= 0 ? !f->returns : isNoReturnApi(m.name);
}

int Program::functionIndex(u64 va) const {
  auto it = funcIndex_.find(va);
  return it == funcIndex_.end() ? -1 : (int)it->second;
}

int Program::functionContaining(u64 va) const {
  auto it = std::upper_bound(spans_.begin(), spans_.end(), va, [](u64 v, const Span& s) { return v < s.start; });
  int best = -1;
  for (int back = 0; it != spans_.begin() && back < 8; back++) {
    --it;
    if (va >= it->end) continue;
    // Ortak kodda sahibi, başı bu adrese en yakın olan fonksiyondur
    const int k = (int)it->func;
    auto rank = [&](int i) { return funcs[(size_t)i].va <= va && !(funcs[(size_t)i].ehOwner && (funcs[(size_t)i].ehKind == EhBlock::Except || funcs[(size_t)i].ehPad)) ? funcs[(size_t)i].va : 0; };
    if (best < 0 || rank(k) > rank(best)) best = k;
  }
  return best;
}

bool Program::isVmCode(u64 va) const {
  if (inZone(va)) return true;
  if (interpreters.empty()) return false;
  const int i = functionContaining(va);
  return i >= 0 && isInterpreter(funcs[(size_t)i].va);
}

std::span<const Xref> Program::xrefsTo(u64 va) const {
  auto lo = std::lower_bound(xrefs.begin(), xrefs.end(), va, [](const Xref& x, u64 v) { return x.to < v; });
  auto hi = std::upper_bound(lo, xrefs.end(), va, [](u64 v, const Xref& x) { return v < x.to; });
  return {lo, hi};
}

std::vector<Xref> Program::xrefsFrom(u64 begin, u64 end) const {
  std::vector<Xref> r;
  auto lo = std::lower_bound(xrefByFrom_.begin(), xrefByFrom_.end(), begin, [&](u32 i, u64 v) { return xrefs[i].from < v; });
  for (; lo != xrefByFrom_.end() && xrefs[*lo].from < end; ++lo) r.push_back(xrefs[*lo]);
  return r;
}

int Program::importIndex(u64 iat) const {
  auto it = importIndex_.find(iat);
  return it == importIndex_.end() ? -1 : (int)it->second;
}

const StringItem* Program::stringAt(u64 va) const {
  auto it = std::lower_bound(strings.begin(), strings.end(), va, [](const StringItem& s, u64 v) { return s.va < v; });
  return it != strings.end() && it->va == va ? &*it : nullptr;
}

u64 Program::insnAt(u64 va) const {
  const int f = functionContaining(va);
  if (f < 0) return va;
  for (auto& b : funcs[(size_t)f].blocks) {
    if (va < b.start || va >= b.end) continue;
    x86::Insn in;
    for (u64 a = b.start; a <= va && decode(a, in); a = in.next())
      if (in.next() > va) return a;
  }
  return va;
}
bool Program::decode(u64 va, Insn& in) const {
  const u8* p = img->at(va);
  if (!p) {
    in = Insn{};
    in.va = va;
    in.len = 1;
    return false;
  }
  return x86::decode(p, img->available(va), va, img->x64, in);
}

std::string Program::symbol(u64 va) const {
  std::shared_lock lk(lock_);
  if (auto it = userNames_.find(va); it != userNames_.end()) return it->second;
  if (auto it = names_.find(va); it != names_.end()) return it->second;
  if (auto it = derived_.find(va); it != derived_.end()) {
    const u64 o = it->second.first;
    if (auto u = userNames_.find(o); u != userNames_.end()) return u->second + it->second.second;
    if (auto u = names_.find(o); u != names_.end()) return u->second + it->second.second;
    return std::format("sub_{:X}{}", o, it->second.second);
  }
  return {};
}

std::span<const EhBlock> Program::ehOf(u64 func) const {
  auto lo = std::lower_bound(eh.begin(), eh.end(), func, [](const EhBlock& b, u64 v) { return b.func < v; });
  auto hi = std::upper_bound(lo, eh.end(), func, [](u64 v, const EhBlock& b) { return v < b.func; });
  return {lo, hi};
}

std::vector<u32> Program::ehBodies(u64 func) const {
  std::vector<u32> v;
  for (auto& b : ehOf(func)) {
    if (b.inside || b.kind == EhBlock::Cleanup || b.kind == EhBlock::Filter) continue;
    const int k = functionIndex(b.handler);
    if (k >= 0 && funcs[(size_t)k].ehOwner == func && std::find(v.begin(), v.end(), (u32)k) == v.end()) v.push_back((u32)k);
  }
  return v;
}

std::string Program::label(u64 va) const {
  std::string s = symbol(va);
  if (!s.empty()) return s;
  if (int i = importIndex(va); i >= 0) return demangle(img->imports[(size_t)i].name);
  if (functionIndex(va) >= 0) return std::format("sub_{:X}", va);
  if (const StringItem* t = stringAt(va)) {
    std::string e = cEscape(t->text);
    if (e.size() > 60) {
      size_t k = 57;
      while (k && ((u8)e[k] & 0xC0) == 0x80) k--;  // UTF-8 karakterini bölme
      e = e.substr(0, k) + "...";
    }
    return std::string(t->wide ? "L\"" : "\"") + e + "\"";
  }
  if (isCode(va)) return std::format("loc_{:X}", va);
  if (img->sectionAt(va)) return std::format("data_{:X}", va);
  return {};
}

std::string Program::functionName(const Function& f) const {
  std::string s = symbol(f.va);
  return s.empty() ? std::format("sub_{:X}", f.va) : s;
}

bool Program::find(const std::string& name, u64& va, bool cell) const {
  if (name.empty()) return false;
  auto import = [&] {
    std::string_view s = name;
    if (s.starts_with("__imp_")) s.remove_prefix(6);
    std::string_view dll;
    if (const size_t k = s.find_first_of("!."); k != s.npos && k && k + 1 < s.size()) dll = s.substr(0, k), s = s.substr(k + 1);
    if (dll.size() && s.starts_with("dll!")) s.remove_prefix(4);
    for (auto& m : img->imports)
      if (m.name == s && (dll.empty() || (m.dll.size() >= dll.size() && !_strnicmp(m.dll.c_str(), dll.data(), dll.size())))) return va = m.iat, true;
    for (auto& m : img->imports)
      if (m.name.size() > s.size() && m.name[0] == '?' && demangle(m.name) == name) return va = m.iat, true;
    return false;
  };
  if (cell && import()) return true;
  if (name[0] == '?') {  // süslü C++ adı olduğu gibi yazılmış
    for (auto& e : img->exports)
      if (e.name == name && e.forwarder.empty()) return va = e.va, true;
    for (auto& y : img->symbols)
      if (y.name == name) return va = img->base + y.rva, true;
  }
  {
    std::shared_lock lk(lock_);
    for (auto* m : {&userNames_, &names_})
      for (auto& [a, n] : *m)
        if (n == name && !(m == &names_ && userNames_.count(a))) return va = a, true;
  }
  for (auto& [a, d] : derived_)
    if (name.ends_with(d.second) && symbol(a) == name) return va = a, true;
  if ((name == "main" || name == "WinMain") && mainVa) return va = mainVa, true;
  std::string_view h = name;
  for (const char* k : {"sub_", "loc_", "data_", "0x", "0X"})
    if (h.starts_with(k)) { h.remove_prefix(strlen(k)); break; }
  if (!h.empty() && h.size() <= 16 && h.find_first_not_of("0123456789abcdefABCDEF") == h.npos) {
    const u64 a = strtoull(std::string(h).c_str(), nullptr, 16);
    if (img->contains(a)) return va = a, true;
  }
  return !cell && import();
}

bool Program::isUserNamed(u64 va) const {
  std::shared_lock lk(lock_);
  return userNames_.count(va) != 0;
}

void Program::rename(u64 va, const std::string& name) {
  std::unique_lock lk(lock_);
  if (name.empty()) userNames_.erase(va);
  else userNames_[va] = name;
}

void Program::setAutoName(u64 va, const std::string& name) {
  if (name.empty()) return;
  std::unique_lock lk(lock_);
  names_.try_emplace(va, name);
}

std::string Program::note(u64 va) const {
  std::shared_lock lk(lock_);
  auto it = notes_.find(va);
  return it == notes_.end() ? std::string() : it->second;
}
void Program::setNote(u64 va, const std::string& text) {
  std::unique_lock lk(lock_);
  if (text.empty()) notes_.erase(va);
  else notes_[va] = text;
}
std::vector<Program::Remark> Program::remarks(u64 begin, u64 end) const {
  std::vector<Remark> r;
  std::shared_lock lk(lock_);
  for (auto it = comments_.lower_bound(begin); it != comments_.end() && it->first < end; ++it) r.push_back({it->first, true, it->second});
  const size_t mid = r.size();
  for (auto it = notes_.lower_bound(begin); it != notes_.end() && it->first < end; ++it) r.push_back({it->first, false, it->second});
  if (mid && mid < r.size()) std::stable_sort(r.begin(), r.end(), [](const Remark& a, const Remark& b) { return a.va < b.va; });
  return r;
}
std::string Program::comment(u64 va) const {
  std::shared_lock lk(lock_);
  auto it = comments_.find(va);
  return it == comments_.end() ? std::string() : it->second;
}

void Program::setComment(u64 va, const std::string& text) {
  std::unique_lock lk(lock_);
  if (text.empty()) comments_.erase(va);
  else comments_[va] = text;
}

FormatOptions Program::formatOptions() const {
  return {[this](u64 va) { return img->contains(va) ? label(va) : std::string(); }};
}

// Not dosyası: her satır "n|c <rva hex> <metin>" biçiminde, metin JSON kaçışlı.
void Program::copyNotes(const Program& from) {
  std::shared_lock a(from.lock_);
  std::unique_lock b(lock_);
  userNames_ = from.userNames_, comments_ = from.comments_, over_ = from.over_;
}

std::shared_ptr<const Overrides> Program::overrides() const {
  static const auto none = std::make_shared<const Overrides>();
  std::shared_lock lk(lock_);
  return over_ ? over_ : none;
}
void Program::setOverrides(std::shared_ptr<const Overrides> o) {
  std::unique_lock lk(lock_);
  over_ = std::move(o);
}

bool Program::saveNotes(const std::wstring& path, const std::string& extra) const {
  std::shared_lock lk(lock_);
  std::string s = "nester-notlar 1 " + img->sha256 + "\n";
  std::map<u64, std::string> n(userNames_.begin(), userNames_.end());
  for (auto& [va, t] : n) s += std::format("n {:X} {}\n", va - img->base, jsonEscape(t));
  for (auto& [va, t] : comments_) s += std::format("c {:X} {}\n", va - img->base, jsonEscape(t));
  if (over_) {
    const Overrides& o = *over_;
    const u64 b = img->base;
    if (o.types && !o.types->empty()) s += "t 0 " + jsonEscape(o.types->source()) + "\n";
    for (auto& [va, t] : o.protos) s += std::format("f {:X} {}\n", va - b, jsonEscape(t));
    for (auto& [va, t] : o.globals) s += std::format("g {:X} {}\n", va - b, jsonEscape(t.text));
    for (auto& [k, l] : o.locals) s += std::format("l {:X} {}\n", k.first - b, jsonEscape(k.second + "\t" + l.name + "\t" + l.type.text));
    for (auto& [va, t] : o.marks) s += std::format("i {:X} .{}\n", va - b, jsonEscape(t));
    for (auto& [va, t] : o.tags) s += std::format("e {:X} {}\n", va - b, jsonEscape(t));
    for (auto& [va, t] : o.stops) s += std::format("k {:X} {}\n", va - b, jsonEscape(std::format("{}{}\t{}\t{}", (int)t.on, (int)t.silent, t.condition, t.log)));
    for (auto& [k, t] : o.numbers) s += std::format("s {:X} {}\n", k.first - b, jsonEscape(std::format("{:X}\t{}", k.second, t)));
  }
  return writeFile(path, s + extra);
}

bool Program::loadNotes(const std::wstring& path) {
  std::vector<u8> d;
  std::string err;
  if (!readFile(path, d, err)) return false;
  std::string_view s((const char*)d.data(), d.size());
  if (s.rfind("nester-notlar 1 ", 0) != 0) return false;
  auto unescape = [](std::string_view t) {
    std::string r;
    for (size_t i = 0; i < t.size(); i++) {
      if (t[i] != '\\' || i + 1 >= t.size()) { r += t[i]; continue; }
      char c = t[++i];
      if (c == 'n') r += '\n';
      else if (c == 'r') r += '\r';
      else if (c == 't') r += '\t';
      else if (c == 'u' && i + 4 < t.size()) r += (char)strtoul(std::string(t.substr(i + 1, 4)).c_str(), nullptr, 16), i += 4;
      else r += c;
    }
    return r;
  };
  auto o = std::make_shared<Overrides>();
  std::unique_lock lk(lock_);
  size_t i = s.find('\n');
  while (i != s.npos && ++i < s.size()) {
    size_t j = s.find('\n', i);
    std::string_view ln = s.substr(i, j == s.npos ? s.npos : j - i);
    i = j;
    size_t sp = ln.find(' ', 2);
    if (ln.size() < 4 || sp == ln.npos || ln[1] != ' ' || !strchr("nctfglsiek", ln[0])) continue;
    u64 va = img->base + strtoull(std::string(ln.substr(2, sp - 2)).c_str(), nullptr, 16);
    const std::string t = unescape(ln.substr(sp + 1));
    if (ln[0] == 'n' || ln[0] == 'c') {
      (ln[0] == 'n' ? userNames_[va] : comments_[va]) = t;
      continue;
    }
    const size_t a = t.find('\t'), b = a == t.npos ? a : t.find('\t', a + 1);
    if (ln[0] == 't') {
      auto u = std::make_shared<UserTypes>(img->x64);
      std::string e;
      if (u->add(t, e)) o->types = u;
    } else if (ln[0] == 'f') {
      o->protos[va] = t;
    } else if (ln[0] == 'g') {
      o->globals[va].text = t;
    } else if (ln[0] == 'i') {
      o->marks[va] = t.empty() ? t : t.substr(1);
    } else if (ln[0] == 'e') {
      o->tags[va] = t;
    } else if (ln[0] == 'k' && a >= 2 && b != t.npos) {
      o->stops[va] = {t[0] == '1', t[1] == '1', t.substr(a + 1, b - a - 1), t.substr(b + 1)};
    } else if (ln[0] == 'l' && b != t.npos) {
      auto& l = o->locals[{va, t.substr(0, a)}];
      l.name = t.substr(a + 1, b - a - 1), l.type.text = t.substr(b + 1);
    } else if (ln[0] == 's' && a != t.npos) {
      o->numbers[{va, strtoull(t.c_str(), nullptr, 16)}] = t.substr(a + 1);
    }
  }
  if (!o->empty()) over_ = std::move(o);
  return true;
}

}  // namespace nester
