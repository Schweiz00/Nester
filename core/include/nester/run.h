// Neşter - çalışırken görülenler: hangi kod yürüdü, çağrılar hangi değerlerle yapıldı, ne döndü, hangi metinler belirdi.
// Adresler dosyanın kendi adresleridir. Kayıt diske yazılır, sonraki açılışta da durur; iki motorun C koduna not olarak işlenir.
#pragma once
#include <shared_mutex>

#include "nester/detect.h"
#include "nester/sieve.h"

namespace nester {

class Session;

struct RunValue {
  char place = 0;       // 'A'+n yazmaç, 'a'+n xmm, '0'+n yığındaki n. sözcük
  char type = '?';      // i sayı, p gösterge, s char*, w wchar_t*, f float, d double, q 64 bit, x xmm0, v yok, ? bilinmiyor
  char kind = 0;        // gösterdiği yer: 0 yok, a metin, w geniş metin, b baytlar
  bool inside = false;  // v programın içinde bir adres
  u64 v = 0;
  std::string text;     // metin (UTF-8) ya da ham baytlar
  bool operator==(const RunValue&) const = default;
};

// Bir çağrının ya da fonksiyonun bir kez çalışması
struct RunSample {
  u32 id = 0, tid = 0, run = 0;
  double ms = 0;
  u64 to = 0;           // çağrıda hedef, fonksiyonda dönüş adresi
  bool inside = false;  // "to" programın içinde
  std::string name;     // dışındaysa adı: "kernel32.CreateFileA"
  std::vector<RunValue> args;
  bool back = false;    // döndüğü görüldü
  RunValue ret;
  std::vector<std::pair<u32, RunValue>> out;  // çağrı bitince içeriği değişmiş olan argümanlar
};

// Zaman sırasındaki olaylar
struct RunEvent {
  enum Kind : u8 { Call, Enter, Module, Unload, Thread, ThreadEnd, Exception, Debug, Output, Start, Exit, Watch } kind = Call;
  double ms = 0;
  u32 tid = 0;
  u64 at = 0;           // Call, Enter: adres
  u32 sample = 0;       // Call, Enter: o adresin kaçıncı örneği
  std::string text;     // Watch: izlenen adres; ardından ";r" okudu, ";rw" okuyup yazdı, yoksa yazdı
};
NESTER_API std::string watchText(const RunEvent& e);  // "140005000 adresine yazdı, 12 kez"

struct RunText {  // dosyada olmayan, çalışırken beliren metin
  std::string text;
  bool wide = false;
  u64 at = 0;           // ilk görüldüğü çağrı ya da fonksiyon
  u32 count = 0;
};

class NESTER_API RunData {
 public:
  RunData(u64 base, u64 size, bool x64) : base_(base), size_(size), x64_(x64) {}

  void counted(bool on) { counted_ = on; }  // Go ve Rust: metin sıfırla bitmez, uzunluğu bir sonraki argümandadır
  // Yardımcı programdan gelen satırlar (ayikla/ana.cpp). Tanımadığı satırda false.
  void begin(const std::string& title);  // yeni bir çalıştırma başlıyor
  bool feed(std::string_view line);
  void drop();                           // başlatılamadı: son çalıştırmanın kaydı silinir
  static constexpr const char* kAside = "fonksiyon çağırmak için";  // böyle başlatılanların adı
  void onward();                         // çağırmak için başlatılmıştı, program sürdürüldü: artık olağan bir çalıştırma
  bool full() const;                     // program en az bir kez kendi akışıyla çalıştı: girilmeyen yerler gerçekten çalışmamıştır
  void pulse(bool now = false);          // değişiklik olduysa sürümü artırır; en çok saniyede üç kez
  u64 version() const { return version_; }
  bool empty() const { return !has_; }   // hiç çalıştırılmadı

  u64 toFile(u64 live) const;            // çalışan adres -> dosya adresi; program dışındaysa 0
  u64 toLive(u64 va) const { return live_ && va >= base_ && va - base_ < size_ ? va - base_ + live_ : 0; }
  u64 liveBase() const { return live_; }

  std::vector<RunSample> callsAt(u64 at) const;
  std::vector<RunSample> entriesOf(u64 func) const;
  bool ran(u64 block) const;
  std::pair<u32, u32> coverage(const Function& f) const;  // yürüyen ve bütün blokları
  size_t blocks() const;
  int runs() const;
  std::vector<RunEvent> events(size_t from = 0, size_t max = SIZE_MAX) const;
  size_t eventCount() const;
  std::string output() const;            // programın yazdıkları
  std::vector<RunText> texts(const Session& s) const;
  std::vector<std::string> titles() const;
  SieveScan sieve() const;               // son çalıştırmanın bellek denetimi

