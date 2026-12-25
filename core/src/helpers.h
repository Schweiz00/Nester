// Derleyicinin araya eklediği yardımcı çağrılar: decompiler bunları gösterge değil, gürültü olarak görür.
#pragma once
#include "nester/program.h"

namespace nester {

enum class Helper : u8 {
  None,
  Nop,            // etkisiz: güvenlik çerezi denetimi, CFG denetimi, JMC
  Chkstk,         // büyük yığın ayırma
  GuardDispatch,  // hedefi rax'te olan CFG çağrısı
  SehProlog,      // x86: __SEH_prolog4, _EH_prolog3...
  SehEpilog,
  GoStack,    // Go: runtime.morestack: yığını büyütüp fonksiyonu baştan çalıştırır
  GoBarrier,  // Go: çöp toplayıcının yazma engeli
  GoCheck,    // Go: sınır denetimi tutmadı, program hata verip durur
  GoZero,     // Go: runtime.duffzero'nun ortasına çağrı: rdi'den başlayarak helperSize() bayt sıfırlar
  GoCopy,     // Go: runtime.duffcopy: rsi -> rdi
  Ftol,           // x86: st0 -> edx:eax
  LDiv, LRem, LMul, ULDiv, ULRem, LShl, LShr, ULShr,  // x86: 64 bit aritmetik
  LDivRem, ULDivRem,  // x86: __alldvrm / __aulldvrm: bölüm edx:eax, kalan ebx:ecx
  LToD, ULToD,        // x86: _ltod3 / _ultod3: edx:ecx -> xmm0
  DToL, DToUL, DToUI,  // x86: _dtol3 / _dtoul3 / _dtoui3: xmm0 -> edx:eax ya da eax
  Math,                // xmm0 (ve xmm1) alıp xmm0 döndüren matematik fonksiyonu: __libm_sse2_*; hangisi olduğu mathName()'de
  MathSt,              // x86: st0 (ve st1) alıp st0 döndüren: _CIsin, _CIpow
  EhProlog,            // x86: _EH_prolog: istisna kaydını ve ebp çerçevesini kurar, esp 16 iner
};

// Hedefi yazmaçta tutulan içe aktarma çağrıları: "mov esi, [GetTickCount]" ... "call esi". Komut adresi -> imports indeksi
std::unordered_map<u64, i32> importCalls(const Program& p, const Function& f);

Helper classifyHelper(const Program& p, u64 func, i32 import, const x86::Insn& call);
// Blok bitince denetim başka bir fonksiyonun başına akıyorsa true: in, oraya giden sanal bir "jmp" olur
bool fallsInto(const Program& p, const Function& f, const Block& b, x86::Insn& in);
// x86: çağrının ardından itilenleri atan "add esp, N"in N'si; araya yığına dokunmayan komutlar girebilir. Yoksa -1
i32 cleanedAfter(const Program& p, const x86::Insn& call, u64 end);
// Math ve MathSt yardımcısının C'deki adı: "sqrt", "pow"...
const char* mathName(const Program& p, u64 func, i32 import = -1);
bool mathTwoArgs(const char* name);

// Adı bilinmeyen yardımcıları gövdesinden ve emülatörde deneyerek davranışından tanır; Function::helper'ı doldurur
void findHelpers(Program& p);

// Yığın taşması ve geçersiz bellek erişimi dahil her donanım istisnasını yakalar; dönüş: istisna kodu ya da 0
unsigned long guardedCall(void (*fn)(void*), void* a);

// x86: içe aktarılan fonksiyonun yığından attığı bayt (imzasından ya da adının süsünden); bilinmiyorsa -1
i32 stackBytes(const Import& m);

}  // namespace nester
