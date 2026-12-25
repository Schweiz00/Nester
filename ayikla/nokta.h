// Kendiliğinden toplama: Neşter'in bildirdiği bloklara, fonksiyonlara ve çağrılara tek seferlik noktalar (int3) konur.
// Nokta vurulunca argümanlar okunur, bayt geri yazılır ve program sürer; çağrı dönünce sonuç alınır, nokta yeniden kurulur.
// Komut öykünmesi ya da adım adım yürütme yoktur: program kendi komutlarını çalıştırır, yalnız kısa süreliğine durur.
#pragma once
#include <windows.h>

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "nester/x86.h"

namespace nokta {
using nester::u32;
using nester::u64;
using nester::u8;
using Addr = ULONG_PTR;

// Argümanın yeri ve türü iki harfle yazılır. Yer: 'A'+n yazmaç, 'a'+n xmm, '0'+n yığındaki n. sözcük.
// Tür: i sayı, p gösterge, s char*, w wchar_t*, f float, d double, q 64 bit sayı, ? bilinmiyor. Dönüş: aynı harfler, x xmm0'daki sayı, v yok.
struct Call {
  u32 rva = 0;
  u8 len = 0;
  bool tail = false;  // fonksiyonun sonunda oraya atlıyor (jmp): argümanlar girişteki gibi durur
  bool inRax = false; // denetimli dolaylı çağrı (CFG): gerçek hedef rax'ta
  u8 max = 8;         // en çok bu kadar örnek
  char ret = '?';
  std::string args;
  u32 hits = 0, same = 0;
  u64 last = 0;
};
struct Func {
  u32 rva = 0;
  char ret = '?';
  std::string args;
  u32 hits = 0, same = 0;
  u64 last = 0;
};

struct Plan {
  std::string module;                         // hedef modülün dosya adı, küçük harfle
  u32 lo = 0, hi = 0;                         // kod aralığı
  std::vector<std::pair<u32, u32>> data;      // yazılabilir bölümler
  std::vector<std::pair<u32, std::string>> patches;  // canlı yamalar: yüklenince yazılır
  std::vector<u32> cells;                            // yamaların içinde adres taşıyan hücreler: taban farkı eklenir
  u64 base = 0;                                      // dosyanın kendi tabanı
  std::vector<u32> blocks;
  std::vector<Func> funcs;
  std::vector<Call> calls;
  u32 maxFunc = 2;
};

class Collector {
 public:
  void setPlan(Plan p);
  Plan& plan() { return p_; }
  bool wants(const std::string& path) const;  // bu modül hedef mi?
  void loaded(HANDLE process, Addr base, u32 size);
  void unloaded();
  Addr base() const { return base_; }
  u32 size() const { return size_; }

  void arm();     // program serbest çalışacak: noktalar kurulur
  void disarm();  // durdu: bütün baytlar geri yazılır
  bool onEvent(const DEBUG_EVENT& e);  // olay bizim noktamızınsa işler ve true döner
  bool justHit(Addr cip) const;        // bu adresteki iş parçacığı bir noktaya yeni çarpmış, olayı henüz işlenmemiş olabilir
  void threadGone(DWORD tid);
  void processGone();
  void flush();                 // biriken blokları gönderir
  void renew();                 // örnek sayaçları sıfırlanır: istenen bir çağrının içi de baştan izlensin

  // Bellek okunurken noktalarımız görünmesin; yazılırken yazılan yerdeki noktalar kalksın
  void hide(Addr a, void* buf, size_t n);
  std::vector<std::pair<Addr, u8>> points();  // kurulu noktalarımız: adresi, özgün baytı
  void drop(Addr a, size_t n);
  void yield(Addr a, size_t n); // motor buraya kendi durma noktasını koyacak: bizimki şimdilik çekilir
  void mark(Addr a);            // kullanıcının durma noktası vuruldu: oradaki blok yürüdü sayılır
  void keepData();              // program bitmeden önce verilerin son hâli saklanır
  bool readKept(Addr a, void* buf, size_t n) const;
  std::string changes() const;  // yüklendiği andan beri değişen veriler: "rva:baytlar rva:baytlar"

 private:
  enum : u8 { kBlock = 1, kEntry = 2, kCall = 4, kReturn = 8 };
  struct Frame {
    u32 id = 0;
    Addr sp = 0, back = 0;
    u32 again = 0;  // dönünce yeniden kurulacak nokta (rva), yoksa 0
    char ret = 'v';
    bool send = false;
    struct Mem { int arg = 0; char type = '?'; Addr at = 0; std::string was; };
    std::vector<Mem> mem;  // gösterge argümanların çağrıdan önce gösterdiği içerik
  };
  bool in(Addr a) const { return base_ && a - base_ >= p_.lo && a - base_ < p_.hi; }
  size_t at(Addr a) const { return (size_t)(a - base_ - p_.lo); }
  void one(Addr a, bool on);
  void sheet(bool on);
  HANDLE thread(DWORD tid);
  void hit(u32 rva, DWORD tid, CONTEXT& c);
  void back(Addr a, DWORD tid, CONTEXT& c);
  bool returnsTo(Addr r);
  bool sample(char what, u32 rva, const std::string& args, char ret, bool entry, Addr other, Addr back, DWORD tid, CONTEXT& c, u32& hits, u32& same, u64& last, u32 max);

  mutable std::recursive_mutex m_;
  Plan p_;
  HANDLE h_ = nullptr;
  Addr base_ = 0;
  u32 size_ = 0;
  bool on_ = false, first_ = true;
  std::vector<u8> role_, orig_, live_, seen_;           // kod aralığının her baytı için
  std::unordered_map<Addr, u8> far_, farSeen_;          // modülün dışındaki dönüş noktaları
  std::unordered_map<u32, u32> callAt_, funcAt_;
  std::unordered_map<DWORD, std::vector<Frame>> frames_;
  std::unordered_map<DWORD, HANDLE> threads_;
  std::unordered_map<Addr, bool> named_;
  std::vector<u32> cover_;
  std::unordered_map<u32, bool> lost_;  // yerine kullanıcının noktası konan bloklar
  std::vector<std::pair<Addr, std::string>> was_, kept_;  // verilerin ilk ve son hâli
  u32 id_ = 0;
};

// ana.cpp'nin verdikleri
void send(const std::string& line, bool now = false);
std::string escape(const std::string& s);
std::string hex(u64 v);
double clockMs();
std::string addressName(Addr a);  // "modül\tad"; bilinmiyorsa boş
std::vector<Addr> userBreakpoints();
u32 shownThread();  // ekranda gösterilen iş parçacığı; son olayınki olmayabilir
bool inside(Addr a);  // incelenen dosyanın içinde
std::vector<Addr> callers(HANDLE thread);  // çağrı yığınındaki dönüş adresleri, içten dışa
void hideOwn(Addr a, void* buf, size_t n);  // okunan baytlarda toplayıcının noktaları görünmesin
std::vector<std::pair<Addr, u8>> ownPoints();  // toplayıcının programa koyduğu noktalar: adresi, özgün baytı

bool readMem(HANDLE h, Addr a, void* buf, size_t n, size_t* got = nullptr);
bool writeMem(HANDLE h, Addr a, const void* buf, size_t n);
std::string look(HANDLE h, Addr p, char type, std::string* raw = nullptr);  // göstergenin gösterdiği yer: ";a;metin", ";w;metin", ";b;baytlar" ya da boş

}  // namespace nokta
