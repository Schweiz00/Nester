// Makine komutlarını ara dile çevirir. Her bellek okuması ayrı bir geçici değişkene alınır,
// böylece okuma/yazma sırası sonraki adımlarda korunabilir.
#include "golang.h"
#include "ir.h"

namespace nester::ir {
using namespace x86;

static const Packed kPacked[] = {
    {I_addps, "_mm_add_ps", 'b', 4, Op::FAdd, 's'}, {I_addpd, "_mm_add_pd", 'b', 8, Op::FAdd, 'd'}, {I_subps, "_mm_sub_ps", 'b', 4, Op::FSub, 's'},
    {I_subpd, "_mm_sub_pd", 'b', 8, Op::FSub, 'd'}, {I_mulps, "_mm_mul_ps", 'b', 4, Op::FMul, 's'}, {I_mulpd, "_mm_mul_pd", 'b', 8, Op::FMul, 'd'},
    {I_divps, "_mm_div_ps", 'b', 4, Op::FDiv, 's'}, {I_divpd, "_mm_div_pd", 'b', 8, Op::FDiv, 'd'}, {I_minps, "_mm_min_ps", 'b', 0, Op::Undef, 's'},
    {I_maxps, "_mm_max_ps", 'b', 0, Op::Undef, 's'}, {I_minpd, "_mm_min_pd", 'b', 0, Op::Undef, 'd'}, {I_maxpd, "_mm_max_pd", 'b', 0, Op::Undef, 'd'},
    {I_paddb, "_mm_add_epi8", 'b', 1, Op::Add, 'i'}, {I_paddw, "_mm_add_epi16", 'b', 2, Op::Add, 'i'}, {I_paddd, "_mm_add_epi32", 'b', 4, Op::Add, 'i'},
    {I_paddq, "_mm_add_epi64", 'b', 8, Op::Add, 'i'}, {I_psubb, "_mm_sub_epi8", 'b', 1, Op::Sub, 'i'}, {I_psubw, "_mm_sub_epi16", 'b', 2, Op::Sub, 'i'},
    {I_psubd, "_mm_sub_epi32", 'b', 4, Op::Sub, 'i'}, {I_psubq, "_mm_sub_epi64", 'b', 8, Op::Sub, 'i'}, {I_pmullw, "_mm_mullo_epi16", 'b', 2, Op::Mul, 'i'},
    {I_pmulld, "_mm_mullo_epi32", 'b', 4, Op::Mul, 'i'}, {I_pmuludq, "_mm_mul_epu32", 'b', 0, Op::Undef, 'i'}, {I_pmuldq, "_mm_mul_epi32", 'b', 0, Op::Undef, 'i'},
    {I_pmulhw, "_mm_mulhi_epi16", 'b', 0, Op::Undef, 'i'}, {I_pmulhuw, "_mm_mulhi_epu16", 'b', 0, Op::Undef, 'i'}, {I_pmaddwd, "_mm_madd_epi16", 'b', 0, Op::Undef, 'i'},
    {I_pmaddubsw, "_mm_maddubs_epi16", 'b', 0, Op::Undef, 'i'}, {I_psadbw, "_mm_sad_epu8", 'b', 0, Op::Undef, 'i'}, {I_pcmpeqb, "_mm_cmpeq_epi8", 'b', 1, Op::Eq, 'i'},
    {I_pcmpeqw, "_mm_cmpeq_epi16", 'b', 2, Op::Eq, 'i'}, {I_pcmpeqd, "_mm_cmpeq_epi32", 'b', 4, Op::Eq, 'i'}, {I_pcmpeqq, "_mm_cmpeq_epi64", 'b', 8, Op::Eq, 'i'},
    {I_pcmpgtb, "_mm_cmpgt_epi8", 'b', 0, Op::Undef, 'i'}, {I_pcmpgtw, "_mm_cmpgt_epi16", 'b', 0, Op::Undef, 'i'}, {I_pcmpgtd, "_mm_cmpgt_epi32", 'b', 0, Op::Undef, 'i'},
    {I_pcmpgtq, "_mm_cmpgt_epi64", 'b', 0, Op::Undef, 'i'}, {I_pminub, "_mm_min_epu8", 'b', 0, Op::Undef, 'i'}, {I_pmaxub, "_mm_max_epu8", 'b', 0, Op::Undef, 'i'},
    {I_pminsw, "_mm_min_epi16", 'b', 0, Op::Undef, 'i'}, {I_pmaxsw, "_mm_max_epi16", 'b', 0, Op::Undef, 'i'}, {I_punpcklbw, "_mm_unpacklo_epi8", 'b', 0, Op::Undef, 'i'},
    {I_punpcklwd, "_mm_unpacklo_epi16", 'b', 0, Op::Undef, 'i'}, {I_punpckldq, "_mm_unpacklo_epi32", 'b', 4, Op::Undef, 'i'}, {I_punpcklqdq, "_mm_unpacklo_epi64", 'b', 8, Op::Undef, 'i'},
    {I_punpckhbw, "_mm_unpackhi_epi8", 'b', 0, Op::Undef, 'i'}, {I_punpckhwd, "_mm_unpackhi_epi16", 'b', 0, Op::Undef, 'i'}, {I_punpckhdq, "_mm_unpackhi_epi32", 'b', 4, Op::Undef, 'i'},
    {I_punpckhqdq, "_mm_unpackhi_epi64", 'b', 8, Op::Undef, 'i'}, {I_unpcklps, "_mm_unpacklo_ps", 'b', 4, Op::Undef, 's'}, {I_unpcklpd, "_mm_unpacklo_pd", 'b', 8, Op::Undef, 'd'},
    {I_unpckhps, "_mm_unpackhi_ps", 'b', 4, Op::Undef, 's'}, {I_unpckhpd, "_mm_unpackhi_pd", 'b', 8, Op::Undef, 'd'}, {I_packssdw, "_mm_packs_epi32", 'b', 0, Op::Undef, 'i'},
    {I_packsswb, "_mm_packs_epi16", 'b', 0, Op::Undef, 'i'}, {I_packuswb, "_mm_packus_epi16", 'b', 0, Op::Undef, 'i'}, {I_packusdw, "_mm_packus_epi32", 'b', 0, Op::Undef, 'i'},
    {I_pshufb, "_mm_shuffle_epi8", 'b', 0, Op::Undef, 'i'}, {I_haddps, "_mm_hadd_ps", 'b', 0, Op::Undef, 's'}, {I_haddpd, "_mm_hadd_pd", 'b', 0, Op::Undef, 'd'},
    {I_aesenc, "_mm_aesenc_si128", 'b', 0, Op::Undef, 'i'}, {I_aesenclast, "_mm_aesenclast_si128", 'b', 0, Op::Undef, 'i'}, {I_aesdec, "_mm_aesdec_si128", 'b', 0, Op::Undef, 'i'},
    {I_aesdeclast, "_mm_aesdeclast_si128", 'b', 0, Op::Undef, 'i'}, {I_shufps, "_mm_shuffle_ps", 'i', 4, Op::Undef, 's'}, {I_shufpd, "_mm_shuffle_pd", 'i', 0, Op::Undef, 'd'},
    {I_palignr, "_mm_alignr_epi8", 'i', 0, Op::Undef, 'i'}, {I_pclmulqdq, "_mm_clmulepi64_si128", 'i', 0, Op::Undef, 'i'}, {I_cmpps, "_mm_cmp_ps", 'i', 0, Op::Undef, 's'},
    {I_cmppd, "_mm_cmp_pd", 'i', 0, Op::Undef, 'd'}, {I_pshufd, "_mm_shuffle_epi32", 'v', 4, Op::Undef, 'i'}, {I_pshuflw, "_mm_shufflelo_epi16", 'v', 0, Op::Undef, 'i'},
    {I_pshufhw, "_mm_shufflehi_epi16", 'v', 0, Op::Undef, 'i'}, {I_aeskeygenassist, "_mm_aeskeygenassist_si128", 'v', 0, Op::Undef, 'i'}, {I_cvtdq2ps, "_mm_cvtepi32_ps", 'u', 4, Op::I2F, 's'},
    {I_cvtps2dq, "_mm_cvtps_epi32", 'u', 0, Op::Undef, 'i'}, {I_cvttps2dq, "_mm_cvttps_epi32", 'u', 4, Op::F2I, 'i'}, {I_cvtdq2pd, "_mm_cvtepi32_pd", 'u', 8, Op::I2F, 'd'},
    {I_cvtps2pd, "_mm_cvtps_pd", 'u', 8, Op::F2F, 'd'}, {I_cvtpd2ps, "_mm_cvtpd_ps", 'u', 4, Op::F2F, 's'}, {I_cvttpd2dq, "_mm_cvttpd_epi32", 'u', 4, Op::F2I, 'i'},
    {I_cvtpd2dq, "_mm_cvtpd_epi32", 'u', 0, Op::Undef, 'i'}, {I_sqrtps, "_mm_sqrt_ps", 'u', 4, Op::FSqrt, 's'}, {I_sqrtpd, "_mm_sqrt_pd", 'u', 8, Op::FSqrt, 'd'},
    {I_rcpps, "_mm_rcp_ps", 'u', 0, Op::Undef, 's'}, {I_rsqrtps, "_mm_rsqrt_ps", 'u', 0, Op::Undef, 's'}, {I_pabsb, "_mm_abs_epi8", 'u', 0, Op::Undef, 'i'},
    {I_pabsw, "_mm_abs_epi16", 'u', 0, Op::Undef, 'i'}, {I_pabsd, "_mm_abs_epi32", 'u', 0, Op::Undef, 'i'}, {I_pmovsxbw, "_mm_cvtepi8_epi16", 'u', 0, Op::Undef, 'i'},
    {I_pmovsxbd, "_mm_cvtepi8_epi32", 'u', 0, Op::Undef, 'i'}, {I_pmovsxbq, "_mm_cvtepi8_epi64", 'u', 0, Op::Undef, 'i'}, {I_pmovsxwd, "_mm_cvtepi16_epi32", 'u', 0, Op::Undef, 'i'},
    {I_pmovsxwq, "_mm_cvtepi16_epi64", 'u', 0, Op::Undef, 'i'}, {I_pmovsxdq, "_mm_cvtepi32_epi64", 'u', 0, Op::Undef, 'i'}, {I_pmovzxbw, "_mm_cvtepu8_epi16", 'u', 0, Op::Undef, 'i'},
    {I_pmovzxbd, "_mm_cvtepu8_epi32", 'u', 0, Op::Undef, 'i'}, {I_pmovzxbq, "_mm_cvtepu8_epi64", 'u', 0, Op::Undef, 'i'}, {I_pmovzxwd, "_mm_cvtepu16_epi32", 'u', 0, Op::Undef, 'i'},
    {I_pmovzxwq, "_mm_cvtepu16_epi64", 'u', 0, Op::Undef, 'i'}, {I_pmovzxdq, "_mm_cvtepu32_epi64", 'u', 0, Op::Undef, 'i'}, {I_movshdup, "_mm_movehdup_ps", 'u', 0, Op::Undef, 's'},
    {I_movsldup, "_mm_moveldup_ps", 'u', 0, Op::Undef, 's'}, {I_movddup, "_mm_movedup_pd", 'u', 0, Op::Undef, 'd'}, {I_aesimc, "_mm_aesimc_si128", 'u', 0, Op::Undef, 'i'},
    {I_psllw, "_mm_slli_epi16", 's', 0, Op::Undef, 'i'}, {I_pslld, "_mm_slli_epi32", 's', 4, Op::Shl, 'i'}, {I_psllq, "_mm_slli_epi64", 's', 8, Op::Shl, 'i'},
    {I_psrlw, "_mm_srli_epi16", 's', 0, Op::Undef, 'i'}, {I_psrld, "_mm_srli_epi32", 's', 4, Op::Shr, 'i'}, {I_psrlq, "_mm_srli_epi64", 's', 8, Op::Shr, 'i'},
    {I_psraw, "_mm_srai_epi16", 's', 0, Op::Undef, 'i'}, {I_psrad, "_mm_srai_epi32", 's', 4, Op::Sar, 'i'}, {I_pslldq, "_mm_slli_si128", 's', 0, Op::Undef, 'i'},
    {I_psrldq, "_mm_srli_si128", 's', 0, Op::Undef, 'i'}, {I_sha256msg1, "_mm_sha256msg1_epu32", 'b', 0, Op::Undef, 'i'}, {I_sha256msg2, "_mm_sha256msg2_epu32", 'b', 0, Op::Undef, 'i'},
    {I_pminsb, "_mm_min_epi8", 'b', 0, Op::Undef, 'i'}, {I_pminsd, "_mm_min_epi32", 'b', 0, Op::Undef, 'i'}, {I_pminuw, "_mm_min_epu16", 'b', 0, Op::Undef, 'i'},
    {I_pminud, "_mm_min_epu32", 'b', 0, Op::Undef, 'i'}, {I_pmaxsb, "_mm_max_epi8", 'b', 0, Op::Undef, 'i'}, {I_pmaxsd, "_mm_max_epi32", 'b', 0, Op::Undef, 'i'},
    {I_pmaxuw, "_mm_max_epu16", 'b', 0, Op::Undef, 'i'}, {I_pmaxud, "_mm_max_epu32", 'b', 0, Op::Undef, 'i'}, {I_paddsb, "_mm_adds_epi8", 'b', 0, Op::Undef, 'i'},
    {I_paddsw, "_mm_adds_epi16", 'b', 0, Op::Undef, 'i'}, {I_paddusb, "_mm_adds_epu8", 'b', 0, Op::Undef, 'i'}, {I_paddusw, "_mm_adds_epu16", 'b', 0, Op::Undef, 'i'},
    {I_psubsb, "_mm_subs_epi8", 'b', 0, Op::Undef, 'i'}, {I_psubsw, "_mm_subs_epi16", 'b', 0, Op::Undef, 'i'}, {I_psubusb, "_mm_subs_epu8", 'b', 0, Op::Undef, 'i'},
    {I_psubusw, "_mm_subs_epu16", 'b', 0, Op::Undef, 'i'}, {I_pavgb, "_mm_avg_epu8", 'b', 0, Op::Undef, 'i'}, {I_pavgw, "_mm_avg_epu16", 'b', 0, Op::Undef, 'i'},
    {I_phaddw, "_mm_hadd_epi16", 'b', 0, Op::Undef, 'i'}, {I_phaddd, "_mm_hadd_epi32", 'b', 0, Op::Undef, 'i'}, {I_phaddsw, "_mm_hadds_epi16", 'b', 0, Op::Undef, 'i'},
    {I_phsubw, "_mm_hsub_epi16", 'b', 0, Op::Undef, 'i'}, {I_phsubd, "_mm_hsub_epi32", 'b', 0, Op::Undef, 'i'}, {I_phsubsw, "_mm_hsubs_epi16", 'b', 0, Op::Undef, 'i'},
    {I_psignb, "_mm_sign_epi8", 'b', 0, Op::Undef, 'i'}, {I_psignw, "_mm_sign_epi16", 'b', 0, Op::Undef, 'i'}, {I_psignd, "_mm_sign_epi32", 'b', 0, Op::Undef, 'i'},
    {I_pmulhrsw, "_mm_mulhrs_epi16", 'b', 0, Op::Undef, 'i'}, {I_hsubps, "_mm_hsub_ps", 'b', 0, Op::Undef, 's'}, {I_hsubpd, "_mm_hsub_pd", 'b', 0, Op::Undef, 'd'},
    {I_addsubps, "_mm_addsub_ps", 'b', 0, Op::Undef, 's'}, {I_addsubpd, "_mm_addsub_pd", 'b', 0, Op::Undef, 'd'}, {I_blendps, "_mm_blend_ps", 'i', 0, Op::Undef, 's'},
    {I_blendpd, "_mm_blend_pd", 'i', 0, Op::Undef, 'd'}, {I_pblendw, "_mm_blend_epi16", 'i', 0, Op::Undef, 'i'}, {I_dpps, "_mm_dp_ps", 'i', 0, Op::Undef, 's'},
    {I_dppd, "_mm_dp_pd", 'i', 0, Op::Undef, 'd'}, {I_mpsadbw, "_mm_mpsadbw_epu8", 'i', 0, Op::Undef, 'i'}, {I_roundps, "_mm_round_ps", 'v', 0, Op::Undef, 's'},
    {I_roundpd, "_mm_round_pd", 'v', 0, Op::Undef, 'd'}, {I_sha1nexte, "_mm_sha1nexte_epu32", 'b', 0, Op::Undef, 'i'}, {I_sha1msg1, "_mm_sha1msg1_epu32", 'b', 0, Op::Undef, 'i'},
    {I_sha1msg2, "_mm_sha1msg2_epu32", 'b', 0, Op::Undef, 'i'}, {I_sha1rnds4, "_mm_sha1rnds4_epu32", 'i', 0, Op::Undef, 'i'}, {I_vpsllvd, "_mm_sllv_epi32", 'b', 0, Op::Undef, 'i'},
    {I_vpsllvq, "_mm_sllv_epi64", 'b', 0, Op::Undef, 'i'}, {I_vpsrlvd, "_mm_srlv_epi32", 'b', 0, Op::Undef, 'i'}, {I_vpsrlvq, "_mm_srlv_epi64", 'b', 0, Op::Undef, 'i'},
    {I_vpsravd, "_mm_srav_epi32", 'b', 0, Op::Undef, 'i'},
};

const Packed* packedOf(Mn m) {
  static const auto t = [] {
    std::array<const Packed*, I_KnownCount> a{};
    for (auto& p : kPacked) a[p.mn] = &p;
    return a;
  }();
  return m < I_KnownCount ? t[m] : nullptr;
}
const Packed* packedByName(const char* n) {
  static const auto t = [] {
    std::unordered_map<std::string_view, const Packed*> a;
    for (auto& p : kPacked) a[p.name] = &p;
    return a;
  }();
  auto it = t.find(n);
  return it == t.end() ? nullptr : it->second;
}

void initRegs(Func& f, int xs) {
  f.vars.resize(kRegs);
  for (int i = 0; i < kRegs; i++) {
    Var& v = f.vars[(size_t)i];
    v.kind = VK::Reg, v.reg = (i16)i;
    v.size = (u8)(i < 16 ? f.ps : i < 32 ? xs : i < 34 ? 1 : 8);
  }
}

struct Lifter {
  Func& f;
  const Program& P;
  const bool x64;
  const int ps;
  int xs = 16;  // xmm değişkeninin genişliği
  Block* b = nullptr;
  u64 va = 0;
  int fp = 0;  // x87 yığın derinliği
  bool dirDown = false;  // DF bayrağı (std / cld): string komutları geriye doğru ilerliyor
  RegSet entry = 0;      // x86: hâlâ fonksiyonun girişindeki değeri taşıyan yazmaçlar
  struct Enter {
    RegSet entry = 0;
    bool down = false;
  };
  std::vector<Enter> enter;  // blok girişlerinde
  // x86: yığına konup henüz atılmamış dword'ler. 1: önceki bir çağrının argümanı ya da saklanan yazmaç, 2: ayrılıp yazılmamış, 3: ayrılıp yazılmış yer.
  // Derleyici birkaç çağrının temizliğini tek "add esp"te toplayabilir; yeni çağrının argümanları bunların üstündekilerdir
  std::vector<u8> pend;
  int pushRun = 0;
  std::vector<std::optional<i64>> pushed;  // son push'lanan sabitler
  std::unordered_map<u64, Signature> taught;  // imzası sonradan öğrenilen fonksiyonlar
  struct Slot {
    Stmt* st;
    E val;
    bool read = false;
  };
  std::vector<Slot> slots;  // değeri bilinen son push'lar: "push 10h / pop ebx" doğrudan atama olur
  void touchSlots(const Insn& in) {
    if (slots.empty()) return;
    bool clear = in.flow == Flow::Call, read = false;
    if (in.mn != I_push && in.mn != I_pop) clear |= in.mn == I_lea ? in.op[1].base.cls == RC::Gpr && in.op[1].base.idx == RSP : (regEffects(in, x64).write & gprBit(RSP)) != 0;
    for (int i = 0; i < in.nops; i++) {
      const Operand& o = in.op[i];
      if (!o.isMem() || in.mn == I_lea || o.base.cls != RC::Gpr || (o.base.idx != RSP && o.base.idx != RBP)) continue;
      ((o.acc & AccW) ? clear : read) = true;
    }
    if (clear) slots.clear();
    if (read)
      for (Slot& s : slots) s.read = true;
  }
  void unstack(i64 bytes) { pend.resize(pend.size() - (size_t)std::min<i64>(std::max<i64>(bytes, 0) / 4, (i64)pend.size())); }
  void track(const Insn& in) {
    const Operand &d = in.op[0], &o = in.op[1];
    const RegSet wr = regEffects(in, false).write;
    if (in.mn == I_push) {
      const bool held = d.isGpr() && (entry >> d.reg.idx & 1);
      if (held && d.reg.idx != RAX && d.reg.idx != RCX && d.reg.idx != RDX) pushRun = 0, pushed.clear();
      pend.push_back(held);
    } else if (in.mn == I_pop) {
      unstack(4);
    } else if (wr & gprBit(RSP)) {
      if ((in.mn == I_add || in.mn == I_sub) && o.isImm() && std::abs(o.imm) < 256) {
        if ((in.mn == I_add) == (o.imm > 0)) unstack(std::abs(o.imm));
        else pend.insert(pend.end(), (size_t)std::abs(o.imm) / 4, 2);
      } else {
        pend.clear();
      }
    }
    if (in.mn == I_mov && d.isMem() && d.seg == SegFS && !d.base && !d.index && !d.disp && !d.imm)  // istisna çerçevesi kuruluyor: buraya kadar itilenler (çerez dahil) onun
      std::fill(pend.begin(), pend.end(), (u8)1), pushRun = 0, pushed.clear();
    if (d.isMem() && (d.acc & AccW) && d.base.cls == RC::Gpr && d.base.idx == RSP && !d.index && d.disp >= 0 && in.mn != I_push)  // ayrılan yere argüman yazılıyor
      for (i64 k = d.disp / 4; k <= (d.disp + std::max<int>(d.size, 1) - 1) / 4 && k < (i64)pend.size(); k++) pend[pend.size() - 1 - (size_t)k] = 3;
    entry &= ~(wr & ~gprBit(RSP));
  }
  // Adresteki printf biçimi ("%i" gibi metin listesine girmeyecek kadar kısa olanlar dahil)
  bool formatAt(u64 a, std::vector<const char*>& kinds) const {
    if (const StringItem* str = P.stringAt(a)) return formatArgs(str->text, str->wide, kinds);
    if (!f.I.contains(a) || f.P.isCode(a)) return false;
    const std::string t = f.I.readCString(a, 64);
    return !t.empty() && std::all_of(t.begin(), t.end(), [](char c) { return (u8)c >= 9 && (u8)c < 127; }) && formatArgs(t, false, kinds);
  }
  // Çağrının ardından yığında duran değerleri sonraki bir çağrı mı atıyor? Öyleyse onun argümanlarıdır: a->f(b->g(), x)
  bool leftForNext(const Insn& call) {
    i64 depth = 0;
    std::vector<std::optional<i64>> imm;
    auto wants = [&](const Signature& g) {  // yığından okuduğu bayt; biçim metni alanlarda metinden sayılır
      i64 n = g.pops;
      for (auto& p : g.params)
        if (p.kind == ParamInfo::Stack) n = std::max<i64>(n, p.where - 4 + std::max<i32>(4, (p.size + 3) & ~3));
      if (!g.varargs || g.params.empty() || g.params.back().kind != ParamInfo::Stack) return n;
      const size_t k = (size_t)(g.params.back().where / 4);
      std::vector<const char*> kinds;
      if (k && k <= imm.size() && imm[imm.size() - k] && formatAt((u32)*imm[imm.size() - k], kinds))
        for (const char* c : kinds) n += ApiParam::sizeOfCode(c, false) > 4 ? 8 : 4;
      return n;
    };
    Insn q;
    for (u64 a = call.next(); a < blockEnd && P.decode(a, q); a = q.next()) {
      if (q.mn == I_push) {
        depth += 4, imm.push_back(q.op[0].isImm() ? std::optional<i64>(q.op[0].imm) : std::nullopt);
      } else if (q.mn == I_pop) {
        if (!depth) return false;
        depth -= 4;
      } else if (q.flow == Flow::Call) {
        i64 k = -1, need = -1;
        const Target t = resolve(q);
        if (classifyHelper(P, t.func, t.import, q) != Helper::None) return false;
        if (t.import >= 0) {
          const Signature g = f.S.forImport((u32)t.import);
          k = g.known ? (i64)g.pops : -1, need = wants(g);
        } else if (t.func) {
          if (P.functionIndex(t.func) >= 0) k = (i64)f.S.of(t.func).pops, need = wants(f.S.of(t.func));
        } else if (const Signature* v = f.S.virtualAt(q.va)) {
          k = (i64)v->pops, need = wants(*v);
        } else {
          k = f.S.popsAt(q.va);
        }
        if (std::max(k, need) > depth) return true;
        depth -= std::max<i64>(k, 0), imm.clear();
      } else if (q.flow != Flow::Next) {
        return false;
      } else if (regEffects(q, false).write & gprBit(RSP)) {
        if (q.mn != I_add || !q.op[1].isImm() || q.op[1].imm > depth) return false;
        depth -= q.op[1].imm, imm.clear();
      }
    }
    return false;
  }
  // Blok girişlerinde yön bayrağı ve el değmemiş yazmaçlar
  void entries() {
    const auto& bl = f.F.blocks;
    enter.clear();
    if (x64) {
      bool any = false;
      for (auto& q : bl)
        if (const u8* p = f.I.at(q.start, q.end - q.start)) any |= std::memchr(p, 0xFD, (size_t)(q.end - q.start)) != nullptr;
      if (!any) return;
    }
    std::vector<RegSet> kill(bl.size(), 0);
    std::vector<i8> dir(bl.size(), -1);
    Insn in;
    for (size_t i = 0; i < bl.size(); i++)
      for (u64 a = bl[i].start; a < bl[i].end && P.decode(a, in); a = in.next()) {
        kill[i] |= in.flow == Flow::Call ? gprBit(RAX) | gprBit(RCX) | gprBit(RDX) : regEffects(in, x64).write;
        if (in.mn == I_std) dir[i] = 1;
        else if (in.mn == I_cld || in.flow == Flow::Call) dir[i] = 0;
      }
    RegSet all = x64 ? 0 : 0xFF & ~gprBit(RSP);
    for (auto& p : f.sig.params)
      if (p.kind == ParamInfo::Gpr) all &= ~gprBit(p.where);
    enter.resize(bl.size());
    std::vector<u8> seen(bl.size(), 0);
    std::vector<u32> work{0};
    enter[0].entry = all, seen[0] = 1;
    while (!work.empty()) {
      const u32 i = work.back();
      work.pop_back();
      Enter o = enter[i];
      o.entry &= ~kill[i];
      if (dir[i] >= 0) o.down = dir[i] != 0;
      for (u32 s : bl[i].succ) {
        Enter& t = enter[s];
        if (!seen[s]) seen[s] = 1, t = o, work.push_back(s);
        else if ((t.entry & ~o.entry) || (t.down && !o.down)) t.entry &= o.entry, t.down &= o.down, work.push_back(s);
      }
    }
  }
  std::string* err;
  bool dead = false;  // dönmeyen çağrıdan sonrası işlenmez
  std::unordered_map<u64, i32> viaReg;  // yazmaç üzerinden çağrılan içe aktarmalar

