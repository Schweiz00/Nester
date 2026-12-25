// Komut tabloları. Intel el kitabındaki opcode haritasının metin hâli; program açılırken
// bir kez ayrıştırılıp küçük yapılara çevrilir (bkz. x86_decode.cpp, Tables).
//
// İşlenen kodları: <tür><boyut>
//   E  modrm r/m (GPR veya bellek)   G  modrm.reg GPR      Z  opcode'un alt 3 biti GPR
//   B  VEX.vvvv GPR                  R  modrm r/m, yalnız yazmaç
//   V  modrm.reg XMM   W  modrm r/m XMM/bellek   U  W ama yalnız yazmaç   H  VEX.vvvv XMM   L  imm[7:4] XMM
//   P  modrm.reg MMX   N  modrm r/m MMX/bellek   M  yalnız bellek   T  VSIB bellek
//   I  anlık değer     Is işaret genişletilen imm8    J  göreli dal   A  uzak adres   O  mutlak adres
//   K  maske: Kg (reg) Kr (r/m) Kv (vvvv)   S/C/D  segment, kontrol, debug yazmacı   X/Y  [rsi] / [rdi]
// Boyutlar: b1 w2 d4 q8 o16 x=vektör h=vektör/2 f=/4 e=/8 v=2,4,8 z=2,4 y=4,8 n=yerel t=10
//           i=yazmaç4/bellek2  j=yazmaç4/bellek1  m=yazmaç v/bellek2  p=uzak işaretçi  2=32 bayt  0=boyutsuz
// Ekler: !d varsayılan 64 bit  !f zorunlu 64 bit  !i 64 bitte geçersiz  ~2/~3 aynı komutun VEX biçimi 2/3 işlenenli
// '|' ile ayrılan seçenekler sırasıyla öneksiz, 66, F3, F2.
#pragma once

