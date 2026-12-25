// Neşter - hata ayıklayıcı: incelenen dosyayı x64dbg'nin motoruyla çalıştırır. Motor ayrı bir yardımcı programdadır
// (x64dbg\x64\nester-ayikla64.exe, x64dbg\x32\nester-ayikla32.exe); onunla borudan konuşulur, penceresi yoktur.
#pragma once
#include <condition_variable>
#include <mutex>
#include <thread>

#include "nester/patch.h"
#include "nester/record.h"
#include "nester/run.h"

namespace nester {

struct RunOptions {
  bool aside = false;       // yalnız fonksiyon çağırmak için: program başında durup kapanacak, "çalışmadı" notları yazılmasın
  std::wstring args, dir;       // komut satırı ve çalışma klasörü (boşsa dosyanın klasörü)
  std::wstring host;            // DLL'i yükleyecek program; boşsa kendi küçük yükleyicimiz
  std::wstring call;            // yükleyici DLL'in bu işlevini de çağırsın: "ad değer değer"
  u32 pid = 0;                  // başlatmak yerine çalışan sürece bağlan
  bool collect = true;          // değerleri kendiliğinden topla
  bool stopAtEntry = false;     // giriş noktasında dur
  bool capture = true;          // programın çıktısını yakala (konsol programları)
  bool skipAntiCheat = false;   // hile koruması sürücüsü uyarısı görüldü, yine de çalıştır
  std::vector<std::wstring> plugins;  // yüklenecek x64dbg eklentileri
  std::vector<std::string> events;    // program bu olaylarda da durur: debugEventKinds adları
  bool person = false;          // karşıda sorulara yanıt verecek biri var; yoksa yanıt hep hayır
};
// Programın durabileceği olaylar
struct DebugEventKind { const char *name, *text; };
NESTER_API std::span<const DebugEventKind> debugEventKinds();

struct DebugStop {
  std::string why;   // giris, nokta, adim, istisna, donanim, bellek, duraklatma, imlec, sistem
  u64 at = 0;        // çalışan adres
  u32 tid = 0;
  u64 extra = 0;
};
struct DebugModule {
  u64 base = 0;
  u32 size = 0;
  std::string path, name;
};
struct DebugThread {
  u32 tid = 0, suspended = 0;
  u64 ip = 0, start = 0;
  std::string name;
  bool current = false;
};
struct DebugFrame {
  u64 sp = 0, at = 0, from = 0;
  std::string text;
  bool call = false;  // dönüş yeri "cagir" komutunun köprüsü
};
struct DebugRegs {
  std::vector<std::pair<std::string, u64>> r;  // rax ... rip, eflags, hata
  std::vector<std::array<u8, 16>> xmm;
  std::vector<double> st;
  u64 get(std::string_view name) const {
    for (auto& [n, v] : r)
      if (n == name) return v;
    return 0;
  }
  u64 ip() const { return get("rip") | get("eip"); }
  u64 sp() const { return get("rsp") | get("esp"); }
};
struct DebugRegion {
  u64 base = 0, size = 0;
  u32 protect = 0, type = 0, state = 0;
  std::string info;
};
struct DebugLook {        // bir adreste ne var
  u64 at = 0;
  std::string module, label;
  std::vector<u8> bytes;  // okunabildiği kadarı
  bool code = false;      // çalıştırılabilir bellek
};
struct DebugMeaning {     // çalışan programdaki bir değerin okunur karşılığı
  enum Kind : u8 { None, Code, Api, Text, Data, Stack, Number } kind = None;
  std::string text;
  u64 file = 0;           // incelenen dosyanın içindeyse dosyadaki adresi
};
struct DebugMenu {        // eklentilerin eklediği menüler
  int id = 0, parent = 0;
  bool entry = false;
  std::string title;
};
struct DebugBreak {
  u64 at = 0;
  int type = 0;  // 1 yazılım, 2 donanım, 4 bellek
  bool on = false, once = false;
  u64 hits = 0;
  std::string condition;
};

// x64dbg'nin ayrı pencerelerinde duranlar
struct DebugTable {       // arama sonuçları: x64dbg'nin ve eklentilerin bulduğu listeler
  int id = 0, progress = 0;
  size_t rows = 0;
  std::string title;
};
struct DebugRows {
  size_t total = 0;       // süzgece uyanlar; rows bunların istenen kısmı
  std::vector<std::string> cols;
  std::vector<std::vector<std::string>> rows;
  std::vector<std::pair<std::string, std::string>> commands;  // eklentinin satır için eklediği komutlar: başlık, komut ($0 ilk sütun)
};
struct DebugScript {
  struct Line { int type = 0; bool stop = false; std::string said, text; };  // type: 0 komut, 1 dallanma, 2 etiket, 3 açıklama, 4 boş
  int ip = 0;             // sıradaki satır, 1'den
  bool running = false;
  std::string error, said;
  std::vector<Line> lines;
};
struct DebugSymbol { u64 at = 0; int type = 0; u32 ordinal = 0; std::string name; };  // type: 0 içe aktarılan, 1 dışa aktarılan, 2 sembol
struct DebugNumber { u64 at = 0; bool ok = false; u64 now = 0, was = 0; };  // bellekteki bir sayının ham bitleri: şimdi ve son taramada
struct DebugHandle { u64 handle = 0; u32 access = 0; std::string type, name; };
struct DebugWindow { u64 handle = 0, parent = 0, proc = 0; u32 tid = 0, style = 0; bool enabled = false; std::string size, cls, title; };
struct DebugLink { std::string local, remote, state; };
struct DebugProcess { u32 pid = 0; bool x64 = false; std::string name, title; };
// Programın çalışacağı öteki bilgisayar: orada nester-uzak.exe açıktır. Gereken her şey oraya kendiliğinden gönderilir
struct DebugRemote {
  std::string host;        // "192.168.1.20" ya da "192.168.1.20:40470"; boşsa program bu bilgisayarda çalışır
  std::string key;         // nester-uzak.exe'nin gösterdiği şifre
  std::string path;        // incelenen dosyanın oradaki yolu; boşsa dosya yanındaki DLL'leriyle gönderilir
  bool on() const { return !host.empty(); }
  bool operator==(const DebugRemote&) const = default;
};
NESTER_API DebugRemote parseRemote(std::string text);  // "ADRES ŞİFRE [YOL]"
struct DebugQuestion { int id = 0; bool wantsText = false; std::string title, text; };
// Duran programın bir fonksiyonunu istenen değerlerle çağırma (ayikla/cagri.h)
struct DebugCall {
  struct Place {          // değerler için programda açılan yer: çağrı içeriğini değiştirmiş mi
    std::string name;
    u64 at = 0;
    std::vector<u8> was;
    char kind = 0;        // m metin, w geniş metin, b baytlar, d dizi, e boş dizi, n sayı, s std::string, S std::wstring
    int size = 0;         // elemanın boyu ve türü
    bool real = false, sign = true, ptr = false;
  };
  u64 fn = 0;                                       // çalışan adres
  std::vector<std::pair<i32, u64>> gpr;             // yazmaç numarası (x86 sırası), değeri
  std::vector<std::pair<i32, std::array<u8, 16>>> xmm;
  std::vector<u64> stack;                           // dönüş adresinin hemen üstündeki sözcükten başlayarak
  Signature sig;
  std::string title, api;                           // "topla(a = 3, b = 4)"; api: sabit adları için
  bool inside = false, fresh = false, quiet = false;  // fonksiyonun ilk komutunda dur; ayrı iş parçacığında; çağrıları toplama
  std::vector<Place> places;
  size_t events = 0;                                // çağrıdan önceki olay sayısı
};
struct DebugCalled {
  enum Kind : u8 { None, Returned, Fault, Dropped, Ended } kind = None;  // Ended: iş parçacığı fonksiyonun içinde kapandı
  double ms = 0;
  u32 tid = 0, error = 0;                           // error: GetLastError
  std::vector<u64> gpr;
  std::vector<std::array<u8, 16>> xmm;
  std::optional<double> st0;
  std::string value;                                // dönüş değeri: "sayı;tür;gösterdiği"
  u64 code = 0, at = 0, a = 0, b = 0;               // Fault; Dropped: yalnız at
  std::vector<u64> from;                            // Fault dosyanın dışında çıktıysa içindeki dönüş adresleri
  bool waits = false;                               // Dropped: Windows'un içinde bekliyordu
};
struct TraceRow {         // iz kaydının okunur bir satırı
  TraceStep step;
  u64 file = 0;           // incelenen dosyanın içindeyse dosyadaki adresi
  std::string where, text, effect;  // fonksiyon, komut, değiştirdikleri
};

class NESTER_API Debugger {
 public:
  enum class State : u8 { Idle, Starting, Running, Paused, Ended };

