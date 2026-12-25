// Neşter - sahte Windows: emülatörde yürüyen programın gördüğü işletim sistemi.
// Sistem DLL'lerinin yalnız dosyası okunur, kodları çalıştırılmaz. Program gerçek diske, kayıt defterine, ağa ya da başka
// bir sürece dokunamaz: oluşturduğu dosyalar ve süreçler yalnız burada, bellekte yaşar.
#pragma once
#include "nester/emu.h"

namespace nester {

class FakeWindows {
 public:
  struct Fn {
    std::string name;  // sıra numarasıyla dışa verilenlerde "#12"
    u32 ordinal = 0, rva = 0;
  };
  struct Module {
    std::string name;   // küçük harfle: "kernel32.dll"
    std::string shown;  // dosyadaki yazılışı: "KERNEL32.dll"
    std::wstring path;
    std::vector<u8> mem;
    u64 base = 0;
    size_t size = 0;
    bool target = false;  // incelenen dosyanın kendisi
    bool made = false;    // bu bilgisayarda bulunamadı: fonksiyonları istendikçe uydurulur
    std::vector<Fn> fns;
    std::unordered_map<std::string, u32> byName;
    std::unordered_map<u32, u32> byOrdinal, byRva;
  };
  struct Call {
    std::string dll, name, text;  // text: okunabilen argümanlar
    u64 from = 0, result = 0, count = 0;
    bool known = true;  // false: taklit edilmedi, varsayılan sonuç döndü
  };
  // Programın bellekte oluşturduğu dosya
  struct File {
    std::wstring path;
    std::shared_ptr<std::vector<u8>> data;
    bool made = false;  // programın kendisi oluşturdu ya da değiştirdi
  };

  FakeWindows(Emulator& e, const Image& img);
  ~FakeWindows();
  FakeWindows(const FakeWindows&) = delete;
  FakeWindows& operator=(const FakeWindows&) = delete;

  // Dosyanın içe aktarma tablosunu doldurur, TLS alanını kurar. Eksik DLL ve fonksiyonlar uydurulur.
  void bind();
  // DLL'i adıyla (api-ms-win-... dahil) yükler; bulunamazsa ve make doğruysa boş bir taklidi kurulur
  Module* load(std::string name, bool make);
  Module* find(std::string name);
  Module* at(u64 va);
  u64 proc(Module& m, const std::string& name, bool make = true);
  u64 proc(Module& m, u32 ordinal);
  // Adres bir API ise modülü ve adı
  const Fn* fnAt(u64 va, Module** m = nullptr);
  const std::vector<std::unique_ptr<Module>>& modules() const { return mods_; }

  std::vector<Call> calls;  // sırayla, en çok kMaxCalls
  u64 total = 0;            // bütün API çağrıları
  static constexpr size_t kMaxCalls = 20000;
  std::vector<File> files;
  std::vector<std::string> messages;  // programın gösterdiği pencereler ve hata ayıklayıcıya yazdıkları
  bool exited = false;
  u32 exitCode = 0;
  std::string trouble;  // sürdürülemeyen bir istek olduysa nedeni
  // Her API çağrısından önce; false dönerse yürütme durur
  std::function<bool(const Module&, const Fn&, u64 from)> onCall;
  // Paylaşılan sayfadaki saatleri ilerletir (uzun koşularda ara ara çağrılmalı)
  void tick();

  // Ayrılmış bellek bölgeleri
  struct Region {
    u64 va = 0, size = 0, alloc = 0;  // alloc: bölgenin ait olduğu ayırmanın başı
    u32 state = 0x1000, prot = 4, type = 0x20000, first = 4;
  };
  const std::map<u64, Region>& regions() const { return regs_; }

  struct Api;
  struct Impl;

 private:
  friend struct Impl;
  bool external(u64 ip);
  bool syscall(u32 number);
  bool fault(Emulator::Stop s, u64 at);
  bool raise(u32 code, u64 at, std::span<const u64> info);
  void enlist(Module& m, bool last);
  void buildExports(Module& m, const Image& file);
  u64 nano() const;  // başlangıçtan beri geçen süre (ns)

  Emulator& E;
  const Image& I;
  const bool x64;
  std::vector<std::unique_ptr<Module>> mods_;
  std::map<u64, Region> regs_;
  std::unordered_map<u32, u32> sys_;  // sistem çağrısı numarası -> ntdll fonksiyonu
  Module* ntdll_ = nullptr;
  Module* self_ = nullptr;
  u64 nextBase_ = 0, nextAlloc_ = 0, ldr_ = 0, lastFault_ = 0;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nester
