// Neşter arayüzü - programın durumu ve sayfaların ortak işleri
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "nester/listing.h"
#include "nester/session.h"
#include "ui.h"

namespace app {

using namespace nester;

enum class Page : int { Home, Overview, Asm, Code, Graph, Hex, Findings, Strings, Apis, Classes, Types, Marks, Patches, Compare, Script, Debug, Run, Plugins, Assistant, Search, Settings, Count };

struct Place {
  Page page = Page::Home;
  u64 va = 0;
  bool operator==(const Place&) const = default;
};

// ---------------------------------------------------------------- arka plan

// Sırayla iş yapan iş parçacığı; aynı anahtarla bekleyen iş varsa yenisi onun yerine geçer
class Worker {
 public:
  explicit Worker(int threads = 1);
  ~Worker();
  void post(const std::string& key, std::function<void()> job, bool front = false);
  void clear();  // bekleyenleri siler
  bool busy() const { return running_ > 0 || waiting_ > 0; }

 private:
  void loop();
  std::vector<std::thread> threads_;
  std::deque<std::pair<std::string, std::function<void()>>> jobs_;
  std::mutex m_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::atomic<int> running_ = 0, waiting_ = 0;
};

// Arka planda bitince sonucunu ana iş parçacığında kullanmak için
void later(std::function<void()> f);

// ---------------------------------------------------------------- açık dosya

struct Doc : std::enable_shared_from_this<Doc> {
  std::shared_ptr<Session> s;
  std::shared_ptr<Listing> lst;
  std::wstring path;
  std::string name;

  const Program& p() const { return *s->program; }
  const Image& img() const { return *s->img; }
  const Function& fn(u32 f) const { return s->program->funcs[f]; }
  const FuncInfo& info(u32 f) const { return s->map->info[f]; }

  // Fonksiyonun C kodu. Hazır değilse ister ve elindeki son hâlini (ya da boş) döndürür.
  std::shared_ptr<const Decompiled> code(u32 f, bool* fresh = nullptr);