namespace nester::x86::tbl {

static const char* const kOneByte[256] = {
    /*00*/ "add Eb,Gb", "add Ev,Gv", "add Gb,Eb", "add Gv,Ev", "add AL,Ib", "add AX,Iz", "push ES!i", "pop ES!i",
    /*08*/ "or Eb,Gb", "or Ev,Gv", "or Gb,Eb", "or Gv,Ev", "or AL,Ib", "or AX,Iz", "push CS!i", "",
    /*10*/ "adc Eb,Gb", "adc Ev,Gv", "adc Gb,Eb", "adc Gv,Ev", "adc AL,Ib", "adc AX,Iz", "push SS!i", "pop SS!i",
    /*18*/ "sbb Eb,Gb", "sbb Ev,Gv", "sbb Gb,Eb", "sbb Gv,Ev", "sbb AL,Ib", "sbb AX,Iz", "push DS!i", "pop DS!i",
    /*20*/ "and Eb,Gb", "and Ev,Gv", "and Gb,Eb", "and Gv,Ev", "and AL,Ib", "and AX,Iz", "", "daa!i",
    /*28*/ "sub Eb,Gb", "sub Ev,Gv", "sub Gb,Eb", "sub Gv,Ev", "sub AL,Ib", "sub AX,Iz", "", "das!i",
    /*30*/ "xor Eb,Gb", "xor Ev,Gv", "xor Gb,Eb", "xor Gv,Ev", "xor AL,Ib", "xor AX,Iz", "", "aaa!i",
    /*38*/ "cmp Eb,Gb", "cmp Ev,Gv", "cmp Gb,Eb", "cmp Gv,Ev", "cmp AL,Ib", "cmp AX,Iz", "", "aas!i",
    /*40*/ "inc Zv!i", "inc Zv!i", "inc Zv!i", "inc Zv!i", "inc Zv!i", "inc Zv!i", "inc Zv!i", "inc Zv!i",
    /*48*/ "dec Zv!i", "dec Zv!i", "dec Zv!i", "dec Zv!i", "dec Zv!i", "dec Zv!i", "dec Zv!i", "dec Zv!i",
    /*50*/ "push Zv!d", "push Zv!d", "push Zv!d", "push Zv!d", "push Zv!d", "push Zv!d", "push Zv!d", "push Zv!d",
    /*58*/ "pop Zv!d", "pop Zv!d", "pop Zv!d", "pop Zv!d", "pop Zv!d", "pop Zv!d", "pop Zv!d", "pop Zv!d",
    /*60*/ "pusha!i", "popa!i", "bound Gv,M0!i", "", "", "", "", "",
    /*68*/ "push Iz!d", "imul Gv,Ev,Iz", "push Is!d", "imul Gv,Ev,Is", "ins Yb,DX", "ins Yz,DX", "outs DX,Xb", "outs DX,Xz",
    /*70*/ "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f",
    /*78*/ "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f", "jcc Jb!f",
    /*80*/ "#1 Eb,Ib", "#1 Ev,Iz", "#1 Eb,Ib!i", "#1 Ev,Is", "test Eb,Gb", "test Ev,Gv", "xchg Eb,Gb", "xchg Ev,Gv",
    /*88*/ "mov Eb,Gb", "mov Ev,Gv", "mov Gb,Eb", "mov Gv,Ev", "mov Em,Sw", "lea Gv,M0", "mov Sw,Ew", "#1a",
    /*90*/ "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX", "xchg Zv,AX",
    /*98*/ "cbw", "cwd", "callf Ap!i", "wait", "pushf!d", "popf!d", "sahf", "lahf",
    /*A0*/ "mov AL,Ob", "mov AX,Ov", "mov Ob,AL", "mov Ov,AX", "movs Yb,Xb", "movs Yv,Xv", "cmps Xb,Yb", "cmps Xv,Yv",
    /*A8*/ "test AL,Ib", "test AX,Iz", "stos Yb,AL", "stos Yv,AX", "lods AL,Xb", "lods AX,Xv", "scas AL,Yb", "scas AX,Yv",
    /*B0*/ "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib",
    /*B8*/ "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv",
    /*C0*/ "#2 Eb,Ib", "#2 Ev,Ib", "ret Iw!f", "ret!f", "les Gz,Mp!i", "lds Gz,Mp!i", "#11 Eb,Ib", "#11 Ev,Iz",
    /*C8*/ "enter Iw,Ib!d", "leave!d", "retf Iw", "retf", "int3", "int Ib", "into!i", "iret",
    /*D0*/ "#2 Eb,I1", "#2 Ev,I1", "#2 Eb,CL", "#2 Ev,CL", "aam Ib!i", "aad Ib!i", "salc!i", "xlat",
    /*D8*/ "", "", "", "", "", "", "", "",  // x87: ayrı ele alınır
    /*E0*/ "loopne Jb!f", "loope Jb!f", "loop Jb!f", "jcxz Jb!f", "in AL,Ib", "in AZ,Ib", "out Ib,AL", "out Ib,AZ",
    /*E8*/ "call Jz!f", "jmp Jz!f", "jmpf Ap!i", "jmp Jb!f", "in AL,DX", "in AZ,DX", "out DX,AL", "out DX,AZ",
    /*F0*/ "", "int1", "", "", "hlt", "cmc", "#3b", "#3v",
    /*F8*/ "clc", "stc", "cli", "sti", "cld", "std", "#4", "#5",
};

struct Group {
  const char* name;
  const char* s[8];
};
// Boş olmayan 1, 2 ve 11 numaralı gruplar işlenenlerini çağıran tablodan alır.
static const Group kGroups[] = {
    {"1", {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"}},
    {"2", {"rol", "ror", "rcl", "rcr", "shl", "shr", "shl", "sar"}},
    {"11", {"mov", "", "", "", "", "", "", ""}},
    {"1a", {"pop Ev!d", "", "", "", "", "", "", ""}},
    {"3b", {"test Eb,Ib", "test Eb,Ib", "not Eb", "neg Eb", "mul Eb", "imul Eb", "div Eb", "idiv Eb"}},
    {"3v", {"test Ev,Iz", "test Ev,Iz", "not Ev", "neg Ev", "mul Ev", "imul Ev", "div Ev", "idiv Ev"}},
    {"4", {"inc Eb", "dec Eb", "", "", "", "", "", ""}},
    {"5", {"inc Ev", "dec Ev", "call Ev!f", "callf Mp", "jmp Ev!f", "jmpf Mp", "push Ev!d", ""}},
    {"6", {"sldt Em", "str Em", "lldt Ew", "ltr Ew", "verr Ew", "verw Ew", "", ""}},
    {"8", {"", "", "", "", "bt Ev,Ib", "bts Ev,Ib", "btr Ev,Ib", "btc Ev,Ib"}},
    {"12", {"", "", "psrlw Nq,Ib|psrlw Ux,Ib", "", "psraw Nq,Ib|psraw Ux,Ib", "", "psllw Nq,Ib|psllw Ux,Ib", ""}},
    {"13", {"", "", "psrld Nq,Ib|psrld Ux,Ib", "", "psrad Nq,Ib|psrad Ux,Ib", "", "pslld Nq,Ib|pslld Ux,Ib", ""}},
    {"14", {"", "", "psrlq Nq,Ib|psrlq Ux,Ib", "|psrldq Ux,Ib", "", "", "psllq Nq,Ib|psllq Ux,Ib", "|pslldq Ux,Ib"}},
    {"16", {"prefetchnta Mb", "prefetcht0 Mb", "prefetcht1 Mb", "prefetcht2 Mb", "nop Ev", "nop Ev", "nop Ev", "nop Ev"}},
    {"P", {"prefetch Mb", "prefetchw Mb", "prefetchwt1 Mb", "prefetch Mb", "prefetch Mb", "prefetch Mb", "prefetch Mb", "prefetch Mb"}},
};

static const char* const kTwoByte[256] = {
    /*00*/ "#6", "#7", "lar Gv,Ew", "lsl Gv,Ew", "", "syscall", "clts", "sysret",
    /*08*/ "invd", "wbinvd|wbinvd|wbnoinvd|wbinvd", "", "ud2", "", "#P", "femms", "",
    /*10*/ "movups Vx,Wx~2|movupd Vx,Wx~2|movss Vd,Wd|movsd Vq,Wq",
    /*11*/ "movups Wx,Vx~2|movupd Wx,Vx~2|movss Wd,Vd|movsd Wq,Vq",
    /*12*/ "movlps Vq,Wq|movlpd Vq,Mq|movsldup Vx,Wx~2|movddup Vo,Wq",
    /*13*/ "movlps Mq,Vq~2|movlpd Mq,Vq~2",
    /*14*/ "unpcklps Vx,Wx~3|unpcklpd Vx,Wx~3",
    /*15*/ "unpckhps Vx,Wx~3|unpckhpd Vx,Wx~3",
    /*16*/ "movhps Vq,Wq|movhpd Vq,Mq|movshdup Vx,Wx~2|",
    /*17*/ "movhps Mq,Vq~2|movhpd Mq,Vq~2",
    /*18*/ "#16", "nop Ev", "nop Ev", "nop Ev", "nop Ev", "nop Ev", "nop Ev", "nop Ev",
    /*20*/ "mov Rn,Cn", "mov Rn,Dn", "mov Cn,Rn", "mov Dn,Rn", "", "", "", "",
    /*28*/ "movaps Vx,Wx~2|movapd Vx,Wx~2",
    /*29*/ "movaps Wx,Vx~2|movapd Wx,Vx~2",
    /*2A*/ "cvtpi2ps Vq,Nq|cvtpi2pd Vo,Nq|cvtsi2ss Vd,Ey~3|cvtsi2sd Vq,Ey~3",
    /*2B*/ "movntps Mx,Vx~2|movntpd Mx,Vx~2",
    /*2C*/ "cvttps2pi Pq,Wq|cvttpd2pi Pq,Wo|cvttss2si Gy,Wd~2|cvttsd2si Gy,Wq~2",
    /*2D*/ "cvtps2pi Pq,Wq|cvtpd2pi Pq,Wo|cvtss2si Gy,Wd~2|cvtsd2si Gy,Wq~2",
    /*2E*/ "ucomiss Vd,Wd~2|ucomisd Vq,Wq~2",
    /*2F*/ "comiss Vd,Wd~2|comisd Vq,Wq~2",
    /*30*/ "wrmsr", "rdtsc", "rdmsr", "rdpmc", "sysenter", "sysexit", "", "getsec",
    /*38*/ "", "", "", "", "", "", "", "",
    /*40*/ "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev",
    /*48*/ "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev", "cmovcc Gv,Ev",
    /*50*/ "movmskps Gd,Ux~2|movmskpd Gd,Ux~2",
    /*51*/ "sqrtps Vx,Wx~2|sqrtpd Vx,Wx~2|sqrtss Vd,Wd~3|sqrtsd Vq,Wq~3",
    /*52*/ "rsqrtps Vx,Wx~2||rsqrtss Vd,Wd~3|",
    /*53*/ "rcpps Vx,Wx~2||rcpss Vd,Wd~3|",
    /*54*/ "andps Vx,Wx~3|andpd Vx,Wx~3",
    /*55*/ "andnps Vx,Wx~3|andnpd Vx,Wx~3",
    /*56*/ "orps Vx,Wx~3|orpd Vx,Wx~3",
    /*57*/ "xorps Vx,Wx~3|xorpd Vx,Wx~3",
    /*58*/ "addps Vx,Wx~3|addpd Vx,Wx~3|addss Vd,Wd~3|addsd Vq,Wq~3",
    /*59*/ "mulps Vx,Wx~3|mulpd Vx,Wx~3|mulss Vd,Wd~3|mulsd Vq,Wq~3",
    /*5A*/ "cvtps2pd Vx,Wh~2|cvtpd2ps Vh,Wx~2|cvtss2sd Vq,Wd~3|cvtsd2ss Vd,Wq~3",
    /*5B*/ "cvtdq2ps Vx,Wx~2|cvtps2dq Vx,Wx~2|cvttps2dq Vx,Wx~2|",
    /*5C*/ "subps Vx,Wx~3|subpd Vx,Wx~3|subss Vd,Wd~3|subsd Vq,Wq~3",
    /*5D*/ "minps Vx,Wx~3|minpd Vx,Wx~3|minss Vd,Wd~3|minsd Vq,Wq~3",
    /*5E*/ "divps Vx,Wx~3|divpd Vx,Wx~3|divss Vd,Wd~3|divsd Vq,Wq~3",
    /*5F*/ "maxps Vx,Wx~3|maxpd Vx,Wx~3|maxss Vd,Wd~3|maxsd Vq,Wq~3",
    /*60*/ "punpcklbw Pq,Nd|punpcklbw Vx,Wx~3", "punpcklwd Pq,Nd|punpcklwd Vx,Wx~3", "punpckldq Pq,Nd|punpckldq Vx,Wx~3",
    /*63*/ "packsswb Pq,Nq|packsswb Vx,Wx~3", "pcmpgtb Pq,Nq|pcmpgtb Vx,Wx~3", "pcmpgtw Pq,Nq|pcmpgtw Vx,Wx~3",
    /*66*/ "pcmpgtd Pq,Nq|pcmpgtd Vx,Wx~3", "packuswb Pq,Nq|packuswb Vx,Wx~3",
    /*68*/ "punpckhbw Pq,Nq|punpckhbw Vx,Wx~3", "punpckhwd Pq,Nq|punpckhwd Vx,Wx~3", "punpckhdq Pq,Nq|punpckhdq Vx,Wx~3",
    /*6B*/ "packssdw Pq,Nq|packssdw Vx,Wx~3", "|punpcklqdq Vx,Wx~3", "|punpckhqdq Vx,Wx~3",
    /*6E*/ "movd Pq,Ey|movd Vo,Ey~2",
    /*6F*/ "movq Pq,Nq|movdqa Vx,Wx~2|movdqu Vx,Wx~2|",
    /*70*/ "pshufw Pq,Nq,Ib|pshufd Vx,Wx,Ib~2|pshufhw Vx,Wx,Ib~2|pshuflw Vx,Wx,Ib~2",
    /*71*/ "#12", "#13", "#14",
    /*74*/ "pcmpeqb Pq,Nq|pcmpeqb Vx,Wx~3", "pcmpeqw Pq,Nq|pcmpeqw Vx,Wx~3", "pcmpeqd Pq,Nq|pcmpeqd Vx,Wx~3", "emms",
    /*78*/ "vmread En,Gn", "vmwrite Gn,En", "", "",
    /*7C*/ "|haddpd Vx,Wx~3||haddps Vx,Wx~3", "|hsubpd Vx,Wx~3||hsubps Vx,Wx~3",
    /*7E*/ "movd Ey,Pq|movd Ey,Vo~2|movq Vo,Wq~2|",
    /*7F*/ "movq Nq,Pq|movdqa Wx,Vx~2|movdqu Wx,Vx~2|",
    /*80*/ "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f",
    /*88*/ "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f", "jcc Jz!f",
    /*90*/ "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb",
    /*98*/ "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb", "setcc Eb",
    /*A0*/ "push FS!d", "pop FS!d", "cpuid", "bt Ev,Gv", "shld Ev,Gv,Ib", "shld Ev,Gv,CL", "", "",
    /*A8*/ "push GS!d", "pop GS!d", "rsm", "bts Ev,Gv", "shrd Ev,Gv,Ib", "shrd Ev,Gv,CL", "#15", "imul Gv,Ev",
    /*B0*/ "cmpxchg Eb,Gb", "cmpxchg Ev,Gv", "lss Gv,Mp", "btr Ev,Gv", "lfs Gv,Mp", "lgs Gv,Mp", "movzx Gv,Eb", "movzx Gv,Ew",
    /*B8*/ "||popcnt Gv,Ev|", "ud1 Gv,Ev", "#8", "btc Ev,Gv",
    /*BC*/ "bsf Gv,Ev|bsf Gv,Ev|tzcnt Gv,Ev|bsf Gv,Ev", "bsr Gv,Ev|bsr Gv,Ev|lzcnt Gv,Ev|bsr Gv,Ev", "movsx Gv,Eb", "movsx Gv,Ew",
    /*C0*/ "xadd Eb,Gb", "xadd Ev,Gv",
    /*C2*/ "cmpps Vx,Wx,Ib~3|cmppd Vx,Wx,Ib~3|cmpss Vd,Wd,Ib~3|cmpsd Vq,Wq,Ib~3", "movnti My,Gy",
    /*C4*/ "pinsrw Pq,Ei,Ib|pinsrw Vo,Ei,Ib~3", "pextrw Gd,Nq,Ib|pextrw Gd,Uo,Ib~2", "shufps Vx,Wx,Ib~3|shufpd Vx,Wx,Ib~3", "#9",
    /*C8*/ "bswap Zv", "bswap Zv", "bswap Zv", "bswap Zv", "bswap Zv", "bswap Zv", "bswap Zv", "bswap Zv",
    /*D0*/ "|addsubpd Vx,Wx~3||addsubps Vx,Wx~3", "psrlw Pq,Nq|psrlw Vx,Wo~3", "psrld Pq,Nq|psrld Vx,Wo~3", "psrlq Pq,Nq|psrlq Vx,Wo~3",
    /*D4*/ "paddq Pq,Nq|paddq Vx,Wx~3", "pmullw Pq,Nq|pmullw Vx,Wx~3", "|movq Wq,Vo~2|movq2dq Vo,Nq|movdq2q Pq,Uq", "pmovmskb Gd,Nq|pmovmskb Gd,Ux~2",
    /*D8*/ "psubusb Pq,Nq|psubusb Vx,Wx~3", "psubusw Pq,Nq|psubusw Vx,Wx~3", "pminub Pq,Nq|pminub Vx,Wx~3", "pand Pq,Nq|pand Vx,Wx~3",
    /*DC*/ "paddusb Pq,Nq|paddusb Vx,Wx~3", "paddusw Pq,Nq|paddusw Vx,Wx~3", "pmaxub Pq,Nq|pmaxub Vx,Wx~3", "pandn Pq,Nq|pandn Vx,Wx~3",
    /*E0*/ "pavgb Pq,Nq|pavgb Vx,Wx~3", "psraw Pq,Nq|psraw Vx,Wo~3", "psrad Pq,Nq|psrad Vx,Wo~3", "pavgw Pq,Nq|pavgw Vx,Wx~3",
    /*E4*/ "pmulhuw Pq,Nq|pmulhuw Vx,Wx~3", "pmulhw Pq,Nq|pmulhw Vx,Wx~3", "|cvttpd2dq Vh,Wx~2|cvtdq2pd Vx,Wh~2|cvtpd2dq Vh,Wx~2", "movntq Mq,Pq|movntdq Mx,Vx~2",
    /*E8*/ "psubsb Pq,Nq|psubsb Vx,Wx~3", "psubsw Pq,Nq|psubsw Vx,Wx~3", "pminsw Pq,Nq|pminsw Vx,Wx~3", "por Pq,Nq|por Vx,Wx~3",
    /*EC*/ "paddsb Pq,Nq|paddsb Vx,Wx~3", "paddsw Pq,Nq|paddsw Vx,Wx~3", "pmaxsw Pq,Nq|pmaxsw Vx,Wx~3", "pxor Pq,Nq|pxor Vx,Wx~3",
    /*F0*/ "|||lddqu Vx,Mx~2", "psllw Pq,Nq|psllw Vx,Wo~3", "pslld Pq,Nq|pslld Vx,Wo~3", "psllq Pq,Nq|psllq Vx,Wo~3",
    /*F4*/ "pmuludq Pq,Nq|pmuludq Vx,Wx~3", "pmaddwd Pq,Nq|pmaddwd Vx,Wx~3", "psadbw Pq,Nq|psadbw Vx,Wx~3", "maskmovq Pq,Nq|maskmovdqu Vo,Uo~2",
    /*F8*/ "psubb Pq,Nq|psubb Vx,Wx~3", "psubw Pq,Nq|psubw Vx,Wx~3", "psubd Pq,Nq|psubd Vx,Wx~3", "psubq Pq,Nq|psubq Vx,Wx~3",
    /*FC*/ "paddb Pq,Nq|paddb Vx,Wx~3", "paddw Pq,Nq|paddw Vx,Wx~3", "paddd Pq,Nq|paddd Vx,Wx~3", "ud0 Gv,Ev",
};

// 0F 38 ve 0F 3A haritaları: "opcode tanım"
static const char* const k0F38 = R"(
00 pshufb Pq,Nq|pshufb Vx,Wx~3
01 phaddw Pq,Nq|phaddw Vx,Wx~3
02 phaddd Pq,Nq|phaddd Vx,Wx~3
03 phaddsw Pq,Nq|phaddsw Vx,Wx~3
04 pmaddubsw Pq,Nq|pmaddubsw Vx,Wx~3
05 phsubw Pq,Nq|phsubw Vx,Wx~3
06 phsubd Pq,Nq|phsubd Vx,Wx~3
07 phsubsw Pq,Nq|phsubsw Vx,Wx~3
08 psignb Pq,Nq|psignb Vx,Wx~3
09 psignw Pq,Nq|psignw Vx,Wx~3
0A psignd Pq,Nq|psignd Vx,Wx~3
0B pmulhrsw Pq,Nq|pmulhrsw Vx,Wx~3
10 |pblendvb Vo,Wo,X0
14 |blendvps Vo,Wo,X0
15 |blendvpd Vo,Wo,X0
17 |ptest Vx,Wx~2
1C pabsb Pq,Nq|pabsb Vx,Wx~2
1D pabsw Pq,Nq|pabsw Vx,Wx~2
1E pabsd Pq,Nq|pabsd Vx,Wx~2
20 |pmovsxbw Vx,Wh~2
21 |pmovsxbd Vx,Wf~2
22 |pmovsxbq Vx,We~2
23 |pmovsxwd Vx,Wh~2
24 |pmovsxwq Vx,Wf~2
25 |pmovsxdq Vx,Wh~2
28 |pmuldq Vx,Wx~3
29 |pcmpeqq Vx,Wx~3
2A |movntdqa Vx,Mx~2
2B |packusdw Vx,Wx~3
30 |pmovzxbw Vx,Wh~2
31 |pmovzxbd Vx,Wf~2
32 |pmovzxbq Vx,We~2
33 |pmovzxwd Vx,Wh~2
34 |pmovzxwq Vx,Wf~2
35 |pmovzxdq Vx,Wh~2
37 |pcmpgtq Vx,Wx~3
38 |pminsb Vx,Wx~3
39 |pminsd Vx,Wx~3
3A |pminuw Vx,Wx~3
3B |pminud Vx,Wx~3
3C |pmaxsb Vx,Wx~3
3D |pmaxsd Vx,Wx~3
3E |pmaxuw Vx,Wx~3
3F |pmaxud Vx,Wx~3
40 |pmulld Vx,Wx~3
41 |phminposuw Vo,Wo~2
80 |invept Gn,Mo
81 |invvpid Gn,Mo
82 |invpcid Gn,Mo
C8 sha1nexte Vo,Wo|
C9 sha1msg1 Vo,Wo|
CA sha1msg2 Vo,Wo|
CB sha256rnds2 Vo,Wo,X0|
CC sha256msg1 Vo,Wo|
CD sha256msg2 Vo,Wo|
CF |gf2p8mulb Vx,Wx~3
DB |aesimc Vo,Wo~2
DC |aesenc Vx,Wx~3
DD |aesenclast Vx,Wx~3
DE |aesdec Vx,Wx~3
DF |aesdeclast Vx,Wx~3
F0 movbe Gv,Mv|movbe Gv,Mv||crc32 Gy,Eb
F1 movbe Mv,Gv|movbe Mv,Gv||crc32 Gy,Ev
F5 |wrussd My,Gy
F6 wrssd My,Gy|adcx Gy,Ey|adox Gy,Ey|
F8 |movdir64b Gn,M0|enqcmds Gn,M0|enqcmd Gn,M0
F9 movdiri My,Gy|
)";

static const char* const k0F3A = R"(
08 |roundps Vx,Wx,Ib~2
09 |roundpd Vx,Wx,Ib~2
0A |roundss Vd,Wd,Ib~3
0B |roundsd Vq,Wq,Ib~3
0C |blendps Vx,Wx,Ib~3
0D |blendpd Vx,Wx,Ib~3
0E |pblendw Vx,Wx,Ib~3
0F palignr Pq,Nq,Ib|palignr Vx,Wx,Ib~3
14 |pextrb Ej,Vo,Ib~2
15 |pextrw Ei,Vo,Ib~2
16 |pextrd Ey,Vo,Ib~2
17 |extractps Ed,Vo,Ib~2
20 |pinsrb Vo,Ej,Ib~3
21 |insertps Vo,Wd,Ib~3
22 |pinsrd Vo,Ey,Ib~3
40 |dpps Vx,Wx,Ib~3
41 |dppd Vo,Wo,Ib~3
42 |mpsadbw Vx,Wx,Ib~3
44 |pclmulqdq Vx,Wx,Ib~3
60 |pcmpestrm Vo,Wo,Ib~2
61 |pcmpestri Vo,Wo,Ib~2
62 |pcmpistrm Vo,Wo,Ib~2
63 |pcmpistri Vo,Wo,Ib~2
CC sha1rnds4 Vo,Wo,Ib|
CE |gf2p8affineqb Vx,Wx,Ib~3
CF |gf2p8affineinvqb Vx,Wx,Ib~3
DF |aeskeygenassist Vo,Wo,Ib~2
)";

// Yalnızca VEX: "harita.önek.opcode[/reg][.W0|.W1][.L0|.L1][.R|.M] tanım"; {a|b} = W0/W1 eki
static const char* const kVex = R"(
1.F3.10.R vmovss Vo,Ho,Ud
1.F3.10.M vmovss Vd,Wd
1.F2.10.R vmovsd Vo,Ho,Uq
1.F2.10.M vmovsd Vq,Wq
1.F3.11.R vmovss Uo,Ho,Vd
1.F3.11.M vmovss Wd,Vd
1.F2.11.R vmovsd Uo,Ho,Vq
1.F2.11.M vmovsd Wq,Vq
1.NP.12.R vmovhlps Vo,Ho,Uo
1.NP.12.M vmovlps Vo,Ho,Mq
1.66.12.M vmovlpd Vo,Ho,Mq
1.F2.12.L0 vmovddup Vo,Wq
1.F2.12.L1 vmovddup Vx,Wx
1.NP.16.R vmovlhps Vo,Ho,Uo
1.NP.16.M vmovhps Vo,Ho,Mq
1.66.16.M vmovhpd Vo,Ho,Mq
1.NP.41.L1 kand{w|q} Kgq,Kvq,Krq
1.66.41.L1 kand{b|d} Kgq,Kvq,Krq
1.NP.42.L1 kandn{w|q} Kgq,Kvq,Krq
1.66.42.L1 kandn{b|d} Kgq,Kvq,Krq
1.NP.44.L0 knot{w|q} Kgq,Krq
1.66.44.L0 knot{b|d} Kgq,Krq
1.NP.45.L1 kor{w|q} Kgq,Kvq,Krq
1.66.45.L1 kor{b|d} Kgq,Kvq,Krq
1.NP.46.L1 kxnor{w|q} Kgq,Kvq,Krq
1.66.46.L1 kxnor{b|d} Kgq,Kvq,Krq
1.NP.47.L1 kxor{w|q} Kgq,Kvq,Krq
1.66.47.L1 kxor{b|d} Kgq,Kvq,Krq
1.NP.4A.L1 kadd{w|q} Kgq,Kvq,Krq
1.66.4A.L1 kadd{b|d} Kgq,Kvq,Krq
1.NP.4B.L1 kunpck{wd|dq} Kgq,Kvq,Krq
1.66.4B.L1.W0 kunpckbw Kgq,Kvq,Krq
1.NP.90.L0.W0 kmovw Kgq,Krw
1.NP.90.L0.W1 kmovq Kgq,Krq
1.66.90.L0.W0 kmovb Kgq,Krb
1.66.90.L0.W1 kmovd Kgq,Krd
1.NP.91.L0.W0 kmovw Krw,Kgq
1.NP.91.L0.W1 kmovq Krq,Kgq
1.66.91.L0.W0 kmovb Krb,Kgq
1.66.91.L0.W1 kmovd Krd,Kgq
1.NP.92.L0.W0 kmovw Kgq,Rd
1.66.92.L0.W0 kmovb Kgq,Rd
1.F2.92.L0.W0 kmovd Kgq,Rd
1.F2.92.L0.W1 kmovq Kgq,Rq
1.NP.93.L0.W0 kmovw Gd,Krq
1.66.93.L0.W0 kmovb Gd,Krq
1.F2.93.L0.W0 kmovd Gd,Krq
1.F2.93.L0.W1 kmovq Gq,Krq
1.NP.98.L0 kortest{w|q} Kgq,Krq
1.66.98.L0 kortest{b|d} Kgq,Krq
1.NP.99.L0 ktest{w|q} Kgq,Krq
1.66.99.L0 ktest{b|d} Kgq,Krq
1.66.71/2 vpsrlw Hx,Ux,Ib
1.66.71/4 vpsraw Hx,Ux,Ib
1.66.71/6 vpsllw Hx,Ux,Ib
1.66.72/2 vpsrld Hx,Ux,Ib
1.66.72/4 vpsrad Hx,Ux,Ib
1.66.72/6 vpslld Hx,Ux,Ib
1.66.73/2 vpsrlq Hx,Ux,Ib
1.66.73/3 vpsrldq Hx,Ux,Ib
1.66.73/6 vpsllq Hx,Ux,Ib
1.66.73/7 vpslldq Hx,Ux,Ib
1.NP.77.L0 vzeroupper
1.NP.77.L1 vzeroall
1.NP.AE/2.M vldmxcsr Md
1.NP.AE/3.M vstmxcsr Md
2.66.0C vpermilps Vx,Hx,Wx
2.66.0D vpermilpd Vx,Hx,Wx
2.66.0E vtestps Vx,Wx
2.66.0F vtestpd Vx,Wx
2.66.13 vcvtph2ps Vx,Wh
2.66.16.L1 vpermps Vx,Hx,Wx
2.66.18 vbroadcastss Vx,Wd
2.66.19.L1 vbroadcastsd Vx,Wq
2.66.1A.L1.M vbroadcastf128 Vx,Mo
2.66.2C.M vmaskmovps Vx,Hx,Mx
2.66.2D.M vmaskmovpd Vx,Hx,Mx
2.66.2E.M vmaskmovps Mx,Hx,Vx
2.66.2F.M vmaskmovpd Mx,Hx,Vx
2.66.36.L1 vpermd Vx,Hx,Wx
2.66.45 vpsrlv{d|q} Vx,Hx,Wx
2.66.46.W0 vpsravd Vx,Hx,Wx
2.66.47 vpsllv{d|q} Vx,Hx,Wx
2.66.50.W0 vpdpbusd Vx,Hx,Wx
2.66.51.W0 vpdpbusds Vx,Hx,Wx
2.66.52.W0 vpdpwssd Vx,Hx,Wx
2.66.53.W0 vpdpwssds Vx,Hx,Wx
2.66.58 vpbroadcastd Vx,Wd
2.66.59 vpbroadcastq Vx,Wq
2.66.5A.L1.M vbroadcasti128 Vx,Mo
2.66.78 vpbroadcastb Vx,Wb
2.66.79 vpbroadcastw Vx,Ww
2.66.8C.M vpmaskmov{d|q} Vx,Hx,Mx
2.66.8E.M vpmaskmov{d|q} Mx,Hx,Vx
2.66.90.W0 vpgatherdd Vx,Tx,Hx
2.66.90.W1 vpgatherdq Vx,Th,Hx
2.66.91.W0 vpgatherqd Vh,Tx,Hh
2.66.91.W1 vpgatherqq Vx,Tx,Hx
2.66.92.W0 vgatherdps Vx,Tx,Hx
2.66.92.W1 vgatherdpd Vx,Th,Hx
2.66.93.W0 vgatherqps Vh,Tx,Hh
2.66.93.W1 vgatherqpd Vx,Tx,Hx
2.NP.F2 andn Gy,By,Ey
2.NP.F3/1 blsr By,Ey
2.NP.F3/2 blsmsk By,Ey
2.NP.F3/3 blsi By,Ey
2.NP.F5 bzhi Gy,Ey,By
2.F3.F5 pext Gy,By,Ey
2.F2.F5 pdep Gy,By,Ey
2.F2.F6 mulx Gy,By,Ey
2.NP.F7 bextr Gy,Ey,By
2.66.F7 shlx Gy,Ey,By
2.F3.F7 sarx Gy,Ey,By
2.F2.F7 shrx Gy,Ey,By
3.66.00.L1.W1 vpermq Vx,Wx,Ib
3.66.01.L1.W1 vpermpd Vx,Wx,Ib
3.66.02 vpblendd Vx,Hx,Wx,Ib
3.66.04 vpermilps Vx,Wx,Ib
3.66.05 vpermilpd Vx,Wx,Ib
3.66.06.L1 vperm2f128 Vx,Hx,Wx,Ib
3.66.18.L1 vinsertf128 Vx,Hx,Wo,Ib
3.66.19.L1 vextractf128 Wo,Vx,Ib
3.66.1D vcvtps2ph Wh,Vx,Ib
3.66.38.L1 vinserti128 Vx,Hx,Wo,Ib
3.66.39.L1 vextracti128 Wo,Vx,Ib
3.66.46.L1 vperm2i128 Vx,Hx,Wx,Ib
3.66.4A vblendvps Vx,Hx,Wx,Lx
3.66.4B vblendvpd Vx,Hx,Wx,Lx
3.66.4C vpblendvb Vx,Hx,Wx,Lx
3.66.30.L0 kshiftr{b|w} Kgq,Krq,Ib
3.66.31.L0 kshiftr{d|q} Kgq,Krq,Ib
3.66.32.L0 kshiftl{b|w} Kgq,Krq,Ib
3.66.33.L0 kshiftl{d|q} Kgq,Krq,Ib
3.F2.F0 rorx Gy,Ey,Ib
)";

