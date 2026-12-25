// Neşter - analiz edilmiş program: fonksiyonlar, bloklar, referanslar, string'ler
#pragma once
#include <atomic>
#include <mutex>
#include <shared_mutex>

#include "nester/eh.h"
#include "nester/fixes.h"
#include "nester/pe.h"
#include "nester/x86.h"

namespace nester {

enum class XrefKind : u8 { Call, Jump, Read, Write, Address, Pointer };
NESTER_API const char* xrefKindName(XrefKind k);

struct Xref {
  u64 from = 0, to = 0;
  XrefKind kind = XrefKind::Read;
};

struct Block {
  u64 start = 0, end = 0;  // end hariç
  u32 insns = 0;
  std::vector<u32> succ;  // koşullu dallanmada succ[0] = atlanan, succ[1] = devam eden
  std::vector<u32> pred;
};

struct SwitchTable {
  u64 jump = 0;       // tabloyu kullanan jmp
  u64 table = 0;      // hedef tablosunun ilk hücresi
  u64 byteTable = 0;  // iki aşamalı tabloda indeks tablosu
  u8 entrySize = 0;
  i64 low = 0;               // targets[0]'a karşılık gelen case değeri
  std::vector<u64> targets;  // case (low + i) -> hedef
};

struct Function {
  u64 va = 0;
  u32 bytes = 0, insns = 0;
  std::vector<Block> blocks;  // blocks[0] giriştir, kalanı adrese göre sıralı
  std::vector<SwitchTable> switches;
  std::vector<u64> callees;  // doğrudan çağırdığı fonksiyonlar (kuyruk çağrıları dahil), sıralı
  std::vector<u32> apis;     // kullandığı içe aktarmalar: Image::imports indeksleri, sıralı
  bool thunk = false;        // tek işi başka yere atlamak
  bool noreturn = false;
  bool exported = false;
  bool indirectCall = false;    // hedefi statik bilinmeyen çağrı içeriyor
  bool unresolvedJump = false;  // hedefi çözülemeyen jmp içeriyor
  bool badCode = false;         // geçersiz komuta rastlandı
  bool library = false;          // derleyicinin kitaplığından gelen kod (CRT, STL)
  bool guessed = false;          // yalnız boşluk taramasında bulundu: çağıranı ya da başka bir kaydı yok
  bool virt = false;             // kodu koruyucunun bölgesinde: sanallaştırılmış ya da mutasyona uğramış
  u8 helper = 0, helperArg = 0;  // derleyici yardımcısıysa türü (helpers.h)
  bool go = false;               // Go'nun yazmaçlı çağrı kuralını kullanır (golang.h)
  u64 thunkTarget = 0;          // thunk ise hedef fonksiyon
  i32 thunkImport = -1;         // thunk ise hedef içe aktarma
  // İstisna bloğuysa (catch, __except ...) sahibi ve türü. __except gövdesi sahibinin yığınıyla başlar.
  u64 ehOwner = 0;
  EhBlock::Kind ehKind = EhBlock::Catch;
  i32 entrySp = 0, entryFp = 0;  // girişteki yığın ve çerçeve yazmacı, sahibinin girişine göre
  i8 entryFpReg = -1;
  bool ehPad = false;            // GCC: istisna rax'te, catch'in sırası rdx'te gelir
  bool ehFrame = false;          // gövde sahibinin yığınını okur: GCC'nin blokları, __except; x86'da catch, finally ve süzgeç de

  u64 end() const { return blocks.empty() ? va : blocks[0].end; }
  NESTER_API int blockAt(u64 a) const;  // a adresini içeren blok, yoksa -1
};

struct StringItem {
  u64 va = 0;
  u32 bytes = 0;  // bitiş sıfırı hariç
  bool wide = false;
  std::string text;  // UTF-8
};

struct Overrides;
struct BuildInfo;
class DebugInfo;

class NESTER_API Program {
 public:
  using Progress = std::function<void(float, const std::string&)>;

  // Tam statik analiz. cancel true olursa nullptr döner.
  static std::unique_ptr<Program> analyze(std::shared_ptr<const Image> img, const Progress& progress = {},
                                          const std::atomic<bool>* cancel = nullptr, const Fixes& fixes = {});

  std::shared_ptr<const Image> img;
  std::vector<Function> funcs;      // va'ya göre sıralı
  std::vector<StringItem> strings;  // va'ya göre sıralı
  std::vector<Xref> xrefs;          // hedefe göre sıralı
  std::vector<EhBlock> eh;          // istisna blokları, sahibine göre sıralı
  u64 mainVa = 0;                   // main / WinMain (bulunabildiyse)
  bool hasPdb = false;
  std::shared_ptr<const BuildInfo> build;  // derleyicinin bıraktığı bilgi; hiç boş olmaz
  std::shared_ptr<const DebugInfo> debug;  // dosyanın kendi tipleri (debuginfo.h); yoksa boş
  u64 goBarrier = 0;                       // Go: çöp toplayıcının yazma engeli bayrağı
  u64 stackGuard = 0;                      // GCC: yığın korumasının nöbetçi değeri (__stack_chk_guard)

  // Kullanıcının düzeltmeleri ve kod bölümünde olup veri dediği yerler [baş, son), sıralı
  Fixes fixes;
  std::vector<std::pair<u64, u64>> notCode;
  bool isCode(u64 va) const { return img->isCode(va) && (notCode.empty() || !within(notCode, va, 1)); }
  const Fix* fixAt(u64 va) const {
    if (fixes.empty() || va < img->base || va - img->base > 0xFFFFFFFFull) return nullptr;
    const auto it = fixes.find((u32)(va - img->base));
    return it == fixes.end() ? nullptr : &it->second;
  }
  bool importStops(int import) const;  // çağrılınca geri dönmeyen API (ExitProcess gibi)

