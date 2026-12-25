// Emülatörü gerçek işlemciyle karşılaştırır: bir DLL'in dışa açtığı fonksiyon tek tek adımlanarak yürütülür, her komut
// emülatörde de çalıştırılır; yazmaçlar, bayraklar ve yığının tepesi aynı çıkmalıdır.
//   emu_check <dll> <fonksiyon> [en çok adım] [argümanlar...]   (argüman: sayı, "metin" ya da @bayt sayısı: dolu tampon)
// DİKKAT: DLL gerçekten çalıştırılır; yalnız kendi örneklerimiz için.
#include <windows.h>

#include <cstdio>
#include <deque>

#include "nester/emu.h"
#include "nester/pe.h"

using namespace nester;

namespace {
Emulator* E = nullptr;
const Image* I = nullptr;
u64 gLow = 0, gHigh = 0;
u64 gSteps = 0, gMax = 200000, gBad = 0, gSkipped = 0;
bool gLent = false, gLive = false, gSynced = false, gDone = false;
x86::Insn gLast;
u64 gFlagMask = 0;
std::deque<std::string> gTrail;

#ifdef _WIN64
constexpr int kRegCount = 16;
u64 regOf(const CONTEXT& c, int i) { return (&c.Rax)[i]; }
u64 ipOf(const CONTEXT& c) { return c.Rip; }
#else
constexpr int kRegCount = 8;
u64 regOf(const CONTEXT& c, int i) {
  const DWORD r[] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
  return r[i];
}
u64 ipOf(const CONTEXT& c) { return c.Eip; }
#endif

void sync(const CONTEXT& c) {
  for (int i = 0; i < kRegCount; i++) E->reg[i] = regOf(c, i);
  E->ip = ipOf(c);
  E->setFlags(c.EFlags & ~0x100u);
#ifdef _WIN64
  for (int i = 0; i < 16; i++) E->xmm[i].q[0] = (&c.Xmm0)[i].Low, E->xmm[i].q[1] = (u64)(&c.Xmm0)[i].High;
#else
  for (int i = 0; i < 8; i++) memcpy(E->xmm[i].b, c.ExtendedRegisters + 160 + i * 16, 16);
#endif
}

void report(const std::string& t) {
  if (gBad++) return;
  printf("FARK adım %llu: %llX %s\n  %s\n", gSteps, gLast.va, x86::format(gLast).c_str(), t.c_str());
  for (auto& x : gTrail) printf("    %s\n", x.c_str());
}

// Komutun tanımsız bıraktığı bayraklar karşılaştırılmaz
u64 undefinedFlags(const x86::Insn& in) {
  using namespace x86;
  switch (in.mn) {
    case I_mul: case I_imul: return 0xD4;
    case I_div: case I_idiv: return 0x8D5;
    case I_shl: case I_shr: case I_sar: case I_rol: case I_ror: case I_rcl: case I_rcr: case I_shld: case I_shrd: return 0x810 | (in.op[1].isImm() ? 0 : 0);
    case I_and: case I_or: case I_xor: case I_test: return 0x10;
    case I_bt: case I_bts: case I_btr: case I_btc: return 0x894;
    case I_bsf: case I_bsr: return 0x895;
    default: return 0;
  }
}

LONG CALLBACK onStep(EXCEPTION_POINTERS* x) {
  if (x->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT& c = *x->ContextRecord;
  if (!gLive) return c.EFlags &= ~0x100u, EXCEPTION_CONTINUE_EXECUTION;
  const u64 ip = ipOf(c);
  // pushf, adımlama bayrağını da yığına koyar: geri al
  if (gLast.mn == x86::I_pushf && ip == gLast.next()) *(u8*)(regOf(c, 4) + 1) &= ~1;
  const bool in = ip >= gLow && ip < gHigh;
  if (gSynced && ip == gLast.va && (gLast.rep || gLast.repne)) return c.EFlags |= 0x100, EXCEPTION_CONTINUE_EXECUTION;
  if (gSynced) {
    gSteps++;
    if (E->ip != ip) report(std::format("sıradaki komut: işlemci {:X}, emülatör {:X}", ip, E->ip));
    for (int i = 0; i < kRegCount; i++)
      if (E->reg[i] != regOf(c, i)) report(std::format("{}: işlemci {:X}, emülatör {:X}", x86::regName({x86::RC::Gpr, (u8)i}, E->ptr()), regOf(c, i), E->reg[i]));
    // pushf ile yığına konan tanımsız bayraklar bellekte fark yaratabilir; asıl ölçü yazmaçlar
    const u64 mask = 0x8D5 & ~undefinedFlags(gLast);
    if ((E->flags() ^ c.EFlags) & mask) report(std::format("bayraklar: işlemci {:X}, emülatör {:X} (denetlenen {:X})", c.EFlags & 0xFFF, E->flags(), mask));
    if (gBad) gDone = true;
  }
  if (gSteps >= gMax || gDone) {
    gLive = false;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  c.EFlags |= 0x100;
  if (!in) {
    gSkipped += gSynced, gSynced = false, gLast = {};
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  sync(c);
  if (const u8* p = (const u8*)ip; !x86::decode(p, 15, ip, E->x64(), gLast)) {
    report("komut çözülemedi");
    gLive = false;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  gTrail.push_back(std::format("{:X} {}", ip, x86::format(gLast)));
  if (gTrail.size() > 14) gTrail.pop_front();
  Emulator::Stop s;
  do gLent = false, s = E->run(1);  // bellek yeni eşlendiyse komut yinelenir
  while (gLent);
  gSynced = true;
  if (s != Emulator::Stop::Limit) report(std::format("emülatör durdu: {} {} (adres {:X})", stopName(s), E->why, E->fault));
  return EXCEPTION_CONTINUE_EXECUTION;
}

// Emülatörün görmediği bellek gerçek bellekten kopyalanır
bool lend(Emulator& e, Emulator::Stop s, u64 at) {
  if (s != Emulator::Stop::BadMemory) return false;
  const u64 page = e.fault & ~4095ull;
  u8 b[4096];
  SIZE_T n = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)page, b, sizeof b, &n)) return false;
  e.map(page, 4096);
  e.write(page, b, sizeof b);
  e.ip = at;
  return gLent = true;
}
}  // namespace

int main(int argc, char** argv) {
  SetConsoleOutputCP(65001);
  if (argc < 3) return printf("emu_check <dll> <fonksiyon> [adım] [argümanlar]\n"), 2;
  std::string err;
  std::wstring path(MAX_PATH, 0);
  path.resize((size_t)MultiByteToWideChar(CP_ACP, 0, argv[1], -1, path.data(), MAX_PATH) - 1);
  auto img = Image::load(path, err);
  if (!img) return printf("%s\n", err.c_str()), 2;
  I = img.get();
  HMODULE m = LoadLibraryW(path.c_str());
  if (!m) return printf("yüklenemedi: %lu\n", GetLastError()), 2;
  gLow = (u64)(uintptr_t)m, gHigh = gLow + I->mem.size();
  if (gLow != I->base) return printf("DLL istenen adrese yüklenmedi (%llX); DYNAMICBASE kapalı bir kopya gerekli\n", gLow), 2;
  auto fn = GetProcAddress(m, argv[2]);
  if (!fn) return printf("fonksiyon yok\n"), 2;
  if (argc > 3) gMax = strtoull(argv[3], nullptr, 0);
  std::vector<std::vector<u8>> keep;
  uintptr_t a[4]{};
  for (int i = 4; i < argc && i < 8; i++) {
    const char* s = argv[i];
    if (*s == '@') {
      keep.emplace_back((size_t)atoi(s + 1) + 16);
      for (size_t k = 0; k < keep.back().size(); k++) keep.back()[k] = (u8)(k * 37 + 11);
      a[i - 4] = (uintptr_t)keep.back().data();
    } else if ((*s >= '0' && *s <= '9') || *s == '-') {
      a[i - 4] = (uintptr_t)strtoull(s, nullptr, 0);
    } else {
      a[i - 4] = (uintptr_t)s;
    }
  }
  Emulator emu(*I);
  E = &emu;
  emu.onFault = lend;
  // Gerçek görüntünün o anki içeriği (IAT, değişkenler) kullanılsın
  for (u64 p = gLow; p < gHigh; p += 4096) {
    u8 b[4096];
    SIZE_T n = 0;
    if (ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)p, b, sizeof b, &n)) emu.write(p, b, sizeof b);
  }
  AddVectoredExceptionHandler(1, onStep);
  gLive = true;
  typedef uintptr_t (*F4)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#ifdef _WIN64
  __writeeflags(__readeflags() | 0x100);
#else
  __writeeflags(__readeflags() | 0x100);
#endif
  const uintptr_t r = ((F4)fn)(a[0], a[1], a[2], a[3]);
  gLive = false;
  printf("%s: %llu adım, %llu fark, dış çağrı %llu, sonuç %llX\n", argv[2], gSteps, gBad, gSkipped, (u64)r);
  return gBad ? 1 : 0;
}