  explicit Lifter(Func& fn, std::string& e) : f(fn), P(fn.P), x64(fn.x64), ps(fn.ps), err(&e) {}

  E V(int r) { return f.v(r); }
  Stmt* add(Stmt::K k) {
    Stmt* s = new (f.alloc(sizeof(Stmt))) Stmt();
    s->k = k, s->va = va;
    b->st.push_back(s);
    return s;
  }
  void set(int dst, E e) {
    Stmt* s = add(Stmt::Set);
    s->dst = dst, s->e = e;
  }
  E tmp(E e) {
    int t = f.newVar(VK::Temp, e->size);
    set(t, e);
    return f.v(t);
  }
  E load(E addr, int size) { return tmp(f.un(Op::Load, size, addr)); }
  void store(E addr, E val) {
    Stmt* s = add(Stmt::Store);
    s->addr = addr, s->e = val;
  }
  void eval(E e) { add(Stmt::Eval)->e = e; }

  // ---- işlenenler ----
  static int xid(const Reg& r) { return 16 + r.idx; }
  E gpr(int r, int size, int off = 0) { return f.ext(V(r), off, size); }
  void setGpr(int r, E e, int off = 0) {
    if (e->size == ps && off == 0) set(r, e);
    else if (x64 && e->size == 4 && off == 0) set(r, f.un(Op::ZExt, 8, e));
    else set(r, f.ins(V(r), e, off));
  }
  E addrOf(const Operand& o) {
    if (o.absMem()) return f.c((u64)o.imm, ps);
    E a = nullptr;
    if (o.base) a = o.base.cls == RC::Gpr ? V(o.base.idx) : f.c(0, ps);
    if (o.index && o.index.cls == RC::Gpr) {
      E x = V(o.index.idx);
      if (o.scale > 1) x = f.bin(Op::Mul, ps, x, f.c(o.scale, ps));
      a = a ? f.bin(Op::Add, ps, a, x) : x;
    }
    E d = f.c((u64)o.disp, ps);
    if (!a) return d;
    return o.disp ? f.bin(Op::Add, ps, a, d) : a;
  }
  E rd(const Operand& o, int size = 0) {
    if (!size) size = o.size;
    switch (o.type) {
      case OT::Imm: case OT::Rel: return f.c((u64)o.imm, size);
      case OT::Reg:
        switch (o.reg.cls) {
          case RC::Gpr: return o.reg.idx < 16 ? gpr(o.reg.idx, std::min(size, ps)) : f.undef(size);
          case RC::GprHi: return gpr(o.reg.idx, 1, 1);
          case RC::Xmm: case RC::Ymm: case RC::Zmm: return o.reg.idx < 16 ? f.ext(V(xid(o.reg)), 0, std::min(size, xs)) : f.undef(size);
          case RC::X87: return V(st(o.reg.idx));
          case RC::Seg: return f.intrin("__readsegment", size, {f.c(o.reg.idx, 4)});
          default: return f.undef(size);
        }
      case OT::Mem: {
        if (o.seg == SegFS || o.seg == SegGS) {
          static const char* const fs[] = {"__readfsbyte", "__readfsword", "__readfsdword", "__readfsqword"};
          static const char* const gs[] = {"__readgsbyte", "__readgsword", "__readgsdword", "__readgsqword"};
          int k = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;
          return tmp(f.intrin(o.seg == SegFS ? fs[k] : gs[k], size, {f.zx(addrOf(o), 4)}));
        }
        return load(addrOf(o), size);
      }
      default: return f.undef(size);
    }
  }
  void wr(const Operand& o, E e) {
    if (o.isReg()) {
      switch (o.reg.cls) {
        case RC::Gpr:
          if (o.reg.idx < 16) setGpr(o.reg.idx, e);
          return;
        case RC::GprHi: setGpr(o.reg.idx, e, 1); return;
        case RC::Xmm: case RC::Ymm: case RC::Zmm:
          if (o.reg.idx < 16) set(xid(o.reg), f.zx(e, xs));
          return;
        case RC::X87: set(st(o.reg.idx), e); return;
        default: eval(f.intrin("__writesegment", 0, {f.c(o.reg.idx, 4), e})); return;
      }
    }
    if (o.isMem()) {
      if (o.seg == SegFS || o.seg == SegGS) {
        static const char* const fs[] = {"__writefsbyte", "__writefsword", "__writefsdword", "__writefsqword"};
        static const char* const gs[] = {"__writegsbyte", "__writegsword", "__writegsdword", "__writegsqword"};
        int k = e->size == 1 ? 0 : e->size == 2 ? 1 : e->size == 4 ? 2 : 3;
        eval(f.intrin(o.seg == SegFS ? fs[k] : gs[k], 0, {f.zx(addrOf(o), 4), e}));
        return;
      }
      store(addrOf(o), e);
    }
  }
  // xmm'in yalnız alt parçasını değiştirir
  void wrLow(const Insn& in, E e) {
    const Operand& d = in.op[0];
    if (!d.isReg() || d.reg.idx > 15) return;
    int r = xid(d.reg);
    E base = in.vex && in.nops >= 3 && in.op[1].isXmm() ? f.zx(rd(in.op[1], 16), xs) : V(r);
    set(r, f.ins(base, e, 0));
  }
  void flags(Fl k, std::initializer_list<E> a) {
    E e = f.raw(Op::Flags, 1, (u32)a.size());
    e->aux = (u16)k;
    u32 i = 0;
    for (E x : a) e->k[i++] = f.clone(x);
    set(kFlagsReg, e);
  }
  E cond(u8 cc) {
    E e = f.un(Op::Cond, 1, V(kFlagsReg));
    e->aux = cc;
    return e;
  }