// Yalnızca EVEX (AVX-512). Burada olmayanlar VEX/SSE tablosundan türetilir.
static const char* const kEvex = R"(
1.66.6F vmovdqa{32|64} Vx,Wx
1.F3.6F vmovdqu{32|64} Vx,Wx
1.F2.6F vmovdqu{8|16} Vx,Wx
1.66.7F vmovdqa{32|64} Wx,Vx
1.F3.7F vmovdqu{32|64} Wx,Vx
1.F2.7F vmovdqu{8|16} Wx,Vx
1.66.EF vpxor{d|q} Vx,Hx,Wx
1.66.EB vpor{d|q} Vx,Hx,Wx
1.66.DB vpand{d|q} Vx,Hx,Wx
1.66.DF vpandn{d|q} Vx,Hx,Wx
1.66.72/0 vpror{d|q} Hx,Wx,Ib
1.66.72/1 vprol{d|q} Hx,Wx,Ib
1.66.71/2 vpsrlw Hx,Wx,Ib
1.66.71/4 vpsraw Hx,Wx,Ib
1.66.71/6 vpsllw Hx,Wx,Ib
1.66.72/2 vpsrld Hx,Wx,Ib
1.66.72/4 vpsra{d|q} Hx,Wx,Ib
1.66.72/6 vpslld Hx,Wx,Ib
1.66.73/2 vpsrlq Hx,Wx,Ib
1.66.73/3 vpsrldq Hx,Wx,Ib
1.66.73/6 vpsllq Hx,Wx,Ib
1.66.73/7 vpslldq Hx,Wx,Ib
1.66.E2 vpsra{d|q} Vx,Hx,Wo
1.66.74 vpcmpeqb Kgq,Hx,Wx
1.66.75 vpcmpeqw Kgq,Hx,Wx
1.66.76 vpcmpeqd Kgq,Hx,Wx
1.66.64 vpcmpgtb Kgq,Hx,Wx
1.66.65 vpcmpgtw Kgq,Hx,Wx
1.66.66 vpcmpgtd Kgq,Hx,Wx
1.NP.C2 vcmpps Kgq,Hx,Wx,Ib
1.66.C2 vcmppd Kgq,Hx,Wx,Ib
1.F3.C2 vcmpss Kgq,Ho,Wd,Ib
1.F2.C2 vcmpsd Kgq,Ho,Wq,Ib
1.NP.5B.W1 vcvtqq2ps Vh,Wx
1.NP.78.W0 vcvttps2udq Vx,Wx
1.NP.78.W1 vcvttpd2udq Vh,Wx
1.66.78.W0 vcvttps2uqq Vx,Wh
1.66.78.W1 vcvttpd2uqq Vx,Wx
1.F3.78 vcvttss2usi Gy,Wd
1.F2.78 vcvttsd2usi Gy,Wq
1.NP.79.W0 vcvtps2udq Vx,Wx
1.NP.79.W1 vcvtpd2udq Vh,Wx
1.66.79.W0 vcvtps2uqq Vx,Wh
1.66.79.W1 vcvtpd2uqq Vx,Wx
1.F3.79 vcvtss2usi Gy,Wd
1.F2.79 vcvtsd2usi Gy,Wq
1.66.7A.W0 vcvttps2qq Vx,Wh
1.66.7A.W1 vcvttpd2qq Vx,Wx
1.F3.7A.W0 vcvtudq2pd Vx,Wh
1.F3.7A.W1 vcvtuqq2pd Vx,Wx
1.F2.7A.W0 vcvtudq2ps Vx,Wx
1.F2.7A.W1 vcvtuqq2ps Vh,Wx
1.66.7B.W0 vcvtps2qq Vx,Wh
1.66.7B.W1 vcvtpd2qq Vx,Wx
1.F3.7B vcvtusi2ss Vo,Ho,Ey
1.F2.7B vcvtusi2sd Vo,Ho,Ey
1.F3.E6.W1 vcvtqq2pd Vx,Wx
2.66.10.W1 vpsrlvw Vx,Hx,Wx
2.66.11.W1 vpsravw Vx,Hx,Wx
2.66.12.W1 vpsllvw Vx,Hx,Wx
2.66.14 vprorv{d|q} Vx,Hx,Wx
2.66.15 vprolv{d|q} Vx,Hx,Wx
2.66.16 vperm{ps|pd} Vx,Hx,Wx
2.66.19.W0 vbroadcastf32x2 Vx,Wq
2.66.19.W1 vbroadcastsd Vx,Wq
2.66.1A.W0 vbroadcastf32x4 Vx,Mo
2.66.1A.W1 vbroadcastf64x2 Vx,Mo
2.66.1B.W0 vbroadcastf32x8 Vx,M2
2.66.1B.W1 vbroadcastf64x4 Vx,M2
2.66.1F.W1 vpabsq Vx,Wx
2.66.26 vptestm{b|w} Kgq,Hx,Wx
2.66.27 vptestm{d|q} Kgq,Hx,Wx
2.F3.26 vptestnm{b|w} Kgq,Hx,Wx
2.F3.27 vptestnm{d|q} Kgq,Hx,Wx
2.F3.28 vpmovm2{b|w} Vx,Krq
2.F3.38 vpmovm2{d|q} Vx,Krq
2.F3.29 vpmov{b|w}2m Kgq,Ux
2.F3.39 vpmov{d|q}2m Kgq,Ux
2.66.29 vpcmpeqq Kgq,Hx,Wx
2.66.37 vpcmpgtq Kgq,Hx,Wx
2.66.2C vscalef{ps|pd} Vx,Hx,Wx
2.66.2D.W0 vscalefss Vo,Ho,Wd
2.66.2D.W1 vscalefsd Vo,Ho,Wq
2.66.36 vperm{d|q} Vx,Hx,Wx
2.66.39 vpmins{d|q} Vx,Hx,Wx
2.66.3B vpminu{d|q} Vx,Hx,Wx
2.66.3D vpmaxs{d|q} Vx,Hx,Wx
2.66.3F vpmaxu{d|q} Vx,Hx,Wx
2.66.40 vpmull{d|q} Vx,Hx,Wx
2.66.42 vgetexp{ps|pd} Vx,Wx
2.66.43.W0 vgetexpss Vo,Ho,Wd
2.66.43.W1 vgetexpsd Vo,Ho,Wq
2.66.44 vplzcnt{d|q} Vx,Wx
2.66.46 vpsrav{d|q} Vx,Hx,Wx
2.66.4C vrcp14{ps|pd} Vx,Wx
2.66.4D.W0 vrcp14ss Vo,Ho,Wd
2.66.4D.W1 vrcp14sd Vo,Ho,Wq
2.66.4E vrsqrt14{ps|pd} Vx,Wx
2.66.4F.W0 vrsqrt14ss Vo,Ho,Wd
2.66.4F.W1 vrsqrt14sd Vo,Ho,Wq
2.66.54 vpopcnt{b|w} Vx,Wx
2.66.55 vpopcnt{d|q} Vx,Wx
2.66.59.W0 vbroadcasti32x2 Vx,Wq
2.66.59.W1 vpbroadcastq Vx,Wq
2.66.5A.W0 vbroadcasti32x4 Vx,Mo
2.66.5A.W1 vbroadcasti64x2 Vx,Mo
2.66.5B.W0 vbroadcasti32x8 Vx,M2
2.66.5B.W1 vbroadcasti64x4 Vx,M2
2.66.62 vpexpand{b|w} Vx,Wx
2.66.63 vpcompress{b|w} Wx,Vx
2.66.64 vpblendm{d|q} Vx,Hx,Wx
2.66.65 vblendm{ps|pd} Vx,Hx,Wx
2.66.66 vpblendm{b|w} Vx,Hx,Wx
2.66.70.W1 vpshldvw Vx,Hx,Wx
2.66.71 vpshldv{d|q} Vx,Hx,Wx
2.66.72.W1 vpshrdvw Vx,Hx,Wx
2.66.73 vpshrdv{d|q} Vx,Hx,Wx
2.66.75 vpermi2{b|w} Vx,Hx,Wx
2.66.76 vpermi2{d|q} Vx,Hx,Wx
2.66.77 vpermi2{ps|pd} Vx,Hx,Wx
2.66.7A vpbroadcastb Vx,Rd
2.66.7B vpbroadcastw Vx,Rd
2.66.7C vpbroadcast{d|q} Vx,Ry
2.66.7D vpermt2{b|w} Vx,Hx,Wx
2.66.7E vpermt2{d|q} Vx,Hx,Wx
2.66.7F vpermt2{ps|pd} Vx,Hx,Wx
2.66.83.W1 vpmultishiftqb Vx,Hx,Wx
2.66.88 vexpand{ps|pd} Vx,Wx
2.66.89 vpexpand{d|q} Vx,Wx
2.66.8A vcompress{ps|pd} Wx,Vx
2.66.8B vpcompress{d|q} Wx,Vx
2.66.8D vperm{b|w} Vx,Hx,Wx
2.66.8F.W0 vpshufbitqmb Kgq,Hx,Wx
2.66.90.W0 vpgatherdd Vx,Tx
2.66.90.W1 vpgatherdq Vx,Th
2.66.91.W0 vpgatherqd Vh,Tx
2.66.91.W1 vpgatherqq Vx,Tx
2.66.92.W0 vgatherdps Vx,Tx
2.66.92.W1 vgatherdpd Vx,Th
2.66.93.W0 vgatherqps Vh,Tx
2.66.93.W1 vgatherqpd Vx,Tx
2.66.A0.W0 vpscatterdd Tx,Vx
2.66.A0.W1 vpscatterdq Th,Vx
2.66.A1.W0 vpscatterqd Tx,Vh
2.66.A1.W1 vpscatterqq Tx,Vx
2.66.A2.W0 vscatterdps Tx,Vx
2.66.A2.W1 vscatterdpd Th,Vx
2.66.A3.W0 vscatterqps Tx,Vh
2.66.A3.W1 vscatterqpd Tx,Vx
2.66.B4.W1 vpmadd52luq Vx,Hx,Wx
2.66.B5.W1 vpmadd52huq Vx,Hx,Wx
2.66.C4 vpconflict{d|q} Vx,Wx
2.F3.10 vpmovuswb Wh,Vx
2.F3.11 vpmovusdb Wf,Vx
2.F3.12 vpmovusqb We,Vx
2.F3.13 vpmovusdw Wh,Vx
2.F3.14 vpmovusqw Wf,Vx
2.F3.15 vpmovusqd Wh,Vx
2.F3.20 vpmovswb Wh,Vx
2.F3.21 vpmovsdb Wf,Vx
2.F3.22 vpmovsqb We,Vx
2.F3.23 vpmovsdw Wh,Vx
2.F3.24 vpmovsqw Wf,Vx
2.F3.25 vpmovsqd Wh,Vx
2.F3.30 vpmovwb Wh,Vx
2.F3.31 vpmovdb Wf,Vx
2.F3.32 vpmovqb We,Vx
2.F3.33 vpmovdw Wh,Vx
2.F3.34 vpmovqw Wf,Vx
2.F3.35 vpmovqd Wh,Vx
2.F3.2A.W1 vpbroadcastmb2q Vx,Krq
2.F3.3A.W0 vpbroadcastmw2d Vx,Krq
3.66.00.W1 vpermq Vx,Wx,Ib
3.66.01.W1 vpermpd Vx,Wx,Ib
3.66.03 valign{d|q} Vx,Hx,Wx,Ib
3.66.08 vrndscaleps Vx,Wx,Ib
3.66.09 vrndscalepd Vx,Wx,Ib
3.66.0A vrndscaless Vo,Ho,Wd,Ib
3.66.0B vrndscalesd Vo,Ho,Wq,Ib
3.66.18.W0 vinsertf32x4 Vx,Hx,Wo,Ib
3.66.18.W1 vinsertf64x2 Vx,Hx,Wo,Ib
3.66.19.W0 vextractf32x4 Wo,Vx,Ib
3.66.19.W1 vextractf64x2 Wo,Vx,Ib
3.66.1A.W0 vinsertf32x8 Vx,Hx,W2,Ib
3.66.1A.W1 vinsertf64x4 Vx,Hx,W2,Ib
3.66.1B.W0 vextractf32x8 W2,Vx,Ib
3.66.1B.W1 vextractf64x4 W2,Vx,Ib
3.66.1E vpcmpu{d|q} Kgq,Hx,Wx,Ib
3.66.1F vpcmp{d|q} Kgq,Hx,Wx,Ib
3.66.23.W0 vshuff32x4 Vx,Hx,Wx,Ib
3.66.23.W1 vshuff64x2 Vx,Hx,Wx,Ib
3.66.25 vpternlog{d|q} Vx,Hx,Wx,Ib
3.66.26 vgetmant{ps|pd} Vx,Wx,Ib
3.66.27.W0 vgetmantss Vo,Ho,Wd,Ib
3.66.27.W1 vgetmantsd Vo,Ho,Wq,Ib
3.66.38.W0 vinserti32x4 Vx,Hx,Wo,Ib
3.66.38.W1 vinserti64x2 Vx,Hx,Wo,Ib
3.66.39.W0 vextracti32x4 Wo,Vx,Ib
3.66.39.W1 vextracti64x2 Wo,Vx,Ib
3.66.3A.W0 vinserti32x8 Vx,Hx,W2,Ib
3.66.3A.W1 vinserti64x4 Vx,Hx,W2,Ib
3.66.3B.W0 vextracti32x8 W2,Vx,Ib
3.66.3B.W1 vextracti64x4 W2,Vx,Ib
3.66.3E vpcmpu{b|w} Kgq,Hx,Wx,Ib
3.66.3F vpcmp{b|w} Kgq,Hx,Wx,Ib
3.66.42.W0 vdbpsadbw Vx,Hx,Wx,Ib
3.66.43.W0 vshufi32x4 Vx,Hx,Wx,Ib
3.66.43.W1 vshufi64x2 Vx,Hx,Wx,Ib
3.66.50 vrange{ps|pd} Vx,Hx,Wx,Ib
3.66.51.W0 vrangess Vo,Ho,Wd,Ib
3.66.51.W1 vrangesd Vo,Ho,Wq,Ib
3.66.54 vfixupimm{ps|pd} Vx,Hx,Wx,Ib
3.66.55.W0 vfixupimmss Vo,Ho,Wd,Ib
3.66.55.W1 vfixupimmsd Vo,Ho,Wq,Ib
3.66.56 vreduce{ps|pd} Vx,Wx,Ib
3.66.57.W0 vreducess Vo,Ho,Wd,Ib
3.66.57.W1 vreducesd Vo,Ho,Wq,Ib
3.66.66 vfpclass{ps|pd} Kgq,Wx,Ib
3.66.67.W0 vfpclassss Kgq,Wd,Ib
3.66.67.W1 vfpclasssd Kgq,Wq,Ib
3.66.70.W1 vpshldw Vx,Hx,Wx,Ib
3.66.71 vpshld{d|q} Vx,Hx,Wx,Ib
3.66.72.W1 vpshrdw Vx,Hx,Wx,Ib
3.66.73 vpshrd{d|q} Vx,Hx,Wx,Ib
)";

