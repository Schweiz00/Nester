// Go derleyicisinin kuralları: yazmaçların görevi, kaynakta bulunmayan (derleyicinin eklediği) yollar, tip kayıtları
#pragma once
#include "helpers.h"
#include "nester/debuginfo.h"
#include "nester/decompiler.h"
#include "nester/toolchain.h"

namespace nester::go {

// Parametreler ve sonuçlar aynı sırayla dağıtılır; tamsayılar ve ondalıklar ayrı sayılır
inline constexpr int kInt[9] = {x86::RAX, x86::RBX, x86::RCX, x86::RDI, x86::RSI, 8, 9, 10, 11};
inline constexpr int kFloats = 15;                 // xmm0..xmm14; xmm15 her zaman sıfırdır
inline constexpr int kCtx = x86::RDX, kG = 14;     // kapanışın (closure) nesnesi; çalışan goroutine
inline constexpr x86::RegSet kVol = 0x7FFFBFCF;    // rsp, rbp, r14 ve xmm15 dışındaki hiçbir yazmaç çağrıdan sağ çıkmaz
inline constexpr x86::RegSet kIntSet = 0xFCB;      // kInt
inline constexpr x86::RegSet kFltSet = 0x7FFF0000;
inline int intIndex(int reg) {
  for (int i = 0; i < 9; i++)
    if (kInt[i] == reg) return i;
  return -1;
}

// Function::go, yardımcılar, arayüz tablolarının adları, tipler
void mark(Program& p);
Helper helperOf(const Program& p, u64 func);  // adı fonksiyon tablosunda olmayan giriş noktaları da (duffzero'nun ortası)
u32 duffBytes(const Program& p, u64 func);    // GoZero / GoCopy: işlenen bayt

// Blokların görevi: Hidden hiç girilmez (yığın büyütme, çöp toplayıcının yazma engeli), Check yalnız hata verip durur
enum Path : u8 { Normal, Hidden, Check };
std::vector<u8> paths(const Program& p, const Function& f);

// Yığın büyütülmeden önce saklanan yazmaçlar: fonksiyonun yazmaçtaki parametreleri, bildirim sırasıyla.
// Fonksiyonda böyle bir yol yoksa false (küçük fonksiyonlar)
struct Spill {
  i32 at = 0;  // girişteki [sp + at]
  u8 reg = 0;  // 0-15, 16-31: xmm
  u8 size = 8;
};
bool spills(const Program& p, const Function& f, const std::vector<u8>& paths, std::vector<Spill>& out);

// Derleyicinin yığın dökümleri için bıraktığı parametre kaydı: tek yazmaca sığan parçalar, bildirim sırasıyla.
// all: kayıt tam (10 parçadan sonrası yazılmaz). Kayıt yoksa false
struct Piece {
  i32 off = 0;  // parametre alanındaki yeri: yığında geçiyorsa girişteki [sp + 8 + off], yazmaçtaysa saklama yeri
  u8 size = 8;
  u8 no = 0, part = 0, parts = 0;  // ParamInfo'daki gibi
  bool dict = false;               // tür parametrelerinin sözlüğü: kaynakta yazmayan parametre
};
bool pieces(const Program& p, u64 func, std::vector<Piece>& out, bool& all);
// Tip kaydını parametre alıp o tipten yer ayıran (ya da haritadaki yerini veren) çalışma zamanı fonksiyonları: kaydın
// parametre sırası, yoksa -1. pointerTo: bu tipi (map: haritanın değerini) gösteren göstericinin kodu ve adı
int typeArg(const Program& p, u64 func, bool& map);
std::pair<std::string, std::string> pointerTo(const Program& p, u64 type, bool map);
// "pkg.(*T).M" -> "T*"; tipi bilinmiyorsa boş
std::string receiverOf(const Program& p, u64 func);

// Tipi kayıtlardan bilinen metodun imzası; yoksa false
// "test byte ptr [x], al" boş gösterici denetimidir; al'nin değeri önemsizdir
inline x86::RegEffects effects(const x86::Insn& in) {
  x86::RegEffects e = x86::regEffects(in, true);
  if (in.mn == x86::I_test && in.op[0].isMem() && in.op[0].size == 1 && in.op[1].isGpr() && in.op[1].reg.idx == x86::RAX && !(in.op[0].base.cls == x86::RC::Gpr && in.op[0].base.idx == x86::RAX) && !(in.op[0].index.cls == x86::RC::Gpr && in.op[0].index.idx == x86::RAX))
    e.read &= ~x86::gprBit(x86::RAX);
  return e;
}
bool methodSignature(const Program& p, u64 func, Signature& g);
// "func (*os.File) Write([]uint8) (int, error)"; bilinmiyorsa boş
std::string prototype(const Program& p, u64 func);

}  // namespace nester::go