  // ---- x87 ----
  bool called = false;  // bu noktaya bir çağrıdan geçilerek gelindi
  RegSet late = 0;      // bu blokta, son çağrıdan beri yazılıp okunmamış yazmaçlar
  int st(int i) {
    if (i >= fp && i - fp < 8 && !called) f.stIn |= (u8)(1 << (i - fp));  // yığında bizim değerimiz yok: çağıranın bıraktığı
    return kX87 + ((fp - 1 - i) & 7);
  }
  void fpush(E e) {
    fp++;
    set(st(0), e);
  }
  void fpop() { fp--; }
  E f8(E e) { return e->size == 8 ? e : e->size == 4 ? f.un(Op::F2F, 8, e) : f.ext(e, 0, 8); }
  bool x87(const Insn& in) {
    const Operand &a = in.op[0], &o = in.op[1];
    auto memF = [&](const Operand& m) -> E {
      if (m.size == 10) return tmp(f.intrin("__load80", 8, {addrOf(m)}));
      return f8(rd(m));
    };
    auto memI = [&](const Operand& m) -> E { return f.un(Op::I2F, 8, m.size == 2 ? f.sx(rd(m), 4) : rd(m)); };
    auto arith = [&](Op op, bool rev, bool isInt, bool pop) {
      E x, y;
      int d;
      if (a.isMem()) d = st(0), x = V(d), y = isInt ? memI(a) : memF(a);
      else d = st(a.reg.idx), x = V(d), y = V(st(o.reg.idx));
      set(d, rev ? f.bin(op, 8, y, x) : f.bin(op, 8, x, y));
      if (pop) fpop();
      return true;
    };
    auto cmp = [&](E y, int pops, bool toFlags) {
      E e = f.bin(Op::Flags, 1, V(st(0)), y);
      e->aux = (u16)(toFlags ? Fl::Fcmp : Fl::Fsw);
      set(toFlags ? kFlagsReg : kFswReg, e);
      for (int i = 0; i < pops; i++) fpop();
      return true;
    };
    auto dbl = [&](double v) {
      u64 u;
      memcpy(&u, &v, 8);
      fpush(f.c(u, 8));
      return true;
    };
    auto fn1 = [&](const char* n) { set(st(0), f.intrin(n, 8, {V(st(0))})); return true; };
    switch (in.mn) {
      case I_fld: fpush(a.isMem() ? memF(a) : V(st(a.reg.idx))); return true;
      case I_fild: fpush(memI(a)); return true;
      case I_fld1: return dbl(1.0);
      case I_fldz: return dbl(0.0);
      case I_fldpi: return dbl(3.14159265358979323846);
      case I_fldl2e: return dbl(1.44269504088896340736);
      case I_fldl2t: return dbl(3.32192809488736234787);
      case I_fldlg2: return dbl(0.30102999566398119521);
      case I_fldln2: return dbl(0.69314718055994530942);
      case I_fst: case I_fstp:
        if (a.isMem()) {
          if (a.size == 10) eval(f.intrin("__store80", 0, {addrOf(a), V(st(0))}));
          else wr(a, a.size == 4 ? f.un(Op::F2F, 4, V(st(0))) : V(st(0)));
        } else if (a.reg.idx) {
          set(st(a.reg.idx), V(st(0)));
        }
        if (in.mn == I_fstp) fpop();
        return true;
      case I_fist: case I_fistp:
        wr(a, f.ext(f.intrin("llrint", 8, {V(st(0))}), 0, a.size));
        if (in.mn == I_fistp) fpop();
        return true;
      case I_fisttp: wr(a, a.size == 2 ? f.ext(f.un(Op::F2I, 4, V(st(0))), 0, 2) : f.un(Op::F2I, a.size, V(st(0)))); fpop(); return true;
      case I_fadd: return arith(Op::FAdd, false, false, false);
      case I_faddp: return arith(Op::FAdd, false, false, true);
      case I_fiadd: return arith(Op::FAdd, false, true, false);
      case I_fsub: return arith(Op::FSub, false, false, false);
      case I_fsubp: return arith(Op::FSub, false, false, true);
      case I_fisub: return arith(Op::FSub, false, true, false);
      case I_fsubr: return arith(Op::FSub, true, false, false);
      case I_fsubrp: return arith(Op::FSub, true, false, true);
      case I_fisubr: return arith(Op::FSub, true, true, false);
      case I_fmul: return arith(Op::FMul, false, false, false);
      case I_fmulp: return arith(Op::FMul, false, false, true);
      case I_fimul: return arith(Op::FMul, false, true, false);
      case I_fdiv: return arith(Op::FDiv, false, false, false);
      case I_fdivp: return arith(Op::FDiv, false, false, true);
      case I_fidiv: return arith(Op::FDiv, false, true, false);
      case I_fdivr: return arith(Op::FDiv, true, false, false);
      case I_fdivrp: return arith(Op::FDiv, true, false, true);
      case I_fidivr: return arith(Op::FDiv, true, true, false);
      case I_fchs: set(st(0), f.un(Op::FNeg, 8, V(st(0)))); return true;
      case I_fabs: set(st(0), f.un(Op::FAbs, 8, V(st(0)))); return true;
      case I_fsqrt: set(st(0), f.un(Op::FSqrt, 8, V(st(0)))); return true;
      case I_fsin: return fn1("sin");
      case I_fcos: return fn1("cos");
      case I_frndint: return fn1("rint");
      case I_f2xm1: return fn1("__f2xm1");
      case I_fptan: fn1("tan"); return dbl(1.0);
      case I_fsincos: {
        E x = tmp(V(st(0)));
        set(st(0), f.intrin("sin", 8, {x}));
        fpush(f.intrin("cos", 8, {f.clone(x)}));
        return true;
      }
      case I_fpatan: set(st(1), f.intrin("atan2", 8, {V(st(1)), V(st(0))})); fpop(); return true;
      case I_fyl2x: set(st(1), f.bin(Op::FMul, 8, V(st(1)), f.intrin("log2", 8, {V(st(0))}))); fpop(); return true;
      case I_fyl2xp1: set(st(1), f.bin(Op::FMul, 8, V(st(1)), f.intrin("log2", 8, {f.bin(Op::FAdd, 8, V(st(0)), f.c(0x3FF0000000000000ull, 8))}))); fpop(); return true;
      case I_fscale: set(st(0), f.intrin("ldexp", 8, {V(st(0)), f.un(Op::F2I, 4, V(st(1)))})); return true;
      case I_fprem: case I_fprem1: set(st(0), f.intrin(in.mn == I_fprem ? "fmod" : "remainder", 8, {V(st(0)), V(st(1))})); return true;
      case I_fxch: {
        int i = a.isReg() ? a.reg.idx : 1;
        E x = tmp(V(st(0)));
        set(st(0), V(st(i)));
        set(st(i), x);
        return true;
      }
      case I_fcom: case I_fucom: case I_fcomp: case I_fucomp:
        return cmp(a.isMem() ? memF(a) : V(st(in.nops ? a.reg.idx : 1)), in.mn == I_fcomp || in.mn == I_fucomp, false);
      case I_ficom: case I_ficomp: return cmp(memI(a), in.mn == I_ficomp, false);
      case I_fcompp: case I_fucompp: return cmp(V(st(1)), 2, false);
      case I_ftst: return cmp(f.c(0, 8), 0, false);
      case I_fcomi: case I_fucomi: return cmp(V(st(o.reg.idx)), 0, true);
      case I_fcomip: case I_fucomip: return cmp(V(st(o.reg.idx)), 1, true);
      case I_fnstsw: {
        E w = f.intrin("__fsw", 2, {V(kFswReg)});
        wr(a, w);
        return true;
      }
      case I_fnstcw: wr(a, tmp(f.intrin("__fnstcw", 2, {}))); return true;
      case I_fldcw: eval(f.intrin("__fldcw", 0, {rd(a)})); return true;
      case I_ffree: case I_fninit: case I_fnclex: case I_fnop: case I_wait: case I_emms:
        if (in.mn == I_fninit) fp = 0;
        return true;
      default: return false;
    }
  }

  // ---- string komutları ----
  void stringOp(const Insn& in) {
    const int size = in.op[0].isMem() ? in.op[0].size : in.op[1].size;
    const bool rep = in.rep || in.repne;
    auto adv = [&](int r, E bytes) { set(r, f.bin(dirDown ? Op::Sub : Op::Add, ps, V(r), bytes)); };
    E cnt = rep ? tmp(V(RCX)) : nullptr;
    auto bytes = [&]() -> E { return rep ? (size == 1 ? f.clone(cnt) : f.bin(Op::Mul, ps, f.clone(cnt), f.c((u64)size, ps))) : f.c((u64)size, ps); };
    // DF=1 iken yazmaç son elemanı gösterir; bölgenin başı "yazmaç - (bayt - eleman)"dır
    auto start = [&](int r) -> E { return dirDown && rep ? f.bin(Op::Add, ps, f.bin(Op::Sub, ps, V(r), bytes()), f.c((u64)size, ps)) : V(r); };
    switch (in.mn) {
      case I_movs:
        if (rep) {
          eval(f.intrin(dirDown ? "memmove" : "memcpy", 0, {start(RDI), start(RSI), bytes()}));
        } else {
          store(V(RDI), load(V(RSI), size));
        }
        adv(RSI, bytes()), adv(RDI, bytes());
        break;
      case I_stos:
        if (rep) {
          static const char* const n[] = {"__stosb", "__stosw", "__stosd", "__stosq"};
          int k = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;
          eval(f.intrin(n[k], 0, {start(RDI), gpr(RAX, size), f.clone(cnt)}));
        } else {
          store(V(RDI), gpr(RAX, size));
        }
        adv(RDI, bytes());
        break;
      case I_lods: setGpr(RAX, load(rep ? f.bin(dirDown ? Op::Add : Op::Sub, ps, f.bin(dirDown ? Op::Sub : Op::Add, ps, V(RSI), bytes()), f.c((u64)size, ps)) : V(RSI), size)); adv(RSI, bytes()); break;
      case I_scas: {
        if (rep && in.repne && size == 1) {
          // repne scasb: al'i arar; rcx kalan, rdi bulunan yerin bir sonrası
          E n = tmp(f.intrin(dirDown ? "__scan_byte_back" : "__scan_byte", ps, {V(RDI), gpr(RAX, 1), f.clone(cnt)}));  // taranan bayt sayısı (bulunan dahil)
          set(RCX, f.bin(Op::Sub, ps, f.clone(cnt), n));
          E last = load(f.bin(dirDown ? Op::Sub : Op::Add, ps, V(RDI), f.bin(Op::Sub, ps, f.clone(n), f.c(1, ps))), 1);
          flags(Fl::Sub, {gpr(RAX, 1), last});
          adv(RDI, f.clone(n));
          return;
        }
        E m = load(V(RDI), size);
        flags(Fl::Sub, {gpr(RAX, size), m});
        adv(RDI, f.c((u64)size, ps));
        if (rep) warn(in);
        break;
      }
      case I_cmps: {
        if (rep) {
          if (dirDown) warn(in);  // eşitlik doğru çıkar, hangisinin büyük olduğu ilk değil son farka göredir
          E r = tmp(f.intrin("memcmp", 4, {start(RSI), start(RDI), bytes()}));
          // memcmp sonucu işaretsiz karşılaştırmayla aynı işareti taşır
          E z = f.c(0, 4);
          E fl = f.bin(Op::Flags, 1, r, z);
          fl->aux = (u16)Fl::Unknown;
          fl->val = 1;  // memcmp bayrakları
          set(kFlagsReg, fl);
          adv(RSI, f.undef(ps)), adv(RDI, f.undef(ps));
          break;
        }
        E x = load(V(RSI), size), y = load(V(RDI), size);
        flags(Fl::Sub, {x, y});
        adv(RSI, f.c((u64)size, ps)), adv(RDI, f.c((u64)size, ps));
        break;
      }
      default: break;
    }
    if (rep) set(RCX, f.c(0, ps));
  }

  void warn(const Insn& in) {
    f.asmCount++;
    if (f.warnings.size() < 20) f.warnings.push_back(std::format("{:X}: '{}' tam çevrilemedi", in.va, format(in)));
  }
  // Anlamını bilmediğimiz komut: metni yazılır, yazdığı yazmaçlar bilinmeyen değer olur.
  void opaque(const Insn& in) {
    warn(in);
    RegEffects e = regEffects(in, x64);
    std::vector<E> a;
    for (int i = 0; i < in.nops; i++)
      if ((in.op[i].acc & AccR) && (in.op[i].isGpr() || in.op[i].isXmm())) a.push_back(rd(in.op[i]));
    E x = f.raw(Op::Intrin, 0, (u32)a.size());
    x->name = f.str("__asm:" + format(in));
    for (u32 i = 0; i < x->n; i++) x->k[i] = a[i];
    eval(x);
    for (int i = 0; i < 33; i++)
      if ((e.write >> i & 1) && i != RSP) {
        E o = f.intrin("__asm_out", i < 16 ? ps : i < 32 ? xs : 1, {});
        if (i == 32) o = f.raw(Op::Flags, 1, 0), o->aux = (u16)Fl::Unknown;
        set(i, o);
      }
  }

  // ---- çağrılar ----
  struct Target {
    u64 func = 0;
    i32 import = -1;
  };
  Target resolve(const Insn& in) const {
    Target t;
    u64 a = in.target();
    if (!a && in.nops && in.op[0].absMem()) t.import = P.importIndex((u64)in.op[0].imm);
    if (auto it = viaReg.find(in.va); it != viaReg.end() && !a) t.import = it->second;
    if (a) {
      const Function* g = P.functionAt(a);
      for (int i = 0; g && g->thunk && i < 6; i++) {
        if (g->thunkImport >= 0) {
          t.import = g->thunkImport;
          return t;
        }
        a = g->thunkTarget;
        g = P.functionAt(a);
      }
      t.func = a;
    }
    return t;
  }
  void addSp(i64 n) {
    if (n) set(RSP, f.bin(Op::Add, ps, V(RSP), f.c((u64)n, ps)));
  }