// x87: D8..DF. Bellek biçimleri [opcode-D8][reg]
static const char* const kX87Mem[8][8] = {
    {"fadd Md", "fmul Md", "fcom Md", "fcomp Md", "fsub Md", "fsubr Md", "fdiv Md", "fdivr Md"},
    {"fld Md", "", "fst Md", "fstp Md", "fldenv M0", "fldcw Mw", "fnstenv M0", "fnstcw Mw"},
    {"fiadd Md", "fimul Md", "ficom Md", "ficomp Md", "fisub Md", "fisubr Md", "fidiv Md", "fidivr Md"},
    {"fild Md", "fisttp Md", "fist Md", "fistp Md", "", "fld Mt", "", "fstp Mt"},
    {"fadd Mq", "fmul Mq", "fcom Mq", "fcomp Mq", "fsub Mq", "fsubr Mq", "fdiv Mq", "fdivr Mq"},
    {"fld Mq", "fisttp Mq", "fst Mq", "fstp Mq", "frstor M0", "", "fnsave M0", "fnstsw Mw"},
    {"fiadd Mw", "fimul Mw", "ficom Mw", "ficomp Mw", "fisub Mw", "fisubr Mw", "fidiv Mw", "fidivr Mw"},
    {"fild Mw", "fisttp Mw", "fist Mw", "fistp Mw", "fbld Mt", "fild Mq", "fbstp Mt", "fistp Mq"},
};
// Yazmaç biçimleri: T0 = st(0), Ti = st(i)
static const char* const kX87Reg[8][8] = {
    {"fadd T0,Ti", "fmul T0,Ti", "fcom Ti", "fcomp Ti", "fsub T0,Ti", "fsubr T0,Ti", "fdiv T0,Ti", "fdivr T0,Ti"},
    {"fld Ti", "fxch Ti", "", "", "", "", "", ""},
    {"fcmovcc T0,Ti", "fcmovcc T0,Ti", "fcmovcc T0,Ti", "fcmovcc T0,Ti", "", "", "", ""},
    {"fcmovcc T0,Ti", "fcmovcc T0,Ti", "fcmovcc T0,Ti", "fcmovcc T0,Ti", "", "fucomi T0,Ti", "fcomi T0,Ti", ""},
    {"fadd Ti,T0", "fmul Ti,T0", "fcom Ti", "fcomp Ti", "fsubr Ti,T0", "fsub Ti,T0", "fdivr Ti,T0", "fdiv Ti,T0"},
    {"ffree Ti", "fxch Ti", "fst Ti", "fstp Ti", "fucom Ti", "fucomp Ti", "", ""},
    {"faddp Ti,T0", "fmulp Ti,T0", "fcomp Ti", "", "fsubrp Ti,T0", "fsubp Ti,T0", "fdivrp Ti,T0", "fdivp Ti,T0"},
    {"", "", "", "", "", "fucomip T0,Ti", "fcomip T0,Ti", ""},
};
struct X87Fixed {
  unsigned short op;
  const char* s;
};
static const X87Fixed kX87Fixed[] = {
    {0xD9D0, "fnop"},   {0xD9E0, "fchs"},   {0xD9E1, "fabs"},    {0xD9E4, "ftst"},   {0xD9E5, "fxam"},   {0xD9E8, "fld1"},
    {0xD9E9, "fldl2t"}, {0xD9EA, "fldl2e"}, {0xD9EB, "fldpi"},   {0xD9EC, "fldlg2"}, {0xD9ED, "fldln2"}, {0xD9EE, "fldz"},
    {0xD9F0, "f2xm1"},  {0xD9F1, "fyl2x"},  {0xD9F2, "fptan"},   {0xD9F3, "fpatan"}, {0xD9F4, "fxtract"}, {0xD9F5, "fprem1"},
    {0xD9F6, "fdecstp"}, {0xD9F7, "fincstp"}, {0xD9F8, "fprem"}, {0xD9F9, "fyl2xp1"}, {0xD9FA, "fsqrt"}, {0xD9FB, "fsincos"},
    {0xD9FC, "frndint"}, {0xD9FD, "fscale"}, {0xD9FE, "fsin"},   {0xD9FF, "fcos"},   {0xDAE9, "fucompp"}, {0xDBE2, "fnclex"},
    {0xDBE3, "fninit"}, {0xDED9, "fcompp"}, {0xDFE0, "fnstsw AW"},
};

