// Neşter - x86 / x64 komut çözücü (disassembler)
#pragma once
#include "nester/common.h"

namespace nester::x86 {

// Analiz ve decompiler'ın anlamını bildiği komutlar. Listede olmayanlar da çözülür;
// onlara çalışma anında I_KnownCount'tan sonra bir numara verilir.
#define NESTER_MNEMONICS(X)                                                                                         \
  X(aaa) X(aad) X(aam) X(aas) X(adc) X(adcx) X(add) X(addpd) X(addps) X(addsd) X(addss) X(adox) X(aesdec)           \
  X(aesdeclast) X(aesenc) X(aesenclast) X(aesimc) X(aeskeygenassist) X(and) X(andn) X(andnpd) X(andnps) X(andpd)    \
  X(andps) X(bextr) X(blsi) X(blsmsk) X(blsr) X(bsf) X(bsr) X(bswap) X(bt) X(btc) X(btr) X(bts) X(bzhi) X(call)     \
  X(callf) X(cbw) X(clc) X(cld) X(cli) X(cmc) X(cmovcc) X(cmp) X(cmppd) X(cmpps) X(cmps) X(cmpsd) X(cmpss)          \
  X(cmpxchg) X(cmpxchg16b) X(cmpxchg8b) X(comisd) X(comiss) X(cpuid) X(crc32) X(cvtdq2pd) X(cvtdq2ps) X(cvtpd2dq)   \
  X(cvtpd2ps) X(cvtps2dq) X(cvtps2pd) X(cvtsd2si) X(cvtsd2ss) X(cvtsi2sd) X(cvtsi2ss) X(cvtss2sd) X(cvtss2si)       \
  X(cvttpd2dq) X(cvttps2dq) X(cvttsd2si) X(cvttss2si) X(cwd) X(daa) X(das) X(dec) X(div) X(divpd) X(divps) X(divsd) \
  X(divss) X(emms) X(endbr32) X(endbr64) X(enter) X(fabs) X(fadd) X(faddp) X(fchs) X(fcmovcc) X(fcom) X(fcomi)      \
  X(fcomip) X(fcomp) X(fcompp) X(fcos) X(fdiv) X(fdivp) X(fdivr) X(fdivrp) X(ffree) X(fiadd) X(ficom) X(ficomp)     \
  X(fidiv) X(fidivr) X(fild) X(fimul) X(fist) X(fistp) X(fisttp) X(fisub) X(fisubr) X(fld) X(fld1) X(fldcw)         \
  X(fldl2e) X(fldl2t) X(fldlg2) X(fldln2) X(fldpi) X(fldz) X(fmul) X(fmulp) X(fnclex) X(fninit) X(fnop) X(fnstcw)   \
  X(fnstsw) X(fpatan) X(fprem) X(fprem1) X(fptan) X(frndint) X(fscale) X(fsin) X(fsincos) X(fsqrt) X(fst) X(fstp)   \
  X(fsub) X(fsubp) X(fsubr) X(fsubrp) X(ftst) X(fucom) X(fucomi) X(fucomip) X(fucomp) X(fucompp) X(fxam) X(fxch)    \
  X(fyl2x) X(fyl2xp1) X(f2xm1) X(haddpd) X(haddps) X(hlt) X(idiv) X(imul) X(in) X(inc) X(ins) X(int) X(int1)        \
  X(int3) X(into) X(iret) X(jcc) X(jcxz) X(jmp) X(jmpf) X(lahf) X(lddqu) X(ldmxcsr) X(lea) X(leave) X(lfence)       \
  X(lods) X(loop) X(loope) X(loopne) X(lzcnt) X(maxpd) X(maxps) X(maxsd) X(maxss) X(mfence) X(minpd) X(minps)       \
  X(minsd) X(minss) X(mov) X(movapd) X(movaps) X(movbe) X(movd) X(movddup) X(movdqa) X(movdqu) X(movhlps) X(movhpd) \
  X(movhps) X(movlhps) X(movlpd) X(movlps) X(movmskpd) X(movmskps) X(movntdq) X(movntdqa) X(movnti) X(movntpd)      \
  X(movntps) X(movntq) X(movq) X(movs) X(movsd) X(movshdup) X(movsldup) X(movss) X(movsx) X(movsxd) X(movupd)       \
  X(movups) X(movzx) X(mul) X(mulpd) X(mulps) X(mulsd) X(mulss) X(mulx) X(neg) X(nop) X(not) X(or) X(orpd) X(orps)  \
  X(out) X(outs) X(pabsb) X(pabsd) X(pabsw) X(packssdw) X(packsswb) X(packusdw) X(packuswb) X(paddb) X(paddd)       \
  X(paddq) X(paddw) X(palignr) X(pand) X(pandn) X(pause) X(pclmulqdq) X(pcmpeqb) X(pcmpeqd) X(pcmpeqq) X(pcmpeqw)   \
  X(pcmpgtb) X(pcmpgtd) X(pcmpgtq) X(pcmpgtw) X(pcmpistri) X(pdep) X(pext) X(pextrb) X(pextrd) X(pextrq) X(pextrw)  \
  X(pinsrb) X(pinsrd) X(pinsrq) X(pinsrw) X(pmaddubsw) X(pmaddwd) X(pmaxsw) X(pmaxub) X(pminsw) X(pminub)           \
  X(pmovmskb) X(pmovsxbd) X(pmovsxbw) X(pmovsxdq) X(pmovsxwd) X(pmovzxbd) X(pmovzxbw) X(pmovzxdq) X(pmovzxwd)       \
  X(pmovzxbq) X(pmovzxwq) X(pmovsxbq) X(pmovsxwq) X(pmuldq) X(pmulhuw) X(pmulhw) X(pmulld) X(pmullw) X(pmuludq)     \
  X(pop) X(popa) X(popcnt) X(popf) X(por) X(prefetch) X(prefetchnta) X(prefetcht0) X(prefetcht1) X(prefetcht2)      \
  X(prefetchw) X(psadbw) X(pshufb) X(pshufd) X(pshufhw) X(pshuflw) X(pslld) X(pslldq) X(psllq) X(psllw) X(psrad)    \
  X(psraw) X(psrld) X(psrldq) X(psrlq) X(psrlw) X(psubb) X(psubd) X(psubq) X(psubw) X(ptest) X(punpckhbw)           \
  X(punpckhdq) X(punpckhqdq) X(punpckhwd) X(punpcklbw) X(punpckldq) X(punpcklqdq) X(punpcklwd) X(push) X(pusha)     \
  X(pushf) X(pxor) X(rcl) X(rcpps) X(rcpss) X(rcr) X(rdpmc) X(rdrand) X(rdseed) X(rdtsc) X(rdtscp) X(ret) X(retf)   \
  X(rol) X(ror) X(rorx) X(roundsd) X(roundss) X(rsqrtps) X(rsqrtss) X(sahf) X(salc) X(sar) X(sarx) X(sbb) X(scas)   \
  X(setcc) X(sfence) X(sgdt) X(sha256msg1) X(sha256msg2) X(sha256rnds2) X(shl) X(shld) X(shlx) X(shr) X(shrd)       \
  X(shrx) X(shufpd) X(shufps) X(sidt) X(sldt) X(smsw) X(sqrtpd) X(sqrtps) X(sqrtsd) X(sqrtss) X(stc) X(std) X(sti)  \
  X(stmxcsr) X(stos) X(str) X(sub) X(subpd) X(subps) X(subsd) X(subss) X(swapgs) X(syscall) X(sysenter) X(test)     \
  X(tzcnt) X(ucomisd) X(ucomiss) X(ud0) X(ud1) X(ud2) X(unpckhpd) X(unpckhps) X(unpcklpd) X(unpcklps) X(vmcall)     \
  X(vmmcall) X(vpcext) X(vbroadcastf128) X(vbroadcasti128) X(vbroadcastsd) X(vbroadcastss) X(vextractf128)          \
  X(vextracti128) X(vinsertf128) X(vinserti128) X(vperm2f128) X(vperm2i128) X(vpermq) X(vpbroadcastb)               \
  X(vpbroadcastd) X(vpbroadcastq) X(vpbroadcastw) X(vpxord) X(vpxorq) X(vzeroall) X(vzeroupper) X(wait) X(xadd)     \
  X(pminsb) X(pminsd) X(pminuw) X(pminud) X(pmaxsb) X(pmaxsd) X(pmaxuw) X(pmaxud) X(paddsb) X(paddsw) X(paddusb)     \
  X(paddusw) X(psubsb) X(psubsw) X(psubusb) X(psubusw) X(pavgb) X(pavgw) X(phaddw) X(phaddd) X(phaddsw) X(phsubw)   \
  X(phsubd) X(phsubsw) X(psignb) X(psignw) X(psignd) X(pmulhrsw) X(hsubps) X(hsubpd) X(addsubps) X(addsubpd)        \
  X(blendps) X(blendpd) X(pblendw) X(blendvps) X(blendvpd) X(pblendvb) X(dpps) X(dppd) X(mpsadbw) X(insertps)       \
  X(extractps) X(roundps) X(roundpd) X(vpermilps) X(vpermilpd) X(vpermd) X(vpsllvd) X(vpsllvq) X(vpsrlvd)           \
  X(vpsrlvq) X(vpsravd) X(sha1nexte) X(sha1msg1) X(sha1msg2) X(sha1rnds4) X(vfmadd132ss) X(vfmadd213ss)             \
  X(vfmadd231ss) X(vfmadd132sd) X(vfmadd213sd) X(vfmadd231sd) X(vfmadd132ps) X(vfmadd213ps) X(vfmadd231ps)          \
  X(vfmadd132pd) X(vfmadd213pd) X(vfmadd231pd) X(vfnmadd132ss) X(vfnmadd213ss) X(vfnmadd231ss) X(vfnmadd132sd)      \
  X(vfnmadd213sd) X(vfnmadd231sd) X(vfmsub132ss) X(vfmsub213ss) X(vfmsub231ss) X(vfmsub132sd) X(vfmsub213sd)        \
  X(vfmsub231sd)                                                                                                   \
  X(xchg) X(xgetbv) X(xlat) X(xor) X(xorpd) X(xorps)

enum Mn : u16 {
  I_invalid = 0,
#define X(n) I_##n,
  NESTER_MNEMONICS(X)
#undef X
      I_KnownCount
};

enum class RC : u8 { None, Gpr, GprHi, Xmm, Ymm, Zmm, Mmx, X87, Seg, Cr, Dr, K, Rip };

struct Reg {
  RC cls = RC::None;
  u8 idx = 0;  // GprHi için 0..3 = ah,ch,dh,bh
  bool operator==(const Reg&) const = default;
  explicit operator bool() const { return cls != RC::None; }
};

enum : u8 { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };
enum : u8 { SegES, SegCS, SegSS, SegDS, SegFS, SegGS, SegNone = 0xFF };

enum class OT : u8 { None, Reg, Mem, Imm, Rel, Far };
enum : u8 { AccR = 1, AccW = 2, AccRW = 3 };

struct Operand {
  OT type = OT::None;
  u8 acc = 0;
  u16 size = 0;  // bayt
  Reg reg;       // OT::Reg
  // OT::Mem
  Reg base, index;
  u8 scale = 1;
  u8 seg = SegNone;  // yalnızca açık segment öneki varsa
  bool ripRel = false;
  i64 disp = 0;
  // OT::Imm -> değer; OT::Rel -> hedef VA; OT::Mem -> mutlak adres (ripRel ya da çıplak disp ise)
  i64 imm = 0;

