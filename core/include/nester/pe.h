// Neşter - PE (EXE / DLL) ayrıştırıcı
#pragma once
#include "nester/common.h"

namespace nester {

struct Section {
  std::string name;
  u32 rva = 0, vsize = 0, rawOff = 0, rawSize = 0, flags = 0;
  double entropy = 0;
  bool exec() const { return (flags & 0x20000000) != 0; }
  bool write() const { return (flags & 0x80000000) != 0; }
  bool read() const { return (flags & 0x40000000) != 0; }
};

struct Import {
  std::string dll, name;  // name boş olamaz; sıra numarasıyla alınanlarda "#12"
  u16 ordinal = 0;
  bool byOrdinal = false, delay = false;
  i32 pops = -1;  // 32 bit nesne dosyası: adın süsünden, çağrılanın yığından attığı bayt (_ad@12); bilinmiyorsa -1
  u64 iat = 0;    // adresin yazılacağı hücrenin VA'sı
};

struct Export {
  std::string name, forwarder;
  u32 ordinal = 0;
  u64 va = 0;
};

struct Resource {
  std::string type, name;
  u32 lang = 0, rva = 0, size = 0;
  double entropy = 0;
};

// x64 .pdata kaydı
struct UnwindEntry {
  u32 begin = 0, end = 0;
  u32 root = 0;     // zincirleme kayıtlarda asıl fonksiyonun başı
  u32 info = 0;     // UNWIND_INFO
  u32 handler = 0;  // istisna işleyicisi (varsa)
  u32 handlerData = 0;
  bool cold = false;  // GCC'nin ayırdığı, sık çalışmayan parça; root ait olduğu fonksiyon
};

// Bağlayıcının yazdığı kayıt: programı oluşturan nesne dosyaları hangi araçla, kaç tane
struct RichItem {
  u16 product = 0, build = 0;
  u32 count = 0;
  NESTER_API std::string tool() const;    // "C", "C++", "ASM", "LNK", "RES" ...; bilinmiyorsa boş
  NESTER_API std::string studio() const;  // "Visual Studio 2022"
};

class NESTER_API Image {
 public:
  enum Kind : u8 { Pe, Object, Library, Raw };  // program, .obj, .lib, bunların dışındaki her şey
  // Ham kodun nasıl okunacağı: başlığı olmadığı için kullanıcı söyler ya da guessRaw tahmin eder
  struct RawCode {
    bool x64 = true;
    u64 at = 0x10000;  // ilk baytın adresi
    bool operator==(const RawCode&) const = default;
  };
  struct RawGuess {
    RawCode code;
    int sure = 0, other = 0;  // 0-100: seçilen ve öteki okunuşun makine koduna ne kadar benzediği
  };

  // Diskteki dosyayı açar. Türü tanınmayan dosya yalnız as verilmişse, ham kod olarak açılır.
  static std::shared_ptr<Image> load(const std::wstring& path, std::string& err, const RawCode* as = nullptr);
  static std::shared_ptr<Image> parse(std::vector<u8> file, std::string name, std::string& err, const RawCode* as = nullptr);
  static Kind sniff(std::span<const u8> file);
  static RawGuess guessRaw(std::span<const u8> file);
  // Çalışan süreçten kopyalanmış, bellek düzenindeki modül.
  static std::shared_ptr<Image> fromMemory(std::vector<u8> mem, u64 base, std::string name, std::string& err);

  Kind kind = Pe;
  RawCode raw;  // kind == Raw
  std::string name;
  std::wstring path;
  std::vector<u8> file;  // ham dosya (bellekten alındıysa boş)
  std::vector<u8> mem;   // yüklenmiş düzen; mem[rva]
  bool x64 = false, dll = false, driver = false, managed = false, live = false;
  bool reproducible = false;  // başlıktaki tarih, tarih değil derlemenin özeti
  u64 base = 0;
  u32 entryRva = 0, sizeOfHeaders = 0, timestamp = 0, checksum = 0;
  u16 machine = 0, subsystem = 0, dllChars = 0, characteristics = 0;
  u8 linkMajor = 0, linkMinor = 0;
  u32 sectionAlign = 0, fileAlign = 0;

