// Neşter - emülatör: x86 / x64 kodunu gerçek işlemcide çalıştırmadan, yalıtılmış bir bellekte yürütür.
// Dosyaya, ağa ya da işletim sistemine erişemez; zararlı bir fonksiyon bile güvenle denenebilir.
#pragma once
#include "nester/pe.h"
#include "nester/x86.h"

namespace nester {

class NESTER_API Emulator {
 public:
  enum class Stop : u8 {
    None,
    Return,       // çağrılan fonksiyon döndü
    Limit,        // komut sınırı doldu
    BadCode,      // çözülemeyen komut
    BadMemory,    // eşlenmemiş adrese erişim
    Unsupported,  // emülatörün bilmediği komut
    Divide,       // sıfıra bölme / taşma
    Import,       // karşılığı olmayan API çağrısı
    Halt,         // int3, hlt, ud2...
    User,         // onStep / onImport durdurdu
  };
  union alignas(32) Vec {
    u8 b[32];
    u16 w[16];
    u32 d[8];
    u64 q[4];
    i8 sb[32];
    i16 sw[16];
    i32 sd[8];
    i64 sq[4];
    float f[8];
    double lf[4];
  };

  explicit Emulator(const Image& img);
  ~Emulator();
  Emulator(const Emulator&) = delete;
  Emulator& operator=(const Emulator&) = delete;

  // Yazmaçlar
  u64 reg[16]{};
  u64 ip = 0;
  Vec xmm[16]{};
  u64 mm[8]{};
  double st[8]{};  // st[0] en üst
  int fdepth = 0;
  u16 fcw = 0x027F, fsw = 0;
  u32 mxcsr = 0x1F80;
  bool cf = false, pf = false, af = false, zf = false, sf = false, of = false, df = false;

  bool fast = true;  // false: her komut ağır yoldan (sınama için)
  u64 count = 0;    // yürütülen komut sayısı
  u64 fault = 0;    // hatalı erişimin adresi
  bool faultWrite = false, faultGuard = false;
  i64 clock = 0;    // rdtsc'ye eklenen süre (Sleep gibi)
  u64 last = 0;     // son dallanan komut
  std::string why;  // durma nedeni (Unsupported / Import)

  // Bellek. Görüntüye yazılanlar yalnız emülatörün kopyasını değiştirir.
  bool read(u64 va, void* out, size_t n);
  bool write(u64 va, const void* in, size_t n);
  template <class T>
  T get(u64 va) {
    T v{};
    read(va, &v, sizeof(T));
    return v;
  }
  template <class T>
  bool put(u64 va, T v) {
    return write(va, &v, sizeof(T));
  }
  bool map(u64 va, size_t n);  // sıfırlanmış bellek ekler
  u64 alloc(size_t n);         // boş bir yerden bellek ayırır (sonunda koruma boşluğu kalır)
  bool mapped(u64 va, size_t n = 1);
  std::string readString(u64 va, size_t max = 4096);
  std::wstring readWide(u64 va, size_t max = 4096);

  // Kodun yazdığı bitişik aralıklar (adrese göre sıralı): yalnız görüntüde ve alloc() ile ayrılanlarda
  struct Range {
    u64 va = 0;
    size_t size = 0;
  };
  std::vector<Range> written(bool stackToo = false) const;
  void clearWritten();
  // trackReads açıkken kodun görüntüden okuduğu aralıklar
  bool trackReads = false;
  std::vector<Range> readFromImage() const;
  // İzlenen adreslere (sıralı) yazıldıkça onWatch çağrılır; ip o sırada yazan komutun sonunu gösterir
  std::vector<u64> watch;
  std::function<void(Emulator&, size_t index)> onWatch;

  // fn'i verilen argümanlarla çağırır; cc: 0 cdecl/stdcall/x64, 1 thiscall (ilki ecx), 2 fastcall (ilk ikisi ecx, edx)
  Stop call(u64 fn, std::span<const u64> args, u64 maxInsns, int cc = 0);
  Stop run(u64 maxInsns);  // ip'den devam eder; kLast'a dönülünce Return. Geri çağrıların içinden de çağrılabilir.
  void interrupt() { stop(Stop::User); }  // geri çağrıdan: yürütmeyi durdur
  // Onda açılmış yığını, yazmaçları ve sayaçları ilk duruma getirir; bellek değişiklikleri kalır
  void resetCpu();
  // Yazılan her şeyi unutur
  void resetMemory();

  bool x64() const { return x64_; }
  int ptr() const { return x64_ ? 8 : 4; }
  u64 arg(int i);              // API / fonksiyon girişinde i. argüman
  void ret(u64 value, int stackArgs = 0);  // çağrılandan dönmüş gibi yapar (x86 stdcall: argüman sayısı)
  u64 importCell(u32 i) const { return kImport + (u64)i * 16; }  // IAT hücresine konan sahte adres

  // Görüntünün yanına başka bir modül (sistem DLL'i gibi) koyar; sayfaları gerektikçe kopyalanır, mem yaşamaya devam etmeli.
  // Oraya atlanınca kod çalıştırılmaz, onExternal çağrılır.
  void addModule(u64 base, std::span<const u8> mem);
  // Sayfa korumaları: yalnızca erişimi engelleyenler taklit edilir
  enum class Prot : u8 { Normal, NoAccess, Guard };
  void protect(u64 va, size_t n, Prot p);
  bool unmap(u64 va, size_t n);
  // Bellek bir kez yazıldıktan sonra n bayt içinde programın yazdığı bir yer var mı?
  bool wasWritten(u64 va, size_t n = 1);