  bool isReg() const { return type == OT::Reg; }
  bool isMem() const { return type == OT::Mem; }
  bool isImm() const { return type == OT::Imm; }
  bool isGpr() const { return type == OT::Reg && (reg.cls == RC::Gpr || reg.cls == RC::GprHi); }
  bool isXmm() const { return type == OT::Reg && (reg.cls == RC::Xmm || reg.cls == RC::Ymm || reg.cls == RC::Zmm); }
  // Yazmaçsız, sabit adresli bellek işleneni mi?
  bool absMem() const { return type == OT::Mem && !index && (ripRel || !base); }
};

enum class Flow : u8 { Next, Jump, CondJump, Call, Ret, Trap, Halt };

struct Insn {
  u64 va = 0;
  Mn mn = I_invalid;
  u8 len = 0;
  u8 nops = 0;
  Operand op[5];
  u8 opsz = 4;  // etkin işlenen boyutu (2/4/8)
  u8 adsz = 8;  // adres boyutu
  u8 cc = 0;    // jcc / setcc / cmovcc koşulu
  Flow flow = Flow::Next;
  bool lock = false, rep = false, repne = false;
  bool vex = false;   // adı 'v' ile yazılan VEX/EVEX biçimi
  u8 mask = 0;        // EVEX k maskesi
  bool zero = false;  // EVEX {z}
  u8 bcast = 0;       // EVEX yayın eleman sayısı
  bool sae = false;