  std::vector<Section> sections;
  std::vector<Import> imports;
  std::vector<Export> exports;
  std::vector<Resource> resources;
  std::vector<UnwindEntry> unwind;  // begin'e göre sıralı
  std::vector<u32> relocs;          // mutlak adres içeren hücrelerin RVA'ları, sıralı
  std::vector<u64> tlsCallbacks;
  std::vector<RichItem> rich;
  std::vector<std::pair<std::string, std::string>> version;
  std::string manifest, pdbPath, pdbGuid;
  u64 securityCookie = 0, guardCheckPtr = 0, guardDispatchPtr = 0;
  std::vector<u32> guardFunctions;  // CFG tablosundaki fonksiyon RVA'ları
  bool hasSignature = false;
  size_t overlayOffset = 0, overlaySize = 0;
  std::vector<std::string> warnings;  // bozuk/olağandışı başlık bulguları
  // Görüntünün dışındaki bellek, adrese göre sıralı: paket açılırken ayrılıp doldurulan bölgeler (koruyucunun çalışırken
  // kurduğu tablolar). Yalnız sanal kod çözücü okur; at() bunlara bakmaz.
  struct Extra {
    u64 va = 0;
    std::vector<u8> bytes;
  };
  std::vector<Extra> extra;
  // Paket açılırken yüklenen DLL'lerin dışa verdiği fonksiyonlar, adrese göre sıralı: koruyucu API'yi içe aktarma
  // tablosu yerine kendi çözdüğü adresten çağırır
  struct Api {
    u64 va = 0;
    std::string dll, name;
  };
  std::vector<Api> apis;
  const Api* apiAt(u64 va) const {
    auto it = std::lower_bound(apis.begin(), apis.end(), va, [](const Api& a, u64 v) { return a.va < v; });
    return it != apis.end() && it->va == va ? &*it : nullptr;
  }
  const u8* outside(u64 va, size_t n) const {
    auto it = std::upper_bound(extra.begin(), extra.end(), va, [](u64 v, const Extra& e) { return v < e.va; });
    if (it == extra.begin()) return nullptr;
    --it;
    const u64 o = va - it->va;
    return o < it->bytes.size() && n <= it->bytes.size() - o ? it->bytes.data() + o : nullptr;
  }

  // Yalnız nesne dosyası ve kitaplıkta
  struct Piece {
    u32 rva = 0, size = 0, rawOff = 0, member = 0;
  };
  struct Fixup {
    u32 rva = 0, entry = 0;  // bağlayıcının değiştireceği yer ve dosyadaki kaydı
  };
  struct Symbol {
    u32 rva = 0, member = 0;
    std::string name;
    bool func = false, own = false;  // own: şablon ya da satır içi değil, bu dosyanın kendi kodu
  };
  std::vector<Piece> pieces;         // dosyadaki bölümlerin yerleştirildiği yerler, rva'ya göre sıralı
  std::vector<Fixup> fixups;         // rva'ya göre sıralı
  std::vector<Symbol> symbols;       // rva'ya göre sıralı
  std::vector<std::string> members;  // kitaplıktaki nesnelerin adları
  std::string madeBy;                // derleyici, nesnenin bölümlerinden anlaşıldıysa
  std::string md5, sha1, sha256, imphash;