// İlk işleneni yalnızca yazılan komutlar
static const char* const kWriteFirst =
    "mov lea movzx movsx movsxd movbe pop setcc in ins stos movs popcnt lzcnt tzcnt bsf bsr rdrand rdseed rorx sarx shlx "
    "shrx andn bextr bzhi pdep pext blsr blsi blsmsk mulx lar lsl sldt str smsw sgdt sidt stmxcsr fnstcw fnstsw fst fstp "
    "fist fistp fisttp fnstenv fnsave fbstp movaps movups movapd movupd movdqa movdqu movd movq lddqu movntdqa movntps "
    "movntpd movntdq movntq movnti movmskps movmskpd pmovmskb movddup movshdup movsldup cvtps2pd cvtpd2ps cvtdq2ps cvtps2dq "
    "cvttps2dq cvttpd2dq cvtdq2pd cvtpd2dq cvttss2si cvttsd2si cvtss2si cvtsd2si cvttps2pi cvttpd2pi cvtps2pi cvtpd2pi "
    "sqrtps sqrtpd rsqrtps rcpps pshufd pshuflw pshufhw pshufw pabsb pabsw pabsd pmovsxbw pmovsxbd pmovsxbq pmovsxwd "
    "pmovsxwq pmovsxdq pmovzxbw pmovzxbd pmovzxbq pmovzxwd pmovzxwq pmovzxdq pextrb pextrw pextrd extractps aesimc "
    "aeskeygenassist roundps roundpd phminposuw lods movdq2q movq2dq movdiri fxsave xsave xsavec xsaveopt xsaves rdfsbase "
    "rdgsbase rdpid vmread";