  // x86: çağrıdan önce ecx'e konan değer "this" olabilir mi? Arada (sanal tablo okuması dışında) okunduysa olamaz
  bool thisLike(const Insn& call) const {
    Insn in;
    bool def = false, used = false, push = false;
    const bool fixed = call.nops && call.op[0].absMem();  // "call [g_f]": sabit yerdeki gösterici; ecx bu çağrı için kurulmuş olmalı
    for (u64 a = b->va; a < call.va && P.decode(a, in); a = in.next()) {
      const RegEffects fx = regEffects(in, false);
      if (def && (fx.read & gprBit(RCX))) {
        const bool table = in.mn == I_mov && in.op[0].isGpr() && in.op[1].isMem() && in.op[1].base.cls == RC::Gpr && in.op[1].base.idx == RCX && !in.op[1].index && !in.op[1].disp;
        used |= !table;
      }
      if (fx.write & gprBit(RCX)) def = true, used = in.mn == I_pop && !push;  // "pop ecx": önceki çağrının argümanı atılıyor
      push = in.mn == I_push;
      if (in.flow == Flow::Call) def = true, used = true;  // çağrı ecx'i bozar
    }
    return !used && (def || !fixed);
  }

  // Sonuç: çağrı yapıldıysa true (yardımcılar için false)
  bool call(const Insn& in, bool tail) {
    Target t = resolve(in);
    Helper h = classifyHelper(P, t.func, t.import, in);
    const int spAdj = tail ? ps : 0;  // kuyruk atlamasında dönüş adresi hâlâ yığında
    switch (h) {
      case Helper::Nop: pushRun = 0; return false;
      case Helper::Chkstk:
        if (!x64) set(RSP, f.bin(Op::Sub, ps, V(RSP), V(RAX)));
        return false;
      case Helper::SehProlog: {
        // __SEH_prolog4(boyut, tablo) ya da _EH_prolog3(boyut)
        const Function* g = P.functionAt(t.func);
        Insn first;
        bool eh3 = g && P.decode(g->va, first) && first.op[0].isGpr() && first.op[0].reg.idx == RAX;
        i64 size = 0;
        size_t need = eh3 ? 1 : 2;
        if (pushed.size() >= need && pushed[pushed.size() - need]) size = *pushed[pushed.size() - need];
        set(RBP, f.bin(Op::Add, ps, V(RSP), f.c(eh3 ? 0 : 4, ps)));
        set(RSP, f.bin(Op::Add, ps, V(RBP), f.c((u64)(-(eh3 ? 0x1C : 0x20) - size), ps)));
        pushRun = 0, pend.clear();
        return false;
      }
      case Helper::EhProlog:
        set(RBP, f.bin(Op::Sub, ps, V(RSP), f.c(4, ps)));
        set(RSP, f.bin(Op::Sub, ps, V(RSP), f.c(16, ps)));
        pushRun = 0, pend.clear();
        return false;
      case Helper::SehEpilog:
        set(RSP, f.bin(Op::Add, ps, V(RBP), f.c(4, ps)));
        for (int r : {RBP, RBX, RSI, RDI, RCX}) set(r, f.undef(ps));
        return false;
      case Helper::Ftol: {
        E r = tmp(f.un(Op::F2I, 8, V(st(0))));
        fpop();
        set(RAX, f.ext(r, 0, 4)), set(RDX, f.ext(f.clone(r), 4, 4));
        return false;
      }
      case Helper::LDiv: case Helper::LRem: case Helper::LMul: case Helper::ULDiv: case Helper::ULRem: {
        auto at = [&](int o) { return o + spAdj ? f.bin(Op::Add, ps, V(RSP), f.c((u64)(o + spAdj), ps)) : V(RSP); };
        E a = load(at(0), 8), c = load(at(8), 8);
        Op op = h == Helper::LDiv ? Op::SDiv : h == Helper::LRem ? Op::SMod : h == Helper::LMul ? Op::Mul : h == Helper::ULDiv ? Op::UDiv : Op::UMod;
        E r = tmp(f.bin(op, 8, a, c));
        set(RAX, f.ext(r, 0, 4)), set(RDX, f.ext(f.clone(r), 4, 4));
        addSp(16), unstack(16);
        pushRun = 0;
        return false;
      }
      case Helper::LShl: case Helper::LShr: case Helper::ULShr: {
        E a = f.bin(Op::Concat, 8, V(RDX), V(RAX));
        E r = tmp(f.bin(h == Helper::LShl ? Op::Shl : h == Helper::LShr ? Op::Sar : Op::Shr, 8, a, gpr(RCX, 1)));
        set(RAX, f.ext(r, 0, 4)), set(RDX, f.ext(f.clone(r), 4, 4));
        return false;
      }
      case Helper::LDivRem: case Helper::ULDivRem: {
        const bool sg = h == Helper::LDivRem;
        E a = load(V(RSP), 8), c = load(f.bin(Op::Add, ps, V(RSP), f.c(8, ps)), 8);
        a = tmp(a), c = tmp(c);
        E q = tmp(f.bin(sg ? Op::SDiv : Op::UDiv, 8, a, c)), m = tmp(f.bin(sg ? Op::SMod : Op::UMod, 8, f.clone(a), f.clone(c)));
        set(RAX, f.ext(q, 0, 4)), set(RDX, f.ext(f.clone(q), 4, 4)), set(RCX, f.ext(m, 0, 4)), set(RBX, f.ext(f.clone(m), 4, 4));
        addSp(16), unstack(16);
        pushRun = 0;
        return false;
      }
      case Helper::LToD: case Helper::ULToD: {
        const Function* g = P.functionAt(t.func);
        const int z = g && g->helperArg == 4 ? 4 : 8;
        E r = tmp(f.un(h == Helper::LToD ? Op::I2F : Op::U2F, z, f.bin(Op::Concat, 8, V(RDX), V(RCX))));
        set(16, f.zx(r, xs));
        return false;
      }
      case Helper::DToL: case Helper::DToUL: case Helper::DToUI: {
        const Function* g = P.functionAt(t.func);
        const int z = g && g->helperArg == 4 ? 4 : 8;
        E v = f.ext(V(16), 0, z);
        E r = tmp(h == Helper::DToUL ? f.intrin("__dtoul", 8, {v}) : f.un(Op::F2I, 8, v));
        set(RAX, f.ext(r, 0, 4));
        if (h != Helper::DToUI) set(RDX, f.ext(f.clone(r), 4, 4));
        return false;
      }
      case Helper::Math: {
        const char* n = mathName(P, t.func);
        E a = f.ext(V(16), 0, 8);
        E r = !strcmp(n, "sqrt") ? f.un(Op::FSqrt, 8, a) : mathTwoArgs(n) ? f.intrin(n, 8, {a, f.ext(V(17), 0, 8)}) : f.intrin(n, 8, {a});
        set(16, f.zx(tmp(r), xs));
        return false;
      }
      case Helper::MathSt: {
        const char* n = mathName(P, t.func, t.import);
        E r;
        if (mathTwoArgs(n)) {
          r = tmp(f.intrin(n, 8, {V(st(1)), V(st(0))}));
          fpop();
        } else {
          r = tmp(!strcmp(n, "sqrt") ? f.un(Op::FSqrt, 8, V(st(0))) : !strcmp(n, "fabs") ? f.un(Op::FAbs, 8, V(st(0))) : f.intrin(n, 8, {V(st(0))}));
        }
        set(st(0), r);
        return false;
      }
      case Helper::GoStack: return false;
      case Helper::GoBarrier:  // r11: yazılacak adreslerin kuyruğu
        if (P.symbol(t.func).find("gcWriteBarrier") == std::string::npos) break;
        set(11, tmp(f.intrin("__readbarrier", ps, {})));
        return false;
      case Helper::GoZero:
        eval(f.intrin("__stosb", 0, {V(RDI), f.c(0, 1), f.c(go::duffBytes(P, t.func), ps)}));
        set(RDI, f.undef(ps));
        return false;
      case Helper::GoCopy:
        eval(f.intrin("memcpy", 0, {V(RDI), V(RSI), f.c(go::duffBytes(P, t.func), ps)}));
        set(RDI, f.undef(ps)), set(RSI, f.undef(ps)), set(16, f.undef(xs));
        return false;
      default: break;
    }
    auto ci = std::make_unique<CallInfo>();
    ci->func = t.func, ci->import = t.import, ci->tail = tail, ci->at = in.va;
    E target = nullptr;
    if (h == Helper::GuardDispatch) target = V(RAX), ci->func = 0, ci->import = -1;
    else if (t.import < 0 && !t.func) target = rd(in.op[0]);
    ci->indirect = target != nullptr;
    if (ci->import >= 0) ci->sig = f.S.forImport((u32)ci->import), ci->name = f.I.imports[(size_t)ci->import].name;
    else if (const Image::Api* api = ci->func && !f.I.contains(ci->func, 1) ? f.I.apiAt(ci->func) : nullptr) {  // koruyucunun kendi çözüp çağırdığı API
      ci->name = api->name;
      if (const ApiProto* a = findApi(api->name)) ci->sig = Signatures::forApi(*a, x64);
      else ci->sig.guessed = true, ci->sig.retSize = (u8)ps, ci->sig.conv = x64 ? 'x' : 'c';
    } else if (auto it = taught.find(ci->func); ci->func && it != taught.end()) ci->sig = it->second;
    else if (ci->func && P.functionIndex(ci->func) >= 0) ci->sig = f.S.of(ci->func);
    else if (const Signature* vs = f.S.virtualAt(in.va)) {
      ci->sig = *vs;
      if (!ci->sig.retSize) ci->sig.retSize = (u8)ps;  // void sanılan bir metodun sonucu okunuyorsa kaybolmasın; okunmuyorsa atılır
    }
    else ci->sig.guessed = true, ci->sig.retSize = (u8)ps, ci->sig.conv = f.F.go ? 'g' : x64 ? 'x' : 'c';
    const bool go = ci->sig.conv == 'g';
    // PDB'den ya da imza veritabanından adı bilinen CRT fonksiyonları
    if (ci->func && !ci->sig.known && !go) {
      std::string n = P.symbol(ci->func);
      if (!n.empty() && n.find("::") == n.npos)
        if (const ApiProto* a = findApi(n)) ci->sig = Signatures::forApi(*a, x64);
    }
    Signature& g = ci->sig;
#ifdef NESTER_IZLE
    if (getenv("NESTER_CAGRI")) fprintf(stderr, "çağrı %llX -> %llX içe %d ad '%s' bilinen %d tahmin %d param %zu apis %zu\n", (unsigned long long)in.va, (unsigned long long)ci->func, ci->import, ci->name.c_str(), g.known, g.guessed, g.params.size(), f.I.apis.size());
#endif
    if (!x64 && !g.known && !g.retFloat && f.S.floatAt(in.va)) g.retFloat = true, g.retSize = 8, g.retCode.clear(), g.retType.clear();
    std::vector<E> args;
    if (target) args.push_back(target);
    auto stk = [&](i32 off, int size) { return load(f.bin(Op::Add, ps, V(RSP), f.c((u64)(off + spAdj), ps)), size); };
    for (auto& p : g.params) {
      // Çağrılanın okumadığı yazmaç bu çağrı için kurulmadıysa oradaki değer başka bir işin artığıdır
      if (p.filler && !go && p.kind != ParamInfo::Stack && !(late >> (p.kind == ParamInfo::Gpr ? p.where : 16 + p.where) & 1)) args.push_back(f.c(0, std::min<int>(p.size, 8)));
      else if (p.kind == ParamInfo::Gpr) args.push_back(gpr(p.where, std::min<int>(p.size, ps)));
      else if (p.kind == ParamInfo::Xmm) args.push_back(f.zx(V(16 + p.where), p.size));
      else args.push_back(stk(p.where - ps, p.size <= 8 || p.size == 16 ? p.size : 8));
    }
    i64 pops = g.pops;
    if (g.guessed || g.varargs) ci->fixed = (int)g.params.size();
    if (go && g.guessed) {
      for (size_t i = g.params.size(); i < 9; i++) {
        ParamInfo p;
        p.kind = ParamInfo::Gpr, p.where = go::kInt[i], p.size = 8;
        g.params.push_back(p);
        args.push_back(V(p.where));
      }
      if (g.more.empty()) {  // sonuçların kaçı kullanılıyor bilinmiyor: hepsi hazır tutulur, kullanılmayan atılır
        for (int i = 1; i < 9; i++) g.more.push_back({false, (u8)go::kInt[i], 8, "", ""});
        for (int i = 0; i < 2; i++) g.more.push_back({true, (u8)i, 8, "", ""});
      }
    } else if (x64 && (g.guessed || g.varargs)) {
      static const int order[4] = {RCX, RDX, R8, R9};
      for (size_t i = g.params.size(); i < 4; i++) {
        ParamInfo p;
        p.kind = ParamInfo::Gpr, p.where = order[i], p.size = 8;
        g.params.push_back(p);
        args.push_back(V(order[i]));
      }
      for (size_t i = g.params.size(); i < (g.varargs ? 12u : 8u); i++) {
        ParamInfo p;
        p.kind = ParamInfo::Stack, p.where = 0x28 + 8 * ((i32)i - 4), p.size = 8;
        g.params.push_back(p);
        args.push_back(stk(p.where - 8, 8));
      }
      if (g.guessed)  // ondalık adaylar: ilk dört sıradan biri xmm ile geçiriliyor olabilir (seçimi pruneCalls yapar)
        for (int i = 0; i < 4; i++) {
          ParamInfo p;
          p.kind = ParamInfo::Xmm, p.where = i, p.size = 8, p.isFloat = true;
          g.params.push_back(p);
          args.push_back(f.ext(V(16 + i), 0, 8));
        }
    }
    if (!x64 && (g.guessed || g.varargs)) {
      const i32 after = cleanedAfter(P, in, blockEnd ? blockEnd : in.next() + 1);
      int clean = after < 0 ? -1 : after / 4;
      const i32 known = f.S.popsAt(in.va);
      int own = 0;  // bu çağrıya ait olabilecekler; altlarında başka bir çağrınınki varsa sınır kesindir
      while (own < (int)pend.size() && pend[pend.size() - 1 - (size_t)own] != 1) own++;
      const bool split = own < (int)pend.size();
      const int most = split ? own : std::max(pushRun, 0);
      int total = known > 0 ? std::min(known / 4, split ? own : std::max(pushRun, own)) : clean < 0 || (!split && g.varargs && clean < most) ? most : split ? std::min(clean, own) : std::min(clean, 32);
      if (known > 0) clean = -1;
      if (!known && clean < 0) {  // temizlik daha sonra yapılıyor ya da argümanı yok: duran değerler sonraki çağrınındır
        if (g.varargs || !leftForNext(in)) clean = pushRun;
        else total = clean = 0;
      }
      if (g.varargs && !g.params.empty() && g.params.back().kind == ParamInfo::Stack) {  // sayı biçim metninden kesin bulunur
        const size_t k = (size_t)(g.params.back().where / 4);
        if (k && k <= pushed.size() && pushed[pushed.size() - k]) {
          std::vector<const char*> kinds;
          if (formatAt((u32)*pushed[pushed.size() - k], kinds)) {
            total = (int)k;
            for (const char* c : kinds) total += ApiParam::sizeOfCode(c, false) > 4 ? 2 : 1;
            if (clean == (int)(k + kinds.size())) total = clean;  // scanf: "%f" için de tek adres verilir
          }
        }
      }
      if (g.guessed && !tail) {
        pops = known >= 0 ? known : clean >= 0 ? 0 : pushRun * 4;
        // Sanal çağrı: ecx "this" taşır. Başka işte kullanılmış bir ecx ise yalnız artıktır
        // İtilenleri çağıran atıyorsa (cdecl) metot değildir
        const bool byCaller = known <= 0 && after > 0 && total > 0 && (!known || after / 4 == own);
        if ((ci->import < 0 || ci->name.starts_with("?")) && !byCaller && thisLike(in)) {
        ParamInfo p;
        p.kind = ParamInfo::Gpr, p.where = RCX, p.size = 4;
        g.params.push_back(p);
        args.push_back(V(RCX));
        }
      }
      i32 off = 4;
      for (auto& p : g.params)
        if (p.kind == ParamInfo::Stack) off = std::max(off, p.where + std::max<i32>(4, (p.size + 3) & ~3));
      for (; off < 4 + total * 4 && off < 4 + 128; off += 4) {
        ParamInfo p;
        p.kind = ParamInfo::Stack, p.where = off, p.size = 4;
        g.params.push_back(p);
        args.push_back(stk(off - 4, 4));
      }
      if (g.guessed) g.pops = (u32)pops;
    }
    if (!x64 && !tail) {
      if (pops > 0) {
        unstack(pops);
      } else {
        i32 end = 4;
        for (auto& p : g.params)
          if (p.kind == ParamInfo::Stack) end = std::max(end, p.where + std::max<i32>(4, (p.size + 3) & ~3));
        for (i32 k = 0; k < (end - 4) / 4 && k < (i32)pend.size(); k++) pend[pend.size() - 1 - (size_t)k] = 1;
      }
    }
    E e = f.raw(Op::Call, 0, (u32)args.size());
    for (u32 i = 0; i < e->n; i++) e->k[i] = args[i];
    bool fpRet = !x64 && g.retFloat;
    if (!x64 && g.guessed) {  // hemen ardından x87 değeri tüketiliyorsa ondalık döndürüyordur
      Insn nx;
      u64 a = in.next();
      for (int i = 0; i < 4 && P.decode(a, nx) && nx.flow == Flow::Next; i++, a = nx.next()) {
        if (nx.mn == I_fstp || nx.mn == I_fst || nx.mn == I_fmul || nx.mn == I_fadd || nx.mn == I_fsub || nx.mn == I_fcomp || nx.mn == I_fistp) { fpRet = fp == 0; break; }
        if (nx.mn == I_fld || nx.mn == I_fild || nx.mn == I_fldz || nx.mn == I_fld1) break;
      }
      if (fpRet) g.retFloat = true, g.retSize = 8;
    }
    e->size = g.retSize;
    e->call = ci.get();
    const bool noret = g.noreturn;
    const int rs = g.retSize;
    const bool rf = g.retFloat;
    const bool guess = g.guessed;
    f.calls.push_back(std::move(ci));
    Stmt* s = add(rs ? Stmt::Set : Stmt::Eval);
    s->e = e;
    s->clob = (go ? (u64)go::kVol : (x64 ? 0x3F0F07ull : 0xFF0007ull) & ~(t.func && !target ? f.S.keptBy(t.func) : 0)) | kFlagsBit;
    if (rs) {
      int t1 = f.newVar(VK::Temp, rs);
      s->dst = t1;
      if (go) {  // ilkinden sonraki sonuçlar
        std::vector<int> more;
        for (size_t i = 0; i < e->call->sig.more.size(); i++) {
          const ResultInfo& r = e->call->sig.more[i];
          E x = f.un(Op::Result, r.size, f.v(t1));
          x->aux = (u16)i, x->call = e->call;
          more.push_back(tmpVar(x));
        }
        for (size_t i = 0; i < more.size(); i++) {
          const ResultInfo& r = e->call->sig.more[i];
          result(r.isFloat ? 16 + r.where : r.where, more[i], r.size);
        }
        result(rf ? 16 : RAX, t1, rs);
      } else
      if (rf) {
        if (x64 || e->call->sig.inXmm) set(16, f.zx(f.v(t1), xs));
        else fpush(rs == 4 ? f.un(Op::F2F, 8, f.v(t1)) : f.v(t1));
      } else if (!x64 && rs == 8) {
        set(RAX, f.ext(f.v(t1), 0, 4)), set(RDX, f.ext(f.v(t1), 4, 4));
      } else {
        set(RAX, rs < ps && rs < 4 ? f.ins(f.undef(ps), f.v(t1), 0) : f.zx(f.v(t1), ps));
        if (x64 && guess) {  // tamsayı mı ondalık mı bilinmiyor: ikisi de hazır tutulur, kullanılmayan atılır
          int t2 = f.newVar(VK::Temp, xs);
          s->dst2 = t2;
          set(16, f.v(t2));
        }
      }
    }
    if (!tail) addSp(pops);
    called = true, late = 0;
    pushRun = 0;
    pushed.clear();
    slots.clear();
    if (noret) dead = true;
    return true;
  }
  int tmpVar(E e) {
    const int v = f.newVar(VK::Temp, e->size);
    set(v, e);
    return v;
  }
  void result(int reg, int var, int size) {
    if (reg >= 16) set(reg, f.zx(f.v(var), xs));
    else set(reg, size < 4 ? f.ins(f.undef(ps), f.v(var), 0) : f.zx(f.v(var), ps));
  }