  explicit Debugger(std::shared_ptr<RunData> data);
  ~Debugger();
  Debugger(const Debugger&) = delete;

  static bool available(bool x64, std::string* why = nullptr);
  // Dosyayı çalıştırır. Kod ve imzalar oturumdan okunur, başladıktan sonra oturuma bağlı değildir.
  bool start(const Session& s, const RunOptions& o, std::string& err);
  // Programı kapatır (bağlanılmışsa bırakır); topladıkları kalır. look: kapanırken belleği denetlenir, bitmesi beklenir
  void stop(bool look = true);
  bool detach(std::string& err);
  // Bellek denetimi: programın belleğinde dosyasında olmayan kod var mı. Program kapanırken kendiliğinden yapılır, sonucu data().sieve()
  bool inspect(bool all, std::string& err);  // şimdi denetler, bitene dek bekler. all: programın bilgisayarındaki bütün süreçler
  void skipInspect();                        // süren denetimi keser
  // Sonraki başlatmaların yeri. Ortam değişkeniyle de verilir: NESTER_UZAK="ADRES ŞİFRE [YOL]"
  void setRemote(DebugRemote r);
  DebugRemote remote() const;
  static bool tryRemote(const DebugRemote& r, std::string& about, std::string& err);  // bağlantıyı dener; about: nasıl bir bilgisayar
  std::vector<DebugProcess> processes(std::string& err) const;  // çalışan programlar; uzak seçiliyse oradakiler
  std::string doing() const;            // başlatılırken ne yapıldığı ("Program gönderiliyor: %40"); yoksa boş
  void cancelStart();                   // gönderme uzun sürüyorsa vazgeçer; start "vazgeçildi" ile döner
  std::string place() const;            // program öteki bilgisayardaysa onun adı