  u64 entry() const { return entryRva ? base + entryRva : 0; }
  u64 end() const { return base + mem.size(); }
  bool contains(u64 va, size_t n = 1) const { return va >= base && va - base < mem.size() && n <= mem.size() - (va - base); }
  // va'dan başlayan n baytın tamamı görüntü içindeyse işaretçi, değilse nullptr
  const u8* at(u64 va, size_t n = 1) const { return contains(va, n) ? mem.data() + (va - base) : nullptr; }
  size_t available(u64 va) const { return contains(va) ? mem.size() - (size_t)(va - base) : 0; }
  // [va, end) içinde sıfır olmayan ilk baytın yeri. Bir bölüm, dosyada olmayan yüz milyonlarca sıfırla büyütülmüş olabilir
  u64 skipZeros(u64 va, u64 end) const;
  template <class T>
  bool read(u64 va, T& v) const {
    const u8* p = at(va, sizeof(T));
    if (!p) return false;
    std::memcpy(&v, p, sizeof(T));
    return true;
  }
  int ptrSize() const { return x64 ? 8 : 4; }
  bool readPtr(u64 va, u64& v) const;
  std::string readCString(u64 va, size_t max = 4096) const;

  const Section* sectionAt(u64 va) const;
  bool isCode(u64 va) const {
    const Section* s = sectionAt(va);
    return s && s->exec();
  }
  bool isRelocated(u64 va) const;
  std::pair<u32, u32> directory(int i) const { return {dirs_[i][0], dirs_[i][1]}; }  // IMAGE_DIRECTORY_ENTRY_*: RVA, boy
  const UnwindEntry* unwindAt(u64 va) const;
  std::optional<size_t> fileOffset(u64 va) const;

  const Piece* pieceAt(u64 va) const;
  std::string kindName() const;  // "program", "DLL", "sürücü", "nesne dosyası", "kitaplık (.lib)", "ham kod"
  std::string subsystemName() const;
  std::string buildDate() const;  // "2024-05-01 12:30 UTC"; tarih değilse nedenini yazar
  std::string compilerGuess() const;
  std::string objectSummary() const;  // Rich kaydından: "35 C++, 12 C, 4 Assembly"; yoksa boş

 private:
  bool parseHeaders(std::string& err);
  bool parseOther(const RawCode* as, std::string& err);
  bool parseObjects(std::string& err);
  bool parseRaw(std::string& err);
  void parseDirectories();
  void parseImports(u32 rva, u32 size);
  void parseDelayImports(u32 rva, u32 size);
  void parseExports(u32 rva, u32 size);
  void parseRelocs(u32 rva, u32 size);
  void parseTls(u32 rva);
  void parseLoadConfig(u32 rva, u32 size);
  void parseDebug(u32 rva, u32 size);
  void parseUnwind(u32 rva, u32 size);
  void parseResources(u32 rva, u32 size);
  void parseVersion(u32 rva, u32 size);
  void parseRich();
  void computeHashes();
  void warn(std::string s) { warnings.push_back(std::move(s)); }
  u32 dirs_[16][2]{};
};

// GCC / Clang ve Rust adları: "_ZN3app4mainEv" -> "app::main". Çözülemezse boş. params: "(int, char const*)"
NESTER_API std::string demangleItanium(std::string_view s, std::string* params = nullptr);
NESTER_API std::string demangleItaniumType(std::string_view s);  // RTTI tip adı: "N3app5HesapE"
// "??0Foo@@QEAA@XZ" -> "Foo::Foo". Çözülemezse girdiyi döndürür.
NESTER_API std::string demangle(const std::string& s, bool nameOnly = true);
NESTER_API std::string undecorate(const std::string& s);  // MSVC adının tam bildirimi: "public: int __cdecl A::f(char const *)"
// Uzun C++ adlarını kısaltır: std::basic_string<char,...> -> std::string, varsayılan şablon parametreleri atılır
NESTER_API std::string prettyName(const std::string& s);
std::string shortStd(const std::string& s);  // yalnız kısaltma: s zaten çözülmüş bir ad
// RTTI tip adı: ".?AVFoo@ns@@" -> "ns::Foo"
NESTER_API std::string demangleType(const std::string& s);

}  // namespace nester