  E retValue() {
    const Signature& g = f.sig;
    if (!g.retSize) return nullptr;
    if (!g.more.empty()) {
      E e = f.raw(Op::Tuple, g.retSize, (u32)g.more.size() + 1);
      e->k[0] = g.retFloat ? f.ext(V(16), 0, g.retSize) : gpr(RAX, g.retSize);
      for (size_t i = 0; i < g.more.size(); i++) e->k[i + 1] = g.more[i].isFloat ? f.ext(V(16 + g.more[i].where), 0, g.more[i].size) : gpr(g.more[i].where, g.more[i].size);
      return e;
    }
    if (g.retFloat) return x64 || g.inXmm ? f.ext(V(16), 0, g.retSize) : g.retSize == 4 ? f.un(Op::F2F, 4, V(st(0))) : V(st(0));
    if (!x64 && g.retSize == 8) return f.bin(Op::Concat, 8, V(RDX), V(RAX));
    return gpr(RAX, g.retSize);
  }

  // ---- x86: add/adc ve sub/sbb çiftleri tek 64 bitlik işlem olarak kurulur ----
  struct Half {
    bool on = false, neg = false;
    Op op = Op::Add;
    E a = nullptr, c = nullptr;  // alt yarının işlenenleri
    int reg = -1;                // alt yarının sonucunu tutan yazmaç
    bool mem = false;            // ya da bellek (deyimin sırası at - 1)
    size_t at = 0;
  } half;
  u64 blockEnd = 0;
  bool carryNext(const Insn& in, Mn w1, Mn w2) const {
    if (x64 || in.op[0].size != 4) return false;
    Insn j;
    u64 a = in.next();
    for (int k = 0; k < 10 && a < blockEnd && P.decode(a, j); k++, a = j.next()) {
      if (j.mn == w1 || j.mn == w2) return j.op[0].size == 4 && !(j.op[0].isReg() && j.op[1].isReg() && j.op[0].reg == j.op[1].reg);
      if (j.flow != Flow::Next || (regEffects(j, x64).write & kFlagsBit)) return false;
    }
    return false;
  }
  bool regKept(int r, size_t from) const {
    for (size_t i = from; i < b->st.size(); i++)
      if (b->st[i]->k == Stmt::Set && (b->st[i]->dst == r || b->st[i]->dst2 == r)) return false;
    return true;
  }
  void wide(const Insn& in) {  // adc / sbb: half'taki alt yarıyla birleştirir
    const Operand &d = in.op[0], &s = in.op[1];
    const Half h = half;
    half = {};
    E a = tmp(rd(d)), c = tmp(rd(s, 4)), cy = tmp(cond(2)), w;
    flags(in.mn == I_adc ? Fl::Adc : Fl::Sbb, {a, c, cy});
    auto cat = [&](E hi, E lo) { return f.bin(Op::Concat, 8, hi, f.clone(lo)); };
    if (h.neg) w = f.un(Op::Neg, 8, cat(in.mn == I_adc ? a : f.un(Op::Neg, 4, a), h.a));  // neg lo ; adc hi, 0 ; neg hi  /  neg hi ; neg lo ; sbb hi, 0
    else w = f.bin(h.op, 8, cat(a, h.a), cat(c, h.c));
    w = tmp(w);
    if (h.reg >= 0 && regKept(h.reg, h.at)) set(h.reg, f.ext(f.clone(w), 0, 4));
    if (h.mem) {
      Stmt* o = b->st[h.at - 1];
      bool ok = d.isMem();
      for (size_t i = h.at; i < b->st.size() && ok; i++) {
        const Stmt* q = b->st[i];
        ok = q->k == Stmt::Set && !(q->e->is(Op::Call) || (q->e->is(Op::Intrin) && intrinKind(q->e->name)));
        walk(o->addr, [&](E x) { ok &= !(x->is(Op::Var) && x->var == q->dst); });
      }
      if (ok) {
        E ad = o->addr;
        b->st.erase(b->st.begin() + (ptrdiff_t)h.at - 1);
        store(ad, f.ext(f.clone(w), 0, 4));
      }
    }
    E hi = f.ext(f.clone(w), 4, 4);
    wr(d, h.neg && in.mn == I_adc ? f.un(Op::Neg, 4, hi) : hi);
  }