  State state() const { return state_; }
  bool alive() const { return state_ == State::Running || state_ == State::Paused || state_ == State::Starting; }
  bool paused() const { return state_ == State::Paused; }
  DebugStop where() const;
  u64 serial() const { return serial_; }  // her duruşta ve bitişte artar
  std::optional<u32> exitCode() const;
  u32 pid() const { return pid_; }
  RunData& data() const { return *data_; }
  // Bir olay geldiğinde çağrılır (okuyan iş parçacığından): arayüz yeniden çizsin diye
  void onChange(std::function<void()> f);
  // Durana ya da bitene dek bekler; süre dolarsa false
  bool wait(int ms) const;

  // Yürütme
  bool run(std::string& err);
  bool pause(std::string& err);
  bool stepInto(std::string& err, int n = 1);
  bool stepOver(std::string& err, int n = 1);
  bool stepOut(std::string& err);
  bool runTo(u64 live, std::string& err);
  // Fonksiyon çağırma: call programı yürütür, fonksiyon dönünce program eski yerinde durur (neden: cagri) ve sonuç called()'dadır
  u64 allocate(size_t size, std::string& err);  // programın içinde sıfırlanmış yer
  bool call(DebugCall c, std::string& err);
  void releaseThreads();                        // çağrı sürerken bekletilen öteki iş parçacıkları da çalışsın
  bool dropCall(std::string& err);              // bitmeyen çağrıdan vazgeçer
  DebugCall lastCall() const;
  DebugCalled called() const;