  struct Cpu {
    u64 reg[16]{};
    u64 ip = 0, teb = 0, stackTop = 0;
    Vec xmm[16]{};
    u64 mm[8]{};
    double st[8]{};
    int fdepth = 0;
    u16 fcw = 0, fsw = 0;
    u32 mxcsr = 0;
    bool cf = false, pf = false, af = false, zf = false, sf = false, of = false, df = false;
  };
  Cpu saveCpu() const;
  void loadCpu(const Cpu& c);
  u64 flags() const;
  void setFlags(u64 v);
  void trap(bool on) { trap_ = on; }  // sonraki komuttan sonra tek adım istisnası

  // İçe aktarılan fonksiyon çağrıldı (dönüş adresi yığının tepesinde). true: sonuç hazırlandı (ret() çağrılmış olmalı)
  std::function<bool(Emulator&, u32 import)> onImport;
  // Ek bir modülün içine (API'ye) atlandı. true: ip ve yığın hazırlandı, sürdür
  std::function<bool(Emulator&, u64 ip)> onExternal;
  // syscall, sysenter ya da int 2Eh; numara eax'ten. true: sonuç rax'e yazıldı, sonraki komuttan sürdür
  std::function<bool(Emulator&, u32 number)> onSyscall;
  // Donanım istisnası (geçersiz bellek, int3, sıfıra bölme ...); at: hatalı komut. true: ip hazırlandı, sürdür
  std::function<bool(Emulator&, Stop, u64 at)> onFault;
  // Programın kendisinin yazdığı bir blok ilk kez çalıştırılacak
  std::function<void(Emulator&, u64 ip, u64 from)> onFresh;
  // Her blok başında çağrılır; false dönerse durur
  std::function<bool(Emulator&, u64 block)> onBlock;

  u64 stackTop() const { return stackTop_; }
  u64 teb() const { return teb_; }

 private:
  struct Page;
  struct Code;
  struct Op;
  struct Trace;
  struct Fast;
  Page* page(u64 va);
  Stop loop(u64 maxInsns);
  void dropCode();
  bool step(const x86::Insn& in);
  bool vec(const x86::Insn& in);
  bool fpu(const x86::Insn& in);
  bool strings(const x86::Insn& in);
  u64 ea(const x86::Operand& o);
  u64 rd(const x86::Operand& o, int z = 0);
  void wr(const x86::Operand& o, u64 v);
  Vec rv(const x86::Operand& o, int z);
  void wv(const x86::Operand& o, const Vec& v, int z, bool vex);
  u64 gpr(int i, int z) const { return reg[i] & maskOf(z); }
  void setGpr(int i, u64 v, int z);
  void push(u64 v);
  u64 pop();
  bool cond(int cc) const;
  void szp(u64 v, int z);
  u64 add(u64 a, u64 b, u64 c, int z);
  u64 sub(u64 a, u64 b, u64 c, int z);
  double round(double v, int mode) const;
  void fpush(double v);
  double fpop();
  bool stop(Stop s, std::string w = {});
  void setupThread();

  static constexpr u64 kImport = 0x7E000000;
  static constexpr u64 kLast = 0x7DFF0000;  // çağrılan fonksiyonun döneceği sahte adres

  const Image& img_;
  const bool x64_;
  Stop stop_ = Stop::None;
  bool flush_ = false;  // çalışan kod değiştirildi
  int adsz_ = 8;
  u64 limit_ = 0;
  u64 stackTop_ = 0, stackLow_ = 0, teb_ = 0, peb_ = 0, heap_ = 0;
  u64 iatLow_ = ~0ull, iatHigh_ = 0;
  std::unordered_map<u64, std::unique_ptr<Page>> pages_;
  std::vector<Range> maps_;
  struct Module {
    u64 base = 0;
    std::span<const u8> mem;
  };
  std::vector<Module> mods_;
  std::unordered_map<u64, Prot> prot_;
  u64 modLow_ = ~0ull, modHigh_ = 0;
  bool trap_ = false;  // popf ile açılan tek adım bayrağı
  int depth_ = 0;
  struct Jump {
    u64 ip = ~0ull;
    Code* c = nullptr;
  };
  std::vector<Jump> jumps_;  // son çalışan bloklar
  // Hızlı yol
  Trace* trace(u64 at);
  u64 runTrace(const Trace& t);
  struct Hop {
    u64 ip = ~0ull;
    Trace* t = nullptr;
  };
  std::vector<Hop> hops_;
  std::unordered_map<u64, std::unique_ptr<Trace>> traces_;
  std::vector<std::unique_ptr<Trace>> oldTraces_;  // iç içe koşuda atılanlar: dıştaki koşu hâlâ kullanıyor olabilir
  std::vector<std::unique_ptr<Code>> oldCode_;
  u32 codeVer_ = 1, epoch_ = 0;  // herhangi bir çalışmış kod değiştikçe / bütün önbellek atıldıkça artar
  u64 base_ = 0;                 // yürüyen parçanın başındaki komut sayısı
  u64 none_ = 0;                 // adres hesabında olmayan yazmacın yerine: her zaman 0
  std::unordered_map<u64, std::unique_ptr<Code>> code_;
  struct Tlb {
    u64 tag = ~0ull;
    Page* p = nullptr;
  };
  static constexpr size_t kTlb = 256;
  Tlb tlb_[kTlb];
};

NESTER_API const char* stopName(Emulator::Stop s);

}  // namespace nester