  // ---- tek komut ----
  void insn(const Insn& in) {
    const Operand &d = in.op[0], &s = in.op[1], &t = in.op[2];
    const int z = d.size;
    auto arith2 = [&](Op op, Fl fl) {
      E a = rd(d), c = rd(s, z);
      const bool pair = op == Op::Add ? carryNext(in, I_adc, I_adc) : carryNext(in, I_sbb, I_sbb);
      if (pair) a = tmp(a), c = tmp(c);
      flags(fl, {a, c});
      wr(d, f.bin(op, z, a, c));
      half = {};
      if (pair) half.on = true, half.op = op, half.a = a, half.c = c, half.reg = d.isReg() ? d.reg.idx : -1, half.mem = d.isMem(), half.at = b->st.size();
    };
    auto logic = [&](Op op) {
      E a = rd(d), c = rd(s, z);
      E r = tmp(f.bin(op, z, a, c));
      flags(Fl::Logic, {r});
      wr(d, r);
    };
    auto lockName = [&](const char* n1, const char* n2, const char* n4, const char* n8) { return z == 1 ? n1 : z == 2 ? n2 : z == 4 ? n4 : n8; };
    // Kilitli bellek işlemleri
    if (in.lock && d.isMem()) {
      E a = addrOf(d);
      auto lk = [&](const char* n, E v) { return tmp(f.intrin(n, z, {a, v})); };
      switch (in.mn) {
        case I_inc: { E r = tmp(f.intrin(lockName("_InterlockedIncrement8", "_InterlockedIncrement16", "_InterlockedIncrement", "_InterlockedIncrement64"), z, {a})); flags(Fl::Logic, {r}); return; }
        case I_dec: { E r = tmp(f.intrin(lockName("_InterlockedDecrement8", "_InterlockedDecrement16", "_InterlockedDecrement", "_InterlockedDecrement64"), z, {a})); flags(Fl::Logic, {r}); return; }
        case I_add: case I_sub: {
          E v = rd(s, z);
          if (in.mn == I_sub) v = f.un(Op::Neg, z, v);
          E o = lk(lockName("_InterlockedExchangeAdd8", "_InterlockedExchangeAdd16", "_InterlockedExchangeAdd", "_InterlockedExchangeAdd64"), v);
          flags(Fl::Add, {o, v});
          return;
        }
        case I_xadd: {
          E v = tmp(rd(s, z));
          E o = lk(lockName("_InterlockedExchangeAdd8", "_InterlockedExchangeAdd16", "_InterlockedExchangeAdd", "_InterlockedExchangeAdd64"), v);
          flags(Fl::Add, {o, v});
          wr(s, o);
          return;
        }
        case I_and: { E v = rd(s, z); E o = lk(lockName("_InterlockedAnd8", "_InterlockedAnd16", "_InterlockedAnd", "_InterlockedAnd64"), v); flags(Fl::Logic, {f.bin(Op::And, z, o, v)}); return; }
        case I_or: { E v = rd(s, z); E o = lk(lockName("_InterlockedOr8", "_InterlockedOr16", "_InterlockedOr", "_InterlockedOr64"), v); flags(Fl::Logic, {f.bin(Op::Or, z, o, v)}); return; }
        case I_xor: { E v = rd(s, z); E o = lk(lockName("_InterlockedXor8", "_InterlockedXor16", "_InterlockedXor", "_InterlockedXor64"), v); flags(Fl::Logic, {f.bin(Op::Xor, z, o, v)}); return; }
        case I_bts: case I_btr: {
          E r = tmp(f.intrin(in.mn == I_bts ? (z == 8 ? "_interlockedbittestandset64" : "_interlockedbittestandset") : (z == 8 ? "_interlockedbittestandreset64" : "_interlockedbittestandreset"), 1, {a, f.zx(rd(s), z)}));
          flags(Fl::Bt, {r, f.c(0, 1)});
          return;
        }
        default: break;
      }
    }
    switch (in.mn) {
      case I_nop: case I_endbr32: case I_endbr64: case I_pause: case I_prefetch: case I_prefetchnta: case I_prefetcht0: case I_prefetcht1: case I_prefetcht2: case I_prefetchw:
      case I_vzeroupper: case I_lfence: case I_wait: return;
      case I_cld: dirDown = false; return;
      case I_std: dirDown = true; return;
      case I_mov: case I_movnti:
        if (d.isReg() && d.reg.cls == RC::Seg) { eval(f.intrin("__writesegment", 0, {f.c(d.reg.idx, 4), rd(s)})); return; }
        if (!x64 && f.F.ehOwner && d.isGpr() && d.reg.idx == RSP && s.isMem() && s.base.cls == RC::Gpr && s.base.idx == RBP) return;  // __except gövdesi saklanan esp'yi geri alır
        wr(d, rd(s, z));
        return;
      case I_movzx: wr(d, f.zx(rd(s), z)); return;
      case I_movsx: case I_movsxd: wr(d, f.sx(rd(s), z)); return;
      case I_movbe: wr(d, f.un(Op::Bswap, z, rd(s))); return;
      case I_lea: {
        E a = addrOf(s);
        wr(d, f.ext(a, 0, z));
        return;
      }
      case I_xchg: {
        if (d.isMem() || s.isMem()) {
          const Operand &m = d.isMem() ? d : s, &r = d.isMem() ? s : d;
          E o = tmp(f.intrin(lockName("_InterlockedExchange8", "_InterlockedExchange16", "_InterlockedExchange", "_InterlockedExchange64"), z, {addrOf(m), rd(r)}));
          wr(r, o);
          return;
        }
        E a = tmp(rd(d)), c = tmp(rd(s));
        wr(d, c), wr(s, a);
        return;
      }
      case I_push: {
        E v = d.isImm() ? f.c((u64)d.imm, ps) : f.zx(rd(d), ps);
        if (!d.isImm() && !d.isMem()) v = f.clone(v);
        E val = d.isReg() ? tmp(v) : v;
        addSp(-ps);
        store(V(RSP), val);
        slots.push_back({b->st.back(), val});
        pushRun++;
        pushed.push_back(d.isImm() ? std::optional<i64>(d.imm) : std::nullopt);
        return;
      }
      case I_pop: {
        E v;
        const int n = d.isReg() && d.reg.cls == RC::Gpr ? z : ps;
        if (!slots.empty()) {
          const Slot sl = slots.back();
          slots.pop_back();
          if (!sl.read) sl.st->k = Stmt::Set, sl.st->dst = f.newVar(VK::Temp, ps), sl.st->addr = nullptr;
          v = sl.read || sl.val->isC() ? f.clone(sl.val) : f.v(sl.st->dst);
          if (n < ps) v = f.ext(v, 0, n);
        } else {
          v = load(V(RSP), n);
        }
        addSp(ps);
        wr(d, d.isReg() && d.reg.cls != RC::Gpr ? f.ext(v, 0, 2) : f.ext(v, 0, z));
        pushRun = std::max(0, pushRun - 1);
        if (!pushed.empty()) pushed.pop_back();
        return;
      }
      case I_pushf: addSp(-ps); store(V(RSP), f.intrin("__readeflags", ps, {V(kFlagsReg)})); return;
      case I_popf: { E v = load(V(RSP), ps); addSp(ps); eval(f.intrin("__writeeflags", 0, {v})); return; }
      case I_pusha: {
        E sp = tmp(V(RSP));
        for (int r : {RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI}) {
          E v = r == RSP ? f.clone(sp) : V(r);
          addSp(-4);
          store(V(RSP), v);
        }
        return;
      }
      case I_popa:
        for (int r : {RDI, RSI, RBP, RSP, RBX, RDX, RCX, RAX}) {
          E v = load(V(RSP), 4);
          addSp(4);
          if (r != RSP) set(r, v);
        }
        return;
      case I_leave: {
        set(RSP, V(RBP));
        E v = load(V(RSP), ps);
        addSp(ps);
        set(RBP, v);
        return;
      }
      case I_enter:
        addSp(-ps);
        store(V(RSP), V(RBP));
        set(RBP, V(RSP));
        addSp(-(i64)d.imm);
        return;
      case I_add: arith2(Op::Add, Fl::Add); return;
      case I_sub:
        if (d.isReg() && s.isReg() && d.reg == s.reg) { wr(d, f.c(0, z)); flags(Fl::Logic, {f.c(0, z)}); return; }
        arith2(Op::Sub, Fl::Sub);
        return;
      case I_cmp: { E a = rd(d), c = rd(s, z); flags(Fl::Sub, {a, c}); return; }
      case I_and:
        if (d.isGpr() && d.reg.idx == RSP && s.isImm()) return;  // yığın hizalama
        logic(Op::And);
        return;
      case I_or: logic(Op::Or); return;
      case I_xor:
        if (d.isReg() && s.isReg() && d.reg == s.reg) { wr(d, f.c(0, z)); flags(Fl::Logic, {f.c(0, z)}); return; }
        logic(Op::Xor);
        return;
      case I_test: {
        E a = rd(d);
        if (s.isReg() && d.isReg() && s.reg == d.reg) flags(Fl::Logic, {a});
        else flags(Fl::Logic, {f.bin(Op::And, z, a, rd(s, z))});
        return;
      }
      case I_not: wr(d, f.un(Op::Not, z, rd(d))); return;
      case I_neg: {
        E a = rd(d);
        const bool pair = d.isReg() && carryNext(in, I_adc, I_sbb);
        if (pair) a = tmp(a);
        flags(Fl::Sub, {f.c(0, z), a});
        wr(d, f.un(Op::Neg, z, a));
        half = {};
        if (pair) half.on = half.neg = true, half.a = a, half.reg = d.reg.idx, half.at = b->st.size();
        return;
      }
      case I_inc: { E a = rd(d); flags(Fl::Inc, {a}); wr(d, f.bin(Op::Add, z, a, f.c(1, z))); return; }
      case I_dec: { E a = rd(d); flags(Fl::Dec, {a}); wr(d, f.bin(Op::Sub, z, a, f.c(1, z))); return; }
      case I_adc: case I_sbb: {
        if (in.mn == I_sbb && d.isReg() && s.isReg() && d.reg == s.reg) {
          E r = tmp(f.un(Op::Neg, z, f.zx(cond(2), z)));
          wr(d, r);
          return;  // bayraklar: CF korunur, ZF sonuçtan; pratikte yeniden okunmaz
        }
        if (half.on && (half.neg ? s.isImm() && !s.imm : half.op == (in.mn == I_adc ? Op::Add : Op::Sub))) return wide(in);
        E a = rd(d), c = rd(s, z);
        E cy = tmp(cond(2));
        Op op = in.mn == I_adc ? Op::Add : Op::Sub;
        E r = f.bin(op, z, f.bin(op, z, a, c), f.zx(cy, z));
        flags(in.mn == I_adc ? Fl::Adc : Fl::Sbb, {a, c, cy});
        wr(d, r);
        return;
      }
      case I_adcx: case I_adox: opaque(in); return;
      case I_shl: case I_shr: case I_sar: case I_rol: case I_ror: {
        E a = rd(d);
        E n = s.isImm() ? f.c((u64)s.imm & (z == 8 ? 63 : 31), 1) : f.bin(Op::And, 1, rd(s, 1), f.c(z == 8 ? 63 : 31, 1));
        Op op = in.mn == I_shl ? Op::Shl : in.mn == I_shr ? Op::Shr : in.mn == I_sar ? Op::Sar : in.mn == I_rol ? Op::Rol : Op::Ror;
        E r = tmp(f.bin(op, z, a, n));
        if (op == Op::Shl || op == Op::Shr || op == Op::Sar) flags(op == Op::Shl ? Fl::Shl : op == Op::Shr ? Fl::Shr : Fl::Sar, {r, a, n});
        wr(d, r);
        return;
      }
      case I_shlx: case I_shrx: case I_sarx: {
        E n = f.bin(Op::And, 1, f.ext(rd(t), 0, 1), f.c(z == 8 ? 63 : 31, 1));
        wr(d, f.bin(in.mn == I_shlx ? Op::Shl : in.mn == I_shrx ? Op::Shr : Op::Sar, z, rd(s), n));
        return;
      }
      case I_rorx: wr(d, f.bin(Op::Ror, z, rd(s), f.c((u64)t.imm, 1))); return;
      case I_shld: case I_shrd: {
        E a = rd(d), c = rd(s, z), n = t.isImm() ? f.c((u64)t.imm & (z == 8 ? 63 : 31), 1) : f.bin(Op::And, 1, rd(t, 1), f.c(z == 8 ? 63 : 31, 1));
        if (z <= 4) {
          // İkisini yan yana koyup kaydır
          E r;
          if (in.mn == I_shld) r = f.ext(f.bin(Op::Shr, z * 2, f.bin(Op::Shl, z * 2, f.bin(Op::Concat, z * 2, a, c), n), f.c((u64)z * 8, 1)), 0, z);
          else r = f.ext(f.bin(Op::Shr, z * 2, f.bin(Op::Concat, z * 2, c, a), n), 0, z);
          r = tmp(r);
          flags(Fl::Logic, {r});
          wr(d, r);
        } else {
          E r = tmp(in.mn == I_shld ? f.intrin("__shiftleft128", 8, {c, a, n}) : f.intrin("__shiftright128", 8, {a, c, n}));
          flags(Fl::Logic, {r});
          wr(d, r);
        }
        return;
      }
      case I_bt: case I_bts: case I_btr: case I_btc: {
        if (d.isMem() && !s.isImm()) {  // bit dizisi: indeks işlenen dışına taşabilir
          E n = f.sx(rd(s), ps);
          E a = f.bin(Op::Add, ps, addrOf(d), f.bin(Op::Mul, ps, f.bin(Op::Sar, ps, n, f.c(z == 8 ? 6 : z == 4 ? 5 : 4, 1)), f.c((u64)z, ps)));
          a = tmp(a);
          E v = load(a, z), k = f.bin(Op::And, z, rd(s, z), f.c((u64)z * 8 - 1, z));
          flags(Fl::Bt, {v, k});
          if (in.mn != I_bt) {
            E m = f.bin(Op::Shl, z, f.c(1, z), f.ext(f.clone(k), 0, 1));
            store(f.clone(a), in.mn == I_bts ? f.bin(Op::Or, z, f.clone(v), m) : in.mn == I_btr ? f.bin(Op::And, z, f.clone(v), f.un(Op::Not, z, m)) : f.bin(Op::Xor, z, f.clone(v), m));
          }
          return;
        }
        E a = rd(d);
        E k = s.isImm() ? f.c((u64)s.imm & (z * 8 - 1), z) : f.bin(Op::And, z, rd(s, z), f.c((u64)z * 8 - 1, z));
        flags(Fl::Bt, {a, k});
        if (in.mn == I_bt) return;
        E m = f.bin(Op::Shl, z, f.c(1, z), f.ext(f.clone(k), 0, 1));
        wr(d, in.mn == I_bts ? f.bin(Op::Or, z, f.clone(a), m) : in.mn == I_btr ? f.bin(Op::And, z, f.clone(a), f.un(Op::Not, z, m)) : f.bin(Op::Xor, z, f.clone(a), m));
        return;
      }
      case I_mul: case I_imul: {
        bool sg = in.mn == I_imul;
        if (in.nops >= 2) {
          E a = in.nops == 3 ? rd(s, z) : rd(d), c = in.nops == 3 ? rd(t, z) : rd(s, z);
          flags(Fl::MulS, {a, c});
          wr(d, f.bin(Op::Mul, z, a, c));
          return;
        }
        E a = gpr(RAX, z), c = rd(d);
        flags(sg ? Fl::MulS : Fl::MulU, {a, c});
        if (z == 1) { setGpr(RAX, f.bin(Op::Mul, 2, sg ? f.sx(a, 2) : f.zx(a, 2), sg ? f.sx(c, 2) : f.zx(c, 2))); return; }
        E hi = tmp(f.bin(sg ? Op::MulHS : Op::MulHU, z, a, c));
        E lo = tmp(f.bin(Op::Mul, z, f.clone(a), f.clone(c)));
        setGpr(RAX, lo), setGpr(RDX, hi);
        return;
      }
      case I_mulx: {
        E a = gpr(RDX, z), c = rd(t);
        E hi = tmp(f.bin(Op::MulHU, z, a, c)), lo = tmp(f.bin(Op::Mul, z, f.clone(a), f.clone(c)));
        wr(s, lo), wr(d, hi);
        return;
      }
      case I_div: case I_idiv: {
        bool sg = in.mn == I_idiv;
        E c = tmp(rd(d));
        if (z == 1) {
          E a = tmp(gpr(RAX, 2));
          E q = tmp(f.bin(sg ? Op::SDiv : Op::UDiv, 2, a, sg ? f.sx(c, 2) : f.zx(c, 2))), m = tmp(f.bin(sg ? Op::SMod : Op::UMod, 2, f.clone(a), sg ? f.sx(f.clone(c), 2) : f.zx(f.clone(c), 2)));
          setGpr(RAX, f.bin(Op::Concat, 2, f.ext(m, 0, 1), f.ext(q, 0, 1)));
          return;
        }
        E n = tmp(f.bin(Op::Concat, z * 2, gpr(RDX, z), gpr(RAX, z)));
        E w = sg ? f.sx(c, z * 2) : f.zx(c, z * 2);
        E q = tmp(f.ext(f.bin(sg ? Op::SDiv : Op::UDiv, z * 2, n, w), 0, z));
        E m = tmp(f.ext(f.bin(sg ? Op::SMod : Op::UMod, z * 2, f.clone(n), f.clone(w)), 0, z));
        setGpr(RAX, q), setGpr(RDX, m);
        return;
      }
      case I_cbw: setGpr(RAX, f.sx(gpr(RAX, in.opsz / 2), in.opsz)); return;
      case I_cwd: setGpr(RDX, f.bin(Op::Sar, in.opsz, gpr(RAX, in.opsz), f.c((u64)in.opsz * 8 - 1, 1))); return;
      case I_setcc: wr(d, cond(in.cc)); return;
      case I_cmovcc: {
        E a = rd(s), o = rd(d);
        wr(d, f.sel(cond(in.cc), a, o));
        return;
      }
      case I_bswap: wr(d, f.un(Op::Bswap, z, rd(d))); return;
      case I_bsf: case I_bsr: { E a = rd(s); flags(Fl::Zero, {a}); wr(d, f.zx(f.intrin(in.mn == I_bsf ? (z == 8 ? "__bsf64" : "__bsf32") : (z == 8 ? "__bsr64" : "__bsr32"), 4, {f.zx(a, z == 8 ? 8 : 4)}), z)); return; }
      case I_tzcnt: { E a = rd(s); flags(Fl::Zero, {a}); wr(d, f.zx(f.intrin(z == 8 ? "_tzcnt_u64" : "_tzcnt_u32", z == 8 ? 8 : 4, {f.zx(a, z == 8 ? 8 : 4)}), z)); return; }
      case I_lzcnt: { E a = rd(s); flags(Fl::Zero, {a}); wr(d, f.zx(f.intrin(z == 8 ? "__lzcnt64" : "__lzcnt", z == 8 ? 8 : 4, {f.zx(a, z == 8 ? 8 : 4)}), z)); return; }
      case I_popcnt: { E a = rd(s); flags(Fl::Zero, {a}); wr(d, f.zx(f.intrin(z == 8 ? "__popcnt64" : "__popcnt", z == 8 ? 8 : 4, {f.zx(a, z == 8 ? 8 : 4)}), z)); return; }
      case I_andn: { E r = tmp(f.bin(Op::And, z, f.un(Op::Not, z, rd(s)), rd(t))); flags(Fl::Logic, {r}); wr(d, r); return; }
      case I_blsr: { E a = tmp(rd(s)); E r = tmp(f.bin(Op::And, z, a, f.bin(Op::Sub, z, f.clone(a), f.c(1, z)))); flags(Fl::Logic, {r}); wr(d, r); return; }
      case I_blsi: { E a = tmp(rd(s)); E r = tmp(f.bin(Op::And, z, a, f.un(Op::Neg, z, f.clone(a)))); flags(Fl::Logic, {r}); wr(d, r); return; }
      case I_blsmsk: { E a = tmp(rd(s)); E r = tmp(f.bin(Op::Xor, z, a, f.bin(Op::Sub, z, f.clone(a), f.c(1, z)))); flags(Fl::Logic, {r}); wr(d, r); return; }
      case I_bzhi: { E r = tmp(f.intrin(z == 8 ? "_bzhi_u64" : "_bzhi_u32", z, {rd(s), f.ext(rd(t), 0, 4)})); flags(Fl::Logic, {r}); wr(d, r); return; }
      case I_pext: case I_pdep: wr(d, f.intrin(in.mn == I_pext ? (z == 8 ? "_pext_u64" : "_pext_u32") : (z == 8 ? "_pdep_u64" : "_pdep_u32"), z, {rd(s), rd(t)})); return;
      case I_crc32: wr(d, f.zx(f.intrin(s.size == 1 ? "_mm_crc32_u8" : s.size == 2 ? "_mm_crc32_u16" : s.size == 4 ? "_mm_crc32_u32" : "_mm_crc32_u64", s.size == 8 ? 8 : 4, {rd(d, s.size == 8 ? 8 : 4), rd(s)}), z)); return;
      case I_xadd: {
        E a = tmp(rd(d)), c = tmp(rd(s)), v = f.bin(Op::Add, z, f.clone(a), f.clone(c));
        flags(Fl::Add, {a, c});
        // Adres değişecek yazmacı kullanıyor olabilir: önce bellek. "xadd eax, eax"ta ise son yazılan toplamdır
        if (d.isMem()) wr(d, v), wr(s, f.clone(a));
        else wr(s, f.clone(a)), wr(d, v);
        return;
      }
      case I_cmpxchg: {
        E ax = tmp(gpr(RAX, z)), nv = rd(s, z);
        E o;
        if (d.isMem()) o = tmp(f.intrin(lockName("_InterlockedCompareExchange8", "_InterlockedCompareExchange16", "_InterlockedCompareExchange", "_InterlockedCompareExchange64"), z, {addrOf(d), nv, ax}));
        else o = tmp(rd(d)), wr(d, f.sel(f.bin(Op::Eq, 1, o, ax), nv, f.clone(o)));
        flags(Fl::Sub, {ax, o});
        setGpr(RAX, f.clone(o));
        return;
      }
      case I_cmpxchg8b: case I_cmpxchg16b: {
        int h = in.mn == I_cmpxchg8b ? 4 : 8;
        E cmp = tmp(f.bin(Op::Concat, h * 2, gpr(RDX, h), gpr(RAX, h))), nv = f.bin(Op::Concat, h * 2, gpr(RCX, h), gpr(RBX, h));
        E o = tmp(f.intrin(h == 4 ? "_InterlockedCompareExchange64" : "__cmpxchg16b", h * 2, {addrOf(d), nv, cmp}));
        E fl = f.bin(Op::Flags, 1, f.clone(o), f.clone(cmp));
        fl->aux = (u16)Fl::Sub;
        set(kFlagsReg, fl);
        setGpr(RAX, f.ext(o, 0, h)), setGpr(RDX, f.ext(f.clone(o), h, h));
        return;
      }
      case I_lahf: {
        // CF, PF ve ZF, x87 durum sözcüğündeki C0, C2 ve C3 ile aynı yerdedir: "ucomisd / lahf / test ah, 44h"
        const Stmt* last = nullptr;
        for (size_t i = b->st.size(); i-- && !last;)
          if (b->st[i]->k == Stmt::Set && b->st[i]->dst == kFlagsReg) last = b->st[i];
        if (last && last->e->is(Op::Flags) && last->e->aux == (u16)Fl::Fcmp) {
          setGpr(RAX, f.ext(f.intrin("__fsw", 2, {V(kFlagsReg)}), 1, 1), 1);
          return;
        }
        auto at = [&](u8 cc, int k) { return f.bin(Op::Shl, 1, f.zx(cond(cc), 1), f.c((u64)k, 1)); };
        setGpr(RAX, f.bin(Op::Or, 1, f.bin(Op::Or, 1, f.bin(Op::Or, 1, at(2, 0), at(10, 2)), f.bin(Op::Or, 1, at(4, 6), at(8, 7))), f.c(2, 1)), 1);
        return;
      }
      case I_sahf: {
        // fnstsw ax ; sahf : x87 karşılaştırmasının bayraklara taşınması
        E e = f.un(Op::Flags, 1, gpr(RAX, 1, 1));
        e->aux = (u16)Fl::Fsw;
        set(kFlagsReg, e);
        return;
      }
      case I_clc: case I_stc: flags(Fl::Bt, {f.c(in.mn == I_stc, 4), f.c(0, 4)}); return;
      case I_xlat: setGpr(RAX, load(f.bin(Op::Add, ps, V(RBX), f.zx(gpr(RAX, 1), ps)), 1)); return;
      case I_movs: case I_stos: case I_lods: case I_scas: case I_cmps: stringOp(in); return;
      case I_int3: eval(f.intrin("__debugbreak", 0, {})); return;
      case I_int:
        if (d.imm == 0x29) { eval(f.intrin("__fastfail", 0, {gpr(RCX, 4)})); dead = true; return; }
        opaque(in);
        return;
      case I_ud2: case I_ud0: case I_ud1: eval(f.intrin("__ud2", 0, {})); dead = true; return;
      case I_hlt: eval(f.intrin("__halt", 0, {})); return;
      case I_cpuid: {
        E l = tmp(gpr(RAX, 4)), c = tmp(gpr(RCX, 4));
        static const char* const n[] = {"__cpuid_eax", "__cpuid_ebx", "__cpuid_ecx", "__cpuid_edx"};
        static const int r[] = {RAX, RBX, RCX, RDX};
        std::array<E, 4> o;
        for (int i = 0; i < 4; i++) o[(size_t)i] = tmp(f.intrin(n[i], 4, {f.clone(l), f.clone(c)}));
        for (int i = 0; i < 4; i++) setGpr(r[i], o[(size_t)i]);
        return;
      }
      case I_rdtsc: case I_rdtscp: case I_xgetbv: {
        E v = tmp(in.mn == I_rdtsc ? f.intrin("__rdtsc", 8, {}) : in.mn == I_rdtscp ? f.intrin("__rdtscp_", 8, {}) : f.intrin("_xgetbv", 8, {gpr(RCX, 4)}));
        setGpr(RAX, f.ext(v, 0, 4)), setGpr(RDX, f.ext(f.clone(v), 4, 4));
        if (in.mn == I_rdtscp) setGpr(RCX, f.undef(4));
        return;
      }
      case I_rdrand: case I_rdseed: { E v = tmp(f.intrin(in.mn == I_rdrand ? "__rdrand" : "__rdseed", z, {})); wr(d, v); flags(Fl::Bt, {f.c(1, 4), f.c(0, 4)}); return; }
      case I_mfence: case I_sfence: eval(f.intrin(in.mn == I_mfence ? "_mm_mfence" : "_mm_sfence", 0, {})); return;
      case I_syscall: {
        E e = f.intrin("__syscall", ps, {gpr(RAX, 4), V(R10), V(RDX), V(R8), V(R9)});
        set(RAX, tmp(e));
        return;
      }
      case I_ldmxcsr: eval(f.intrin("_mm_setcsr", 0, {rd(d)})); return;
      case I_stmxcsr: wr(d, tmp(f.intrin("_mm_getcsr", 4, {}))); return;
      default: break;
    }
    if (sse(in)) return;
    if (in.mn >= I_fabs && in.mn <= I_f2xm1 && x87(in)) return;
    if (in.mn == I_wait || in.mn == I_emms) return;
    opaque(in);
  }

