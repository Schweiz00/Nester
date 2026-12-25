// Neşter - oturum: bir dosyanın bütün analizi tek yerde. Bulgular, izler, arama, geri alınabilir adlar, dışa aktarma.
#pragma once
#include <deque>

#include "nester/detect.h"
#include "nester/engine.h"
#include "nester/knowledge.h"
#include "nester/map.h"
#include "nester/patch.h"
#include "nester/protect.h"
#include "nester/rules.h"
#include "nester/resource.h"
#include "nester/run.h"
#include "nester/secrets.h"
#include "nester/unpack.h"

namespace nester {

class Debugger;
struct RunOptions;

struct Finding {
  enum Level : u8 { Info, Notice, Warning, Danger };
  Level level = Info;
  std::string group;   // "Dosya", "Koruma", "Paketleme", "Yetenek", "Analiz karşıtı", "Gizleme", "Şifreleme"
  std::string title, detail;
  std::vector<u64> at;  // kanıt: adresler
};
NESTER_API const char* findingLevelName(Finding::Level l);

// Metinlerde geçen adresler, yollar, anahtarlar
struct Indicator {
  std::string kind;  // "URL", "IP adresi", "E-posta", "Kayıt defteri", "Dosya yolu", "Program adı", "Alan adı"
  std::string text;
  u64 va = 0;               // metnin adresi
  std::vector<u32> funcs;   // kullanan fonksiyonlar
};

struct Capability {
  const ApiTag* tag = nullptr;
  std::vector<std::string> apis;                // kullanılan API'ler
  std::vector<std::pair<u32, u32>> funcs;       // fonksiyon, çağrı sayısı; çoktan aza
};

struct FileSignature {
  bool present = false, valid = false;
  std::string signer, detail;
};
NESTER_API FileSignature checkSignature(const std::wstring& path);

struct SearchHit {
  enum Kind : u8 { Function, String, Import, Export, Class, Comment, Number, Bytes, Code, Insn } kind = Function;
  u64 va = 0;    // gidilecek yer
  u64 func = 0;  // içinde bulunduğu fonksiyon
  std::string text;
};
NESTER_API const char* searchKindName(SearchHit::Kind k);

struct SearchOptions {
  bool names = true, strings = true, comments = true, numbers = true, bytes = true;
  bool code = false;       // C çıktısının içinde de ara (bütün fonksiyonlar çevrilir)
  bool regex = false, matchCase = false;
  size_t max = 2000;
};

class NESTER_API Session {
 public:
  static std::unique_ptr<Session> open(const std::wstring& path, std::string& err, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr, const Image::RawCode* as = nullptr, bool* unknown = nullptr);
  // Dosyayı türüne göre açar. Başlığı olmayan dosya ham kod sayılır: 'as' ile, yoksa daha önce seçildiği gibi, yoksa koda
  // benziyorsa tahminle. unknown: ham kod olabilir ama nasıl okunacağı anlaşılmadı
  static std::shared_ptr<const Image> image(const std::wstring& path, std::string& err, const Image::RawCode* as = nullptr, bool* unknown = nullptr);
  // "yol", "yol 32", "yol 64 140000000": komutlardaki yazılışı; yolda boşluk olabilir
  static std::wstring rawArgs(const std::wstring& text, std::optional<Image::RawCode>& as);
  static std::unique_ptr<Session> open(std::shared_ptr<const Image> img, std::string& err, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);
  // Aynı dosya, verilen yama ve düzeltmelerle (notlarda kayıtlı olanlara bakılmaz)
  static std::unique_ptr<Session> open(std::shared_ptr<const Image> original, const Patches& patches, const Fixes& fixes, std::string& err, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);

  std::shared_ptr<const Image> img;       // incelenen görüntü (yamalar uygulanmış)
  std::shared_ptr<const Image> original;  // dosyanın yamasız hâli; yama yoksa img ile aynı
  std::unique_ptr<Program> program;
  std::unique_ptr<ClassMap> classes;
  std::unique_ptr<Signatures> sigs;
  std::unique_ptr<FunctionMap> map;
  std::unique_ptr<Secrets> secrets;   // şifreli metinler, API özetleri, gömülü dosyalar
  std::vector<CryptoHit> crypto;      // tanınan şifreleme ve özet algoritmaları
  std::vector<Trick> tricks;          // incelemeyi zorlaştıran numaralar
  std::vector<ResourceUse> resourceUses;  // hangi kod hangi kaynağı kullanıyor
  size_t recalled = 0;                // adı, başka dosyada verdiğin addan bilinen fonksiyon sayısı
  std::vector<PackerId> packers;      // tanınan paketleyici, koruyucu ve kurulum paketleri; güvene göre
  RuleRun rules;                      // Detect It Easy kurallarının tanıdıkları
  std::vector<Finding> findings;      // önem sırasıyla
  std::vector<Indicator> indicators;
  std::vector<Capability> capabilities;
  std::shared_ptr<RunData> run;       // çalışırken görülenler (run.h); hiç boş işaretçi olmaz
  std::shared_ptr<const Unpacked> unpacked;  // dosya paketliydi: emülatörde açılışın sonucu (img açılmış hâlidir)
  std::string compiler, packer;       // packer: tanınan paketleyici / koruyucu
  bool isProtected = false;           // özel biçimli bir koruyucuyla korunmuş; sonuçlar eksik kalır
  FileSignature signature;
  int attention = 0;                  // 0-100: ne kadar dikkat istediği; zararlı olduğunun kanıtı değildir
  double seconds = 0;