  bool ok() const { return mn != I_invalid; }
  u64 next() const { return va + len; }
  bool is(Mn m) const { return mn == m; }
  // Doğrudan dal/çağrı hedefi, yoksa 0
  u64 target() const { return nops && op[0].type == OT::Rel ? (u64)op[0].imm : 0; }
};

NESTER_API const char* mnemonicName(Mn m);
NESTER_API const char* ccName(u8 cc);
NESTER_API std::string regName(Reg r, int size);

// p: komut baytları, n: okunabilecek bayt sayısı. Çözülemezse false döner ve len 1 olur.
NESTER_API bool decode(const u8* p, size_t n, u64 va, bool x64, Insn& out);

struct FormatOptions {
  // Adres -> isim. Boş dönerse sayı yazılır.
  std::function<std::string(u64)> symbol;
};
NESTER_API std::string format(const Insn& in, const FormatOptions& opt = {});
// "mov", "rep stosq", "jne" gibi tam komut adı
NESTER_API std::string fullMnemonic(const Insn& in);
NESTER_API std::string formatOperand(const Insn& in, const Operand& o, const FormatOptions& opt = {});

// --- Yazmaç kullanımı (canlılık analizi için) ---
// bit 0-15 GPR, 16-31 xmm0-15, 32 bayraklar
using RegSet = u64;
inline constexpr RegSet gprBit(int i) { return 1ull << i; }
inline constexpr RegSet xmmBit(int i) { return 1ull << (16 + i); }
inline constexpr RegSet kFlagsBit = 1ull << 32;
struct RegEffects {
  RegSet read = 0, write = 0;
};
NESTER_API RegEffects regEffects(const Insn& in, bool x64);

}  // namespace nester::x86