  // ---- SSE / AVX ----
  bool sse(const Insn& in) {
    const Operand &d = in.op[0], &s = in.op[1], &t = in.op[2];
    if (in.mask || in.bcast) return false;
    const bool three = in.vex && in.nops >= 3;
    auto scalar = [&](Op op, int z) {
      E a = f.ext(rd(three ? s : d, 16), 0, z), c = rd(three ? t : s, z);
      wrLow(in, f.bin(op, z, a, c));
      return true;
    };
    auto minmax = [&](bool mx, int z) {
      E a = tmp(f.ext(rd(three ? s : d, 16), 0, z)), c = tmp(rd(three ? t : s, z));
      // minsd: a < b ? a : b   maxsd: b < a ? a : b
      E cnd = mx ? f.bin(Op::FLt, 1, c, a) : f.bin(Op::FLt, 1, a, c);
      wrLow(in, f.sel(cnd, f.clone(a), f.clone(c)));
      return true;
    };
    auto bits = [&](Op op, bool notA = false) {
      const Operand &a = three ? s : d, &c = three ? t : s;
      const int z = d.size;
      if (op == Op::Xor && a.isReg() && c.isReg() && a.reg == c.reg) {
        wr(d, f.c(0, z));
        return true;
      }
      E x = rd(a, z), y = rd(c, z);
      if (notA) x = f.un(Op::Not, z, x);
      wr(d, f.bin(op, z, x, y));
      return true;
    };
    switch (in.mn) {
      case I_movaps: case I_movups: case I_movapd: case I_movupd: case I_movdqa: case I_movdqu: case I_lddqu: case I_movntdq: case I_movntdqa: case I_movntps: case I_movntpd: case I_movntq:
        wr(d, rd(s, d.isMem() ? d.size : s.size));
        return true;
      case I_movss: case I_movsd: {
        const int z = in.mn == I_movss ? 4 : 8;
        if (d.isMem()) { wr(d, rd(s, z)); return true; }
        if (s.isMem()) { wr(d, rd(s, z)); return true; }
        if (three) { set(xid(d.reg), f.ins(f.zx(rd(s, 16), xs), rd(t, z), 0)); return true; }
        set(xid(d.reg), f.ins(V(xid(d.reg)), rd(s, z), 0));
        return true;
      }
      case I_movd: case I_movq:
        if (d.isReg() && d.reg.cls == RC::Mmx) return false;
        if (s.isReg() && s.reg.cls == RC::Mmx) return false;
        wr(d, rd(s, std::min<int>(d.isXmm() ? s.isXmm() ? 8 : s.size : d.size, 8)));
        return true;
      case I_movlps: case I_movlpd:
        if (d.isMem()) wr(d, rd(s, 8));
        else wrLow(in, rd(three ? t : s, 8));
        return true;
      case I_movhps: case I_movhpd:
        if (d.isMem()) wr(d, f.ext(rd(s, 16), 8, 8));
        else set(xid(d.reg), f.ins(three ? f.zx(rd(s, 16), xs) : V(xid(d.reg)), rd(three ? t : s, 8), 8));
        return true;
      case I_movhlps: set(xid(d.reg), f.ins(three ? f.zx(rd(s, 16), xs) : V(xid(d.reg)), f.ext(rd(three ? t : s, 16), 8, 8), 0)); return true;
      case I_movlhps: set(xid(d.reg), f.ins(three ? f.zx(rd(s, 16), xs) : V(xid(d.reg)), f.ext(rd(three ? t : s, 16), 0, 8), 8)); return true;
      case I_addss: return scalar(Op::FAdd, 4);
      case I_addsd: return scalar(Op::FAdd, 8);
      case I_subss: return scalar(Op::FSub, 4);
      case I_subsd: return scalar(Op::FSub, 8);
      case I_mulss: return scalar(Op::FMul, 4);
      case I_mulsd: return scalar(Op::FMul, 8);
      case I_divss: return scalar(Op::FDiv, 4);
      case I_divsd: return scalar(Op::FDiv, 8);
      case I_minss: return minmax(false, 4);
      case I_minsd: return minmax(false, 8);
      case I_maxss: return minmax(true, 4);
      case I_maxsd: return minmax(true, 8);
      case I_sqrtss: wrLow(in, f.un(Op::FSqrt, 4, rd(three ? t : s, 4))); return true;
      case I_sqrtsd: wrLow(in, f.un(Op::FSqrt, 8, rd(three ? t : s, 8))); return true;
      case I_roundss: case I_roundsd: {
        const int z = in.mn == I_roundss ? 4 : 8;
        const Operand& m = in.op[in.nops - 1];
        int k = (int)m.imm & 7;
        const char* n = z == 8 ? (k == 1 ? "floor" : k == 2 ? "ceil" : k == 3 ? "trunc" : "rint") : (k == 1 ? "floorf" : k == 2 ? "ceilf" : k == 3 ? "truncf" : "rintf");
        wrLow(in, f.intrin(n, z, {rd(three && in.nops > 3 ? t : s, z)}));
        return true;
      }
      case I_cvtsi2ss: case I_cvtsi2sd: wrLow(in, f.un(Op::I2F, in.mn == I_cvtsi2ss ? 4 : 8, rd(three ? t : s))); return true;
      case I_cvttss2si: case I_cvttsd2si: wr(d, f.un(Op::F2I, d.size, rd(s, in.mn == I_cvttss2si ? 4 : 8))); return true;
      case I_cvtss2si: case I_cvtsd2si: wr(d, f.ext(f.intrin(in.mn == I_cvtss2si ? "llrintf" : "llrint", 8, {rd(s, in.mn == I_cvtss2si ? 4 : 8)}), 0, d.size)); return true;
      case I_cvtss2sd: wrLow(in, f.un(Op::F2F, 8, rd(three ? t : s, 4))); return true;
      case I_cvtsd2ss: wrLow(in, f.un(Op::F2F, 4, rd(three ? t : s, 8))); return true;
      case I_ucomiss: case I_comiss: { E a = rd(d, 4), c = rd(s, 4); flags(Fl::Fcmp, {a, c}); return true; }
      case I_ucomisd: case I_comisd: { E a = rd(d, 8), c = rd(s, 8); flags(Fl::Fcmp, {a, c}); return true; }
      case I_andps: case I_andpd: case I_pand: if (d.isReg() && d.reg.cls == RC::Mmx) return false; return bits(Op::And);
      case I_andnps: case I_andnpd: case I_pandn: if (d.isReg() && d.reg.cls == RC::Mmx) return false; return bits(Op::And, true);
      case I_orps: case I_orpd: case I_por: if (d.isReg() && d.reg.cls == RC::Mmx) return false; return bits(Op::Or);
      case I_xorps: case I_xorpd: case I_pxor: case I_vpxord: case I_vpxorq: if (d.isReg() && d.reg.cls == RC::Mmx) return false; return bits(Op::Xor);
      case I_pmovmskb: if (s.isReg() && s.reg.cls == RC::Mmx) return false; wr(d, f.zx(f.intrin(s.size == 32 ? "_mm256_movemask_epi8" : "_mm_movemask_epi8", 4, {rd(s)}), d.size)); return true;
      case I_movmskps: wr(d, f.zx(f.intrin("_mm_movemask_ps", 4, {rd(s)}), d.size)); return true;
      case I_movmskpd: wr(d, f.zx(f.intrin("_mm_movemask_pd", 4, {rd(s)}), d.size)); return true;
      case I_ptest: {
        E a = rd(d), c = rd(s);
        E e = f.un(Op::Flags, 1, f.intrin("_mm_testz_si128", 4, {a, c}));
        e->aux = (u16)Fl::Bt;  // ZF yerine: aşağıda "sonuç != 0" anlamına çevrilir
        E z = f.un(Op::Flags, 1, f.bin(Op::Eq, 1, f.clone(e->k[0]), f.c(0, 4)));
        z->aux = (u16)Fl::Logic;
        set(kFlagsReg, z);
        return true;
      }
      case I_pextrb: case I_pextrw: case I_pextrd: case I_pextrq: {
        if (s.isReg() && s.reg.cls == RC::Mmx) return false;
        const int z = in.mn == I_pextrb ? 1 : in.mn == I_pextrw ? 2 : in.mn == I_pextrq || in.opsz == 8 ? 8 : 4;
        E v = f.ext(rd(s, 16), ((int)t.imm * z) & 15, z);
        wr(d, d.isMem() ? v : f.zx(v, d.size));
        return true;
      }
      case I_pinsrb: case I_pinsrw: case I_pinsrd: case I_pinsrq: {
        if (d.reg.cls == RC::Mmx) return false;
        const int z = in.mn == I_pinsrb ? 1 : in.mn == I_pinsrw ? 2 : in.mn == I_pinsrq || in.opsz == 8 ? 8 : 4;
        const Operand &v = three ? t : s, &m = in.op[in.nops - 1];
        set(xid(d.reg), f.ins(three ? f.zx(rd(s, 16), xs) : V(xid(d.reg)), rd(v, z), ((int)m.imm * z) & 15));
        return true;
      }
      case I_vbroadcastss: case I_vbroadcastsd: case I_vpbroadcastb: case I_vpbroadcastw: case I_vpbroadcastd: case I_vpbroadcastq: {
        const int z = in.mn == I_vpbroadcastb ? 1 : in.mn == I_vpbroadcastw ? 2 : in.mn == I_vbroadcastss || in.mn == I_vpbroadcastd ? 4 : 8;
        const char* n = in.mn == I_vpbroadcastb ? "set1_epi8" : in.mn == I_vpbroadcastw ? "set1_epi16" : in.mn == I_vpbroadcastd ? "set1_epi32" : in.mn == I_vpbroadcastq ? "set1_epi64x" : z == 4 ? "set1_ps" : "set1_pd";
        wr(d, f.intrin(f.str((d.size == 32 ? "_mm256_" : "_mm_") + std::string(n)), d.size, {rd(s, z)}));
        return true;
      }
      case I_extractps: {
        E v = f.ext(rd(s, 16), ((int)t.imm & 3) * 4, 4);
        wr(d, d.isMem() ? v : f.zx(v, d.size));
        return true;
      }
      case I_insertps: {
        const Operand &a = three && in.nops > 3 ? s : d, &c = three && in.nops > 3 ? t : s;
        const int m = (int)in.op[in.nops - 1].imm & (c.isMem() ? 0x3F : 0xFF);
        wr(d, f.intrin("_mm_insert_ps", 16, {rd(a, 16), c.isMem() ? f.zx(rd(c, 4), 16) : rd(c, 16), f.c((u64)m, 4)}));
        return true;
      }
      case I_blendvps: case I_blendvpd: case I_pblendvb: {
        const char* n = in.mn == I_blendvps ? "blendv_ps" : in.mn == I_blendvpd ? "blendv_pd" : "blendv_epi8";
        const bool v4 = in.nops > 3;
        wr(d, f.intrin(f.str((d.size == 32 ? "_mm256_" : "_mm_") + std::string(n)), d.size, {rd(v4 ? s : d, d.size), rd(v4 ? t : s, d.size), rd(in.op[in.nops - 1], d.size)}));
        return true;
      }
      case I_vpermilps: case I_vpermilpd: {
        const std::string w = d.size == 32 ? "_mm256_permute" : "_mm_permute", k = in.mn == I_vpermilps ? "_ps" : "_pd";
        if (t.isImm()) wr(d, f.intrin(f.str(w + k), d.size, {rd(s, d.size), f.c((u64)t.imm & 0xFF, 4)}));
        else wr(d, f.intrin(f.str(w + "var" + k), d.size, {rd(s, d.size), rd(t, d.size)}));
        return true;
      }
      case I_vpermd: wr(d, f.intrin("_mm256_permutevar8x32_epi32", 32, {rd(t, 32), rd(s, 32)})); return true;
      case I_vpermq: if (!t.isImm()) return false; wr(d, f.intrin("_mm256_permute4x64_epi64", 32, {rd(s, 32), f.c((u64)t.imm & 0xFF, 4)})); return true;
      case I_vperm2f128: case I_vperm2i128: wr(d, f.intrin("_mm256_permute2x128_si256", 32, {rd(s, 32), rd(t, 32), f.c((u64)in.op[3].imm & 0xFF, 4)})); return true;
      case I_vfmadd132ss: case I_vfmadd213ss: case I_vfmadd231ss: case I_vfnmadd132ss: case I_vfnmadd213ss: case I_vfnmadd231ss: case I_vfmsub132ss: case I_vfmsub213ss: case I_vfmsub231ss:
      case I_vfmadd132sd: case I_vfmadd213sd: case I_vfmadd231sd: case I_vfnmadd132sd: case I_vfnmadd213sd: case I_vfnmadd231sd: case I_vfmsub132sd: case I_vfmsub213sd: case I_vfmsub231sd: {
        const std::string n = mnemonicName(in.mn);
        const int z = n.back() == 's' ? 4 : 8;
        const size_t at = n.find_first_of("123");
        E a = f.ext(rd(d, 16), 0, z), x = f.ext(rd(s, 16), 0, z), y = rd(t, z);
        const char o = n[at];  // 132: a = a * y + x   213: a = x * a + y   231: a = x * y + a
        E m1 = o == '1' ? a : x, m2 = o == '2' ? a : y, c = o == '1' ? x : o == '2' ? y : a;
        if (n.starts_with("vfnm")) m1 = f.un(Op::FNeg, z, m1);
        if (n.starts_with("vfmsub")) c = f.un(Op::FNeg, z, c);
        wrLow(in, f.intrin(z == 4 ? "fmaf" : "fma", z, {m1, m2, c}));
        return true;
      }
      case I_vfmadd132ps: case I_vfmadd213ps: case I_vfmadd231ps: case I_vfmadd132pd: case I_vfmadd213pd: case I_vfmadd231pd: {
        const std::string n = mnemonicName(in.mn);
        const char o = n[n.find_first_of("123")];
        const int z = d.size;
        E a = rd(d, z), x = rd(s, z), y = rd(t, z);
        E m1 = o == '1' ? a : x, m2 = o == '2' ? a : y, c = o == '1' ? x : o == '2' ? y : a;
        wr(d, f.intrin(f.str(std::string(z == 32 ? "_mm256" : "_mm") + "_fmadd_" + n.substr(n.size() - 2)), z, {m1, m2, c}));
        return true;
      }
      case I_vextractf128: case I_vextracti128: wr(d, f.ext(rd(s, 32), t.imm & 1 ? 16 : 0, 16)); return true;
      case I_vinsertf128: case I_vinserti128: set(xid(d.reg), f.ins(rd(s, 32), rd(t, 16), in.op[3].imm & 1 ? 16 : 0)); return true;
      case I_cmpss: case I_cmpsd: {
        if (in.nops < 3) return false;
        const int z = in.mn == I_cmpss ? 4 : 8;
        E a = f.ext(rd(three && in.nops > 3 ? s : d, 16), 0, z), c = rd(three && in.nops > 3 ? t : s, z);
        E r = nullptr;
        switch (in.op[in.nops - 1].imm & 7) {
          case 0: r = f.bin(Op::FEq, 1, a, c); break;
          case 1: r = f.bin(Op::FLt, 1, a, c); break;
          case 2: r = f.bin(Op::FLe, 1, a, c); break;
          case 4: r = f.bin(Op::FNe, 1, a, c); break;
          case 5: r = f.un(Op::LNot, 1, f.bin(Op::FLt, 1, a, c)); break;
          case 6: r = f.un(Op::LNot, 1, f.bin(Op::FLe, 1, a, c)); break;
          default: return false;
        }
        wrLow(in, f.un(Op::Neg, z, f.zx(r, z)));
        return true;
      }
      default: break;
    }
    const Packed* p = packedOf(in.mn);
    if (!p || (d.isReg() && !d.isXmm()) || (s.isReg() && s.reg.cls == RC::Mmx)) return false;
    // Yarım genişlikte yazan dönüşümler (cvttpd2dq): üst yarı sıfırlanır, sonuç yine 16 baytlıktır
    const int z = d.isXmm() ? std::max<int>(16, d.size) : d.size;
    if (z > 32 || s.size > 32) return false;
    const char* name = z == 32 || (p->form == 'u' && s.size == 32) ? f.str("_mm256" + std::string(p->name + 3)) : p->name;
    E r = nullptr;
    switch (p->form) {
      case 'b': r = f.intrin(name, z, {rd(three ? s : d, z), rd(three ? t : s, z)}); break;
      case 'u': r = f.intrin(name, z, {s.isMem() ? f.zx(rd(s), std::max<int>(16, s.size)) : rd(s, std::max<int>(16, s.size))}); break;
      case 'i': r = f.intrin(name, z, {rd(three && in.nops > 3 ? s : d, z), rd(three && in.nops > 3 ? t : s, z), f.c((u64)in.op[in.nops - 1].imm, 4)}); break;
      case 'v': r = f.intrin(name, z, {rd(s, z), f.c((u64)t.imm & 0xFF, 4)}); break;
      case 's': {
        const Operand &a = in.nops == 3 ? s : d, &n = in.nops == 3 ? t : s;
        if (n.isImm()) r = f.intrin(name, z, {rd(a, z), f.c((u64)n.imm & 0xFF, 4)});
        else {  // _mm_sll_epi32: sayaç xmm'de
          std::string v(name);
          size_t k = v.find("li_");
          if (k == v.npos) k = v.find("ai_");
          if (k != v.npos) v.erase(k + 1, 1);
          r = f.intrin(f.str(v), z, {rd(a, z), rd(n, 16)});
        }
        break;
      }
      default: return false;
    }
    wr(d, r);
    return true;
  }