  Session();
  ~Session();
  // Fonksiyonun C kodu; bir kez üretilir, saklanır (en çok kMaxCode fonksiyon). Dosya çalıştırıldıysa görülen değerler
  // satırların yanına "//>" ile yazılır; plain() bunlar olmadan verir.
  std::shared_ptr<const Decompiled> code(u32 func) const;
  std::shared_ptr<const Decompiled> plain(u32 func) const;
  // Aynısı, ama saklamaz: bütün programı gezen işler belleği doldurmasın diye
  std::shared_ptr<const Decompiled> codeOnce(u32 func) const;
  // Kodu hangi motor üretsin: false bizimki (takılırsa ötekine geçer), true yalnız ikinci motor
  bool useSecond() const { return useSecond_; }
  void setSecond(bool on);
  Engine* second() const;  // ikinci motor; yoksa nullptr, nedeni secondError'da
  const std::string& secondError() const { return secondError_; }
  // Dosyayı çalıştıran hata ayıklayıcı (debugger.h); ilk istendiğinde kurulur. Çalıştırma kaydı notların yanında saklanır.
  Debugger& debugger();
  bool debugging() const;              // şu an çalışan bir program var
  std::wstring runPath() const;
  std::string functionName(u32 func) const { return program->functionName(program->funcs[func]); }

  // "strlen", "\"http\"", "0x1F4", "48 8B ?? 05", "/düzenli.*ifade/"; komut dizisi: "mov *, [rcx+*]; ...; call *"
  std::vector<SearchHit> search(const std::string& what, const SearchOptions& o = {}, const std::atomic<bool>* cancel = nullptr) const;

  // Geri alınabilir değişiklikler
  void rename(u64 va, const std::string& name);
  void comment(u64 va, const std::string& text);
  // Tip düzenleme. Hata varsa hiçbir şey değişmez. Boş metin düzenlemeyi kaldırır.
  std::shared_ptr<const Overrides> overrides() const { return program->overrides(); }
  bool addTypes(const std::string& source, std::string& err, std::vector<std::string>* names = nullptr);  // C bildirimleri; aynı adlısı değişir
  bool removeType(const std::string& name, std::string& err);
  bool setProto(u64 func, const std::string& text, std::string& err);  // "int ad(HWND h, char* s)"
  bool setGlobalType(u64 va, const std::string& type, std::string& err);
  bool setLocal(u64 func, const std::string& key, const std::string& name, const std::string& type, std::string& err);  // key: Decompiled::vars
  void setNumber(u64 at, u64 value, const std::string& form);  // numberText biçimi; at: satırın komutu
  std::string protoText(u32 func) const;                       // düzenlenmek üzere bugünkü bildirim
  void setMark(u64 va, const std::optional<std::string>& note);  // yer imi; nullopt kaldırır
  void setTag(u64 func, const std::string& tags);
  void setStop(u64 va, const std::optional<Overrides::Stop>& s);  // durma noktası; nullopt kaldırır. Program çalışıyorsa Debugger::setStops ona da uygular
  // Eski sürümün adları, yorumları ve tipleri; d: compare(bu, eski). Tek adımda geri alınır
  TransferResult transfer(const Session& old, const ProgramDiff& d);
  std::string insnPattern(u64 from, u64 to) const;             // [from, to) komutlarından arama kalıbı: sayılar ve adresler *
  UserTypes::Opaque knownClasses() const;

  // Tek satırlık komut: betik, komut satırı ve yapay zekâ aynı yolu kullanır. "yardim" bütün komutları yazar.
  bool command(const std::string& line, std::string& out);
  // Komutun gerektirdiği izin: yapay zekâ bağlantısı kullanıcıya buna göre sorar
  enum class Need : u8 {
    None,     // yalnız okur ya da geri alınabilen notları değiştirir
    Run,      // dosyayı çalıştırır ya da çalışan programı değiştirir
    Save,     // yeni bir dosya yazar
    Outside,  // bu dosyanın dışına çıkar: başka süreç, dışarıdan eklenti, başka dosyayı okumak ya da üstüne yazmak
  };
  Need need(const std::string& line) const;
  // Komutla başlatılan çalıştırmaya arayüzün seçenekleri (eklentiler, olaylar) buradan eklenir
  std::function<void(RunOptions&)> prepareRun;
  std::atomic<bool> interrupt = false;  // başka iş parçacığından: süren bekleme ya da çalıştırma komutu kısa kessin
  std::string runSummary(size_t most = 40) const;  // çalıştırmanın özeti: ne yaptı, neler belirdi
  bool saveRun() const;                            // toplananları diske yazar (runPath)