  // Okuma ve yazma; adresler çalışan programın adresleridir
  std::optional<DebugRegs> registers();
  bool setRegister(const std::string& name, u64 v, std::string& err);
  // ok: okunamayan baytlar 0 döner
  std::vector<u8> read(u64 at, size_t n, std::vector<u8>* ok = nullptr);
  bool write(u64 at, std::span<const u8> b, std::string& err);
  bool protect(u64 at, u64 size, u32 protect, std::string& err);  // belleğin iznini değiştirir (PAGE_...)
  std::vector<u64> find(std::string_view hexPattern, size_t max, bool writable);
  std::vector<DebugRegion> regions();
  std::vector<DebugModule> modules() const;
  std::vector<DebugThread> threads();
  std::vector<DebugFrame> stack();
  std::vector<DebugBreak> breaks();
  // s verilirse koşulda ve günlük yazısında Neşter'in adları da kullanılabilir
  bool setBreak(u64 at, const std::string& condition, const std::string& log, bool silent, std::string& err, const Session* s = nullptr);
  bool clearBreak(u64 at, std::string& err);
  bool watch(u64 at, int size, bool reads, std::string& err);  // adrese yazan (ve okuyan) komutları bulur, durdurmaz
  // Bir sayının bellekteki yeri: ilk taramada değeri verilir, program değiştirdikçe again ile daraltılır. Program yürürken de olur.
  // type: '1' '2' '4' '8' tam sayı, 'f' float, 'd' double. how: '=' lo..hi, '?' bilinmiyor, '!' değişti, '.' aynı, '>' arttı, '<' azaldı
  bool scan(char type, char how, u64 lo, u64 hi, bool again, size_t& count, bool& cut, std::string& err);
  std::vector<DebugNumber> scanned(size_t from, size_t most, size_t& total);
  char scanType() const { return scanType_; }
  std::string guards(u64 module);        // modülün derlenirken açılmış korumaları: "ASLR DEP CFG GS"
  bool unwatch(u64 at);
  // Kullanıcının durma noktaları (Overrides::stops): çalışan programda yalnız değişenler konur ve kaldırılır
  void setStops(const Session& s);
  std::string addressName(u64 live);     // "kernel32.CreateFileW"; bilinmiyorsa boş
  std::vector<DebugLook> look(std::span<const u64> at, size_t bytes = 64);
  // Yazmaçlardaki, yığındaki ve bellekteki değerlerin anlamı: fonksiyon adı, metin, gösterdiği değer
  std::vector<DebugMeaning> explain(const Session& s, std::span<const u64> v, u64 sp = 0);
  // Sıradaki komut ne yapacak: işlenenlerin değerleri, dallanıp dallanmayacağı, çağrının gerçek argümanları
  std::vector<std::string> next(const Session& s, const DebugRegs& r);
  std::vector<DebugMenu> menus();
  void clickMenu(int id, u64 code = 0, u64 memory = 0);  // code, memory: ekranda seçili yerler (0: söylenmez)
  bool selectThread(u32 tid, std::string& err);
  bool freezeThread(u32 tid, bool on, std::string& err);
  std::optional<u64> evaluate(const std::string& expression, const Session* s = nullptr);
  bool command(const std::string& text, std::string& out);  // x64dbg'nin kendi komutu
  bool input(const std::string& text);   // programın girdisine yazar
  bool loadPlugin(const std::wstring& path, std::string& err);
  static std::vector<std::wstring> shippedPlugins(bool x64);  // Neşter'le gelen eklentilerin dosyaları
  std::vector<std::string> log(size_t from = 0) const;      // x64dbg'nin günlüğü; satırlar biraz geç gelir
  void flushLog();                                          // bekleyen satırlar gelene dek durur

