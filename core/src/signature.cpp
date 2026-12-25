// Fonksiyon imzaları: hangi yazmaç ve yığın hücreleri parametre, dönüş değeri var mı, kaç bayt temizliyor.
// Her fonksiyon blok blok "kullanır / yazar / çağırır" olaylarına indirgenir; canlılık analizi çağrı grafiği
// üzerinde sonuç değişmeyene kadar yinelenir.
#include "golang.h"
#include "helpers.h"
#include "nester/decompiler.h"
#include "vcalls.h"

namespace nester {
using namespace x86;

namespace {
constexpr RegSet kArg64 = 0x0F0000 | (1 << RCX) | (1 << RDX) | (1 << R8) | (1 << R9);  // xmm0-3 + rcx rdx r8 r9
constexpr RegSet kVol64 = 0x3F0000 | 0x0F07;
constexpr RegSet kVol32 = 0xFF0000 | 0x07;
constexpr int kArgOrder[4] = {RCX, RDX, R8, R9};

struct Event {
  RegSet use = 0, def = 0;
  i32 call = -1;  // calls indeksi; bu olay bir çağrı
};

struct CallRef {
  u64 func = 0;     // doğrudan hedef (köprüler çözülmüş)
  i32 import = -1;  // içe aktarma
  bool tail = false;
  bool cond = false;  // "jg f": koşul tutmazsa akış sürer
  Helper helper = Helper::None;
  u64 at = 0;       // çağrının adresi
  i32 group = -1;   // sanal çağrı: hedefi olabilecek metotların öbeği (VGroups)
  bool atEntry = false;  // kuyruk çağrısı ve yığın girişteki gibi: çağrılan, bu fonksiyonun yığın parametrelerini görür
};

struct Sum {
  struct B {
    std::vector<Event> ev;
    std::vector<u32> succ;
    bool ret = false, tail = false;
  };
  std::vector<B> blocks;
  std::vector<CallRef> calls;
  RegSet liveIn = 0;
  std::map<i32, u8> stackArgs;            // girişteki [sp+x] -> okunan boyut
  std::array<u8, 32> width{};             // parametre yazmacının okunduğu en büyük boyut
  u8 raxWidth = 0;                        // dönüşte rax'in anlamlı genişliği
  bool raxAllDefined = false;             // her ret yolunda rax bilerek yazılmış
  bool xmm0AllDefined = false;
  bool raxFresh = false, xmmFresh = false;  // en az bir dönüşte, yazıldıktan sonra hiç okunmamış değer var
  bool edxPair = false, edxAll = false;   // x86: her dönüşte edx de bilerek yazılmış (edx:eax çifti)
  bool edxSet = false;                    // x86: her dönüşte edx'te bir değer var
  std::vector<CallRef> raxFrom, xmmFrom;  // dönüş değerini üreten çağrılar
  bool st0 = false;                       // x87 yığınında değer bırakıyor
  bool stWant = false;                    // çağıranlar x87 sonucunu kullanıyor
  std::vector<i32> bare;                  // x87 yığını boş görünen dönüşlerden önceki son çağrılar: değer varsa onlar bırakmıştır
  std::vector<u8> stRet;                  // calls ile aynı sırada: x87 sonucu kullanılıyor, demek ki float döndürüyor
  std::vector<CallRef> stFrom;            // x86: dönüşten önce x87'ye dokunmayan son çağrı; float döndürüyorsa sonuç o değerdir
  int rets = 0;
  bool outRet = false;                    // x86: ilk parametrenin gösterdiği yeri yalnız dolduruyor ve onu eax'te bırakıyor (gizli sonuç göstericisi)
  bool x64 = true;
  std::set<i32> leaArgs, readArgs;        // yığın parametreleri: yalnız adresi alınan / okunan
  std::set<i32> direct, walk;             // x86: esp/ebp üzerinden doğrudan erişilen; adresi alınıp ilerletilen (va_arg)
  u8 homeStore = 0, homeUse = 0;          // x64: giriş değeri kendi yuvasına yazılan / başka işte kullanılan yazmaç parametreleri
  RegSet soft = 0, hard = 0;              // x86: girişteki ecx / edx'in yalnız "push" ile / başka bir komutla okunması
  int fixedArgs = -1;                     // değişken argümanlı fonksiyonda sabit parametre sayısı
  i32 pops = -1;
  bool wantInt = false, wantFloat = false, wantEdx = false;  // çağıranlar dönüş değerini kullanıyor
  bool effect = false;                    // yığın dışına yazıyor ya da başka fonksiyon çağırıyor
  bool hasCaller = false;
  bool tailOnly = false;                  // bütün çıkışlar kuyruk çağrısı
  bool fp = false;                        // içinde xmm ya da x87 kullanan komut var
  // Go: saklama yolundan okunan parametreler, bilerek döndürülen yazmaçlar, çağıranların kullandığı sonuçlar
  bool goSpill = false, goInfo = false, goAll = true;
  std::vector<go::Spill> goParams;
  std::vector<go::Piece> goPieces;
  std::set<i32> goWrites;                 // gövdenin yazdığı [giriş sp + x] yerleri: parametre değil, saklama ya da sonuç
  RegSet goRet = 0, wantAll = 0;
  RegSet goMax = ~0ull;                   // her dönüşte değer taşıyan yazmaçlar: sonuçlar bunun dışına çıkamaz
  struct Pass {                           // ardından dönülen çağrı ve dönüşe kadar el değmeyen yazmaçlar
    CallRef c;
    RegSet keep = 0;
    bool same = false;                    // dönüş aynı satırda (return f(x)) ya da kuyruk atlaması
    bool sure = false;                    // fonksiyon tek satırlık değil: aynı satırdan dönüş, sonuç döndürüldüğünü gösterir
  };
  std::vector<Pass> goPass;
  RegSet goSoft = 0;                      // içine alınmış fonksiyonun son çağrısının sonuçları: büyük olasılıkla bunun da sonucu
  bool goVoid = false;                    // gövdenin kapanan ayracından dönülüyor: sonuç yok
  std::array<u8, 32> goWidth{};
};
}  // namespace

struct SigBuilder {
  const Program& P;
  const Image& I;
  Signatures& S;
  const ClassMap* C;
  const bool x64;
  const int ps;
  std::vector<Sum> sums;