// İlk işleneni yazılmayan komutlar
static const char* const kReadFirst =
    "cmp test push call callf jmp jmpf jcc loop loope loopne jcxz bt ucomiss ucomisd comiss comisd ptest vtestps vtestpd nop "
    "prefetch prefetchw prefetchwt1 prefetchnta prefetcht0 prefetcht1 prefetcht2 out outs ldmxcsr lgdt lidt lldt ltr verr "
    "verw lmsw invlpg int ret retf enter fld fild fadd fmul fcom fcomp fsub fsubr fdiv fdivr fiadd fimul ficom ficomp fisub "
    "fisubr fidiv fidivr fldcw fldenv frstor fbld fxrstor xrstor xrstors cmps scas clflush clflushopt clwb ud0 ud1 bound "
    "wrfsbase wrgsbase wrssd wrussd fucom fucomp fucomi fcomi fucomip fcomip ffree aam aad vmptrld vmclear vmxon vmwrite "
    "invept invvpid invpcid mul div idiv maskmovq maskmovdqu pcmpistri pcmpestri pcmpistrm pcmpestrm umonitor cldemote";
// Hem okunup hem yazılan 'v' önekli komutlar (diğer VEX komutları hedefi yalnızca yazar)
static const char* const kVexReadWrite =
    "vpternlogd vpternlogq vpermi2b vpermi2w vpermi2d vpermi2q vpermi2ps vpermi2pd vpermt2b vpermt2w vpermt2d vpermt2q "
    "vpermt2ps vpermt2pd vpdpbusd vpdpbusds vpdpwssd vpdpwssds vpmadd52luq vpmadd52huq vpshldvw vpshldvd vpshldvq vpshrdvw "
    "vpshrdvd vpshrdvq vfixupimmps vfixupimmpd vfixupimmss vfixupimmsd vpgatherdd vpgatherdq vpgatherqd vpgatherqq "
    "vgatherdps vgatherdpd vgatherqps vgatherqpd";

}  // namespace nester::x86::tbl
