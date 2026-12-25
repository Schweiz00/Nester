// Neşter - x64 istisna çerçeveleri: .pdata araması ve RtlVirtualUnwind'in emülatör belleği üzerindeki karşılığı.
#pragma once
#include "nester/emu.h"

namespace nester::seh64 {

constexpr u32 kEHandler = 1, kUHandler = 2, kChain = 4;

struct Function {
  u64 at = 0;  // RUNTIME_FUNCTION kaydının adresi
  u32 begin = 0, end = 0, unwind = 0;
};

// base'de yüklü modülün başlığından istisna dizini (RVA, boy)
bool directory(Emulator& e, u64 base, u32& rva, u32& size);
// İstisna dizininde ip'yi kapsayan kayıt (ikili arama)
bool lookup(Emulator& e, u64 base, u32 rva, u32 size, u64 ip, Function& out);

struct Unwound {
  u64 frame = 0;         // EstablisherFrame
  u64 handler = 0, data = 0;  // dil işleyicisi ve HandlerData (yoksa 0)
};

// c'yi bir çerçeve geri sarar (çağıranın bağlamı olur). type: kEHandler ya da kUHandler. false: unwind bilgisi bozuk
bool unwind(Emulator& e, u64 base, const Function& f, Emulator::Cpu& c, u32 type, Unwound& out);

}  // namespace nester::seh64