  // x86: ondalık sonuç st0'da döner ve onu çağıran boşaltmak zorundadır. Boş yığından değer alan bir çağıran, çağrılanın
  // ondalık döndürdüğünü kesin gösterir; gövdesinden anlaşılmasa da (sonucu başka bir çağrı bırakmışsa) işler.
  void x87Returns() {
    const size_t n = sums.size();
    // Değer bırakabilen fonksiyonlar: gövdesi bırakıyor ya da dönüşten önceki son çağrı bırakabiliyor
    std::vector<u8> may(n, 0), sure(n, 0);
    std::vector<u32> sites(n, 0), uses(n, 0);
    for (size_t i = 0; i < n; i++) sure[i] = may[i] = sums[i].st0;
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < n; i++) {
        if (sure[i]) continue;
        u8 a = may[i], b = 0;
        auto from = [&](const CallRef& c) {
          if (c.helper == Helper::MathSt) a = b = 1;
          if (c.helper != Helper::None) return;
          bool any = false;
          eachTarget(c, [&](size_t k) { any = true, a |= may[k], b |= sure[k]; });
          if (!any) a = 1;
        };
        for (i32 k : sums[i].bare) from(sums[i].calls[(size_t)k]);
        for (auto& c : sums[i].calls)
          if (c.tail) from(c);
        if (a != may[i] || b != sure[i]) may[i] = a, sure[i] = b, ch = true;
      }
    }
    for (auto& s : sums)
      for (size_t c = 0; c < s.calls.size(); c++)
        if (!s.calls[c].tail) eachTarget(s.calls[c], [&](size_t k) { sites[k]++, uses[k] += s.stRet[c]; });
    std::vector<size_t> work;
    auto want = [&](const CallRef& c, bool direct) {
      if (c.helper != Helper::None) return;
      if (direct && !c.func) S.st0_.insert(c.at);
      eachTarget(c, [&](size_t k) {
        if (sums[k].stWant || !(direct ? may : sure)[k]) return;
        if (uses[k] * 2 < sites[k]) return;  // çağıranların çoğu boşaltmıyorsa derinlik hesabı yanılmıştır
        sums[k].stWant = true, work.push_back(k);
      });
    };
    for (auto& s : sums) {
      for (size_t c = 0; c < s.stRet.size(); c++)
        if (s.stRet[c]) want(s.calls[c], true);
      if (s.st0)  // dönüşlerden biri değer bırakıyorsa hepsi bırakır
        for (i32 k : s.bare) want(s.calls[(size_t)k], false);
    }
    while (!work.empty()) {
      Sum& s = sums[work.back()];
      work.pop_back();
      s.st0 = true;
      for (i32 k : s.bare) want(s.calls[(size_t)k], false);
      for (auto& c : s.calls)
        if (c.tail) want(c, false);
    }
  }

  SigBuilder(const Program& p, Signatures& s, const ClassMap* c) : P(p), I(*p.img), S(s), C(c), x64(I.x64), ps(I.ptrSize()) {}

  // Derleyici yardımcısının okuduğu ve sonucunu bıraktığı yazmaçlar
  static RegSet helperDefs(Helper h) {
    switch (h) {
      case Helper::LToD: case Helper::ULToD: case Helper::Math: return xmmBit(0);
      case Helper::DToUI: return gprBit(RAX);
      case Helper::MathSt: return 0;
      default: return h >= Helper::Ftol ? gprBit(RAX) | gprBit(RDX) : RegSet(0);
    }
  }
  static RegSet helperUses(Helper h) {
    switch (h) {
      case Helper::LShl: case Helper::LShr: case Helper::ULShr: return gprBit(RAX) | gprBit(RDX) | gprBit(RCX);
      case Helper::LToD: case Helper::ULToD: return gprBit(RCX) | gprBit(RDX);
      case Helper::DToL: case Helper::DToUL: case Helper::DToUI: return xmmBit(0);
      case Helper::Math: return xmmBit(0) | xmmBit(1);
      default: return 0;
    }
  }

  // Komutun x87 yığınında hazır bulmak zorunda olduğu değer sayısı ve yığını ne kadar büyüttüğü
  static std::pair<int, int> x87Stack(const Insn& q) {
    const Operand &a = q.op[0], &o = q.op[1];
    const int top = std::max(q.nops > 0 && a.isReg() ? a.reg.idx : -1, q.nops > 1 && o.isReg() ? o.reg.idx : -1) + 1;
    const bool mem = q.nops > 0 && a.isMem();
    switch (q.mn) {
      case I_fld: return {mem ? 0 : top, 1};
      case I_fild: case I_fld1: case I_fldz: case I_fldpi: case I_fldl2e: case I_fldl2t: case I_fldlg2: case I_fldln2: return {0, 1};
      case I_fst: case I_fist: return {mem ? 1 : top, 0};
      case I_fstp: case I_fistp: case I_fisttp: return {mem ? 1 : top, -1};
      case I_faddp: case I_fsubp: case I_fsubrp: case I_fmulp: case I_fdivp: case I_fdivrp: case I_fcomip: case I_fucomip: return {std::max(top, 2), -1};
      case I_fcomp: case I_fucomp: return {mem ? 1 : std::max(top, 2), -1};
      case I_ficomp: return {1, -1};
      case I_fcompp: case I_fucompp: return {2, -2};
      case I_fyl2x: case I_fyl2xp1: case I_fpatan: return {2, -1};
      case I_fprem: case I_fprem1: case I_fscale: return {2, 0};
      case I_fptan: case I_fsincos: return {1, 1};
      case I_fadd: case I_fsub: case I_fsubr: case I_fmul: case I_fdiv: case I_fdivr: case I_fcom: case I_fucom: case I_fcomi: case I_fucomi: case I_fcmovcc: case I_fxch: return {mem ? 1 : q.nops > 1 ? top : std::max(top, 2), 0};  // "fmul st(0), st(0)" tek değer ister
      case I_fiadd: case I_fisub: case I_fisubr: case I_fimul: case I_fidiv: case I_fidivr: case I_ficom: case I_fabs: case I_fchs: case I_fsqrt: case I_fsin: case I_fcos: case I_frndint: case I_f2xm1: case I_ftst: return {1, 0};
      default: return {0, 0};
    }
  }

  // Dolaylı çağrılardan hedefi bilinenler, komut adresine göre
  struct RegCalls {
    std::unordered_map<u64, i32> imports, groups;
  };
  std::vector<RegCalls> callMap;  // fonksiyon sırasıyla
  std::unique_ptr<VGroups> groups;
  std::vector<i32> groupPops, impPops;  // impPops: içe aktarmaların yığından attığı bayt
  std::vector<u8> impKnown;
  template <class F>
  void eachTarget(const CallRef& c, F&& fn) const {  // programın içindeki hedefler
    if (c.group >= 0) {
      for (u32 k : groups->funcs[(size_t)c.group]) fn((size_t)k);
    } else if (const int k = c.import < 0 && c.func ? P.functionIndex(c.func) : -1; k >= 0) {
      fn((size_t)k);
    }
  }
  CallRef resolve(const Insn& in, const RegCalls& rc) const {
    CallRef c;
    u64 t = in.target();
    if (!t && in.nops && in.op[0].absMem()) c.import = P.importIndex((u64)in.op[0].imm);
    if (!t && c.import < 0) {
      if (auto it = rc.imports.find(in.va); it != rc.imports.end()) c.import = it->second;
      else if (auto g = rc.groups.find(in.va); g != rc.groups.end()) c.group = g->second;
    }
    if (t) {
      const Function* f = P.functionAt(t);
      for (int i = 0; f && f->thunk && i < 6; i++) {
        if (f->thunkImport >= 0) {
          c.import = f->thunkImport;
          t = 0;
          break;
        }
        t = f->thunkTarget;
        f = P.functionAt(t);
      }
      c.func = t;
    }
    c.helper = classifyHelper(P, c.func, c.import, in);
    c.at = in.va;
    return c;
  }

  // Fonksiyonun (çağırdıklarıyla birlikte) gerçekten değiştirdiği geçici yazmaçlar. Derleyici, içini bildiği bir
  // fonksiyonun dokunmadığı yazmaçta çağrı boyunca değer tutar.
  std::vector<RegSet> clob;
  void clobbers() {
    const size_t n = P.funcs.size();
    const RegSet vol = x64 ? kVol64 : kVol32;
    clob.assign(n, 0);
    std::vector<std::vector<u32>> out(n);
    parallelFor(n, [&](size_t i) {
      const Function& f = P.funcs[i];
      if (f.go) {
        clob[i] = go::kVol;
        return;
      }
      RegSet w = f.badCode || f.unresolvedJump || f.thunkImport >= 0 ? vol : 0;
      for (auto& b : f.blocks) {
        Insn in;
        auto go = [&](const CallRef& c) {
          if (c.helper == Helper::Nop) return;
          const int k = c.func && c.helper == Helper::None ? P.functionIndex(c.func) : -1;
          if (k < 0) w = vol;
          else out[i].push_back((u32)k);
        };
        for (u64 a = b.start; a < b.end && w != vol; a = in.next()) {
          if (!P.decode(a, in) || in.mn == I_syscall || in.mn == I_sysenter || in.mn == I_int) w = vol;
          else if (in.flow == Flow::Call || (in.flow == Flow::Jump && b.succ.empty())) go(resolve(in, {}));
          else if (in.flow == Flow::CondJump && f.blockAt(in.target()) < 0) go(resolve(in, {}));
          else w |= regEffects(in, x64).write & vol;
          if (in.next() >= b.end && b.succ.empty() && (in.flow == Flow::Next || in.flow == Flow::CondJump)) w = vol;  // komşuya düşüyor
        }
      }
      clob[i] = w;
    });
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < n; i++)
        for (u32 k : out[i])
          if (clob[k] & ~clob[i]) clob[i] |= clob[k], ch = true;
    }
    for (size_t i = 0; i < n; i++)
      if (!P.funcs[i].go && (vol & ~clob[i])) S.kept_[P.funcs[i].va] = vol & ~clob[i];
  }
  // "cmp edx, 3 / jg f": atlanırsa f'nin sonucuyla dönülür
  static bool leaves(const Function& f, const Insn& in) { return in.flow == Flow::CondJump && in.target() && f.blockAt(in.target()) < 0; }
  // Çağrının bozduğu geçici yazmaçlar; hedef bilinmiyorsa çağıranın (go) kuralı geçerlidir
  RegSet killed(const CallRef& c, bool go) const {
    if (c.helper == Helper::GoZero) return gprBit(RDI);
    if (c.helper == Helper::GoCopy) return gprBit(RDI) | gprBit(RSI) | xmmBit(0);
    if (c.helper == Helper::GoBarrier) return gprBit(11);
    const int k = c.func && c.helper == Helper::None ? P.functionIndex(c.func) : -1;
    return k >= 0 ? clob[(size_t)k] : go ? go::kVol : x64 ? kVol64 : kVol32;
  }

  // x86'da çağrının yığından attığı bayt; bilinmiyorsa -1
  i32 popsOf(const CallRef& c, const std::unordered_map<u64, i32>& local) const {
    if (x64) return 0;
    if (c.import >= 0) {
      return impPops[(size_t)c.import];
    }
    if (c.func) {
      auto it = local.find(c.func);
      return it == local.end() ? -1 : it->second;
    }
    return c.group >= 0 ? groupPops[(size_t)c.group] : -1;
  }

  static int widthRead(const Insn& in, int reg) {
    int w = 0;
    for (int i = 0; i < in.nops; i++) {
      const Operand& o = in.op[i];
      if (o.isReg() && (o.acc & AccR)) {
        if (reg < 16 && o.reg.cls == RC::Gpr && o.reg.idx == reg) w = std::max(w, (int)o.size);
        if (reg < 16 && o.reg.cls == RC::GprHi && o.reg.idx == reg) w = std::max(w, 2);
        if (reg >= 16 && o.isXmm() && o.reg.idx == reg - 16) w = std::max(w, (int)o.size);
      }
      if (o.isMem()) {
        if (o.base.cls == RC::Gpr && o.base.idx == reg) w = std::max(w, 8);
        if (o.index.cls == RC::Gpr && o.index.idx == reg) w = std::max(w, 8);
      }
    }
    return w ? w : 8;
  }

  // x86: "push ecx / push ecx / movsd [esp], xmm0": itilen değer okunmadan üzerine yazılıyor ya da atılıyor mu?
  bool spaceOnly(const Insn& push, u64 end) const {
    i64 at = 0;  // itilen hücrenin esp'ye uzaklığı
    Insn in;
    for (u64 a = push.next(); a < end && P.decode(a, in); a = in.next()) {
      for (int i = 0; i < in.nops; i++) {
        const Operand& o = in.op[i];
        if (!o.isMem() || o.base.cls != RC::Gpr || o.base.idx != RSP || in.mn == I_lea) continue;
        const bool hit = o.index || (o.disp < at + 4 && at < o.disp + (i64)std::max<u16>(o.size, 1));
        if (!hit) continue;
        return !o.index && o.acc == AccW;
      }
      if (in.mn == I_push || in.mn == I_pushf) at += 4;
      else if (in.mn == I_pop) {
        if (!at) return in.op[0].isGpr() && in.op[0].reg.idx == RCX;
        at -= 4;
      } else if ((in.mn == I_add || in.mn == I_sub) && in.op[0].isGpr() && in.op[0].reg.idx == RSP && in.op[1].isImm()) {
        at -= in.mn == I_add ? in.op[1].imm : -in.op[1].imm;
        if (at < 0) return true;
      } else if (in.flow != Flow::Next || (regEffects(in, false).write & gprBit(RSP))) {
        return false;
      }
    }
    return false;
  }

  // "push ebp / mov ebp, esp / push ecx": itilen hücre [ebp - n] yerel değişkeni mi? İlk erişim yazmaysa öyledir
  bool localSlot(const Function& f, i32 slot) const {
    Insn in;
    int g = 0;
    bool frame = false;
    for (u64 a = f.blocks[0].start; a < f.blocks[0].end && g < 6 && P.decode(a, in); a = in.next(), g++)
      if (in.mn == I_mov && in.op[0].isGpr() && in.op[0].reg.idx == RBP && in.op[1].isGpr() && in.op[1].reg.idx == RSP) { frame = true; break; }
    if (!frame) return false;
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next())
        for (int i = 0; i < in.nops; i++) {
          const Operand& o = in.op[i];
          if (!o.isMem() || o.base.cls != RC::Gpr || o.base.idx != RBP) continue;
          const i64 at = o.disp - 4;  // ebp, girişteki sp - 4'tür
          if (at < slot + 4 && slot < at + std::max<i64>(o.size, 1)) return in.mn == I_lea || !(o.acc & AccR);
        }
    return false;
  }

  // Fonksiyonda "mov keep, copy" ile geri yükleme var mı?
  bool restores(const Function& f, int keep, int copy) const {
    Insn in;
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next())
        if (in.mn == I_mov && in.op[0].isReg() && in.op[1].isReg() && in.op[0].size == ps && in.op[0].reg.cls == RC::Gpr && in.op[1].reg.cls == RC::Gpr &&
            in.op[0].reg.idx == keep && in.op[1].reg.idx == copy) return true;
    return false;
  }

  // ownEcx: "push ecx" yalnız yer açıyor; bu, ilk turda yuvanın okunmadan önce yazıldığı görülünce anlaşılır
  void summarize(const Function& f, Sum& s, const std::unordered_map<u64, i32>& popsMap, bool ownEcx = false, RegSet junk = 0) const {
    s.x64 = x64;
    const size_t n = f.blocks.size();
    s.blocks.resize(n);
    const RegCalls& rc = callMap[(size_t)(&f - P.funcs.data())];
    const std::vector<u8> path = go::paths(P, f);
    if (f.go) s.goSpill = go::spills(P, f, path, s.goParams), s.goInfo = go::pieces(P, f.va, s.goPieces, s.goAll);
    // Yığın işaretçisinden türeyen yazmaçlar: girişteki sp'ye göre uzaklık
    struct State {
      std::array<i32, 16> off;
      std::array<bool, 16> known;
      RegSet entry = ~0ull;  // hâlâ giriş değerini taşıyabilen yazmaçlar
      u8 rax = 0;            // rax'e son yazılan genişlik; 0xFF: çağrı artığı/bilinmiyor
      bool raxDef = false, xmmDef = false;
      i8 fp = 0;  // x87 derinliği
      i32 fpCall = -1;  // ardından hiçbir x87 komutu gelmemiş son çağrı
      std::array<i32, 4> last{-1, -1, -1, -1};  // x87 sonucu bırakıp bırakmadığı bilinmeyen son çağrı (birleşen yollarda birkaç tane)
      RegSet p1 = 0;  // ilk yığın parametresini tutan yazmaçlar
    };
    // x86: ilk yığın parametresini tutan yazmaçlar; üzerinden okuma yapılırsa sonuç göstericisi değildir
    std::vector<u8> retP1(n, 2);
    bool p1Bad = false, p1Write = false;
    std::vector<std::optional<State>> in(n);
    State st0;
    st0.off.fill(0);
    st0.known.fill(false);
    st0.known[RSP] = true;
    in[0] = st0;
    std::vector<u32> work{0};
    std::vector<u8> queued(n, 0), visits(n, 0);
    i32 ecxSlot = 0;  // x86: "push ecx" ile konan yuva
    bool ecxDeep = false, slotWrite = false;  // ardından yazmaç saklanıyor; yuvaya ilk erişim yazma
    u64 slotVa = ~0ull, callVa = ~0ull;       // yuvaya ilk erişim, ilk çağrı
    auto x87 = [&](const Insn& q) {  // D8-DF ile başlayan komutlar
      const u8* c = I.at(q.va, q.len);
      int k = 0;
      while (c && k < q.len && (c[k] == 0x66 || c[k] == 0xF2 || c[k] == 0xF3 || c[k] == 0x2E || c[k] == 0x3E || c[k] == 0x26 || c[k] == 0x36 || c[k] == 0x64 || c[k] == 0x65 || c[k] == 0x9B)) k++;
      return c && k < q.len && (c[k] & 0xF8) == 0xD8;
    };
    // Yığında olması gereken değer yoksa onu son çağrı bırakmıştır
    auto left = [&](State& st) {
      if (st.last[0] < 0) return false;
      for (i32 k : st.last)
        if (k >= 0) s.stRet[(size_t)k] = 1;
      st.last.fill(-1), st.fp++;
      return true;
    };
    auto merge = [&](u32 b, const State& o0) {
      if (!in[b]) {
        in[b] = o0;
      } else {
        State& d = *in[b];
        State old = d, o = o0;
        if (!x64 && d.fp != o.fp) {  // yollardan birinde çağrının sonucu st0'da duruyor
          if (d.fp + 1 == o.fp) left(d);
          else if (o.fp + 1 == d.fp) left(o);
          d.fp = std::max(d.fp, o.fp);
        }
        for (i32 k : o.last)
          if (k >= 0 && std::find(d.last.begin(), d.last.end(), k) == d.last.end())
            if (auto e = std::find(d.last.begin(), d.last.end(), -1); e != d.last.end()) *e = k;
        for (int i = 0; i < 16; i++)
          if (d.known[i] && (!o.known[i] || o.off[i] != d.off[i])) {
            if (i == RSP && o.known[i]) continue;  // sp uyuşmazlığında ilk gelen yol geçerli
            d.known[i] = false;
          }
        d.entry |= o.entry;
        d.p1 &= o.p1;
        d.raxDef = d.raxDef && o.raxDef;
        d.xmmDef = d.xmmDef && o.xmmDef;
        d.rax = std::max(d.rax, o.rax);
        if (d.fpCall != o.fpCall) d.fpCall = -1;
        if (old.known == d.known && old.entry == d.entry && old.p1 == d.p1 && old.raxDef == d.raxDef && old.xmmDef == d.xmmDef && old.rax == d.rax && old.fp == d.fp && old.last == d.last) return;
        if (visits[b] > 6) return;
      }
      if (!queued[b]) queued[b] = 1, work.push_back(b);
    };
    std::map<u64, i32> callIx;
    // x86: gövdenin hiç yazmadığı (dönüşte de geri almadığı) korunan yazmaçlar; "push esi" onları saklamıyor, geçiriyordur
    std::optional<RegSet> keep;
    auto untouched = [&]() -> RegSet {
      if (keep) return *keep;
      RegSet w = 0;
      bool ret = false;
      Insn q;
      for (auto& b : f.blocks)
        for (u64 a = b.start; a < b.end && P.decode(a, q); a = q.next()) w |= regEffects(q, x64).write, ret |= q.flow == Flow::Ret;
      keep = ret && !f.ehOwner ? (gprBit(RBX) | gprBit(RSI) | gprBit(RDI) | gprBit(RBP)) & ~w : 0;
      return *keep;
    };
    while (!work.empty()) {
      u32 bi = work.back();
      work.pop_back();
      queued[bi] = 0;
      visits[bi]++;
      State st = *in[bi];
      const Block& b = f.blocks[bi];
      Sum::B& sb = s.blocks[bi];
      const bool first = sb.ev.empty() && !sb.ret && sb.succ.empty();
      if (first)
        for (u32 k : b.succ)
          if (path[k] != go::Hidden) sb.succ.push_back(k);
      std::vector<Event> ev;
      Event cur;
      i32 pushRun = 0;  // araya çağrı girmeden üst üste yapılan push'lar
      std::optional<i32> eax;  // "mov eax, 5000h / call __chkstk"
      Insn ins;
      u32 count = 0;
      RegSet late = 0;  // son çağrıdan beri yazılıp okunmamış yazmaçlar
      std::array<i32, 8> via{};  // x86: yazmaç üzerinden bu blokta okunan son yığın parametresi
      for (u64 a = b.start, over = 0; !over; a = ins.next(), count++) {
        if (a >= b.end) {
          over = count && fallsInto(P, f, b, ins);  // başka fonksiyonun içine akıyor: kuyruk çağrısı
          if (!over) break;
        } else if (!P.decode(a, ins)) {
          break;
        }
        RegEffects e = f.go ? go::effects(ins) : regEffects(ins, x64);
        const Operand &d = ins.op[0], &src = ins.op[1];
        // Yazmaç saklamak için yapılan push okuma sayılmaz.
        if (ins.mn == I_push && d.isReg() && d.reg.cls == RC::Gpr) {
          int r = d.reg.idx;
          bool save = st.entry >> r & 1;
          if (save && ((x64 && r != RCX && r != RDX && r != R8 && r != R9) || (!x64 && r != RCX && r != RDX && r != RAX && !(untouched() >> r & 1)))) e.read &= ~gprBit(r);
          if (save && (junk >> r & 1)) e.read &= ~gprBit(r);
          if (save && bi == 0 && count < 3 && (r == RCX || (r == RAX && x64))) e.read &= ~gprBit(r);  // "push ecx": 4 baytlık yer açma
          else if (save && r == RCX && !x64 && (ownEcx || spaceOnly(ins, b.end) || (st.known[RSP] && localSlot(f, st.off[RSP] - 4)))) e.read &= ~gprBit(r);
          else if (save && r == RCX && !x64 && st.known[RSP] && bi == 0) ecxSlot = st.off[RSP] - 4;
          else if (save && ecxSlot && bi == 0 && a < callVa && r != RAX && r != RCX && r != RDX) ecxDeep = true;
        }
        if (ins.mn == I_pusha) e.read &= ~(RegSet)(st.entry & 0xFF);  // hepsini saklar
        if (ins.mn == I_cpuid && (st.entry >> RCX & 1)) e.read &= ~gprBit(RCX);  // ecx'i yalnız birkaç alt işlev kullanır, onlar da onu doldurur
        // Korunan yazmacın yığına ya da başka bir yazmaca yedeklenmesi de okuma değildir
        if (ins.mn == I_mov && src.isReg() && src.reg.cls == RC::Gpr && src.size == ps && (st.entry >> src.reg.idx & 1) && !((f.go ? go::kVol : x64 ? kVol64 : kVol32) >> src.reg.idx & 1)) {
          if (d.isMem() && d.base.cls == RC::Gpr && st.known[d.base.idx]) e.read &= ~gprBit(src.reg.idx);
          if (d.isReg() && d.reg.cls == RC::Gpr && restores(f, src.reg.idx, d.reg.idx)) e.read &= ~gprBit(src.reg.idx);
        }
        if (x64 && !f.go && (e.read & st.entry & kArg64)) {
          for (int k = 0; k < 4; k++) {
            if (!((e.read & st.entry) >> kArgOrder[k] & 1)) continue;
            const bool home = ins.mn == I_mov && d.isMem() && d.base.cls == RC::Gpr && !d.index && st.known[d.base.idx] && st.off[d.base.idx] + d.disp == 8 + 8 * k && src.isReg() && src.reg.idx == kArgOrder[k] && src.size == 8;
            (home ? s.homeStore : s.homeUse) |= (u8)(1 << k);
          }
        }
        // Giriş değerinin okunduğu genişlik
        RegSet er = e.read & st.entry;
        (ins.mn == I_push && d.isReg() ? s.soft : s.hard) |= er & (gprBit(RCX) | gprBit(RDX));
        for (int r = 0; er; r++, er >>= 1)
          if ((er & 1) && r < 32) {
            if ((ins.mn == I_pxor || ins.mn == I_xorps) && r >= 16) continue;
            s.width[r] = (u8)std::max<int>(s.width[r], widthRead(ins, r));
          }
        // Yığındaki parametreler
        for (int i = 0; i < ins.nops; i++) {
          const Operand& o = ins.op[i];
          s.fp |= o.isXmm();
          if (!o.isMem() || o.base.cls != RC::Gpr || !st.known[o.base.idx]) continue;
          i64 off = st.off[o.base.idx] + o.disp;
          if (ecxSlot && a < slotVa && off < ecxSlot + 4 && ecxSlot < off + std::max<i64>(o.size, 1)) slotVa = a, slotWrite = ins.mn == I_lea || !(o.acc & AccR);
          if (x64 && !f.go && ins.mn == I_lea && !o.index && off >= 8 && off < 0x28) s.leaArgs.insert((i32)off);
          if (off < (f.go ? 8 : x64 ? 0x28 : 4) || off > 0x400) continue;
          if (f.go && ((o.acc & AccW) || ins.mn == I_lea))
            for (i64 k = off; k < off + std::max<int>(ins.mn == I_lea ? 8 : o.size, 1); k++) s.goWrites.insert((i32)k);
          (ins.mn == I_lea ? s.leaArgs : s.readArgs).insert((i32)off);
          if (!x64 && ins.mn != I_lea && o.base.idx != RSP && o.base.idx != RBP && !o.index) via[o.base.idx & 7] = (i32)off;
          if (ins.mn != I_lea && (o.base.idx == RSP || o.base.idx == RBP)) s.direct.insert((i32)off);
          if (ins.mn == I_lea) {
            if (!o.index) s.stackArgs[(i32)off] = std::max<u8>(s.stackArgs[(i32)off], (u8)ps);
          } else if ((o.acc & AccR) && !o.index) {
            u8& w = s.stackArgs[(i32)off];
            w = std::max(w, (u8)std::min<int>(o.size, 16));
          }
        }
        // Çağrılar
        bool isCall = ins.flow == Flow::Call;
        bool tail = ins.flow == Flow::Jump && b.succ.empty();
        if (isCall) callVa = std::min(callVa, a);
        if ((isCall || tail) && ins.target() != f.va) s.effect = true;
        for (int i = 0; i < ins.nops; i++)
          if (const Operand& o = ins.op[i]; o.isMem() && (o.acc & AccW) && !(o.base.cls == RC::Gpr && (o.base.idx == RSP || st.known[o.base.idx]))) s.effect = true;
        if (ins.mn == I_stos || ins.mn == I_movs || ins.mn == I_syscall || ins.mn == I_out || ins.lock) s.effect = true;
        if (leaves(f, ins)) {
          cur.use |= e.read & ~cur.def;
          if (cur.use | cur.def) ev.push_back(cur), cur = {};
          auto [it, fresh] = callIx.try_emplace(a, (i32)s.calls.size());
          if (fresh) {
            CallRef c = resolve(ins, rc);
            c.tail = c.cond = true, c.atEntry = st.known[RSP] && !st.off[RSP];
            s.calls.push_back(c), s.stRet.push_back(0);
          }
          Event ce;
          ce.call = it->second;
          ev.push_back(ce);
          s.effect = true;
          continue;
        }
        if (isCall || tail) {
          if (cur.use | cur.def) ev.push_back(cur), cur = {};
          auto [it, fresh] = callIx.try_emplace(a, (i32)s.calls.size());
          if (fresh) {
            CallRef c = resolve(ins, rc);
            c.tail = tail, c.atEntry = tail && st.known[RSP] && !st.off[RSP];
            s.calls.push_back(c), s.stRet.push_back(0);
          }
          const CallRef& c = s.calls[(size_t)it->second];
          Event ce;
          ce.call = it->second;
          // x64: imzası bilinmeyen hedef. Argümanlar sıralıdır: üçüncüsü bu çağrı için kurulmuşsa ilk ikisi de geçiriliyordur
          if (x64 && !f.go && !c.func && c.group < 0 && (c.helper == Helper::None || c.helper == Helper::GuardDispatch) && (c.import < 0 || !impKnown[(size_t)c.import]))
            for (int k = 3, top = -1; k >= 0; k--) {
              const RegSet at = gprBit(kArgOrder[k]) | xmmBit(k);
              if (top < 0 && (late & at)) top = k;
              if (top >= 0 && !(late & at)) ce.use |= gprBit(kArgOrder[k]);
            }
          late = 0;
          if (!ins.target() && ins.nops) {  // dolaylı hedefi hesaplayan yazmaçlar
            const Operand& o = d;
            if (o.isReg() && o.reg.cls == RC::Gpr) ce.use |= gprBit(o.reg.idx);
            if (o.isMem()) {
              if (o.base.cls == RC::Gpr) ce.use |= gprBit(o.base.idx);
              if (o.index.cls == RC::Gpr) ce.use |= gprBit(o.index.idx);
            }
          }
          ev.push_back(ce);
          if (c.helper == Helper::Nop || c.helper == Helper::Chkstk) {
            if (c.helper == Helper::Chkstk && !x64) {
              if (eax) st.off[RSP] -= (*eax + 3) & ~3;
              else st.known[RSP] = false;
            }
          } else if (c.helper == Helper::EhProlog) {
            st.known[RBP] = st.known[RSP], st.off[RBP] = st.off[RSP] - 4, st.off[RSP] -= 16;
            st.entry &= ~(gprBit(RAX) | gprBit(RBP));
          } else if (c.helper == Helper::SehProlog) {
            // ebp yeni çerçeveyi gösterir, esp aşağı iner
            i32 base = st.off[RSP] + pushRun * 4;
            st.known[RBP] = true, st.off[RBP] = base - 4;
            st.known[RSP] = false;
          } else if (c.helper == Helper::SehEpilog) {
            st.known[RSP] = st.known[RBP], st.off[RSP] = st.off[RBP] + 4;
            st.known[RBP] = false;
          } else {
            const RegSet vol = killed(c, f.go);
            for (int i = 0; i < 16; i++)
              if (vol >> i & 1) st.known[i] = false;
            st.entry &= ~vol, st.p1 &= ~vol;
            const RegSet hd = helperDefs(c.helper);
            if (vol & gprBit(RAX)) st.rax = 0, st.raxDef = hd & gprBit(RAX);
            if (vol & xmmBit(0)) st.xmmDef = hd & xmmBit(0);
            // Dönüş değeri doğrudan geri veriliyorsa genişliği çağrılandan gelir
            if (!x64) {
              i32 pop = popsOf(c, popsMap);
              if (pop < 0) pop = S.popsAt(ins.va);
              st.off[RSP] += std::max(pop, 0);  // hiç tahmin yoksa çağrıdan önce itilmiş argüman da yoktur
            }
            if (vol & gprBit(RAX)) st.rax = hd & gprBit(RAX) ? 4 : 0xFF;
            if (c.helper == Helper::Ftol || c.helper == Helper::MathSt) {  // st0'ı alır
              const int need = c.helper == Helper::MathSt && mathTwoArgs(mathName(P, c.func, c.import)) ? 2 : 1;
              if (st.fp < need && !left(st)) st.fp = (i8)need;
              st.fp = (i8)std::max(0, st.fp - (c.helper == Helper::Ftol ? 1 : need - 1));
              st.fpCall = -1;
            } else {
              st.fpCall = !x64 && !st.fp && !tail ? it->second : -1;
              st.last.fill(-1);
              if (!x64 && !tail && c.helper == Helper::None) st.last[0] = it->second;
            }
          }
          pushRun = 0;
          if (c.helper != Helper::Chkstk && c.helper != Helper::Nop) eax.reset();
          if (tail) sb.tail = true;
          continue;
        }
        cur.use |= e.read & ~cur.def;
        cur.def |= e.write;
        late = (late & ~e.read) | e.write;
        if (!x64) {
          bool load = false;
          for (int i = 0; i < ins.nops; i++) {
            const Operand& o = ins.op[i];
            if (!o.isMem() || o.base.cls != RC::Gpr || ins.mn == I_lea) continue;
            if (st.p1 >> o.base.idx & 1) p1Bad |= (o.acc & AccR) != 0, p1Write |= (o.acc & AccW) != 0;
            load |= i == 1 && ins.mn == I_mov && !o.index && st.known[o.base.idx] && st.off[o.base.idx] + o.disp == 4 && o.size == 4;
          }
          const bool copy = ins.mn == I_mov && d.isGpr() && src.isGpr() && src.size == 4 && (st.p1 >> src.reg.idx & 1);
          st.p1 &= ~e.write;
          if ((load || copy) && d.isGpr()) st.p1 |= gprBit(d.reg.idx);
        }
        // Yığın işaretçisi takibi
        auto offOf = [&](const Operand& o) -> std::optional<i32> {
          if (o.isReg() && o.reg.cls == RC::Gpr && st.known[o.reg.idx]) return st.off[o.reg.idx];
          return std::nullopt;
        };
        bool handled = false;
        if (ins.mn == I_push) st.off[RSP] -= ps, pushRun++, handled = true;
        else if (ins.mn == I_pop) {
          st.off[RSP] += ps, pushRun = std::max(0, pushRun - 1);
          if (d.isReg() && d.reg.cls == RC::Gpr && d.reg.idx != RSP) st.known[d.reg.idx] = false;
          handled = true;
        } else if (ins.mn == I_leave) {
          st.known[RSP] = st.known[RBP], st.off[RSP] = st.off[RBP] + ps, st.known[RBP] = false, handled = true;
        } else if (d.isReg() && d.reg.cls == RC::Gpr && d.size == ps) {
          int r = d.reg.idx;
          if (ins.mn == I_mov && offOf(src)) st.off[r] = *offOf(src), st.known[r] = true, handled = true;
          else if (ins.mn == I_lea && src.base.cls == RC::Gpr && !src.index && st.known[src.base.idx]) st.off[r] = st.off[src.base.idx] + (i32)src.disp, st.known[r] = true, handled = true;
          else if ((ins.mn == I_add || ins.mn == I_sub) && src.isImm() && st.known[r] && !x64 && r != RSP && r != RBP && st.off[r] >= 8 && ins.mn == I_add && src.imm >= 4 && src.imm <= 8) s.walk.insert(st.off[r]), st.known[r] = false, handled = true;
          else if (ins.mn == I_add && src.isImm() && st.known[r] && !x64 && r < 8 && r != RSP && r != RBP && via[(size_t)r] >= 8 && via[(size_t)r] > st.off[r] && src.imm >= 4 && src.imm <= 8) s.walk.insert(via[(size_t)r]), st.known[r] = false, handled = true;
          else if ((ins.mn == I_add || ins.mn == I_sub) && src.isImm() && st.known[r]) st.off[r] += (i32)(ins.mn == I_add ? src.imm : -src.imm), handled = true;
          else if (ins.mn == I_and && r == RSP && src.isImm()) handled = true;  // hizalama
          else if (ins.mn == I_sub && r == RSP && src.isGpr() && src.reg.idx == RAX && eax && st.known[r]) st.off[r] -= *eax, handled = true;  // x64: __chkstk'nin ardından
          if (handled && r == RSP && ins.mn != I_and) pushRun = 0;
        }
        if (!handled)
          for (int i = 0; i < 16; i++)
            if (e.write >> i & 1) st.known[i] = false;
        st.entry &= ~e.write;
        if (e.write & gprBit(RAX)) {
          int w = ps;
          for (int i = 0; i < ins.nops; i++)
            if (ins.op[i].isReg() && (ins.op[i].acc & AccW) && ins.op[i].reg.cls == RC::Gpr && ins.op[i].reg.idx == RAX) w = ins.op[i].size;
          if (ins.mn == I_cbw || ins.mn == I_mul || ins.mn == I_imul || ins.mn == I_div || ins.mn == I_idiv) w = std::max<int>(w == ps ? ins.opsz : w, 1);
          // "xor eax, eax" gibi 32 bit yazma, 1 baytlık sonuçlarla birleşince genişliği büyütmesin
          st.rax = (u8)w, st.raxDef = true;
        }
        if (e.write & gprBit(RAX)) eax = ins.mn == I_mov && d.isGpr() && src.isImm() && d.size >= 4 ? std::optional<i32>((i32)src.imm) : std::nullopt;
        if (e.write & xmmBit(0)) st.xmmDef = true;
        // x87 derinliği
        if (!x64 && x87(ins)) {
          s.fp = true;
          const auto [need, grow] = x87Stack(ins);
          if (st.fp < need) left(st);
          st.fp = (i8)std::max(st.fp, (i8)need);  // hâlâ eksikse çağıran bırakmıştır
          st.fp = (i8)std::clamp(st.fp + grow, 0, 8);
          if (ins.mn == I_fninit) st.fp = 0;
          st.fpCall = -1;
        }
        if (ins.flow == Flow::Ret) {
          sb.ret = true;
          retP1[bi] = st.p1 >> RAX & 1;
          if (s.pops < 0 || (ins.nops && ins.op[0].imm > s.pops)) s.pops = ins.nops ? (i32)ins.op[0].imm : 0;
          if (st.fp == 1) s.st0 = true;
          else if (!st.fp)
            for (i32 k : st.last)
              if (k >= 0) s.bare.push_back(k);
          s.rets++;
          if (st.fpCall >= 0 && !st.fp) s.stFrom.push_back(s.calls[(size_t)st.fpCall]);
          if (st.raxDef) s.raxWidth = std::max(s.raxWidth, st.rax);
          else if (st.rax == 0xFF) s.raxWidth = std::max<u8>(s.raxWidth, 0);
        }
      }
      if (cur.use | cur.def) ev.push_back(cur);
      sb.ev = std::move(ev);
      for (u32 x : b.succ)
        if (path[x] != go::Hidden) merge(x, st);
    }
    if (ecxSlot && !ownEcx && slotWrite && (ecxDeep || slotVa < callVa)) {
      s = {};
      return summarize(f, s, popsMap, true, junk);
    }
    if (f.go) return goReturns(f, s, rc);
    s.tailOnly = true;
    size_t tails = 0;
    for (auto& b : s.blocks) s.tailOnly &= !b.ret, tails += b.tail;
    s.tailOnly &= tails > 0;
    s.outRet = !x64 && p1Write && !p1Bad && std::count(retP1.begin(), retP1.end(), 0) == 0 && std::count(retP1.begin(), retP1.end(), 1) > 0;
    returns(f, s, rc);
    // printf benzeri: son parametrenin yalnız adresi alınıyor (va_start)
    if (!s.leaArgs.empty() && s.pops <= 0) {
      if (x64) {
        const i32 off = *s.leaArgs.begin();
        const int k = off / 8 - 1;
        const int rest = 0xF & ~((1 << k) - 1);
        if (k >= 1 && k < 4 && !(off & 7) && (s.homeStore & rest) == rest && !(s.homeUse & rest)) s.fixedArgs = k;
        if (k == 4 && s.homeStore == 0 && s.readArgs.empty() && s.homeUse == 0xF) s.fixedArgs = 4;
        // Beşinciden sonrakiler yığında: hepsi okunuyor, ardındakinin yalnız adresi alınıyor
        if (k > 4 && k < 12 && !(off & 7) && s.leaArgs.size() == 1 && s.homeStore == 0 && (int)s.readArgs.size() == k - 4 && *s.readArgs.begin() == 0x28 && *s.readArgs.rbegin() == off - 8) s.fixedArgs = k;
      } else {
        const i32 off = s.walk.empty() ? *s.leaArgs.rbegin() : *s.walk.begin();
        const bool only = s.walk.empty() ? s.stackArgs.rbegin()->first == off && !s.readArgs.count(off) : s.leaArgs.count(off) && s.direct.lower_bound(off) == s.direct.end();
        if (off >= 8 && !(off & 3) && only && s.readArgs.count(off - 4)) s.fixedArgs = off / 4 - 1;
      }
    }
  }

  std::unordered_map<std::string_view, std::vector<int>> goStarts;  // kaynak dosyası -> fonksiyonların ilk satırları
  void goSources() {
    for (auto& y : P.build->symbols)
      if (const size_t c = y.func ? y.file.rfind(':') : y.file.npos; c != y.file.npos) goStarts[std::string_view(y.file).substr(0, c)].push_back(atoi(y.file.c_str() + c + 1));
    for (auto& [f, v] : goStarts) std::sort(v.begin(), v.end());
  }

  // Go: dönüşe ulaşan ve başka hiçbir yerde okunmayan değerler sonuçtur. Bütün yazmaçlar birlikte, geriye doğru.
  void goReturns(const Function& f, Sum& s, const RegCalls& rc) const {
    struct Rec {
      RegSet r = 0, w = 0;
      u8 kind = 0;       // 1 çağrı, 2 dönüş, 3 kuyruk atlaması
      u8 dst = 0xFF, width = 0;  // yazılan yazmaç ve genişliği; 0: sabit
      u64 va = 0;
      i32 call = -1;
      u8 side = 0;       // 1: sonuç sayılmaz, 2: rdx kullanılıyorsa sayılmaz (bölümün kalanı, çarpımın üstü)
    };
    constexpr RegSet res = go::kIntSet | go::kFltSet, args = res | gprBit(go::kCtx);
    const size_t n = f.blocks.size();
    std::vector<std::vector<Rec>> code(n);
    std::vector<CallRef> calls;
    for (size_t b = 0; b < n; b++) {
      Insn in;
      for (u64 a = f.blocks[b].start; a < f.blocks[b].end && P.decode(a, in); a = in.next()) {
        const RegEffects fx = go::effects(in);
        Rec q;
        q.r = fx.read, q.w = fx.write, q.va = a;
        if (in.flow == Flow::Call || (in.flow == Flow::Jump && f.blocks[b].succ.empty())) {
          calls.push_back(resolve(in, rc));
          q.call = (i32)calls.size() - 1, calls.back().tail = in.flow == Flow::Jump;
        }
        if (in.flow == Flow::Call) q.kind = 1, q.w = killed(calls.back(), true), q.r |= args;
        else if (in.flow == Flow::Ret) q.kind = 2;
        else if (in.flow == Flow::Jump && f.blocks[b].succ.empty()) q.kind = 3;
        else if (fx.write & res) {
          const Operand &d = in.op[0], &o = in.op[1];
          switch (in.mn) {
            case I_mul: case I_imul: case I_div: case I_idiv: q.side = in.nops == 1 ? 2 : 0; break;
            case I_xchg: case I_xadd: case I_cmpxchg: case I_cmpxchg8b: case I_cmpxchg16b: case I_cpuid: case I_rdtsc: case I_rdtscp: case I_xgetbv: case I_movs: case I_stos:
            case I_lods: case I_scas: case I_cmps: case I_syscall: q.side = 1; break;
            default: break;
          }
          if (d.isGpr() && (d.acc & AccW)) {
            q.dst = d.reg.idx, q.width = (u8)d.size;
            if ((in.mn == I_xor && o.isGpr() && o.reg.idx == d.reg.idx) || (in.mn == I_mov && o.isImm())) q.width = 0;
            if (in.mn == I_movzx) q.width = (u8)o.size;
          } else if (d.isXmm() && (d.acc & AccW)) {
            q.dst = (u8)(16 + d.reg.idx);
            q.width = in.mn == I_xorps || in.mn == I_pxor ? 0 : in.mn == I_cvtsd2ss || in.mn == I_cvtsi2ss || in.mn == I_addss || in.mn == I_subss || in.mn == I_mulss || in.mn == I_divss || (in.mn == I_movss) ? 4 : 8;
          }
        }
        code[b].push_back(q);
      }
    }
    // İleride okunacaklar; yeniden yazılmadan dönüşe ulaşabilenler; dönen her yolda ulaşanlar
    std::vector<RegSet> live(n, 0), out(n, 0), sure(n, ~0ull);
    struct Flow3 {
      RegSet l = 0, t = 0, m = ~0ull;
    };
    RegSet fixed = 0;                           // sabitten başka bir değer de alan sonuçlar
    const BuildInfo::Symbol* y = P.build->symbol(f.va);
    const std::vector<BuildInfo::GoLine> lines = y ? P.build->goLines(I, *y) : std::vector<BuildInfo::GoLine>();
    // defer varsa sonuçlar yığında bekler ve dönüşten önce okunur; sondaki çağrılar ertelenmiş olanlardır
    u32 defers = 0;
    if (y && y->record) I.read(y->record + 12, defers);
    const int first = y && y->file.rfind(':') != std::string::npos ? atoi(y->file.c_str() + y->file.rfind(':') + 1) : INT32_MAX;
    auto lineAt = [&](u64 va) { return BuildInfo::goValue(lines, (u32)(va - f.va)); };
    // Çağrıdan sonra varılan dönüşlerin en küçük satırı; bilinmiyorsa 0
    auto retLine = [&](size_t b, size_t i) {
      std::vector<u8> seen(n, 0);
      std::vector<u32> work;
      int best = INT32_MAX;
      auto scan = [&](size_t k, size_t from) {
        for (size_t j = from; j < code[k].size(); j++)
          if (code[k][j].kind == 2) { best = std::min(best, lineAt(code[k][j].va)); return; }
        for (u32 x : f.blocks[k].succ)
          if (!seen[x]) seen[x] = 1, work.push_back(x);
      };
      scan(b, i + 1);
      while (!work.empty()) {
        const u32 k = work.back();
        work.pop_back(), scan(k, 0);
      }
      return best == INT32_MAX || best < 0 ? 0 : best;
    };
    auto flow = [&](size_t b, bool record) {
      RegSet l = 0, t = 0, u = ~0ull;
      for (u32 k : f.blocks[b].succ) l |= live[k], t |= out[k], u &= sure[k];
      for (size_t i = code[b].size(); i--;) {
        const Rec& q = code[b][i];
        if (q.kind == 2) { l = q.r, t = res, u = res; continue; }
        if (q.kind == 3) {
          if (record) s.goPass.push_back({calls[(size_t)q.call], res, true, false});
          l = q.r | args, t = 0, u = 0;
          continue;
        }
        if (record && y && q.kind == 1 && !defers && (t & u & ~l & (gprBit(RAX) | xmmBit(0)))) {
          const int here = lineAt(q.va), back = retLine(b, i);
          // İçine alınmış fonksiyonun yaptığı çağrının sonuçlarından bir kısmı atılmış olabilir
          const auto at = std::upper_bound(lines.begin(), lines.end(), (u32)(q.va - f.va), [](u32 a, const BuildInfo::GoLine& g) { return a < g.end; });
          s.goPass.push_back({calls[(size_t)q.call], t & u & ~l, y->wrapper || (here >= back && !(at != lines.end() && at->inlined)), here >= back && back > first});
        }
        // Bayrağı için yapılmış işlemin sonucu okunmasa da bilerek bırakılmış sayılmaz
        if (record && !q.kind && q.side != 1 && !(q.side == 2 && (l & gprBit(RDX))) && !(q.w & l & kFlagsBit))
          for (RegSet m = q.w & res & t & u & ~l; m; m &= m - 1) {
            const int r = std::countr_zero(m);
            s.goRet |= 1ull << r;
            if (q.dst == r && !q.width) continue;
            fixed |= 1ull << r;
            s.goWidth[(size_t)r] = std::max<u8>(s.goWidth[(size_t)r], q.dst == r ? q.width : 8);
          }
        l = (l & ~q.w) | q.r, t &= ~q.w, u &= ~q.w;
      }
      return Flow3{l, t, u};
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t b = n; b--;)
        if (const auto [l, t, u] = flow(b, false); (l & ~live[b]) || (t & ~out[b]) || (sure[b] & ~u)) live[b] |= l, out[b] |= t, sure[b] &= u, ch = true;
    }
    for (size_t b = 0; b < n; b++) flow(b, true);
    for (int r = 0; r < 32; r++)
      if (!(fixed >> r & 1)) s.goWidth[(size_t)r] = 8;
    // Dosyadaki sonraki fonksiyon dönüşün hemen altında başlıyorsa dönüş satırı kapanan ayraçtır
    if (y && !lines.empty() && !s.goRet) {
      int last = 0, ret = 0;
      for (auto& q : lines) last = std::max(last, q.value);
      for (auto& v : code)
        for (auto& q : v)
          if (q.kind == 2) ret = std::max(ret, lineAt(q.va));
      const size_t c = y->file.rfind(':');
      if (auto it = c == y->file.npos ? goStarts.end() : goStarts.find(std::string_view(y->file).substr(0, c)); it != goStarts.end() && ret == last && ret > atoi(y->file.c_str() + c + 1)) {
        const auto k = std::upper_bound(it->second.begin(), it->second.end(), ret);
        s.goVoid = k != it->second.end() && *k <= ret + 2;
      }
    }
  }

  // Dönüşe ulaşan değer başka hiçbir yerde okunmuyorsa bilerek bırakılmıştır (yoksa derleyici onu üretmezdi).
  struct RetInfo {
    bool any = false;    // en az bir dönüşte bilerek bırakılmış değer
    bool all = true;     // her dönüşte ya öyle ya da bir çağrının sonucu
    bool every = true;   // her dönüşte bir değer var (bilerek ya da çağrıdan)
    bool weak = true;    // her dönüşte, en çok başka yazmaca kopyalanmış bir değer var
    std::vector<CallRef> from;  // sonucu dönüşe ulaşan çağrılar
  };
  RetInfo returnOf(const Function& f, int reg, const RegCalls& rc) const {
    // Tanım numaraları: 0 giriş, sonra komut sırasıyla
    struct Ev {
      int def = -1;
      bool ret = false;
      int side = -1;  // koşullu kuyruk çağrısı: yalnız bu tanımla dönülür, öteki yolda değer durur
    };
    const size_t n = f.blocks.size();
    std::vector<std::vector<Ev>> ev(n);
    std::vector<u8> kind{0};  // 0 giriş ya da artık, 1 bilerek, 2 yan etki (mul/div...), 3 çağrı sonucu
    std::vector<CallRef> src(1);
    const RegSet bit = 1ull << reg;
    auto isReg = [&](const Operand& o) { return reg < 16 ? o.isGpr() && o.reg.cls == RC::Gpr && o.reg.idx == reg : o.isXmm() && o.reg.idx == reg - 16; };
    auto sameMem = [](const Operand& x, const Operand& y) { return x.isMem() && y.isMem() && x.base == y.base && x.index == y.index && x.scale == y.scale && (x.absMem() ? x.imm == y.imm : x.disp == y.disp) && x.size == y.size && x.seg == y.seg; };
    auto onStack = [](const Operand& o) { return o.base.cls == RC::Gpr && (o.base.idx == RSP || o.base.idx == RBP); };
    std::unordered_set<u64> skip, copy;  // değeri harcamayan okumalar; başka yazmaca kopyalar
    std::vector<std::vector<int>> defAt(n);
    for (size_t b = 0; b < n; b++) {
      Insn in;
      Operand root;  // değerin okunduğu bellek: aynı yere geri yazılması "oku, değiştir, yaz ve döndür" demektir
      bool status = false;  // eax'te x87 durum sözcüğü var: "fnstsw ax / and eax, 4100h / jne"
      for (u64 a = f.blocks[b].start; a < f.blocks[b].end; a = in.next()) {
        if (!P.decode(a, in)) break;
        defAt[b].push_back(-1);
        Ev e;
        if (in.flow == Flow::Call) {
          CallRef c = resolve(in, rc);
          if (c.helper == Helper::Nop || c.helper == Helper::Chkstk || c.helper == Helper::SehProlog || c.helper == Helper::SehEpilog) continue;
          if (!(killed(c, f.go) & bit)) continue;  // çağrılan bu yazmaca dokunmuyor: önceki değer durur
          e.def = defAt[b].back() = (int)kind.size();
          kind.push_back(c.helper < Helper::Ftol ? 3 : helperDefs(c.helper) & bit ? 1 : 2), src.push_back(c);
          ev[b].push_back(e);
          continue;
        }
        if (in.flow == Flow::Jump && f.blocks[b].succ.empty()) {  // kuyruk çağrısı: sonucu olduğu gibi döner
          const CallRef c = resolve(in, rc);
          if (killed(c, f.go) & bit) {
            e.def = (int)kind.size();
            src.push_back(c);
            kind.push_back(c.helper < Helper::Ftol ? 3 : helperDefs(c.helper) & bit ? 1 : 2);
            ev[b].push_back(e);
          }
          Ev r;
          r.ret = true;
          ev[b].push_back(r);
          continue;
        }
        if (leaves(f, in)) {
          const CallRef c = resolve(in, rc);
          if (!(killed(c, f.go) & bit)) continue;
          e.side = (int)kind.size();
          kind.push_back(c.helper < Helper::Ftol ? 3 : helperDefs(c.helper) & bit ? 1 : 2), src.push_back(c);
          ev[b].push_back(e);
          continue;
        }
        RegEffects fx = regEffects(in, x64);
        const bool side = ((in.mn == I_mul || in.mn == I_imul || in.mn == I_div || in.mn == I_idiv) && in.nops == 1 && reg == RDX) || in.mn == I_cmpxchg || in.mn == I_cmpxchg8b ||
                          in.mn == I_cmpxchg16b || in.mn == I_cpuid || in.mn == I_rdtsc || in.mn == I_rdtscp || in.mn == I_xgetbv || in.mn == I_popa;
        if (in.flow == Flow::Ret) e.ret = true;
        // "push eax / pop ecx" yer açma ve temizleme: gerçek okuma değil
        if (in.mn == I_push && in.op[0].isGpr() && in.op[0].reg.idx == reg && reg == RAX && x64) skip.insert(in.va);
        if (reg == RAX && in.nops == 2) {
          if (isReg(in.op[0]) && in.mn == I_mov) root = in.op[1].isMem() && onStack(in.op[1]) ? Operand{} : in.op[1];
          else if (in.mn == I_mov && isReg(in.op[1]) && sameMem(in.op[0], root)) skip.insert(in.va);
          else if ((in.mn == I_lea && in.op[1].base.cls == RC::Gpr && in.op[1].base.idx == reg && !in.op[1].index) || (in.mn == I_mov && isReg(in.op[1]) && in.op[0].isGpr())) {
            Insn nx;  // "lea edx, [rax-1] / mov [rcx], edx": eski değer döner
            if (P.decode(in.next(), nx) && nx.mn == I_mov && sameMem(nx.op[0], root) && nx.op[1].isGpr() && nx.op[1].reg.idx == in.op[0].reg.idx) skip.insert(in.va);
          }
          if (in.mn == I_mov && isReg(in.op[1]) && in.op[0].isGpr() && in.op[0].size >= 4) copy.insert(in.va);
        }
        if ((fx.write & bit) && in.mn != I_mov && (fx.write & ~(bit | kFlagsBit))) root = Operand{};
        if (fx.write & bit) {
          status = reg == RAX && !x64 && (in.mn == I_fnstsw || (status && in.mn == I_and && in.op[1].isImm()));
          e.def = defAt[b].back() = (int)kind.size(), kind.push_back(status ? 0 : side ? 2 : 1), src.emplace_back();
        }
        if (e.ret || e.def >= 0) ev[b].push_back(e);
      }
    }
    // Sonuca etkisi olan değerler: belleğe yazılan, çağrıya verilen, dallanmayı belirleyen ve onları hesaplayanlar.
    // Derleyici işe yaramayan hesabı bırakmaz; etkisi olmadan dönüşe ulaşan değer dönüş değeridir.
    std::vector<u8> used(kind.size(), 0), usedWeak(kind.size(), 0);
    auto demand = [&](bool ignoreCopies, std::vector<u8>& mark) {
      const RegSet args = x64 ? gprBit(RCX) | gprBit(RDX) | gprBit(8) | gprBit(9) | xmmBit(0) | xmmBit(1) | xmmBit(2) | xmmBit(3) : gprBit(RCX) | gprBit(RDX);
      std::vector<RegSet> live(n, 0);
      std::vector<Insn> code;
      // Öteki dönüş yazmacı canlı sayılır: "movd xmm1, eax" ile ondalık sonuca giren eax bilerek bırakılmış değildir
      // 32 bitte __m128 ve birlikte derlenmiş fonksiyonların float'ı da xmm0'da döner: "mov eax, [esp+4] / movups xmm0, [eax]".
      // edx de öyle: eax'in hesabında kullanıldıysa 64 bitlik sonucun üst yarısı değildir
      const RegSet other = reg == RAX ? xmmBit(0) : reg == 16 || (reg == RDX && !x64) ? gprBit(RAX) : 0;
      auto block = [&](size_t b, bool record) {
        RegSet l = 0;
        for (u32 s : f.blocks[b].succ) l |= live[s];
        code.clear();
        Insn in;
        for (u64 a = f.blocks[b].start; a < f.blocks[b].end && P.decode(a, in); a = in.next()) code.push_back(in);
        for (size_t i = code.size(); i--;) {
          const Insn& x = code[i];
          if (record && i < defAt[b].size() && defAt[b][i] >= 0 && (l & bit)) mark[(size_t)defAt[b][i]] = 1;
          RegEffects fx = regEffects(x, x64);
          if (skip.count(x.va) || (ignoreCopies && copy.count(x.va))) fx.read &= ~bit;
          if (x.flow == Flow::Call || (x.flow == Flow::Jump && f.blocks[b].succ.empty())) {
            const CallRef c = resolve(x, rc);
            l = (l & ~(killed(c, f.go) | kFlagsBit)) | (c.helper >= Helper::Ftol ? helperUses(c.helper) : args) | (fx.read & ~gprBit(RSP));
            continue;
          }
          if (leaves(f, x)) l |= args;
          bool act = x.flow != Flow::Next, narrow = false;
          for (int k = 0; k < x.nops; k++) {
            act |= x.op[k].isMem() && (x.op[k].acc & AccW);
            narrow |= x.op[k].isGpr() && (x.op[k].acc & AccW) && x.op[k].size < 4;
          }
          const RegSet wr = fx.write & ~gprBit(RSP);
          act |= !wr || x.mn == I_push;
          if (!act && !(l & wr)) continue;  // sonucu kullanılmıyor
          if (x.flow == Flow::Ret) fx.read = other;
          l = (narrow ? l & ~(wr & kFlagsBit) : l & ~wr) | (fx.read & ~gprBit(RSP));
        }
        return l;
      };
      for (bool ch = true; ch;) {
        ch = false;
        for (size_t b = n; b--;)
          if (const RegSet l = block(b, false); l & ~live[b]) live[b] |= l, ch = true;
      }
      for (size_t b = 0; b < n; b++) block(b, true);
    };
    demand(false, used), demand(true, usedWeak);
    const size_t w = (kind.size() + 63) / 64;
    std::vector<std::vector<u64>> in(n, std::vector<u64>(w, 0));
    in[0][0] = 1;
    std::vector<u8> seen(n, 0);
    std::vector<size_t> work{0};
    seen[0] = 1;
    auto pass = [&](size_t b, auto&& onRet) {
      std::vector<u64> c = in[b];
      for (auto& e : ev[b]) {
        if (e.ret) onRet(c);
        if (e.side >= 0) {
          std::vector<u64> q(w, 0);
          q[(size_t)e.side >> 6] |= 1ull << (e.side & 63);
          onRet(q);
        }
        if (e.def >= 0) std::fill(c.begin(), c.end(), 0), c[(size_t)e.def >> 6] |= 1ull << (e.def & 63);
      }
      return c;
    };
    auto none = [](const std::vector<u64>&) {};
    while (!work.empty()) {
      size_t b = work.back();
      work.pop_back();
      seen[b] = 2;
      std::vector<u64> o = pass(b, none);
      for (u32 t : f.blocks[b].succ) {
        bool ch = !seen[t];
        for (size_t i = 0; i < w; i++)
          if (o[i] & ~in[t][i]) in[t][i] |= o[i], ch = true;
        if (ch && seen[t] != 1) seen[t] = 1, work.push_back(t);
      }
    }
    RetInfo r;
    bool ret = false;
    std::vector<u8> taken(kind.size(), 0);
    for (size_t b = 0; b < n; b++)
      if (seen[b])
        pass(b, [&](const std::vector<u64>& c) {
          ret = true;
          bool fresh = true, def = true, weak = true;
          for (size_t d = 0; d < kind.size(); d++) {
            if (!(c[d >> 6] >> (d & 63) & 1)) continue;
            const bool un = !used[d];
            if (kind[d] == 1 && un) r.any = true;
            weak &= kind[d] == 1 && !usedWeak[d];
            if (!(kind[d] == 1 && un) && kind[d] != 3) fresh = false;
            if (!kind[d]) def = false;
            if (kind[d] == 3 && !taken[d]) taken[d] = 1, r.from.push_back(src[d]);
          }
          r.all &= fresh, r.every &= def, r.weak &= weak;
        });
    if (!ret) r.all = r.every = r.weak = false;
    r.any |= r.weak;  // "lea eax, [r11+1] / mov r11d, eax": yalnız kopyalanan sonuç
    return r;
  }
  void returns(const Function& f, Sum& s, const RegCalls& rc) const {
    RetInfo a = returnOf(f, RAX, rc);
    s.raxFresh = a.any, s.raxAllDefined = a.every, s.raxFrom = std::move(a.from);
    if (x64) {
      RetInfo d = returnOf(f, 16, rc);
      s.xmmFresh = d.any, s.xmm0AllDefined = d.every, s.xmmFrom = std::move(d.from);
    } else {
      RetInfo d = returnOf(f, RDX, rc);
      s.edxAll = d.all && a.every, s.edxPair = d.all && d.any && a.every, s.edxSet = d.every && a.every;
      RetInfo v = returnOf(f, 16, rc);
      s.xmmFresh = v.any, s.xmm0AllDefined = v.every, s.xmmFrom = std::move(v.from);
    }
  }

  RegSet paramRegs(const Signature& g) const {
    RegSet r = 0;
    for (auto& p : g.params) {
      if (p.filler) continue;
      if (p.kind == ParamInfo::Gpr) r |= gprBit(p.where);
      if (p.kind == ParamInfo::Xmm) r |= xmmBit(p.where);
    }
    return r;
  }

  const Signature* calleeSig(const CallRef& c, const std::vector<Signature>& cur, std::vector<Signature>& imp) const {
    if (c.import >= 0) return &imp[(size_t)c.import];
    if (c.func) {
      int i = P.functionIndex(c.func);
      return i < 0 ? nullptr : &cur[(size_t)i];
    }
    return nullptr;
  }

  // x86: "push ecx", okunmayan bir parametre için itilen rastgele bir değer olabilir (derleyici çağrılanın onu okumadığını bilir).
  // Girişteki ecx / edx başka hiçbir işte kullanılmıyorsa ve bir çağıran onu hiç kurmadan çağırıyorsa parametre değildir
  void softRegs(const std::unordered_map<u64, i32>& pops) {
    const size_t n = sums.size();
    std::vector<std::atomic<u8>> junk(n);  // bit 0: ecx, bit 1: edx
    parallelFor(n, [&](size_t i) {
      const Sum& s = sums[i];
      if (s.blocks.empty()) return;
      std::vector<u8> in(s.blocks.size(), 0);  // yazmaç başına iki bit: 1 kurulmuş ya da girişteki değer, 2 önceki çağrının bozduğu
      in[0] = 5;
      auto flow = [&](size_t b, bool record) {
        u8 v = in[b];
        for (const Event& e : s.blocks[b].ev) {
          if (e.call < 0) {
            if (e.def & gprBit(RCX)) v = (u8)((v & ~3) | 1);
            if (e.def & gprBit(RDX)) v = (u8)((v & ~12) | 4);
            continue;
          }
          const CallRef& c = s.calls[(size_t)e.call];
          const u8 bad = (u8)(((v & 3) == 2 ? 1 : 0) | ((v & 12) == 8 ? 2 : 0));
          if (record && bad && c.helper == Helper::None) eachTarget(c, [&](size_t k) { junk[k] |= bad; });
          if (c.cond) continue;
          const RegSet dead = killed(c, false);
          if (dead & gprBit(RCX)) v = (u8)((v & ~3) | 2);
          if (dead & gprBit(RDX)) v = (u8)((v & ~12) | 8);
        }
        return v;
      };
      for (bool ch = true; ch;) {
        ch = false;
        for (size_t b = 0; b < in.size(); b++) {
          if (!in[b]) continue;
          const u8 v = flow(b, false);
          for (u32 x : s.blocks[b].succ)
            if (v & ~in[x]) in[x] |= v, ch = true;
        }
      }
      for (size_t b = 0; b < in.size(); b++)
        if (in[b]) flow(b, true);
    });
    parallelFor(n, [&](size_t i) {
      const u8 j = junk[i];
      const RegSet drop = ((j & 1 ? gprBit(RCX) : 0) | (j & 2 ? gprBit(RDX) : 0)) & sums[i].soft & ~sums[i].hard;
      if (!drop) return;
      Sum t;
      summarize(P.funcs[i], t, pops, false, drop);
      sums[i] = std::move(t);
    });
  }

  // Bir tur: canlılık -> parametreler; çağrı sonrası canlı rax/xmm0 -> çağrılanın dönüşü kullanılıyor
  void liveness(size_t i, const std::vector<Signature>& cur, std::vector<Signature>& imp, std::vector<std::pair<u32, RegSet>>& wants) {
    Sum& s = sums[i];
    const bool go = P.funcs[i].go;
    const size_t n = s.blocks.size();
    std::vector<RegSet> in(n, 0);
    const Signature& me = cur[i];
    RegSet retLive = 0;
    if (me.retSize && !me.retFloat) retLive |= gprBit(RAX);
    if (!x64 && me.retSize == 8 && !me.retFloat) retLive |= gprBit(RDX);
    if (me.retSize && me.retFloat && (x64 || me.inXmm)) retLive |= xmmBit(0);
    for (auto& r : me.more) retLive |= r.isFloat ? xmmBit(r.where) : gprBit(r.where);
    auto flow = [&](size_t b, bool record) {
      const Sum::B& sb = s.blocks[b];
      RegSet live = sb.ret ? retLive : 0;
      for (u32 x : sb.succ) live |= in[x];
      for (size_t k = sb.ev.size(); k--;) {
        const Event& e = sb.ev[k];
        if (e.call >= 0) {
          const CallRef& c = s.calls[(size_t)e.call];
          if (c.helper == Helper::Nop || c.helper == Helper::Chkstk || c.helper == Helper::SehProlog || c.helper == Helper::SehEpilog || c.helper == Helper::EhProlog) {
            live |= e.use;
            continue;
          }
          const Signature* g = calleeSig(c, cur, imp);
          const RegSet rest = c.cond ? live : 0;
          if (c.tail) live = retLive;
          const RegSet vol = killed(c, go);
          const bool own = c.helper >= Helper::GoStack && c.helper <= Helper::GoCopy;  // Go'nun yardımcıları: yazmaçları sabittir
          if (record && !own) eachTarget(c, [&](size_t k) { wants.push_back({(u32)k, live & vol}); });
          live &= ~vol;
          live |= e.use;
          if (c.helper >= Helper::Ftol) live |= helperUses(c.helper);
          else if (own) live |= c.helper == Helper::GoZero ? gprBit(RDI) : c.helper == Helper::GoCopy ? gprBit(RDI) | gprBit(RSI) : 0;
          else if (g) live |= paramRegs(*g);
          else if (c.group >= 0) live |= gprBit(RCX), eachTarget(c, [&](size_t k) { live |= paramRegs(cur[k]); });
          if (c.helper == Helper::GuardDispatch) live |= gprBit(RAX);
          live |= rest;
        } else {
          live = (live & ~e.def) | e.use;
        }
      }
      return live;
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t b = n; b--;) {
        RegSet v = flow(b, false);
        if (v != in[b]) in[b] = v, ch = true;
      }
    }
    for (size_t b = 0; b < n; b++) flow(b, true);
    s.liveIn = n ? in[0] : 0;
  }

  // Hangi fonksiyonların rax / xmm0'da değer döndürebileceği (1: rax, 2: xmm0)
  std::vector<u8> can;
  std::vector<std::vector<u32>> callees;  // çağrılan fonksiyonların sıraları
  void canReturn(const std::vector<Signature>& cur, const std::vector<Signature>& imp) {
    const size_t n = sums.size();
    can.assign(n, 0);
    for (size_t i = 0; i < n; i++) can[i] = (sums[i].raxAllDefined ? 1 : 0) | (sums[i].xmm0AllDefined ? 2 : 0);
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < n; i++)
        for (int bit : {1, 2}) {
          if (!(can[i] & bit)) continue;
          for (const CallRef& c : bit == 1 ? sums[i].raxFrom : sums[i].xmmFrom) {
            bool ok = true;
            if (c.import >= 0) {
              const Signature& g = imp[(size_t)c.import];
              if (g.known) ok = g.retSize && g.retFloat == (bit == 2) && (x64 || bit == 1);
            } else if (c.func) {
              const int k = P.functionIndex(c.func);
              if (k >= 0) ok = cur[(size_t)k].known ? cur[(size_t)k].retSize && cur[(size_t)k].retFloat == (bit == 2) && (x64 || bit == 1) : (can[(size_t)k] & bit) != 0;
              if (k >= 0 && !x64 && sums[(size_t)k].st0) ok = false;  // sonucu x87 yığınında: eax ve xmm0 yalnız artık
              if (k >= 0 && P.funcs[(size_t)k].noreturn) ok = true;
            } else if (c.group >= 0 && !groups->funcs[(size_t)c.group].empty()) {
              ok = false;
              eachTarget(c, [&](size_t k) { ok |= cur[k].known ? cur[k].retSize && cur[k].retFloat == (bit == 2) : (can[k] & bit) != 0; });
            }
            if (!ok) {
              can[i] &= (u8)~bit, ch = true;
              break;
            }
          }
        }
    }
  }

  static void dropTwice(std::vector<ParamInfo>& v) {
    for (size_t i = 0; i < v.size(); i++)
      for (size_t k = i + 1; k < v.size();)
        if (v[k].kind == v[i].kind && v[k].where == v[i].where) v.erase(v.begin() + (ptrdiff_t)k);
        else k++;
  }
  // Go: parametreler saklama yolundan ve derleyicinin kaydından, sonuçlar gövdeden ve çağıranlardan
  static RegSet resultRegs(const Signature& g) {
    RegSet r = g.retSize ? g.retFloat ? xmmBit(0) : gprBit(RAX) : 0;
    for (auto& m : g.more) r |= m.isFloat ? xmmBit(m.where) : gprBit(m.where);
    return r;
  }
  // Go: her dönüşte değer taşıyan yazmaçlar. Çağrı bütün yazmaçları bozar, yalnız kendi sonuçları sağlam kalır;
  // çağrılanın sonuçları da aynı yoldan sınırlanır. En genişten başlanıp daraltılır.
  // settled: sonuçlarını kendisi yazan fonksiyonlar artık kesindir
  std::vector<RegSet> goLimits(const std::vector<Signature>& cur, bool settled) {
    constexpr RegSet res = go::kIntSet | go::kFltSet;
    const size_t n = sums.size();
    std::vector<RegSet> most(n, res);
    std::vector<u8> open(n, 0);
    for (size_t i = 0; i < n; i++) {
      const Function& f = P.funcs[i];
      if (!f.go) continue;
      if (cur[i].known || (settled && sums[i].goRet)) most[i] = resultRegs(cur[i]);
      else open[i] = !f.noreturn && !sums[i].blocks.empty();
    }
    std::vector<u8> less(n, 1);  // sınırı son turda daralanlar
    bool first = true;
    for (bool ch = true; ch;) {
      ch = false;
      std::vector<RegSet> next = most;
      parallelFor(n, [&](size_t i) {
        if (!open[i] || (!first && std::none_of(callees[i].begin(), callees[i].end(), [&](u32 k) { return less[k]; }))) return;
        const Sum& s = sums[i];
        const size_t m = s.blocks.size();
        const BuildInfo::Symbol* y = P.build->symbol(P.funcs[i].va);
        std::vector<RegSet> in(m, res);
        if (y && y->func && !y->assembly && (s.goSpill || s.goInfo || !y->args) && s.goAll) {
          in[0] = 0;
          for (auto& p : cur[i].params)
            if (p.kind != ParamInfo::Stack) in[0] |= p.kind == ParamInfo::Xmm ? xmmBit(p.where) : gprBit(p.where);
          in[0] &= res;
        }
        std::vector<u8> seen(m, 0);
        seen[0] = 1;
        RegSet all = res;
        bool any = false;
        for (bool c2 = true, last = false; c2 || !last;) {
          last = !c2, c2 = false;
          for (size_t b = 0; b < m; b++) {
            if (!seen[b]) continue;
            RegSet d = in[b];
            for (const Event& e : s.blocks[b].ev) {
              if (e.call < 0) { d |= e.def & res; continue; }
              const CallRef& c = s.calls[(size_t)e.call];
              const int k = c.func && c.helper == Helper::None ? P.functionIndex(c.func) : -1;
              if (c.helper == Helper::None) d = k < 0 ? res : most[(size_t)k];
              else d &= ~killed(c, true);
            }
            if (last && (s.blocks[b].ret || s.blocks[b].tail)) all &= d, any = true;
            for (u32 x : s.blocks[b].succ)
              if (!seen[x] || (in[x] & ~d)) c2 |= !seen[x] || (in[x] & ~d), in[x] &= d, seen[x] = 1;
          }
        }
        if (any) next[i] = most[i] & all;
      });
      for (size_t i = 0; i < n; i++) less[i] = next[i] != most[i], ch |= less[i] != 0;
      most.swap(next), first = false;
    }
    return most;
  }

  void makeGo(const Sum& s, const Function& f, const std::vector<Signature>& cur, Signature& g) const {
    auto reg = [&](int r, int size, bool filler) -> ParamInfo& {
      ParamInfo p;
      p.kind = r >= 16 ? ParamInfo::Xmm : ParamInfo::Gpr;
      p.where = r >= 16 ? r - 16 : r;
      p.size = (u8)size, p.filler = filler, p.isFloat = r >= 16 && size <= 8;
      return g.params.emplace_back(std::move(p));
    };
    auto stack = [&](i32 at, int size) -> ParamInfo& {
      ParamInfo p;
      p.kind = ParamInfo::Stack, p.where = at, p.size = (u8)std::min(size, 16);
      return g.params.emplace_back(std::move(p));
    };
    auto piece = [&](ParamInfo& p, const go::Piece& q) {
      p.no = q.no, p.part = q.part, p.parts = q.parts;
      if (q.dict) p.name = "sozluk";
    };
    auto readAt = [&](i32 at) { return s.stackArgs.count(at) && !s.goWrites.count(at); };
    // Kayıt yoksa: okunan yığın yerleri. Önce parametreler, sonra sonuçlar, sonra saklama yerleri gelir
    auto fromStack = [&](i32 last, i32 end) {
      for (auto& [off, w] : s.stackArgs)
        if (off >= last && off < end && !s.goWrites.count(off)) stack(off, w), last = off + w;
    };
    // Giriş yazmaçları: en çok bytes bayt tutan önek
    auto fromRegs = [&](i32 bytes) {
      int ni = 0, nf = 0;
      for (int k = 0; k < 9; k++)
        if (s.liveIn >> go::kInt[k] & 1) ni = k + 1;
      for (int k = 0; k < go::kFloats; k++)
        if (s.liveIn >> (16 + k) & 1) nf = k + 1;
      i32 at = 0;
      for (int k = 0; k < ni + nf; k++) {
        const int r = k < ni ? go::kInt[k] : 16 + k - ni;
        const int z = s.width[(size_t)r] ? std::min<int>(s.width[(size_t)r], 8) : 8;
        at = ((at + z - 1) & -z) + z;
        if (at > bytes) break;
        reg(r, r >= 16 ? (z == 4 ? 4 : 8) : z, !(s.liveIn >> r & 1));
      }
    };
    g.conv = 'g';
    const BuildInfo::Symbol* y = P.build->symbol(f.va);
    const i32 args = y && y->func ? y->args : BuildInfo::kNoArgs;
    if (y && y->assembly) {  // elle yazılmış: kaydı varsa ya da yığından okuyorsa parametreler yığındadır
      if (s.goInfo) for (auto& q : s.goPieces) piece(stack(8 + q.off, q.size), q);
      else if (std::any_of(s.stackArgs.begin(), s.stackArgs.end(), [&](auto& q) { return readAt(q.first); })) fromStack(8, args >= 0 ? 8 + args : 0x400);
      else if (args > 0) fromRegs(args);
    } else if (s.goSpill) {
      size_t k = 0;
      auto stacked = [&](const go::Piece& q) { return std::none_of(s.goParams.begin(), s.goParams.end(), [&](auto& p) { return p.at == 8 + q.off; }); };
      for (auto& p : s.goParams) {
        for (; k < s.goPieces.size() && stacked(s.goPieces[k]); k++) piece(stack(8 + s.goPieces[k].off, s.goPieces[k].size), s.goPieces[k]);
        ParamInfo& q = reg(p.reg, p.size, false);
        if (k < s.goPieces.size() && 8 + s.goPieces[k].off == p.at) piece(q, s.goPieces[k++]);
      }
      for (; k < s.goPieces.size(); k++) piece(stack(8 + s.goPieces[k].off, s.goPieces[k].size), s.goPieces[k]);
      if (!s.goInfo || !s.goAll) fromStack(8, s.goParams.empty() ? 0x400 : s.goParams[0].at);
    } else if (s.goInfo) {
      int ni = 0, nf = 0, floats = 0;
      for (int k = 0; k < go::kFloats; k++)
        if (s.liveIn >> (16 + k) & 1) floats = k + 1;
      size_t left = s.goPieces.size();
      int ints = 0;
      for (int k = 0; k < 9; k++)
        if (s.liveIn >> go::kInt[k] & 1) ints = k + 1;
      for (size_t i = 0; i < s.goPieces.size();) {
        size_t e = i + 1;
        while (e < s.goPieces.size() && s.goPieces[e].no == s.goPieces[i].no) e++;
        bool mem = ni + (int)(e - i) > 9 + (floats - nf);
        for (size_t k = i; k < e; k++) mem |= readAt(8 + s.goPieces[k].off);
        for (; i < e; i++, left--) {
          const go::Piece& q = s.goPieces[i];
          if (mem) { piece(stack(8 + q.off, q.size), q); continue; }
          // Hangi parçanın ondalık olduğu kayıtta yazmaz: yalnız ondalık yazmaçlar okunuyorsa odur
          const bool fl = nf < floats && q.size >= 4 && (ni >= ints || (int)left <= floats - nf);
          const int r = fl ? 16 + nf++ : go::kInt[std::min(ni++, 8)];
          piece(reg(r, q.size, !(s.liveIn >> r & 1)), q);
        }
      }
      if (!s.goAll) fromRegs(0x400), std::stable_sort(g.params.begin(), g.params.end(), [](auto& a, auto& b) { return a.no && !b.no; }), dropTwice(g.params);
    } else if (args) {
      fromRegs(args > 0 ? args : 0x400), fromStack(8, 0x400);
    }
    if (s.liveIn >> go::kCtx & 1 && !(y && y->assembly)) reg(go::kCtx, 8, false).name = "kapanis";
    if (!g.params.empty() && g.params[0].size == 8 && g.params[0].code.empty())
      if (const std::string t = go::receiverOf(P, f.va); !t.empty()) g.params[0].code = "pz", g.params[0].type = t, g.params[0].name = "this";
    g.more.clear(), g.retSize = 0, g.retFloat = false;
    if (f.noreturn) return;
    RegSet want = s.goRet | s.wantAll | s.goSoft;
    for (auto& p : s.goPass) {
      if ((!p.same && !p.sure) || p.c.helper != Helper::None) continue;
      const int k = p.c.func ? P.functionIndex(p.c.func) : -1;
      if (k >= 0 && P.funcs[(size_t)k].noreturn) continue;
      const RegSet q = k >= 0 ? resultRegs(cur[(size_t)k]) : 0;
      if (p.same && q && !(q & ~p.keep)) want |= q;
      else if (p.sure && (k < 0 || q)) want |= k < 0 || q & gprBit(RAX) ? gprBit(RAX) : xmmBit(0);
    }
    if (s.goVoid) want = 0;
    auto res = [&](int r) {
      const u8 z = s.goRet >> r & 1 ? s.goWidth[(size_t)r] : 8;
      if (!g.retSize) g.retSize = z, g.retFloat = r >= 16;
      else g.more.push_back({r >= 16, (u8)(r & 15), z, "", ""});
    };
    int ni = 0, nf = 0;
    for (int k = 0; k < 9 && (s.goMax >> go::kInt[k] & 1); k++)
      if (want >> go::kInt[k] & 1) ni = k + 1;
    for (int k = 0; k < go::kFloats && (s.goMax >> (16 + k) & 1); k++)
      if (want >> (16 + k) & 1) nf = k + 1;
    for (int k = 0; k < ni; k++) res(go::kInt[k]);
    for (int k = 0; k < nf; k++) res(16 + k);
  }

  std::vector<u8> method;  // sanal metot: gövdesi kullanmasa da ilk parametresi this'tir
  Signature make(size_t i, const Signature& old, const std::vector<Signature>& cur) const {
    const Sum& s = sums[i];
    const Function& f = P.funcs[i];
    Signature g = old;
    if (g.known) return g;
    g.params.clear();
    g.noreturn = f.noreturn;
    if (f.go) return makeGo(s, f, cur, g), g;
    // Yığını girişteki gibi bırakıp atladığı fonksiyonun yığın parametreleri bu fonksiyonunkilerdir
    i32 passed = 0;
    for (const CallRef& c : s.calls) {
      if (!c.tail || !c.atEntry || c.helper != Helper::None) continue;
      auto see = [&](const Signature& q) {
        if (q.varargs) return;
        for (auto& p : q.params)
          if (p.kind == ParamInfo::Stack && !p.filler) passed = std::max(passed, p.where + std::max<i32>(p.size, ps));
      };
      if (c.import >= 0) {
        if (const Signature q = S.forImport((u32)c.import); q.known) see(q);
      } else {
        eachTarget(c, [&](size_t k) { see(cur[k]); });
      }
    }
    const bool self = method.size() > i && method[i];
    if (x64) {
      int top = 0;
      std::array<int, 4> kind{};  // 0 yok, 1 tamsayı, 2 ondalık
      for (int k = 0; k < 4; k++) {
        if (s.liveIn >> kArgOrder[k] & 1) kind[k] = 1;
        else if (s.liveIn >> (16 + k) & 1) kind[k] = 2;
        if (!k && self && !kind[k]) kind[k] = 1;
        if (kind[k]) top = k + 1;
      }
      int nst = 0;
      for (auto& [off, w] : s.stackArgs)
        if (off >= 0x28 && (off & 7) == 0) nst = std::max(nst, (off - 0x28) / 8 + 1);
      if (passed > 0x28) nst = std::max(nst, (passed - 0x28 + 7) / 8);
      if (nst > 12) nst = 0;
      if (nst) top = 4;
      if (s.fixedArgs >= 0) top = std::min(top, s.fixedArgs), nst = std::max(0, s.fixedArgs - 4), g.varargs = true;
      const i32 lea = s.leaArgs.empty() ? INT32_MAX : *s.leaArgs.begin();  // adresi alınanın ardındakiler de okunuyor olabilir
      for (int k = 0; k < top; k++) {
        ParamInfo p;
        p.kind = kind[k] == 2 ? ParamInfo::Xmm : ParamInfo::Gpr;
        p.where = kind[k] == 2 ? k : kArgOrder[k];
        u8 w = s.width[kind[k] == 2 ? 16 + k : kArgOrder[k]];
        p.isFloat = kind[k] == 2 && w <= 8;
        p.size = w ? std::min<u8>(w, kind[k] == 2 ? 16 : 8) : 8;
        p.filler = !kind[k];
        g.params.push_back(p);
      }
      for (int k = 0; k < nst; k++) {
        ParamInfo p;
        p.kind = ParamInfo::Stack;
        p.where = 0x28 + 8 * k;
        auto it = s.stackArgs.find(p.where);
        p.size = it == s.stackArgs.end() ? 8 : std::min<u8>(it->second, 8);
        p.filler = it == s.stackArgs.end() && p.where >= passed && p.where < lea;
        g.params.push_back(p);
      }
    } else {
      bool cx = (s.liveIn >> RCX & 1) || self, dx = s.liveIn >> RDX & 1;
      RegSet odd = s.liveIn & (gprBit(RAX) | gprBit(RBX) | gprBit(RSI) | gprBit(RDI) | 0xFF0000);
      auto reg = [&](int r) {
        ParamInfo p;
        p.kind = r >= 16 ? ParamInfo::Xmm : ParamInfo::Gpr;
        p.where = r >= 16 ? r - 16 : r;
        p.size = r >= 16 ? (s.width[r] ? s.width[r] : 8) : std::min<u8>(s.width[r] ? s.width[r] : 4, 4);
        p.isFloat = r >= 16 && p.size <= 8;
        g.params.push_back(p);
      };
      if (cx || dx) reg(RCX), g.params.back().filler = !cx;
      if (dx) reg(RDX);
      for (int r : {RAX, RBX, RSI, RDI})
        if (odd >> r & 1) reg(r);
      for (int r = 16; r < 24; r++)
        if (odd >> r & 1) reg(r);
      i32 bytes = s.pops > 0 ? s.pops : 0;
      for (auto& [off, w] : s.stackArgs) bytes = std::max(bytes, off & 3 ? (off & ~3) : off - 4 + std::max<i32>(w, 4));  // hizasız okuma kendi yuvasında kalır
      bytes = std::max(bytes, passed - 4);
      if (s.pops > 0) bytes = s.pops;
      const bool big = bytes > 256;  // koca bir yapı değer olarak geçiriliyor: yalnız okunan alanları parametre yapılır
      if (bytes > 0x4000) bytes = 0;
      if (s.fixedArgs >= 0) bytes = 4 * s.fixedArgs, g.varargs = true;
      const i32 lea = s.leaArgs.empty() ? INT32_MAX : *s.leaArgs.begin();
      for (i32 o = 4; o < 4 + bytes;) {
        ParamInfo p;
        p.kind = ParamInfo::Stack;
        p.where = o;
        auto it = s.stackArgs.find(o);
        const bool read = it != s.stackArgs.end() || s.stackArgs.count(o + 1) || s.stackArgs.count(o + 2) || s.stackArgs.count(o + 3);
        p.filler = !read && o >= passed && o < lea;
        if (big && !read) {
          o += 4;
          continue;
        }
        u8 w = it == s.stackArgs.end() ? 4 : it->second;
        bool wide = w == 8 && !s.stackArgs.count(o + 4) && o + 8 <= 4 + bytes;
        p.size = wide ? 8 : std::min<u8>(w, 4);
        p.isFloat = wide;
        g.params.push_back(p);
        o += wide ? 8 : 4;
      }
      g.pops = s.pops > 0 ? (u32)s.pops : 0;
      g.conv = odd ? 'u' : dx ? 'f' : cx ? 't' : s.pops > 0 ? 's' : 'c';
    }
    // Dönüş değeri: yazılıp okunmadan bırakılan değer bilerek döndürülmüştür; dönüş yollarından birinde
    // hiç yazılmamışsa (çağrılanlar dahil) fonksiyon değer döndürmüyordur
    bool wantI = s.wantInt, wantF = s.wantFloat;
    if (s.raxFresh || (s.outRet && (!s.hasCaller || f.exported))) wantI = true;
    else if (s.xmmFresh && (x64 || ((!s.hasCaller || f.exported) && !s.effect))) wantF = true;
    else if (!s.effect && !wantI && !wantF && (!s.hasCaller || f.exported)) {
      // Hiçbir yere yazmayan bir fonksiyon değer döndürmek zorundadır (yoksa derleyici gövdesini silerdi)
      if (s.xmm0AllDefined && x64 && !(s.liveIn >> 16 & 1)) wantF = true;
      else wantI = true;
    }
    else if ((!s.hasCaller || f.exported) && s.tailOnly) wantI = true;  // her dönüş başka fonksiyona atlıyor: onun sonucu döner
    wantI = wantI && can[i] & 1, wantF = wantF && can[i] & 2;
    g.inXmm = false;
    if (s.st0 && !x64) g.retSize = 8, g.retFloat = true;
    else if (wantF && !wantI) g.retSize = 8, g.retFloat = true;
    else if (wantF && !s.raxFresh && s.xmmFresh) g.retSize = 8, g.retFloat = true;
    else if (wantI) g.retSize = s.raxWidth ? std::min<u8>(s.raxWidth, (u8)ps) : (u8)ps, g.retFloat = false;
    else g.retSize = 0, g.retFloat = false;
    g.inXmm = !x64 && g.retFloat && !s.st0;
    // edx:eax: çağıran edx'i de okuyorsa (çağrı edx'i bozar; okunuyorsa dönen değerdir) ya da her dönüşte ikisi birlikte dolduruluyorsa
    if (!x64 && g.retSize && !g.retFloat && (((s.edxAll || s.edxSet) && s.wantEdx) || (s.edxPair && (!s.hasCaller || f.exported)))) g.retSize = 8;
    if (f.noreturn) g.retSize = 0;
    return g;
  }

  static ParamInfo typed(ParamInfo::Kind k, i32 where, u8 size, const char* code, const char* type, const char* name) {
    ParamInfo p;
    p.kind = k, p.where = where, p.size = size, p.code = code, p.type = type, p.name = name;
    return p;
  }

  // Prototipi bilinen özel fonksiyonlar (main, WinMain, DllMain, iş parçacığı girişleri...)
  void fixed(std::vector<Signature>& cur) {
    if (P.build->lang == BuildInfo::Go) {  // tipi kayıtlarda yazan metotlar; yazmaçları koddakiyle tutmalı
      parallelFor(P.funcs.size(), [&](size_t i) {
        const Function& f = P.funcs[i];
        Signature g;
        if (!f.go || !go::methodSignature(P, f.va, g)) return;
        if (sums[i].goSpill) {
          std::vector<int> a, b;
          for (auto& p : g.params) a.push_back(p.kind == ParamInfo::Xmm ? 16 + p.where : p.where);
          for (auto& p : sums[i].goParams) b.push_back(p.reg);
          std::sort(a.begin(), a.end()), std::sort(b.begin(), b.end());
          if (a != b) return;
        }
        g.noreturn = f.noreturn;
        cur[i] = std::move(g);
      });
    }
    struct T {
      const char *code, *type, *name;
    };
    auto set = [&](u64 va, std::vector<T> ps_, const char* rc, const char* rt, bool stdc) {
      int i = P.functionIndex(va);
      if (i < 0) return;
      Signature g;
      g.known = true;
      int k = 0;
      for (auto& t : ps_) {
        u8 sz = (u8)ApiParam::sizeOfCode(t.code, x64);
        if (x64) g.params.push_back(k < 4 ? typed(ParamInfo::Gpr, kArgOrder[k], sz, t.code, t.type, t.name) : typed(ParamInfo::Stack, 0x28 + 8 * (k - 4), sz, t.code, t.type, t.name));
        else g.params.push_back(typed(ParamInfo::Stack, 4 + 4 * k, sz, t.code, t.type, t.name));
        k++;
      }
      g.retCode = rc, g.retType = rt;
      g.retSize = (u8)ApiParam::sizeOfCode(rc, x64);
      g.conv = x64 ? 'x' : stdc ? 's' : 'c';
      g.pops = stdc && !x64 ? 4 * k : 0;
      g.noreturn = P.funcs[(size_t)i].noreturn;
      cur[(size_t)i] = g;
    };
    if (P.mainVa && P.build->lang != BuildInfo::Go) {
      std::string n = P.symbol(P.mainVa);
      if (n == "WinMain" || n == "wWinMain")
        set(P.mainVa, {{"h", "HINSTANCE", "hInstance"}, {"h", "HINSTANCE", "hPrevInstance"}, {n[0] == 'w' ? "pw2" : "pc1", n[0] == 'w' ? "LPWSTR" : "LPSTR", "lpCmdLine"}, {"i4", "int", "nShowCmd"}}, "i4", "int", true);
      else
        set(P.mainVa, {{"i4", "int", "argc"}, {n[0] == 'w' ? "ppw2" : "ppc1", n[0] == 'w' ? "wchar_t**" : "char**", "argv"}, {n[0] == 'w' ? "ppw2" : "ppc1", n[0] == 'w' ? "wchar_t**" : "char**", "envp"}}, "i4", "int", false);
    }
    auto dllMain = [&](u64 va) { set(va, {{"h", "HINSTANCE", "hinstDLL"}, {"u4", "DWORD", "fdwReason"}, {"pv", "LPVOID", "lpvReserved"}}, "b4", "BOOL", true); };
    if (I.dll && I.entryRva) dllMain(I.entry());
    for (auto& y : I.symbols)
      if (y.func && y.name == "DllMain") dllMain(I.base + y.rva);
    for (u64 t : I.tlsCallbacks) set(t, {{"pv", "PVOID", "DllHandle"}, {"u4", "DWORD", "Reason"}, {"pv", "PVOID", "Reserved"}}, "v", "void", true);
    // İstisna blokları: çağıranı çalışma zamanıdır
    for (auto& f : P.funcs) {
      if (!f.ehOwner) continue;
      if (f.ehKind == EhBlock::Except) set(f.va, {}, "v", "void", false);
      else if (f.ehPad) {
        set(f.va, {}, "v", "void", false);
        Signature& g = cur[(size_t)P.functionIndex(f.va)];
        g.params = {typed(ParamInfo::Gpr, RAX, (u8)ps, "pv", "void*", "istisna"), typed(ParamInfo::Gpr, RDX, (u8)ps, "in", "", "secici")};
        if (!x64) g.conv = 'u';
      }
      else if (!x64) {  // parametresi yok: her şeyi sahibinin yığınından okur
        if (!f.ehFrame) continue;
        if (f.ehKind == EhBlock::Catch) set(f.va, {}, "pv", "void*", false);
        else if (f.ehKind == EhBlock::Filter) set(f.va, {}, "i4", "int", false);
        else set(f.va, {}, "v", "void", false);
      }
      else if (f.ehKind == EhBlock::Catch) set(f.va, {{"pv", "void*", "istisna"}, {"un", "size_t", "cerceve"}}, "pv", "void*", false);
      else if (f.ehKind == EhBlock::Cleanup) set(f.va, {{"pv", "void*", "istisna"}, {"un", "size_t", "cerceve"}}, "v", "void", false);
      else if (f.ehKind == EhBlock::Filter) set(f.va, {{"pz", "EXCEPTION_POINTERS*", "bilgi"}, {"un", "size_t", "cerceve"}}, "i4", "int", false);
      else set(f.va, {{"b1", "BOOLEAN", "istisnaVar"}, {"un", "size_t", "cerceve"}}, "v", "void", false);
    }
    // Geri çağrı parametresi olarak verilen fonksiyonlar
    static const std::unordered_map<std::string, int> thread = {{"CreateThread", 2}, {"CreateRemoteThread", 3}, {"_beginthreadex", 2}, {"_beginthread", 0}, {"QueueUserWorkItem", 0}};
    for (auto& [api, pos] : thread)
      for (u32 k = 0; k < I.imports.size(); k++) {
        if (I.imports[k].name != api) continue;
        for (auto& x : P.xrefsTo(I.imports[k].iat)) {
          int fi = P.functionContaining(x.from);
          if (fi < 0) continue;
          // Çağrıdan hemen önce adresi alınan fonksiyon
          u64 best = 0;
          int bk = P.funcs[(size_t)fi].blockAt(x.from);
          if (bk < 0) continue;
          for (auto& r : P.xrefsFrom(P.funcs[(size_t)fi].blocks[(size_t)bk].start, x.from))
            if (r.kind == XrefKind::Address && P.functionIndex(r.to) >= 0) best = r.to;
          if (best) set(best, {{"pv", "LPVOID", "lpParameter"}}, "u4", "DWORD", api != "_beginthread");
        }
      }
  }

  // Metotlarından en az biri ecx'i (x64: rcx'i) kullanan tablolar: COM arayüzlerinde this yığından gelir
  void thisTables(std::vector<u8>& touched) {
    method.assign(P.funcs.size(), 0);
    for (auto& q : C->classes)
      for (auto& t : q.vtables) {
        bool any = false;
        for (u64 m : t.methods)
          if (const int k = P.functionIndex(m); k >= 0) any |= (sums[(size_t)k].liveIn >> RCX & 1) != 0;
        for (u64 m : t.methods)
          if (const int k = any && !C->stackThis(m) ? P.functionIndex(m) : -1; k >= 0 && !P.funcs[(size_t)k].thunk) method[(size_t)k] = touched[(size_t)k] = 1;
      }
  }
  // Yığını hiç oynatmadan dolaylı atlayan fonksiyonun geçirdiği argüman baytı; bilinemiyorsa -1
  i32 forwarded(const Function& f) const {
    i32 bytes = 0;
    Insn in;
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
        if (in.flow == Flow::Call || in.flow == Flow::Ret || (regEffects(in, false).write & gprBit(RSP))) return -1;
        if (in.flow == Flow::Jump && in.nops && in.op[0].absMem()) return -1;  // "jmp [g_f]": sabit yerdeki gösterici, sanal çağrı değil
        for (int g = 0; g < in.nops; g++)
          if (const Operand& m = in.op[g]; m.isMem() && m.base.cls == RC::Gpr && m.base.idx == RSP) {
            if (m.index || m.disp < 4 || in.mn == I_lea) return -1;
            bytes = std::max(bytes, (i32)(m.disp + m.size + 3 & ~3) - 4);
          }
      }
    return bytes ? bytes : -1;
  }
  // Çağrının esp'ye etkisi, solvePops'un beklediği biçimde
  i32 stackEffect(const CallRef& c, const std::unordered_map<u64, i32>& pops) const {
    switch (c.helper) {
      case Helper::None: return popsOf(c, pops);
      case Helper::Chkstk: return kPopsAlloca;
      case Helper::SehProlog: return kPopsSehProlog;
      case Helper::SehEpilog: return kPopsSehEpilog;
      case Helper::EhProlog: return kPopsEhProlog;
      default: return (c.helper >= Helper::LDiv && c.helper <= Helper::ULRem) || c.helper == Helper::LDivRem || c.helper == Helper::ULDivRem ? 16 : kPopsNoArgs;
    }
  }

  // ---- ondalık değerlerin genişliği: float, double ya da vektör ----
  // xmm yazmaçlarındaki değerler fonksiyonun içinde izlenir: parametrenin genişliğini okunuşu, dönüşünkini yazılışı verir.
  // Yalnız taşınan (içinde kanıtı olmayan) değerinki, aynı değeri gören öteki fonksiyonlardan gelir.
  // kAs: float vektörü olduğu kesin (movups her türü taşır). kAny: yığında 16 bayt olarak taşınmış, başka kanıt yoksa vektördür
  enum : u16 { kF4 = 1, kF8 = 2, kPs = 4, kPd = 8, kPi = 16, kI4 = 32, kI8 = 64, kNull = 128, kAs = 256, kAny = 512, kOne = kF4 | kF8, kVec = kPs | kPd | kPi | kAs };
  struct FpVal {
    u16 kind = 0;   // ne olduğu
    u8 par = 0;     // hangi parametrelerin giriş değeri olabileceği
    u32 calls = 0;  // hangi çağrıların sonucu olabileceği
    static FpVal of(int k) {
      FpVal v;
      v.kind = (u16)k;
      return v;
    }
    bool join(const FpVal& o) {
      const bool ch = (o.kind & ~kind) || (o.par & ~par) || (o.calls & ~calls);
      kind |= o.kind, par |= o.par, calls |= o.calls;
      return ch;
    }
  };
  using FpState = std::array<FpVal, 17>;  // xmm0-15 ve x87 yığınının tepesi
  struct FpUse {
    std::array<u16, 9> own{};               // 0: dönüş, 1 + k: k. xmm parametresi
    std::vector<std::pair<u32, u32>> same;  // aynı değeri taşıyan iki düğüm
    std::vector<std::pair<u32, u16>> seen;  // başka fonksiyonun düğümü için buradan görülen
  };
  static u32 fpNode(size_t fn, int slot) { return (u32)(fn * 9) + (u32)slot; }
  static u16 packedKind(Mn m) {  // "mulps" vektör (float), "mulpd" vektör (double), "paddd" vektör (tam sayı)
    const std::string_view s = mnemonicName(m);
    return s.ends_with("ps") || s.ends_with("ss") || m == I_movshdup || m == I_movsldup || s.find("f128") != s.npos ? kPs | kAs : s.ends_with("pd") || s.ends_with("sd") || m == I_movddup ? kPd : kPi;
  }
  static u16 moveKind(Mn m) { return packedKind(m) & ~kAs; }
  static bool wholeMove(Mn m) { return m == I_movaps || m == I_movups || m == I_movapd || m == I_movupd || m == I_movdqa || m == I_movdqu; }
  static bool bitwise(Mn m) {
    switch (m) {
      case I_andps: case I_andpd: case I_andnps: case I_andnpd: case I_orps: case I_orpd: case I_xorps: case I_xorpd: case I_pand: case I_pandn: case I_por: case I_pxor: case I_vpxord: case I_vpxorq: return true;
      default: return false;
    }
  }
  static bool onStack(const Operand& o) { return o.isMem() && o.base.cls == RC::Gpr && (o.base.idx == RSP || o.base.idx == RBP); }
  // k. işlenendeki xmm yazmacının okunması değerin genişliği için ne söylüyor? 0: hiçbir şey (kopya, maske, yayma)
  static u16 fpRead(const Insn& in, int k) {
    const Operand &o = in.op[k], &last = in.op[in.nops - 1];
    if (wholeMove(in.mn)) return in.op[0].isMem() && !onStack(in.op[0]) ? moveKind(in.mn) : 0;
    if (bitwise(in.mn)) return 0;
    switch (in.mn) {
      case I_cvtdq2pd: case I_cvtdq2ps: case I_cvttps2dq: case I_cvtps2dq: case I_cvttpd2dq: case I_cvtpd2dq: case I_unpcklps: case I_unpcklpd: case I_punpckldq: case I_punpcklqdq: case I_insertps:
      case I_movddup: case I_movlhps: case I_vbroadcastss: case I_vbroadcastsd: case I_movmskps: case I_movmskpd: case I_ptest: return 0;
      case I_cvtps2pd: return kF4;
      case I_cvtpd2ps: return kF8;
      case I_movd: return kF4;
      case I_movq: return in.op[0].isGpr() ? kF8 : 0;
      case I_shufps: case I_pshufd: return last.isImm() && !(last.imm & 0xFF) ? 0 : in.mn == I_shufps ? kPs | kAs : kPs;
      case I_shufpd: return last.isImm() && !(last.imm & 0xFF) ? 0 : kPd;
      case I_movhlps: case I_movlps: case I_movhps: return kPs;
      case I_movhpd: return kPd;
      default: break;
    }
    // "vaddss xmm0, xmm1, xmm2": ilk kaynağın da yalnız alt parçası kullanılır
    const int z = in.vex && k == 1 && in.nops >= 3 && in.op[0].isXmm() && in.op[0].size <= 8 ? in.op[0].size : o.size;
    return z == 4 ? kF4 : z == 8 ? kF8 : packedKind(in.mn);
  }
  static FpVal fpWrite(const Insn& in, const FpState& s) {  // ilk işlenene yazılan değer
    const int a = in.vex && in.nops >= 3 && in.op[1].isXmm() ? 1 : 0, b = a + 1;
    auto reg = [&](int k) { return k < in.nops && in.op[k].isXmm() && in.op[k].reg.idx < 16 ? s[in.op[k].reg.idx] : FpVal{}; };
    const bool twice = b < in.nops && in.op[b].isXmm() && in.op[a].reg == in.op[b].reg;
    if (wholeMove(in.mn)) return in.op[1].isXmm() ? reg(1) : onStack(in.op[1]) ? FpVal{} : FpVal::of(moveKind(in.mn));
    if (bitwise(in.mn)) {
      if (twice && (in.mn == I_xorps || in.mn == I_xorpd || in.mn == I_pxor || in.mn == I_vpxord || in.mn == I_vpxorq)) return FpVal::of(kNull);
      FpVal v = reg(a);
      v.join(reg(b));
      return v;
    }
    switch (in.mn) {
      case I_movss: case I_movsd: {
        FpVal v = reg(b);
        v.kind |= in.mn == I_movss ? kF4 : kF8;
        return v;
      }
      case I_movd: return FpVal::of(kI4);
      case I_movq: return in.op[1].isXmm() ? reg(1) : FpVal::of(kI8);
      case I_movlpd: return FpVal::of(kF8);
      case I_movhpd: return FpVal::of(kPd);
      case I_movlps: case I_movhps: case I_movhlps: case I_movlhps: return FpVal::of(kPs);
      case I_cvtps2pd: return FpVal::of(!in.op[1].isXmm() || ((reg(1).kind & kVec) && !(reg(1).kind & kF4)) ? kPd : kF8);
      case I_cvtpd2ps: return FpVal::of(!in.op[1].isXmm() || ((reg(1).kind & kVec) && !(reg(1).kind & kF8)) ? kPs | kAs : kF4);
      case I_cvtdq2ps: return FpVal::of(reg(1).kind & kI4 ? kF4 : kPs | kAs);
      case I_cvtdq2pd: return FpVal::of(reg(1).kind & (kI4 | kI8) ? kF8 : kPd);
      case I_unpcklps: return twice ? reg(a) : FpVal::of(kPs);
      case I_pshufd: return FpVal::of(reg(1).kind & (kPs | kF4) ? kPs : reg(1).kind & (kPd | kF8) ? kPd : kPi);
      default: break;
    }
    return FpVal::of(in.op[0].size == 4 ? kF4 : in.op[0].size == 8 ? kF8 : packedKind(in.mn));
  }

  void fpUse(size_t i, const std::vector<Signature>& cur, const std::vector<Signature>& imp, FpUse& u) const {
    const Function& f = P.funcs[i];
    const RegCalls& rc = callMap[i];
    const size_t n = f.blocks.size();
    std::vector<FpState> in(n);
    std::vector<u8> seen(n, 0), queued(n, 0);
    std::unordered_map<u64, u32> order;
    std::vector<CallRef> made;  // sonucu izlenen çağrılar
    for (auto& p : cur[i].params)
      if (p.kind == ParamInfo::Xmm && p.where >= 0 && p.where < 8) in[0][(size_t)p.where].par = (u8)(1 << p.where);
    // Yığına bütün konan xmm. Geri yalnız alt parçası okunuyorsa tek bir sayıdır: "movapd [rsp+20h], xmm0 / mov rax, [rsp+20h]"
    std::unordered_map<u64, u8> slots;  // 1: bütün okunuyor, 2: alt parçası, 4: üst parçası ya da adresi
    auto slotOf = [](const Operand& o, i32 less = 0) { return (u64)o.base.idx << 32 | (u32)((i32)o.disp - less); };
    auto spill = [&](const Insn& x) -> const Operand* {
      if (!wholeMove(x.mn)) return nullptr;
      for (int k = 0; k < 2; k++)
        if (onStack(x.op[k]) && !x.op[k].index) return &x.op[k];
      return nullptr;
    };
    auto whole = [&](const Operand& o) -> u16 {
      const auto it = slots.find(slotOf(o));
      return it != slots.end() && (it->second & 4 || it->second == 1) ? kAny : 0;
    };
    {
      std::vector<std::pair<Operand, bool>> reads;
      Insn x;
      for (const Block& q : f.blocks)
        for (u64 a = q.start; a < q.end && P.decode(a, x); a = x.next())
          if (const Operand* o = spill(x)) slots[slotOf(*o)] |= o == &x.op[1];
          else
            for (int k = 0; k < x.nops; k++)
              if (onStack(x.op[k]) && !x.op[k].index && (x.mn == I_lea || (x.op[k].acc & AccR))) reads.push_back({x.op[k], x.mn == I_lea || x.op[k].size >= 16});
      for (auto& [o, all] : reads)
        for (i32 d = 0; d < 16 && !slots.empty(); d += 4)
          if (const auto it = slots.find(slotOf(o, d)); it != slots.end()) it->second |= d || all ? 4 : 2;
    }
    auto few = [&](const CallRef& c) { return c.group < 0 || groups->funcs[(size_t)c.group].size() <= 64; };
    auto from = [&](const FpVal& v, auto&& fn) {  // değerin geldiği düğümler
      for (int k = 0; k < 8; k++)
        if (v.par >> k & 1) fn(fpNode(i, 1 + k));
      for (size_t c = 0; c < made.size() && c < 32; c++)
        if (v.calls >> c & 1) eachTarget(made[c], [&](size_t t) { fn(fpNode(t, 0)); });
    };
    auto tell = [&](u32 node, u16 k) {
      if (!k) return;
      if (node >= fpNode(i, 0) && node < fpNode(i + 1, 0)) u.own[node - fpNode(i, 0)] |= k;
      else u.seen.push_back({node, k});
    };
    auto read = [&](const FpVal& v, u16 k) {
      if (k && (v.par || v.calls)) from(v, [&](u32 node) { tell(node, k); });
    };
    auto pass = [&](const FpVal& v, u32 node) {  // değer bu düğüme geçiyor
      tell(node, (u16)((v.kind & (kOne | kVec | kAny)) | (v.kind & kI4 ? kF4 : 0) | (v.kind & kI8 ? kF8 : 0)));
      from(v, [&](u32 x) { if (x != node) u.same.push_back({x, node}); });
    };
    auto step = [&](FpState& s, const Insn& x, bool ends, bool rec) {
      const bool side = leaves(f, x), out = side || (x.flow == Flow::Jump && ends);
      if (x.flow == Flow::Call || out) {
        const CallRef c = resolve(x, rc);
        if (c.helper == Helper::Nop || c.helper == Helper::Chkstk || c.helper == Helper::SehProlog || c.helper == Helper::SehEpilog || c.helper == Helper::EhProlog) return;
        if (rec) {
          auto give = [&](const Signature& g, i64 t) {
            for (auto& p : g.params) {
              if (p.kind != ParamInfo::Xmm || p.where < 0 || p.where > 7) continue;
              if (t >= 0) pass(s[(size_t)p.where], fpNode((size_t)t, 1 + p.where));
              else read(s[(size_t)p.where], p.size == 4 ? kF4 : p.size == 8 ? kF8 : 0);
            }
          };
          if (c.import >= 0) {
            if (imp[(size_t)c.import].known) give(imp[(size_t)c.import], -1);
          } else if (c.helper == Helper::None && few(c)) {
            eachTarget(c, [&](size_t t) { give(cur[t], (i64)t); });
          }
        }
        FpVal r;
        if (c.import >= 0) {
          const Signature& g = imp[(size_t)c.import];
          if (g.known && g.retFloat) r.kind = g.retSize == 4 ? kF4 : g.retSize == 8 ? kF8 : kPs;
        } else if (c.helper >= Helper::Ftol) {
          if (c.helper == Helper::MathSt || (helperDefs(c.helper) & xmmBit(0))) r.kind = kF8;
        } else if (c.helper == Helper::None && few(c)) {
          const auto [it, fresh] = order.try_emplace(x.va, (u32)made.size());
          if (fresh) made.push_back(c);
          if (it->second < 32) r.calls = 1u << it->second;
        }
        if (out && rec) pass(r, fpNode(i, 0));
        if (side) return;
        const RegSet dead = killed(c, false) >> 16;
        for (size_t k = 0; k < 16; k++)
          if (dead >> k & 1) s[k] = {};
        if (dead & 1) s[0] = r;
        s[16] = r;
        return;
      }
      if (x.flow == Flow::Ret) {
        if (rec) pass(s[!x64 && !cur[i].inXmm ? 16 : 0], fpNode(i, 0));
        return;
      }
      bool any = false;
      for (int k = 0; k < x.nops; k++) any |= x.op[k].isXmm();
      if (!any) {
        if (x64) return;
        const Operand& o = x.op[0];
        switch (x.mn) {  // x87: yalnız yığının tepesi izlenir
          case I_fld: s[16] = o.isMem() ? FpVal::of(o.size == 4 ? kF4 : kF8) : FpVal{}; break;
          case I_fld1: case I_fldz: s[16] = FpVal::of(kNull); break;
          case I_fild: s[16] = {}; break;
          case I_fst: case I_fstp:
            if (rec && o.isMem()) read(s[16], o.size == 4 ? kF4 : kF8);
            if (x.mn == I_fstp) s[16] = {};
            break;
          case I_fchs: case I_fabs: case I_fnstsw: case I_fnstcw: case I_fldcw: case I_wait: case I_fnclex: break;
          default: {
            const std::string_view nm = mnemonicName(x.mn);
            if (nm[0] == 'f') s[16] = {};
          }
        }
        return;
      }
      const RegEffects e = regEffects(x, x64);
      const Operand* put = spill(x);
      if (rec)
        for (int k = 0; k < x.nops; k++)
          if (const Operand& o = x.op[k]; o.isXmm() && (o.acc & AccR) && o.reg.idx < 16 && (e.read >> (16 + o.reg.idx) & 1)) read(s[o.reg.idx], put && put == &x.op[0] ? whole(*put) : fpRead(x, k));
      if (!(e.write >> 16 & 0xFFFF)) return;
      const bool first = x.op[0].isXmm() && (x.op[0].acc & AccW);
      const FpVal v = !first ? FpVal{} : put ? FpVal::of(whole(*put)) : fpWrite(x, s);
      for (size_t k = 0; k < 16; k++)
        if (e.write >> (16 + k) & 1) s[k] = first && x.op[0].reg.idx == k ? v : FpVal{};
    };
    auto block = [&](size_t b, bool rec) {
      FpState s = in[b];
      const Block& q = f.blocks[b];
      Insn x;
      for (u64 a = q.start; a < q.end && P.decode(a, x); a = x.next()) step(s, x, q.succ.empty(), rec);
      return s;
    };
    std::vector<u32> work{0};
    seen[0] = queued[0] = 1;
    while (!work.empty()) {
      const u32 b = work.back();
      work.pop_back(), queued[b] = 0;
      const FpState o = block(b, false);
      for (u32 t : f.blocks[b].succ) {
        bool ch = !seen[t];
        seen[t] = 1;
        for (size_t k = 0; k < o.size(); k++) ch |= in[t][k].join(o[k]);
        if (ch && !queued[t]) queued[t] = 1, work.push_back(t);
      }
    }
    for (size_t b = 0; b < n; b++)
      if (seen[b]) block(b, true);
  }

  void fpSizes(std::vector<Signature>& cur, const std::vector<Signature>& imp) {
    const size_t n = cur.size();
    auto wide = [](const ParamInfo& p) { return p.kind == ParamInfo::Xmm && p.where >= 0 && p.where < 8; };
    std::vector<FpUse> u(n);
    parallelFor(n, [&](size_t i) {
      const Function& f = P.funcs[i];
      if (f.go || f.thunk || f.blocks.empty()) return;
      if (sums[i].fp || cur[i].retFloat || std::any_of(cur[i].params.begin(), cur[i].params.end(), wide)) fpUse(i, cur, imp, u[i]);
    });
    std::vector<u16> own(n * 9, 0), far(n * 9, 0), is(n * 9, 0);
    std::vector<u32> first(n * 9 + 1, 0), link;
    for (size_t i = 0; i < n; i++) {
      std::copy(u[i].own.begin(), u[i].own.end(), own.begin() + (ptrdiff_t)(i * 9));
      for (auto& [node, k] : u[i].seen) far[node] |= k;
      for (auto& [a, b] : u[i].same) first[a + 1]++, first[b + 1]++;
    }
    for (size_t k = 1; k < first.size(); k++) first[k] += first[k - 1];
    link.resize(first.back());
    {
      std::vector<u32> at(first.begin(), first.end() - 1);
      for (auto& q : u)
        for (auto& [a, b] : q.same) link[at[a]++] = b, link[at[b]++] = a;
    }
    auto one = [](u16 k) -> u16 { return k & kF8 ? kF8 : k & kF4; };
    std::vector<u32> work;
    auto fix = [&](u32 node, int k) {
      if (k && !is[node]) is[node] = (u16)k, work.push_back(node);
    };
    auto sure = [&](size_t i) { return cur[i].known || cur[i].user || cur[i].exact; };
    for (size_t i = 0; i < n; i++) {
      if (sure(i)) {
        if (cur[i].retFloat) fix(fpNode(i, 0), cur[i].retSize == 4 ? kF4 : cur[i].retSize == 8 ? kF8 : kPs);
        for (auto& p : cur[i].params)
          if (wide(p)) fix(fpNode(i, 1 + p.where), p.size == 4 ? kF4 : p.size == 8 ? kF8 : kPs);
        continue;
      }
      for (int k = 0; k < 9; k++) {
        const u32 node = fpNode(i, k);
        const u16 a = own[node], b = far[node];
        if (!(a & kVec)) fix(node, one(a));
        else if (k) fix(node, a & kVec);
        // "shufps" ya da "addps" ile biten hesap tek bir sayı da olabilir: çağıranlar nasıl okuyorsa odur
        else fix(node, (b & kOne) && !(b & kVec) ? one(b) : (a & kOne) && !(b & kVec) ? one(a) : a & kVec);
      }
    }
    auto flow = [&] {
      while (!work.empty()) {
        const u32 a = work.back();
        work.pop_back();
        for (u32 k = first[a]; k < first[a + 1]; k++) fix(link[k], is[a]);
      }
    };
    flow();
    for (u32 node = 0; node < far.size(); node++) fix(node, node % 9 ? (far[node] & kOne ? one(far[node]) : far[node] & kVec) : (far[node] & kVec ? far[node] & kVec : one(far[node])));
    flow();
    for (u32 node = 0; node < far.size(); node++) fix(node, (own[node] | far[node]) & kAny);
    flow();
    // Hangi vektör olduğu: movups her türü taşır, kesin olmayan aynı değeri gören öteki fonksiyonlardan öğrenir
    std::vector<u16> vec(n * 9, 0);
    auto which = [](u16 k) -> u16 { return k & kAs ? kAs : k & kPi ? kPi : k & kPd; };
    for (u32 node = 0; node < is.size(); node++)
      if (is[node] & (kVec | kAny)) {
        vec[node] = which(is[node]);
        if (!vec[node]) vec[node] = which(own[node] | far[node]);
        if (vec[node]) work.push_back(node);
      }
    for (size_t at = 0; at < work.size(); at++)
      for (u32 k = first[work[at]]; k < first[work[at] + 1]; k++)
        if (const u32 to = link[k]; !vec[to] && (is[to] & (kVec | kAny))) vec[to] = vec[work[at]], work.push_back(to);
    for (size_t i = 0; i < n; i++) {
      Signature& g = cur[i];
      if (sure(i) || P.funcs[i].go || P.funcs[i].thunk) continue;
      auto size = [](u16 k) -> u8 { return k == kF4 ? 4 : k == kF8 ? 8 : 16; };
      auto type = [](u16 k, std::string& code, std::string& name) {
        if (k && code.empty()) code = "z16", name = k == kAs ? "__m128" : k == kPi ? "__m128i" : "__m128d";
      };
      for (auto& p : g.params)
        if (wide(p))
          if (const u16 k = is[fpNode(i, 1 + p.where)]) {
            p.size = size(k), p.isFloat = p.size <= 8;
            if (!p.isFloat) type(vec[fpNode(i, 1 + p.where)], p.code, p.type);
          }
      // x87 yığınında dönen değer hep double sayılır: yazmaç genişliği taşımaz, çağıranda gereksiz dönüşümler görünürdü
      if (const u16 k = is[fpNode(i, 0)]; k && g.retFloat && g.retSize && (x64 || g.inXmm)) {
        g.retSize = size(k);
        if (g.retSize == 16) type(vec[fpNode(i, 0)], g.retCode, g.retType);
      }
    }
  }

  void run() {
    const size_t n = P.funcs.size();
    sums.resize(n);
    std::unordered_map<u64, i32> pops;
    for (auto& m : I.imports) impKnown.push_back(findApi(m.name) || protoOfName(m.name, x64)), impPops.push_back(x64 ? 0 : stackBytes(m));
    if (C) groups = std::make_unique<VGroups>(P, *C), groupPops.assign(groups->size(), -1);
    callMap.resize(n), S.vcalls_.resize(n), S.imports_.resize(n);
    parallelFor(n, [&](size_t i) {
      if (P.funcs[i].blocks.empty()) return;
      callMap[i].imports = S.imports_[i] = importCalls(P, P.funcs[i]);
      S.vcalls_[i] = virtualCalls(P, C, P.funcs[i], callMap[i].imports);
      if (groups)
        for (auto& v : S.vcalls_[i])
          if (const int g = groups->of(v.cls, v.table, v.slot); g >= 0) callMap[i].groups[v.at] = g;
    });
    if (!x64) {
      // Önce her fonksiyonun "ret N" değeri; kuyruk atlaması yapanlar hedeften alır
      std::vector<i32> v(n, -1);
      std::vector<u64> jumps(n, 0);  // dolaylı kuyruk atlaması
      parallelFor(n, [&](size_t i) {
        for (auto& b : P.funcs[i].blocks) {
          Insn in, last;
          for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) last = in;
          if (last.flow == Flow::Ret) v[i] = last.nops ? (i32)last.op[0].imm : 0;
          else if (last.flow == Flow::Jump && b.succ.empty()) jumps[i] = last.va;
        }
      });
      for (int round = 0; round < 4; round++) {
        if (groups)
          for (size_t g = 0; g < groups->size(); g++) {
            std::map<i32, u32> votes;
            for (u32 k : groups->funcs[g])
              if (v[k] >= 0) votes[v[k]]++;
            const auto best = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; });
            if (best != votes.end()) groupPops[g] = best->first;
          }
        for (size_t i = 0; i < n; i++)
          if (v[i] < 0) {
            const Function& f = P.funcs[i];
            if (f.thunkImport >= 0) {
              v[i] = impPops[(size_t)f.thunkImport];
            } else {
              for (u64 c : f.callees)
                if (int k = P.functionIndex(c); k >= 0 && v[(size_t)k] >= 0 && (f.thunkTarget == c || f.callees.size() == 1)) v[i] = v[(size_t)k];
              for (auto& [at, g] : callMap[i].groups)
                if (v[i] < 0 && jumps[i] == at) v[i] = groupPops[(size_t)g];
            }
          }
      }
      // "mov ecx, [ecx+0E8h] / mov edx, [esp+4] / mov [esp+4], edx / mov eax, [ecx] / jmp [eax+74h]": aldığı argümanları
      // başka bir nesnenin metoduna geçirir; onları hedef atar
      for (size_t i = 0; i < n; i++)
        if (v[i] < 0 && jumps[i] && std::any_of(S.vcalls_[i].begin(), S.vcalls_[i].end(), [&](auto& c) { return c.at == jumps[i]; })) v[i] = forwarded(P.funcs[i]);
      for (size_t i = 0; i < n; i++)
        if (v[i] >= 0) pops[P.funcs[i].va] = v[i];
      S.pops_ = solvePops(P, S.vcalls_, [&](size_t i, const Insn& in) { return stackEffect(resolve(in, callMap[i]), pops); });
      for (size_t i = 0; i < n; i++)
        for (auto& [at, g] : callMap[i].groups)
          if (groupPops[(size_t)g] >= 0) S.pops_[at] = S.sure_[at] = groupPops[(size_t)g];
    }
    clobbers();
    if (P.build->lang == BuildInfo::Go) goSources();
    parallelFor(n, [&](size_t i) { summarize(P.funcs[i], sums[i], pops); });
    callees.resize(n);
    parallelFor(n, [&](size_t i) {
      auto& v = callees[i];
      for (const CallRef& c : sums[i].calls) eachTarget(c, [&](size_t k) { v.push_back((u32)k); });
      std::sort(v.begin(), v.end()), v.erase(std::unique(v.begin(), v.end()), v.end());
    });
    if (!x64) softRegs(pops);
    if (!x64)
      for (size_t i = 0; i < n; i++)
        if (sums[i].pops < 0)
          if (auto it = pops.find(P.funcs[i].va); it != pops.end()) sums[i].pops = it->second;

    if (!x64) x87Returns();

    std::vector<Signature> cur(n), imp(I.imports.size());
    for (u32 k = 0; k < imp.size(); k++) imp[k] = S.forImport(k);
    for (size_t i = 0; i < n; i++) cur[i].conv = P.funcs[i].go ? 'g' : x64 ? 'x' : 'c';
    fixed(cur);
    canReturn(cur, imp);
    for (size_t i = 0; i < n; i++) cur[i] = make(i, cur[i], cur);
    if (P.build->lang == BuildInfo::Go) {
      const std::vector<RegSet> most = goLimits(cur, false);
      for (size_t i = 0; i < n; i++) sums[i].goMax = P.funcs[i].go ? most[i] : ~0ull;
    }
    // İlk turdan sonra yalnız çağırdıklarının ya da kendisinin imzası değişenler yeniden hesaplanır
    std::vector<u8> changed(n, 1), touched(n, 1);
    for (int round = 0; round < 16; round++) {
      std::vector<std::vector<std::pair<u32, RegSet>>> wants(n);
      std::vector<u8> stale(n, 0);
      parallelFor(n, [&](size_t i) {
        for (size_t k = 0; k < callees[i].size() && !stale[i]; k++) stale[i] = changed[callees[i][k]];
        if (stale[i] || changed[i]) liveness(i, cur, imp, wants[i]);
      });
      bool ch = false;
      if (!round && C) thisTables(touched);
      for (size_t i = 0; i < n; i++) {
        if (stale[i] || changed[i]) touched[i] = 1;
        for (auto& [fi, k] : wants[i]) {
          Sum& t = sums[fi];
          if (!t.hasCaller || (k & ~t.wantAll)) touched[fi] = 1;
          t.hasCaller = true, t.wantAll |= k;
          t.wantInt |= (k & gprBit(RAX)) != 0, t.wantFloat |= (k & xmmBit(0)) != 0, t.wantEdx |= (k & gprBit(RDX)) != 0;
        }
      }
      // Kendi dönüşünü başka çağrıdan alan fonksiyonların genişliği
      std::vector<Signature> next(n);
      parallelFor(n, [&](size_t i) {
        changed[i] = 0;
        if (!touched[i]) return;
        next[i] = make(i, cur[i], cur);
        changed[i] = next[i].params.size() != cur[i].params.size() || next[i].retSize != cur[i].retSize || next[i].retFloat != cur[i].retFloat || next[i].inXmm != cur[i].inXmm || resultRegs(next[i]) != resultRegs(cur[i]) || paramRegs(next[i]) != paramRegs(cur[i]);
      });
      for (size_t i = 0; i < n; i++) {
        ch = ch || changed[i];
        if (touched[i]) cur[i] = std::move(next[i]), touched[i] = 0;
      }
      if (!ch) break;
    }
    // Go: son çağrı içine alınmış başka fonksiyondansa onun da sonuçlarının hepsi döndürülüyor sayılır. Yanılma payı
    // olduğu için çağrılanlardan istenmez, yalnız bu fonksiyonun ve onu aynı biçimde çağıranların sonucu olur
    if (P.build->lang == BuildInfo::Go) {
      const std::vector<RegSet> most = goLimits(cur, true);
      for (int round = 0; round < 8; round++) {
        std::vector<u8> more(n, 0);
        parallelFor(n, [&](size_t i) {
          Sum& s = sums[i];
          if (!P.funcs[i].go || cur[i].known || P.funcs[i].noreturn || s.goVoid) return;
          RegSet soft = 0, fits = 0;
          for (auto& p : s.goPass) {
            const int k = p.c.func && p.c.helper == Helper::None ? P.functionIndex(p.c.func) : -1;
            const RegSet q = k >= 0 && !P.funcs[(size_t)k].noreturn ? resultRegs(cur[(size_t)k]) : 0;
            if ((p.same || p.sure) && q && !(q & ~p.keep)) soft |= q;
          }
          for (int k = 0; k < 9 && (most[i] >> go::kInt[k] & 1); k++) fits |= gprBit(go::kInt[k]);
          for (int k = 0; k < go::kFloats && (most[i] >> (16 + k) & 1); k++) fits |= xmmBit(k);
          soft &= fits;
          if (soft & ~resultRegs(cur[i])) s.goSoft |= soft, more[i] = 1;
        });
        bool any = false;
        for (size_t i = 0; i < n; i++)
          if (more[i]) cur[i] = make(i, cur[i], cur), any = true;
        if (!any) break;
      }
    }
    // Süslü C++ adı imzayı da taşır: gövdeden çıkanla çelişmiyorsa o kullanılır
    std::unordered_map<u64, const ApiProto*> written;
    for (auto& e : I.exports)
      if (e.forwarder.empty() && e.name[0] == '?') written.try_emplace(e.va, protoOfName(e.name, x64));
    for (auto& y : I.symbols)
      if (y.func && y.name[0] == '?') written.try_emplace(I.base + y.rva, protoOfName(y.name, x64));
    for (size_t i = 0; i < n && !written.empty(); i++) {
      const auto it = written.find(P.funcs[i].va);
      if (it == written.end() || !it->second || cur[i].known || P.funcs[i].thunk || P.funcs[i].go) continue;
      Signature g = Signatures::fromProto(*it->second, x64, cur[i]);
      g.user = false, g.exact = true, g.noreturn = P.funcs[i].noreturn;
      if (x64 && !g.varargs && cur[i].params.size() > g.params.size()) continue;
      if (!x64) {
        // Yazmaçla alınanlar ve yığından atılan bayt tutmalı
        bool odd = !g.varargs && cur[i].pops != g.pops;
        i32 end = 4;
        for (auto& q : g.params)
          if (q.kind == ParamInfo::Stack) end = std::max(end, q.where + std::max<i32>((q.size + 3) & ~3, 4));
        for (auto& q : cur[i].params) odd |= q.kind == ParamInfo::Stack ? !g.varargs && q.where >= end : std::none_of(g.params.begin(), g.params.end(), [&](auto& w) { return w.kind == q.kind && w.where == q.where; });
        if (odd) continue;
      }
      if (cur[i].retSize && !g.retSize && sums[i].raxFresh && x64) continue;
      cur[i] = std::move(g);
    }
    // Adı bilinen CRT fonksiyonları: gövdeden çıkan imzayla çelişmiyorsa gerçek prototip kullanılır
    for (size_t i = 0; i < n; i++) {
      if (cur[i].known || P.funcs[i].thunk || P.funcs[i].go) continue;
      const std::string nm = P.symbol(P.funcs[i].va);
      if (nm.empty() || nm.find(':') != nm.npos || P.isUserNamed(P.funcs[i].va)) continue;
      const ApiProto* a = findApi(nm);
      if (!a) continue;
      Signature g = Signatures::forApi(*a, x64);
      bool odd = false;
      for (auto& q : cur[i].params) odd |= !x64 && q.kind != ParamInfo::Stack;
      auto extent = [](const Signature& q) {
        i32 end = 0;
        for (auto& p : q.params)
          if (p.kind == ParamInfo::Stack) end = std::max(end, p.where + std::max<i32>((p.size + 3) & ~3, 4));
        return end;
      };
      if (odd || (x64 ? cur[i].params.size() > g.params.size() : extent(cur[i]) > extent(g)) || (!x64 && !g.varargs && cur[i].pops != g.pops)) continue;
      if (g.varargs != (sums[i].fixedArgs >= 0) || (cur[i].retSize && !g.retSize && sums[i].raxFresh)) continue;
      g.noreturn = P.funcs[i].noreturn;
      cur[i] = std::move(g);
    }
    // x86: son çağrının x87 yığınında bıraktığı değer döndürülüyor (kullanılmasaydı derleyici onu atardı)
    if (!x64)
      for (bool ch = true; ch;) {
        ch = false;
        for (size_t i = 0; i < n; i++) {
          const Sum& s = sums[i];
          if (cur[i].known || cur[i].retFloat || !s.rets || (int)s.stFrom.size() < s.rets || s.raxFresh || P.funcs[i].noreturn) continue;
          bool all = true;
          for (const CallRef& c : s.stFrom) {
            const int k = c.func ? P.functionIndex(c.func) : -1;
            all &= c.import >= 0 ? imp[(size_t)c.import].known && imp[(size_t)c.import].retFloat : k >= 0 && cur[(size_t)k].retFloat && !cur[(size_t)k].inXmm;
          }
          if (all) cur[i].retSize = 8, cur[i].retFloat = true, ch = true;
        }
      }
    fpSizes(cur, imp);
    // Sınıf metotlarının ilk parametresi "this"
    if (C)
      for (size_t i = 0; i < n; i++) {
        int k = C->thisOf(P.funcs[i].va);
        if (k < 0 || cur[i].known || cur[i].params.empty()) continue;
        if (const ParamInfo& p = cur[i].params[0]; C->stackThis(P.funcs[i].va) ? p.kind != ParamInfo::Stack || p.where != 4 : p.kind != ParamInfo::Gpr || p.where != RCX) continue;
        cur[i].params[0].name = "this";
        cur[i].params[0].type = C->classes[(size_t)k].name + "*";
        cur[i].params[0].code = "pz";
        cur[i].params[0].size = (u8)ps;
      }
    // __except gövdesi sahibinin yerine döner
    for (size_t i = 0; i < n; i++)
      if (P.funcs[i].ehOwner && (P.funcs[i].ehKind == EhBlock::Except || P.funcs[i].ehPad))
        if (const int k = P.functionIndex(P.funcs[i].ehOwner); k >= 0) {
          const Signature& o = cur[(size_t)k];
          cur[i].retSize = o.retSize, cur[i].retFloat = o.retFloat, cur[i].inXmm = o.inXmm, cur[i].retCode = o.retCode, cur[i].retType = o.retType;
        }
    // Köprüler hedefin imzasını taşır
    for (size_t i = 0; i < n; i++) {
      const Function& f = P.funcs[i];
      if (f.thunkImport >= 0) cur[i] = imp[(size_t)f.thunkImport];
      else if (f.thunkTarget)
        if (int k = P.functionIndex(f.thunkTarget); k >= 0) cur[i] = cur[(size_t)k];
    }
    S.map_.reserve(n);
    for (size_t i = 0; i < n; i++) S.map_[P.funcs[i].va] = std::move(cur[i]);
  }
};