  // x64dbg'nin öteki pencereleri
  std::vector<DebugTable> tables() const;
  DebugRows rows(int table, size_t from, size_t most, const std::string& filter = "");
  void dropTable(int id);
  DebugScript script();
  u64 scriptSerial() const;                                 // betikte bir şey değiştikçe artar
  bool loadScript(const std::wstring& path, std::string& err);
  bool runScript(std::string& err, bool step = false, int to = 0);  // betik durana dek döner
  void stopScript();
  void closeScript();
  void scriptStop(int line);                                // satıra durma noktası koyar ya da kaldırır
  void scriptGo(int line);                                  // sıradaki satırı değiştirir
  // Modülün adları; incelenen dosyanınkilere Neşter'in bildiği fonksiyon adları da katılır
  std::vector<DebugSymbol> symbols(const Session& s, u64 module, const std::string& filter, size_t most, size_t* total = nullptr);
  std::vector<DebugHandle> handles();
  std::vector<DebugWindow> windows();
  std::vector<DebugLink> links();                           // TCP bağlantıları
  std::vector<std::pair<u64, u64>> sehChain();              // yığındaki yeri, işleyici (32 bit)
  bool stopOn(const std::string& event, bool on);           // debugEventKinds'ten biri; çalışırken de değişir
  // Bir komutun ya da eklentinin göstermek istediği yer: 'k' kodda, 'b' bellekte. Bir kez verilir
  std::optional<std::pair<char, u64>> wanted();
  std::optional<DebugQuestion> question() const;            // motorun ya da bir eklentinin sorduğu
  void answer(bool yes, const std::string& text = "");
  // İz kaydı: durduğu yerden adımlayarak yürütür, her komutu dosyaya yazar. Program durunca stopTrace çağrılır
  enum class Scope { Own, File, System };                   // programın kendi fonksiyonları; hazır kitaplıkları da; Windows'un kodu da
  bool startTrace(const Session& s, bool into, Scope scope, const std::string& until, u64 most, std::string& err);
  void stopTrace();
  bool tracing() const;
  std::wstring tracePath() const;                           // son kaydın dosyası
  std::vector<TraceRow> describe(const Session& s, const TraceFile& t, size_t from, size_t n);

  // Oturumun yama listesini çalışan programa da uygular: eklenen yazılır, kaldırılan geri alınır
  void setPatches(const Patches& list);

 private:
  struct Impl;
  bool ask(const std::vector<std::string>& f, std::string& out, int ms = 8000);
  bool go(const std::vector<std::string>& f, std::string& err);
  void line(std::string_view s);
  void fetchDumps();
  void reader();
  void changed();
  std::unique_ptr<Impl> i_;
  std::shared_ptr<RunData> data_;
  std::atomic<State> state_ = State::Idle;
  std::atomic<bool> closing_ = false;
  std::atomic<u64> serial_ = 0;
  std::atomic<u32> pid_ = 0;
  std::atomic<char> scanType_ = '4';
};
// Çalışan programdan çözülen komuttaki adresleri dosyadaki karşılıklarına çevirir
NESTER_API void toFileInsn(const RunData& d, bool x64, x86::Insn& in);
NESTER_API std::string flagText(u64 eflags);     // "ZF PF"
NESTER_API std::string errorText(u64 code);      // GetLastError: "ERROR_FILE_NOT_FOUND"
NESTER_API size_t numberSize(char type);          // Debugger::scan'in türleri
NESTER_API std::string numberText(char type, u64 bits);
// Neşter'in bildiği adları ve dosya adreslerini (sub_140001000, g_can, 140003000) ayıklayıcının anlayacağı biçime çevirir.
// braces: yalnız { } içleri (günlük yazısı)
NESTER_API std::string liveExpression(const Session& s, const std::string& text, bool braces = false);
// Yazılan sayı -> ham bitleri. Kesirli türlerde lo..hi, yazıldığı kadar yuvarlanınca aynı çıkanların aralığıdır (100: 99.5 - 100.5)
NESTER_API bool numberBits(char type, std::string text, u64& value, u64& lo, u64& hi, std::string& err);
NESTER_API std::string protectName(u32 protect);  // "okunur, yazılır"
NESTER_API const char* debugStateName(Debugger::State s);
NESTER_API std::string stopText(const DebugStop& s);  // "durma noktası", "adım" ...
// Son çağrının sonucu: "topla(a = 3, b = 4) = 7", değişen yerler, içinde yapılan çağrılar. brief: tek satır
NESTER_API std::string callText(const Session& s, Debugger& d, bool brief = false);
NESTER_API std::string faultText(u64 code, u64 a = 0, u64 b = 0);  // "C0000005 bellek hatası: 10 adresi okunamadı"
// Çağırma penceresi için: fonksiyonun istediği değerler
struct CallShape {
  struct Field {
    std::string name, type, hint;  // adı yoksa boş; hint: örnek değer
    char text = 0;                 // 't': metin bekliyor, 'b': baytlar bekliyor, metin de olabilir
  };
  std::string name, proto;
  std::vector<Field> fields;
  bool open = false;  // parametreleri bilinmiyor ya da sayısı değişken: sonuna değer eklenebilir
};
NESTER_API bool callShape(const Session& s, const std::string& target, CallShape& c, std::string& err);

}  // namespace nester