  // Değerin okunur hâli. api ve param: sabit adı aramak için; p: bilinen tipi
  std::string show(const Session& s, const RunValue& v, const ParamInfo* p = nullptr, const std::string& api = {}, int param = 0) const;
  // "CreateFileA("C:\\...", GENERIC_WRITE, ...) = 0x1C8"
  std::string showCall(const Session& s, u64 at, const RunSample& x) const;
  std::string targetName(const Session& s, const RunSample& x) const;
  // Çağrının Türkçe karşılığı, gerçek değerleriyle: "C:\...\a.txt dosyasını yazmak için oluşturur"
  Step describe(const Session& s, u64 at, const RunSample& x) const;
  CallUse callUse(const Session& s, u64 at, const RunSample& x) const;  // argümanlarında gerçek değerler olan çağrı
  // Program ne yaptı: zaman sırasıyla, aynıları bir kez
  std::vector<Step> behaviour(const Session& s, u8 least = 1, size_t max = 2000) const;
  // Çağrının argümanlarının yerleri ("BpCi4?": yazmaç ya da yığın, tür); hedefin imzası bilinmiyorsa boş. api: adı biliniyorsa
  static std::string callPlaces(const Session& s, u64 at, const std::string& api = {});
  static bool own(const Session& s, u64 at);  // adres programcının kendi kodunda mı (kitaplık ya da derleyicinin başlangıç kodu değil)

  // İncelemeyi zorlaştıran denemeler: statik bulunanlardan çalışırken girilenler ve yalnız çalışırken görülenler (live)
  struct LiveTrick { Trick t; bool live = false; };
  std::vector<LiveTrick> tricks(const Session& s) const;
  // "sayı;tür;gösterdiği" biçiminde gelen değer
  RunValue value(std::string_view s, char place, char type) const;

  // C kodunun satırlarına görülen değerleri yazar. stamp: fonksiyonun kayıtları değişti mi
  std::shared_ptr<const Decompiled> annotate(const Session& s, const Function& f, const Decompiled& d) const;
  u64 stamp(const Function& f, const Decompiled& d) const;

  bool save(const std::wstring& path) const;
  bool load(const std::wstring& path);
  void clear();

 private:
  struct Hot { std::vector<RunSample> s; };
  void put(RunEvent e);
  std::vector<std::pair<u64, RunSample>> callList(u64 from = 0) const;  // zaman sırasıyla; from: bu fonksiyona ilk girişten sonrakiler
  std::vector<std::string> remarks(const Session& s, const CallUse& c, const std::vector<RunSample>& v) const;
  mutable std::shared_mutex m_;
  u64 base_ = 0, size_ = 0, live_ = 0;
  bool x64_ = true, loading_ = false, counted_ = false;
  std::unordered_map<u64, Hot> calls_, funcs_;
  std::unordered_set<u64> blocks_;
  std::unordered_map<u64, std::string> names_;                       // çalışan adres -> ad
  std::unordered_map<u32, std::pair<u64, u32>> open_;                // örnek no -> yeri; üst bit: fonksiyon
  std::map<u64, std::vector<u8>> globals_;                           // değişen veriler
  std::vector<RunEvent> events_;
  std::vector<std::string> titles_;
  SieveScan sieve_;
  std::string output_, log_;                                         // log_: diske yazılacak satırlar
  std::atomic<u64> version_ = 0;
  std::atomic<bool> has_ = false;
  bool changed_ = false;
  double lastPulse_ = 0;
};

// Baytların başında okunur bir metin varsa UTF-8 olarak, yoksa boş. least: en az harf sayısı
NESTER_API std::string textIn(std::span<const u8> b, bool* wide = nullptr, size_t least = 4);
NESTER_API std::string quotedText(std::span<const u8> b);  // aynısı, "..." ya da L"..." biçiminde

// Çalıştırmanın sayıları ve tek seferlik olayları
struct RunInfo {
  std::string title, exit;               // exit: çıkış kodu, daha bitmediyse boş
  int runs = 0;
  double ms = 0;                         // son olayın zamanı
  size_t funcs = 0, funcsRan = 0;        // programcının kendi fonksiyonları
  size_t blocks = 0, blocksRan = 0;
  size_t calls = 0;
  struct Fault { u64 at = 0; bool inside = false, last = false; std::string code; };  // last: yakalanmadı, program bundan kapandı
  std::vector<Fault> faults;
  std::vector<std::string> modules, prints;  // çalışırken yüklenenler; hata ayıklayıcıya yazdıkları
};
NESTER_API RunInfo runInfo(const Session& s);

// Yardımcı programa gönderilecek toplama planı: bloklar, fonksiyonlar ve çağrılar, argümanlarının yerleriyle
NESTER_API std::vector<std::string> runPlan(const Session& s);

}  // namespace nester