std::unique_ptr<Signatures> Signatures::build(const Program& p, const ClassMap* c) {
  auto s = std::make_unique<Signatures>();
  s->P = &p;
  SigBuilder b(p, *s, c);
  b.run();
  return s;
}

const Signature& Signatures::of(u64 f) const {
  if (const auto* u = user_.load(std::memory_order_acquire))
    if (auto it = u->find(f); it != u->end()) return it->second;
  return inferred(f);
}
void Signatures::teach(u64 func, const Signature& g) {
  base_.try_emplace(func, map_[func]);
  map_[func] = g;
}
const Signature& Signatures::inferred(u64 f) const {
  static const Signature none;
  if (auto b = base_.find(f); b != base_.end()) return b->second;
  auto it = map_.find(f);
  return it == map_.end() ? none : it->second;
}

Signature Signatures::forApi(const ApiProto& a, bool x64) {
  Signature g;
  g.known = true;
  g.varargs = a.conv == 'v';
  g.conv = x64 ? 'x' : a.conv == 's' ? 's' : 'c';
  g.retCode = a.ret.code, g.retType = a.ret.type;
  const int rs = ApiParam::sizeOfCode(a.ret.code, x64);
  const bool wide = isVector(a.ret.code, a.ret.type);  // xmm0'da döner
  g.retFloat = wide || a.ret.code == "f4" || a.ret.code == "f8", g.inXmm = wide && !x64;
  g.retSize = (u8)(rs <= 8 || wide ? rs : x64 ? 8 : 4);
  g.noreturn = isNoReturnApi(a.name);
  int slot = 0, xmm = 0;
  i32 off = 4;
  auto add = [&](const std::string& code, const std::string& type, const std::string& name) {
    ParamInfo p;
    int sz = ApiParam::sizeOfCode(code, x64);
    p.code = code, p.type = type, p.name = name;
    p.isFloat = code == "f4" || code == "f8";
    const bool vec = isVector(code, type);
    if (code[0] == 'z' && (x64 ? sz != 1 && sz != 2 && sz != 4 && sz != 8 : vec && xmm >= 3))  // çağıran, kopyasının adresini verir
      p.code = vec ? "pz16" : "pz", p.type += "*", sz = x64 ? 8 : 4;
    if (x64) {
      p.size = (u8)(sz ? sz : 8);
      if (slot < 4) p.kind = p.isFloat ? ParamInfo::Xmm : ParamInfo::Gpr, p.where = p.isFloat ? slot : kArgOrder[slot];
      else p.kind = ParamInfo::Stack, p.where = 0x28 + 8 * (slot - 4);
      slot++;
    } else if (vec && xmm < 3) {
      p.kind = ParamInfo::Xmm, p.where = xmm++, p.size = 16;
    } else {
      p.kind = ParamInfo::Stack;
      p.where = off;
      p.size = (u8)std::min(sz ? sz : 4, 255);
      off += std::max(4, (sz + 3) & ~3);
    }
    g.params.push_back(p);
  };
  if (rs > 8 && !wide) add("pz", a.ret.type + "*", "sonuc"), g.retCode = "pz", g.retType += "*";  // dönen de o yerin adresidir
  const int skip = (int)g.params.size();
  for (size_t i = 0; i < a.params.size(); i++) {
    const ApiParam& p = a.params[i];
    add(p.code.empty() ? "in" : p.code, p.type, p.name);
    ParamInfo& q = g.params.back();
    q.keeps = apiKeeps(a.name, (int)i);
    q.dir = p.dir, q.lenMul = p.lenMul, q.lenPtr = p.lenPtr, q.lenArg = p.lenArg < 0 ? p.lenArg : (i8)(p.lenArg + skip);
  }
  g.pops = !x64 && a.conv == 's' ? (u32)(off - 4) : 0;
  return g;
}