  // Koruyucunun (VMProtect, Themida ...) kendi kodu ve verisi [baş, son), adrese göre sıralı
  std::vector<std::pair<u64, u64>> zones;
  std::vector<std::pair<u64, u64>> constData;  // yazılabilir bölümde duran, ama hiç değişmeyen veri (bayt kodu gibi)
  std::vector<u64> interpreters;               // ev yapımı sanal makinelerin yorumlayıcı fonksiyonları, sıralı
  bool inZone(u64 va) const { return !zones.empty() && within(zones, va, 1); }
  bool isConstData(u64 va, size_t n) const { return !constData.empty() && within(constData, va, n); }
  bool isInterpreter(u64 func) const { return std::binary_search(interpreters.begin(), interpreters.end(), func); }
  bool isVirtualized(u64 func) const {
    const Function* f = functionAt(func);
    return f && f->virt;
  }
  bool isVmCode(u64 va) const;  // koruyucu bölgesi ya da yorumlayıcı gövdesi

  int functionIndex(u64 va) const;       // tam başlangıç adresi
  int functionContaining(u64 va) const;  // gövdesinde va bulunan fonksiyon
  // Kod bölümünde duran ve koddan başvurulan veri (32 bitlik kitaplıklarda sanal tablolar, sabitler, GUID'ler)
  bool dataInCode(u64 va) const { return !xrefsTo(va).empty() && functionContaining(va) < 0; }
  const Function* functionAt(u64 va) const {
    int i = functionIndex(va);
    return i < 0 ? nullptr : &funcs[(size_t)i];
  }
  std::span<const Xref> xrefsTo(u64 va) const;
  std::span<const EhBlock> ehOf(u64 func) const;  // fonksiyonun istisna blokları
  std::vector<u32> ehBodies(u64 func) const;      // onların ayrı yazılan gövdeleri (temizlik dışında)
  std::vector<Xref> xrefsFrom(u64 begin, u64 end) const;
  int importIndex(u64 iat) const;  // IAT hücresi -> Image::imports indeksi, yoksa -1
  const Import* importAt(u64 iat) const {
    int i = importIndex(iat);
    return i < 0 ? nullptr : &img->imports[(size_t)i];
  }
  const StringItem* stringAt(u64 va) const;
  bool decode(u64 va, x86::Insn& in) const;
  u64 insnAt(u64 va) const;              // va'yı içeren komutun başı

  // Sembol adı; yoksa boş.
  std::string symbol(u64 va) const;
  // Her adres için okunabilir ad: sembol, sub_..., "string", veri etiketi
  std::string label(u64 va) const;
  std::string functionName(const Function& f) const;
  // Ad -> adres: sembol, API, sub_X / loc_X / data_X ya da onaltılı adres. cell: API adında, adresin durduğu hücre
  bool find(const std::string& name, u64& va, bool cell = false) const;
  bool isUserNamed(u64 va) const;
  void rename(u64 va, const std::string& name);  // boş ad, adı kaldırır
  std::string comment(u64 va) const;
  void setComment(u64 va, const std::string& text);
  void setAutoName(u64 va, const std::string& name);  // var olan adı ezmez

  // Analizin kendi notu (çözülen metin gibi); C çıktısında ve listelerde satırın yanında görünür
  std::string note(u64 va) const;
  void setNote(u64 va, const std::string& text);
  // [begin, end) aralığındaki yorumlar ve notlar, adres sırasıyla (aynı adreste önce kullanıcının yorumu)
  struct Remark {
    u64 va = 0;
    bool user = false;
    std::string text;
  };
  std::vector<Remark> remarks(u64 begin = 0, u64 end = ~0ull) const;

  // Kullanıcının adları ve yorumları; satır satır metin. extra: dosyaya eklenecek öteki satırlar
  bool saveNotes(const std::wstring& path, const std::string& extra = {}) const;
  bool loadNotes(const std::wstring& path);
  void copyNotes(const Program& from);  // aynı dosyanın başka analizinden

  // Kullanıcının tipleri ve gösterim seçimleri (overrides.h); hiç boş işaretçi dönmez
  std::shared_ptr<const Overrides> overrides() const;
  void setOverrides(std::shared_ptr<const Overrides> o);

  x86::FormatOptions formatOptions() const;

 private:
  friend class Analyzer;
  static bool within(const std::vector<std::pair<u64, u64>>& v, u64 va, size_t n) {
    auto it = std::upper_bound(v.begin(), v.end(), va, [](u64 a, const auto& p) { return a < p.first; });
    return it != v.begin() && va <= std::prev(it)->second && n <= std::prev(it)->second - va;
  }
  std::unordered_map<u64, std::string> names_;
  std::unordered_map<u64, std::string> userNames_;
  std::map<u64, std::string> comments_, notes_;
  std::shared_ptr<const Overrides> over_;
  std::unordered_map<u64, u32> funcIndex_, importIndex_;
  std::unordered_map<u64, std::pair<u64, std::string>> derived_;  // istisna bloğu -> sahibi, ek ("$catch0")
  std::vector<u32> xrefByFrom_;
  struct Span {
    u64 start, end;
    u32 func;
  };
  std::vector<Span> spans_;  // blok aralıkları, sıralı
  mutable std::shared_mutex lock_;
};

// Dönmeyen API'ler (ExitProcess, abort...)
NESTER_API bool isNoReturnApi(const std::string& name);

}  // namespace nester