  bool run() {
    const Function& F = f.F;
    // Fonksiyon ymm kullanıyorsa xmm değişkenleri 32 baytlık tutulur
    size_t n = 0;
    for (auto& bk : F.blocks) {
      n += bk.insns;
      Insn in;
      for (u64 a = bk.start; a < bk.end && P.decode(a, in); a = in.next())
        for (int i = 0; i < in.nops; i++)
          if (in.op[i].isReg()) xs = std::max(xs, in.op[i].reg.cls == RC::Ymm ? 32 : in.op[i].reg.cls == RC::Zmm ? 64 : 0);
    }
    if (n > 60000) {
      *err = std::format("fonksiyon çok büyük ({} komut)", n);
      return false;
    }
    initRegs(f, xs);
    viaReg = importCalls(P, F);
    f.bl.resize(F.blocks.size());
    std::vector<int> depth(F.blocks.size(), -100);
    std::vector<u8> past(F.blocks.size(), 0);  // blok girişinde: önünde çağrı var
    std::vector<std::vector<u8>> left(F.blocks.size());  // blok girişinde yığında duran, henüz atılmamış dword'ler (pend)
    entries();
    std::vector<int> work{0};
    depth[0] = 0;
    // Go: yığın büyütme ve yazma engeli yolları hiç, hata verip duran denetimler birebir çeviride yazılır
    const std::vector<u8> path = go::paths(P, F);
    auto drop = [&](u32 k) { return path[k] == go::Hidden || (path[k] == go::Check && !f.exact); };
    std::vector<u8> cut(F.blocks.size(), 0);  // dallarından biri yazılmıyor
    for (size_t i = 0; i < F.blocks.size(); i++) {
      if (path[i] == go::Check) f.checks += !f.exact;
      if (drop((u32)i)) continue;
      Block& nb = f.bl[i];
      nb.va = F.blocks[i].start;
      for (u32 s : F.blocks[i].succ)
        if (drop(s)) cut[i] = 1;
        else nb.succ.push_back((int)s);
      for (u32 s : F.blocks[i].pred)
        if (!drop(s)) nb.pred.push_back((int)s);
    }
    while (!work.empty()) {
      int bi = work.back();
      work.pop_back();
      const nester::Block& src = F.blocks[(size_t)bi];
      b = &f.bl[(size_t)bi];
      fp = depth[(size_t)bi], called = past[(size_t)bi], late = 0;
      dirDown = !enter.empty() && enter[(size_t)bi].down;
      entry = enter.empty() ? 0 : enter[(size_t)bi].entry;
      dead = false;
      pushRun = 0;
      pend = left[(size_t)bi];  // önceki blokta itilenler: "koşul ? a : b" argümanlı çağrılar
      pushed.clear();
      slots.clear();
      half = {};
      blockEnd = src.end;
      if (F.go && !bi) {
        va = src.start;
        set(go::kG, f.intrin("getg", ps, {}));
        set(31, f.c(0, xs));
      }
      Insn in;
      b->term = b->succ.empty() ? Term::Stop : Term::Goto;
      for (u64 a = src.start; a < src.end; a = in.next()) {
        va = a;
        if (!P.decode(a, in)) break;
        const bool last = in.next() >= src.end;
        b->tva = a;
        if (in.flow == Flow::CondJump && cut[(size_t)bi]) break;
        if (in.flow == Flow::CondJump) {
          E c;
          if (in.mn == I_jcc) {
            c = cond(in.cc);
          } else {
            const int cs = in.adsz;
            if (in.mn != I_jcxz) set(RCX, f.zx(f.bin(Op::Sub, cs, gpr(RCX, cs), f.c(1, cs)), ps));
            c = f.bin(in.mn == I_jcxz ? Op::Eq : Op::Ne, 1, gpr(RCX, cs), f.c(0, cs));
            if (in.mn == I_loope || in.mn == I_loopne) c = f.bin(Op::LAnd, 1, c, cond(in.mn == I_loope ? 4 : 5));
          }
          b->cond = c;
          if (b->succ.size() == 2) {
            b->term = Term::If;
          } else if (b->succ.size() == 1) {
            // Dallardan biri fonksiyon dışına (kuyruk çağrısı) gidiyor: yeni blok açılır
            u64 t = in.target();
            bool sameBoth = f.bl[(size_t)b->succ[0]].va == t && in.next() == t;
            if (sameBoth) { b->term = Term::Goto; b->cond = nullptr; break; }
            Block extra;
            extra.va = extra.tva = in.va;
            extra.pred = {bi};
            int keep = b->succ[0];
            int id = (int)f.bl.size();
            f.bl.push_back(std::move(extra));
            b = &f.bl[(size_t)bi];
            b->term = Term::If;
            b->succ = {id, keep};
            depth.push_back(fp);
            Block* save = b;
            b = &f.bl[(size_t)id];
            b->term = Term::Stop;
            Insn j = in;
            j.mn = I_jmp, j.flow = Flow::Jump;
            tailCall(j);
            b = save;
          } else {
            b->term = Term::Stop;
          }
          break;
        }
        if (in.flow == Flow::Jump) {
          if (!last) break;
          int sw = -1;
          for (size_t k = 0; k < F.switches.size(); k++)
            if (F.switches[k].jump == a) sw = (int)k;
          if (sw >= 0) {
            b->term = Term::Switch;
            b->sw = sw;
            b->cond = rd(in.op[0]);
            const SwitchTable& tb = F.switches[(size_t)sw];
            std::unordered_map<u64, int> at;
            for (size_t k = 0; k < b->succ.size(); k++) at[f.bl[(size_t)b->succ[k]].va] = (int)k;
            for (size_t k = 0; k < tb.targets.size(); k++)
              if (auto it = at.find(tb.targets[k]); it != at.end()) b->cases.push_back({tb.low + (i64)k, it->second});
            break;
          }
          if (!b->succ.empty()) { b->term = Term::Goto; break; }
          tailCall(in);
          break;
        }
        if (in.flow != Flow::Next) slots.clear();
        if (in.flow == Flow::Call) {
          call(in, false);
          entry &= ~(gprBit(RAX) | gprBit(RCX) | gprBit(RDX));
          if (dead && b->succ.empty()) break;
          dead = false;
          continue;
        }
        if (in.flow == Flow::Ret) {
          b->term = Term::Ret;
          b->cond = retValue();
          break;
        }
        touchSlots(in);
        insn(in);
        const RegEffects fx = regEffects(in, x64);
        late = (late & ~fx.read) | fx.write;
        if (!x64) track(in);
        if (in.flow == Flow::Halt && !last) { dead = false; continue; }  // istisna işleyicisi buradan sürdürüyor
        if (in.flow == Flow::Halt || (dead && b->succ.empty())) break;
      }
      // Blok ortasında başka fonksiyona akış (ardıl yok, son komut düz): kuyruk çağrısı
      if (!dead && b->term == Term::Stop && b->succ.empty() && fallsInto(P, F, src, in)) tailCall(in);
      for (int s : f.bl[(size_t)bi].succ)
        if (s < (int)depth.size() && depth[(size_t)s] == -100) {
          depth[(size_t)s] = fp, past[(size_t)s] = called, left[(size_t)s] = pend, std::replace_if(left[(size_t)s].begin(), left[(size_t)s].end(), [](u8 k) { return k > 1; }, (u8)1), work.push_back(s);
        }
    }
    return true;
  }

  void tailCall(const Insn& in) {
    b->term = Term::Stop;
    bool did = call(in, true);
    if (!did) { b->term = Term::Ret; b->cond = retValue(); return; }
    const bool noret = f.calls.back()->sig.noreturn;
    if (noret) { b->term = Term::Stop; return; }
    b->term = Term::Ret;
    b->cond = retValue();
  }
};

bool lift(Func& f, std::string& err) {
  Lifter l(f, err);
  return l.run();
}

struct InsnLifter::Impl {
  Func f;
  std::string err;
  Lifter l;
  Block b;
  Impl(const Program& p, const Signatures& s, const ClassMap* c, const Function& fn, int xs) : f(p, s, c, fn), l(f, err) {
    initRegs(f, xs);
    l.xs = xs, l.b = &b;
  }
  void start(u64 va, int fp) {
    b.st.clear(), b.va = va;
    l.va = va, l.fp = fp, l.dirDown = false, l.entry = 0, l.dead = false, l.half = {}, l.pushRun = 0, l.pushed.clear(), l.pend.clear(), l.slots.clear();
  }
};
InsnLifter::InsnLifter(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, int xs) : p_(std::make_unique<Impl>(p, s, c, f, xs)) {}
InsnLifter::~InsnLifter() = default;
Func& InsnLifter::func() { return p_->f; }
void InsnLifter::teach(u64 func, const Signature& s) { p_->l.taught[func] = s; }
std::vector<Stmt*> InsnLifter::insn(const Insn& in, int& fp, bool& dead) {
  Impl& i = *p_;
  i.start(in.va, fp);
  i.l.insn(in);
  fp = i.l.fp, dead = i.l.dead;
  return std::move(i.b.st);
}
bool InsnLifter::call(const Insn& in, bool tail, std::vector<std::optional<i64>> pushed, int& fp, std::vector<Stmt*>& st, bool& dead) {
  Impl& i = *p_;
  i.start(in.va, fp);
  i.l.pushRun = (int)pushed.size(), i.l.pushed = std::move(pushed);
  const bool did = i.l.call(in, tail);
  fp = i.l.fp, dead = i.l.dead;
  st = std::move(i.b.st);
  return did;
}

}  // namespace nester::ir