Signature Signatures::forImport(u32 k) const {
  const Import& im = P->img->imports[k];
  if (const ApiProto* a = findApi(im.name)) {
    Signature g = forApi(*a, P->img->x64);
    g.noreturn = P->importStops((int)k);
    return g;
  }
  if (const ApiProto* a = protoOfName(im.name, P->img->x64)) {
    Signature g = fromProto(*a, P->img->x64, {});
    g.user = false, g.exact = true, g.noreturn = P->importStops((int)k);
    return g;
  }
  Signature g;
  if (const i32 bytes = P->img->x64 ? -1 : stackBytes(im); bytes >= 0) {  // "_ad@12": kaç parametresi olduğu kesin
    g.conv = 's', g.pops = (u32)bytes, g.retSize = 4, g.noreturn = P->importStops((int)k);
    for (i32 o = 0; o < bytes; o += 4) {
      ParamInfo p;
      p.kind = ParamInfo::Stack, p.where = 4 + o, p.size = 4;
      g.params.push_back(std::move(p));
    }
    return g;
  }
  g.guessed = true;
  g.conv = P->img->x64 ? 'x' : 'c';
  g.retSize = (u8)P->img->ptrSize();
  g.noreturn = P->importStops((int)k);
  return g;
}

}  // namespace nester