 private:
  struct Entry {
    std::shared_ptr<const Decompiled> d;
    u64 version = ~0ull;
    bool asked = false;
    u64 used = 0;
  };
  std::mutex m_;
  std::unordered_map<u32, Entry> code_;
  u64 tick_ = 0;
};

// Dosya açma işi
struct Loading {
  std::wstring path;
  std::shared_ptr<const Image> img;  // verilmişse path yerine bu
  std::optional<Image::RawCode> as;
  bool ask = true, unknown = false;  // unknown: ham kod olabilir, nasıl okunacağı sorulmalı
  std::thread th;
  std::atomic<bool> cancel = false, done = false;
  std::atomic<float> at = 0;
  std::mutex m;
  std::string text, err;
  std::shared_ptr<Doc> doc;
  double since = 0;
  ~Loading() {
    cancel = true;
    if (th.joinable()) th.join();
  }
};

// ---------------------------------------------------------------- ayarlar

struct Settings {
  bool dark = true;
  float zoom = 1.0f;         // arayüz ölçeği
  float code = 16;           // kod yazısının boyu
  bool bytes = false;        // Assembly'de komut baytları
  bool library = false;      // listede kitaplık fonksiyonları
  bool info = true;          // sağdaki bilgi paneli
  bool split = false;        // C kodunun yanında Assembly
  bool hints = true;         // adların üstünde bekleyince ön izleme
  bool nav = true;           // soldaki menü açık
  float navW = 236, listW = 270, infoW = 320, splitW = 0.5f;
  int sort = 0;              // fonksiyon listesi: adres, ad, önem, boy
  std::vector<std::wstring> recent;
  bool grp[5] = {true, true, true, true, true};
  bool dbgC = false;         // hata ayıklayıcı sayfasında C kodu göster
  float dbgW = 450, dbgH = 270;  // sağ sütunun eni, alt bölümün boyu
  std::vector<std::pair<std::wstring, bool>> plugins;  // x64dbg eklentileri: dosya, açık mı
  std::vector<std::string> stopEvents;                 // çalışan program bu olaylarda da durur
  std::string ai, aiModel;                             // sohbet hangi yapay zekâ programıyla; boş model: onun kendi seçtiği
  std::string aiEffort;                                // ne kadar düşünsün: low, medium, high, xhigh, max; boş: onun kendi seçtiği
  std::vector<std::string> trusted;                    // yapay zekânın sormadan çalıştırıp yazabileceği dosyalar (sha256)
  std::string remote;                                  // uzaktan hata ayıklamada en son yazılan adres
};
extern Settings cfg;
void loadSettings();
void saveSettings();
std::wstring dataDir();  // Belgeler\Neşter

// ---------------------------------------------------------------- durum

extern std::shared_ptr<Doc> doc;
extern std::unique_ptr<Loading> loading;
extern Place here;          // açık sayfa ve üzerinde durulan adres
extern u64 jump;            // her gidişte artar: görünümler buna bakıp satırı görünür yapar (imleç gezerken artmaz)
extern Worker codeWork, slowWork;
extern bool hidden;         // penceresiz çalışıyor (resim üretiliyor)

// as: ham kod böyle okunsun; ask: nasıl okunacağı anlaşılamayan dosyada kullanıcıya sorulsun
void openFile(const std::wstring& path, std::optional<Image::RawCode> as = {}, bool ask = true);
void askRaw(const std::wstring& path);     // "Ham kod olarak aç" penceresi
void askRaw(u64 va, u64 end);              // açık dosyanın bir parçası için
void openImage(std::shared_ptr<const Image> img);  // dosyanın içinden çıkan program: diske yazılmadan incelenir
void askOpen();
void closeFile();
void go(Page p);                                   // sayfayı değiştir
void go(u64 va, Page p = Page::Count, bool push = true);  // adrese git; sayfa verilmezse uygun olan
void back();
void forward();
bool canBack();
bool canForward();
int curFunc();              // üzerinde durulan fonksiyon, yoksa -1
void setCursor(u64 va);     // geçmişe yazmadan: imleç satırdan satıra gezerken
void toast(const std::string& s, ui::Ico i = ui::Ico::Check);
const char* pageName(Page p);
ui::Ico pageIcon(Page p);

// Ortak pencereler
void askRename(u64 va);
void askComment(u64 va);
void askXrefs(u64 va);
void askPalette(const std::string& start = {});
// Ortadaki pencere; body her karede çağrılır (ilk karede opening doğru), closeDialog() ile kapanır
void openDialog(const char* id, float w, std::function<void(bool opening)> body);
void closeDialog();
bool dialogOpen(const char* id);
bool popupOpen();
void touched();                    // notlar değişti: birazdan kaydedilir
void exportMenu(const char* id);   // rapor ve dışa aktarma seçenekleri (ImGui::OpenPopup(id) ile açılır)

// ---------------------------------------------------------------- sayfalar

void drawHome();
void openSieve();                  // ana sayfada bellek denetimini açar (sieve.cpp)
bool sieveOpen();
void drawSieve(ImVec2 z);
bool sieveFound(const SieveScan& s);                 // gösterilecek bir bulgusu var mı
void sieveFindings(const SieveScan& s, u32 live);    // bulgular; live: şu an hata ayıklanan süreç, adresleri tıklanınca belleği açılır
void drawOverview();
void drawAsm();
void drawCode();
void drawGraph();
void drawHex();
void drawFindings();
void drawStrings();
void drawApis();
void drawClasses();
void drawSearch();
void drawSettings();
void drawPatches();
void drawCompare();
void drawTypes();
void drawMarks();
void drawDebug();
void drawRun();
void drawPlugins();
void drawAssistant();
void drawScript();
void scriptKeep();   // yazılan betik saklanır: kapanınca kaybolmasın
bool scriptOver();   // çalışan betik yok
ui::Row outputRow(std::string_view t);  // komut çıktısının satırı: adresler ve adlar bağlantı (Span::kind 1) olur
void openScript(const std::wstring& path);
bool inC();  // açık sayfada C kodu mu gösteriliyor
void pageHead(const char* name, const std::string& note, const std::function<void()>& right);  // sayfanın üst çubuğu
void docChanged(bool same = false);  // yeni dosya: sayfalar önbelleklerini boşaltır. same: aynı dosyanın yeni analizi, yer korunur
void onDocChange(std::function<void(bool same)> f);

// ---------------------------------------------------------------- yama

void askAsm(u64 va);                      // "Komutu değiştir" penceresi
void askBytes(u64 va, size_t n);          // "Baytları değiştir" penceresi
void patchMenu(u64 va, u64 end = 0);      // sağ tık menüsündeki bölüm; end: seçimin sonu (hariç)
void pumpPatches();                       // yama listesi değiştiyse analizi arka planda yeniler
bool patching(float& at);                 // yenileniyor mu
std::string takePatchError();             // son yenileme neden olmadı; bir kez verir
bool isPatched(u64 va, size_t n = 1);

// ---------------------------------------------------------------- değerlerle çağırma (call.cpp)

bool callable(u64 va);  // burada bir fonksiyon başlıyor ya da içe aktarılan API
void askCall(u64 va);
bool callBusy();
void pumpCall();

// ---------------------------------------------------------------- analizi düzeltme (fixes.cpp)

void fixMenu(u64 va, u64 end, u64 ref);  // sağ tık menüsündeki bölüm; end: seçimin sonu ya da 0, ref: tıklanan API
void fixStart(u64 va);                   // P: burada fonksiyon başlar
void fixInner(u64 va);                   // U: başlamaz
void fixData(u64 va, u64 end);           // D: veridir
void drawFixes(ImVec2 size);             // Yamalar sayfasındaki liste

// ---------------------------------------------------------------- tipler

void askLocal(u64 func, const Decompiled::VarInfo& v, bool onType);  // değişkenin adı ve tipi
void askProto(u32 f);
void askGlobalType(u64 va);
void askStruct(const Decompiled& d, const std::string& name, u64 func, const Decompiled::VarInfo* v);  // S1 -> kalıcı tip
void numberMenu(u64 at, u64 value, int size);

bool isMarked(u64 va);
void toggleMark(u64 va);   // B
void askMark(u64 va);      // notuyla
void askTag(u32 f);        // fonksiyonun etiketleri
void searchFor(const std::string& what);  // Arama sayfasını bu aramayla açar

void compareWith(const std::wstring& path);  // açık dosyayı ötekiyle karşılaştırır
void compareOriginal();                      // yamalı hâliyle yamasızını
bool comparing();

void frame();               // bütün pencere
void start();
bool finish();              // kapanırken; false: vazgeçildi

// ---------------------------------------------------------------- ortak çizimler

std::string human(u64 n);
std::string hex(u64 v);
ImU32 levelColor(Finding::Level l);
ImU32 kindColor(FuncKind k, bool library);
std::string funcTitle(u32 f);       // ad
std::string funcNote(u32 f);        // görevi, tek satır
void funcTip(u32 f);                // fare üstündeyken ön izleme
void refTip(u64 va);
// Adrese götüren küçük bağlantı; tıklanınca true
bool addrLink(u64 va, Page p = Page::Count, const char* text = nullptr);
bool funcLink(u32 f, float w = 0, bool showNote = false);
ImU32 tokColor(Tok k);
ImU32 asmColor(AsmToken::Kind k);

}  // namespace app
