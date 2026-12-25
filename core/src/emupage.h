// Emülatörün iç yapıları (emu.cpp ile emuvec.cpp paylaşır).
#pragma once
#include "nester/emu.h"

namespace nester {

struct Emulator::Page {
  u8 b[4096]{};
  u64 mark[64]{};  // kodun yazdığı baytlar
  u64 seen[64]{};  // kodun okuduğu baytlar (trackReads açıkken)
  bool dirty = false, stack = false;
  u64 code = 0;  // çözülmüş komut bulunan 64 baytlık dilimler
  u32 ver = 0;   // çalıştırılmış kodu değiştikçe artar
  // [at, at + n) baytlarının dilimleri; n en çok 4096
  static u64 lines(size_t at, size_t n) {
    const size_t a = at >> 6, b = (at + n - 1) >> 6;
    return (b - a == 63 ? ~0ull : (1ull << (b - a + 1)) - 1) << a;
  }
};
struct Emulator::Code {
  std::vector<x86::Insn> v;
  Page *p = nullptr, *q = nullptr;  // kodun durduğu sayfalar
  u32 pv = 0, qv = 0;
  bool good() const { return p && p->ver == pv && (!q || q->ver == qv); }
};

// Hızlı yol: tek işlem ve düz akan kod parçası (emufast.cpp)
struct Emulator::Op {
  using Fn = u32 (*)(Emulator&, const Op&);
  Fn fn = nullptr;
  u64 imm = 0;
  i64 disp = 0;
  const x86::Insn* in = nullptr;  // yalnız ağır yoldakilerde
  i32 at = 0, next = 0;           // komutun ve sonrakinin parçanın başına uzaklığı
  u32 k = 0;                      // parçadaki sırası
  u16 d = 0, s = 0, base = 0, index = 0;  // yazmaçların reg'in başına uzaklığı (bayt)
  u8 shift = 0, cc = 0;
  bool narrow = false;            // 32 bit adres
};
struct Emulator::Trace {
  u64 base = 0;
  u32 seen = 0;  // hangi kod sürümünde geçerli olduğu görüldü
  std::vector<Op> ops;
  std::vector<x86::Insn> heavy;
  std::vector<std::pair<Page*, u32>> pages;
  bool good(u32 ver);
};

}  // namespace nester