  // Yama ve düzeltme listesi hemen değişir ama analiz eskisidir: stale() ise renewed() yenisini açar; adlar, geri alma
  // geçmişi ve çalışan program devralınır.
  const Patches& patches() const { return patches_; }
  const Fixes& fixes() const { return fixes_; }
  bool stale() const { return patches_ != applied_ || fixes_ != appliedFixes_; }
  std::unique_ptr<Session> renewed(std::string& err) const;
  // Bu komut eski analizin üstünde de çalışır: arka arkaya verilen düzeltmeler tek seferde işlenir
  static bool worksStale(const std::string& line);
  bool setFix(u64 va, Fix f, std::string& err);  // boş düzeltme kaldırır
  void setFixes(Fixes list);
  bool patch(u64 va, std::span<const u8> bytes, std::string& err);
  void setPatches(Patches list);
  void rejectPatches();  // uygulanamayan son isteği geri çeker
  void adopt(const Session& old);
  bool undo();
  bool redo();
  u64 version() const { return codeVersion_ + run->version(); }  // her değişiklikte artar: arayüz görünümlerini buna göre yeniler
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  bool dirty() const { return dirty_; }
  std::wstring notesPath() const;  // dosyanın notları: Belgeler\Neşter\notlar altında, sha256 ile
  bool saveNotes();

  std::string reportJson(size_t maxCode = 400) const;
  std::string reportHtml() const;
  // Klasöre bütün çıktıları yazar; yazılan dosyaların adlarını döndürür
  std::vector<std::wstring> exportAll(const std::wstring& dir, std::string& err, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr) const;
  std::string allCode(bool library, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr) const;  // tek C dosyası
  std::string listing() const;    // adresli ve baytlı komut dökümü (.lst)
  std::string assembly() const;   // yalnız kod, fonksiyon fonksiyon (.asm)
  std::string symbolMap() const;  // adres - ad listesi (.map)

 private:
  struct Edit {
    enum Kind : u8 { Name, Comment, Patch, Type, Batch, Fixing } kind = Name;
    u64 va = 0;
    std::string before, after;
    Patches was, now;  // Patch: listenin tamamı
    std::shared_ptr<const Overrides> typesWas, typesNow;  // Type: seçimlerin tamamı
    bool quiet = false;                                   // Type: kodu etkilemeyen değişiklik (yer imi, etiket)
    std::vector<Edit> parts;                              // Batch
    Fixes fixesWas, fixesNow;                             // Fixing: listenin tamamı
  };
  bool runCommand(const std::string& cmd, std::string rest, std::string& out, bool& known);          // runcommand.cpp
  bool lookCommand(const std::string& cmd, std::string rest, std::string& out, bool& known) const;  // lookcommand.cpp
  bool toolCommand(const std::string& cmd, std::string rest, std::string& out, bool& known);        // toolcommand.cpp
  void apply(const Edit& e, bool forward);
  void change(std::shared_ptr<Overrides> o, bool quiet = false);
  void recall();
  std::unordered_map<u64, Signature> userSignatures() const;
  void dropCode() const;
  Decompiled make(u32 f, bool second) const;
  void findFile();
  void findPacker();
  void findStrings();
  void findAbilities();
  void findHidden();
  void findDetections();
  std::vector<Edit> undo_, redo_;
  std::map<u64, std::string> unnamed_;  // adı kaldırılan fonksiyonlar: özeti -> eski adı
  Patches patches_, applied_;
  Fixes fixes_, appliedFixes_;
  bool dirty_ = false;
  mutable std::shared_mutex lock_;
  std::atomic<bool> useSecond_ = false;
  mutable std::once_flag secondOnce_;
  mutable std::unique_ptr<Engine> second_;
  mutable std::string secondError_;
  static constexpr size_t kMaxCode = 600;
  mutable std::unordered_map<u32, std::shared_ptr<const Decompiled>> code_;
  mutable std::deque<u32> codeOrder_;
  struct Noted { std::shared_ptr<const Decompiled> from, to; u64 stamp = 0; };
  std::shared_ptr<const Decompiled> noted(u32 f, const std::shared_ptr<const Decompiled>& d) const;
  mutable std::unordered_map<u32, Noted> noted_;  // çalışma notları işlenmiş kodlar
  std::shared_ptr<Debugger> debugger_;
  mutable std::atomic<u64> codeVersion_ = 0;
};

}  // namespace nester
