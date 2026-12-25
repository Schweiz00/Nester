// Yardımcı programı başlatır, isteklerini yollar, olaylarını okur
#include "nester/debugger.h"

#include <windows.h>

#include <chrono>
#include <filesystem>

#include "link.h"
#include "live.h"
#include "nester/knowledge.h"
#include "remote.h"

namespace nester {
namespace {

std::string escaped(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (char c : s) {
    if (c == '\t') r += "\\t";
    else if (c == '\n') r += "\\n";
    else if (c == '\r') r += "\\r";
    else if (c == '\\') r += "\\\\";
    else r += c;
  }
  return r;
}
std::string plain(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\\' || i + 1 >= s.size()) { r += s[i]; continue; }
    const char c = s[++i];
    r += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
  }
  return r;
}
u64 num(std::string_view s) { return strtoull(std::string(s).c_str(), nullptr, 16); }
std::string hex(u64 v) { return std::format("{:X}", v); }
std::vector<std::string_view> split(std::string_view s, char c) {
  std::vector<std::string_view> v;
  for (size_t i = 0;;) {
    const size_t k = s.find(c, i);
    v.push_back(s.substr(i, k == s.npos ? k : k - i));
    if (k == s.npos) return v;
    i = k + 1;
  }
}
std::string fileOf(const std::string& path) {
  const size_t k = path.find_last_of("\\/");
  return k == path.npos ? path : path.substr(k + 1);
}
std::wstring helperPath(bool x64) { return moduleDir() + (x64 ? L"\\x64dbg\\x64\\nester-ayikla64.exe" : L"\\x64dbg\\x32\\nester-ayikla32.exe"); }
std::wstring loaderPath(bool x64) { return moduleDir() + (x64 ? L"\\x64dbg\\x64\\nester-yukle64.exe" : L"\\x64dbg\\x32\\nester-yukle32.exe"); }

// Sorun ararken: NESTER_IZ bir dosya adıysa borudan geçen satırlar oraya yazılır
void trace(char way, std::string_view s) {
  static FILE* f = [] { const wchar_t* p = _wgetenv(L"NESTER_IZ"); return p ? _wfopen(p, L"wb") : nullptr; }();
  if (!f) return;
  static std::mutex m;
  std::lock_guard l(m);
  fprintf(f, "%c %.*s\n", way, (int)std::min<size_t>(s.size(), 4000), s.data()), fflush(f);
}
std::wstring fullPath(const std::wstring& p) {
  std::wstring r(32768, 0);
  const DWORD n = GetFullPathNameW(p.c_str(), (DWORD)r.size(), r.data(), nullptr);
  if (!n || n >= r.size()) return p;
  return r.resize(n), r;
}
std::wstring inQuotes(const std::wstring& s) { return L"\"" + s + L"\""; }

// İçe aktarma tablosundaki yer: nokta oraya değil, gösterdiği API'nin kendisine konur
std::string importName(const Session& s, u64 va) {
  const Import* i = s.program->importAt(va);
  return i ? i->name : std::string();
}

}  // namespace

struct Debugger::Impl {
  std::shared_ptr<HelperLink> link;      // yardımcıyla konuşulan yol; çalışmıyorken boş
  std::shared_ptr<RemoteLink> far_;      // yol öteki bilgisayara gidiyorsa o da
  DebugRemote remote;                    // sonraki başlatmaların yeri
  std::string doing;                     // başlatılırken ne yapıldığı
  std::atomic<bool> cancel = false;      // başlatmaktan vazgeçildi
  std::string farTrace;                  // öteki bilgisayarda süren iz kaydının oradaki adı
  std::thread reader;
  mutable std::mutex m;
  mutable std::condition_variable cv;
  std::timed_mutex send;
  std::mutex starting, closing;
  u32 next = 1;
  struct Reply { bool done = false, ok = false; std::string text; };
  std::map<u32, Reply> replies;
  bool gone = true, ready = false;
  std::string readyError;
  DebugStop stop;
  std::optional<u32> exit;
  std::vector<DebugModule> modules;
  std::vector<std::string> log;
  std::function<void()> change;
  Patches live;                       // çalışan programa yazılmış yamalar
  std::shared_ptr<const Image> image;  // özgün dosya
  std::map<u64, Overrides::Stop> stops;  // programda duran noktalar; dosya adresiyle
  std::map<u64, std::string> said;       // koşulların yazıldığı hâli; canlı adresle
  bool attached = false, look = false;   // look: program kapanırken belleği denetlenir
  std::vector<DebugTable> tables;
  std::optional<DebugQuestion> question;
  std::optional<std::pair<char, u64>> wanted;
  bool person = false, tracing = false;
  u64 script = 0;
  DebugCall call;                        // son istenen çağrı ve sonucu
  DebugCalled called;

  std::shared_ptr<RemoteLink> away() const {
    std::lock_guard l(m);
    return far_;
  }
  // Pencere kapanırken bir komut da kapatıyor olabilir: ikincisi birincinin bitmesini bekler
  void close() {
    std::lock_guard one(closing);
    if (!link) return;
    if (!send.try_lock_for(std::chrono::seconds(2))) {  // karşı taraf okumuyor: yazan iş parçacığı ancak o kapanınca döner
      link->kill();
      send.lock();
    }
    link->finish();  // yardımcı program girdisi kapanınca kendini kapatır
    send.unlock();
    if (!link->ended(far_ ? 7000 : 4000)) link->kill();
    if (reader.joinable()) reader.join();
    std::lock_guard l(m);
    link.reset(), far_.reset();
  }
};

Debugger::Debugger(std::shared_ptr<RunData> data) : i_(std::make_unique<Impl>()), data_(std::move(data)) {
  // Betikler ve testler için: NESTER_UZAK "adres[:kapı] şifre [dosyanın oradaki yolu]"
  if (const wchar_t* p = _wgetenv(L"NESTER_UZAK"); p && *p) i_->remote = parseRemote(toUtf8(p));
}
Debugger::~Debugger() {
  {
    std::lock_guard l(i_->m);
    i_->change = {};
  }
  stop(false);
}

const char* debugStateName(Debugger::State s) {
  static const char* const n[] = {"çalışmıyor", "başlatılıyor", "çalışıyor", "durdu", "bitti"};
  return n[(int)s];
}
bool samePath(const std::wstring& a, const std::wstring& b) { return !_wcsicmp(fullPath(a).c_str(), fullPath(b).c_str()); }

std::string protectName(u32 p) {
  std::string s;
  switch (p & 0xFF) {
    case PAGE_READONLY: s = "okunur"; break;
    case PAGE_READWRITE: s = "okunur, yazılır"; break;
    case PAGE_WRITECOPY: s = "okunur, yazılınca kopyalanır"; break;
    case PAGE_EXECUTE: s = "çalıştırılır"; break;
    case PAGE_EXECUTE_READ: s = "okunur, çalıştırılır"; break;
    case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY: s = "okunur, yazılır, çalıştırılır"; break;
    case PAGE_NOACCESS: s = "erişilmez"; break;
    default: break;
  }
  return p & PAGE_GUARD ? s + ", korumalı" : s;
}

std::string stopText(const DebugStop& s) {
  static const std::pair<const char*, const char*> n[] = {{"koptu", "öteki bilgisayarla bağlantı koptu"}, {"giris", "programın giriş noktası"}, {"nokta", "durma noktası"}, {"adim", "adım"}, {"istisna", "istisna"}, {"donanim", "donanım noktası"}, {"bellek", "bellek noktası"}, {"duraklatma", "duraklatıldı"}, {"imlec", "imlecin yeri"}, {"cagri-ic", "çağrılan fonksiyonun başı"}, {"sistem", "sistemin ilk durağı"}, {"modul", "modül yüklendi"}, {"modul-cikti", "modül çıkarıldı"}, {"tls", "TLS geri çağrısı, giriş noktasından önce"}, {"dllmain", "DLL'in girişi"}, {"is-giris", "iş parçacığının ilk komutu"}, {"is-basladi", "iş parçacığı açıldı"}, {"is-bitti", "iş parçacığı bitti"}, {"metin", "hata ayıklama metni yazıldı"}, {"iz", "kayıt bitti"}, {"cagri", "çağrı bitti"}};
  for (auto& [k, v] : n)
    if (s.why == k) return s.why == "istisna" && s.extra ? std::format("istisna {:X}", s.extra) : v;
  return s.why;
}

void toFileInsn(const RunData& d, bool x64, x86::Insn& in) {
  for (int i = 0; i < in.nops; i++) {
    x86::Operand& o = in.op[i];
    if (o.type == x86::OT::Imm && o.size == (x64 ? 8 : 4)) {
      if (const u64 v = d.toFile(x64 ? (u64)o.imm : (u32)o.imm)) o.imm = (i64)v;
    } else if (o.type == x86::OT::Mem && !o.ripRel && !x64) {
      if (o.absMem()) {
        if (const u64 v = d.toFile((u32)o.imm)) o.imm = o.disp = (i64)v;
      } else if (const u64 v = d.toFile((u32)o.disp)) {
        o.disp = (i64)v;
      }
    }
  }
}
std::string flagText(u64 f) {
  static const std::pair<int, const char*> n[] = {{0, "CF"}, {2, "PF"}, {4, "AF"}, {6, "ZF"}, {7, "SF"}, {8, "TF"}, {10, "DF"}, {11, "OF"}};
  std::string s;
  for (auto& [b, t] : n)
    if (f >> b & 1) s += (s.empty() ? "" : " ") + std::string(t);
  return s;
}
std::string errorText(u64 code) {
  if (code)
    for (auto& c : constantsOf(code))
      if (c.starts_with("ERROR_")) return c;
  return {};
}

bool Debugger::available(bool x64, std::string* why) {
  const std::wstring p = helperPath(x64);
  const bool ok = GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
  if (!ok && why) *why = "Hata ayıklama parçası bulunamadı: " + toUtf8(p);
  return ok;
}

void Debugger::onChange(std::function<void()> f) {
  std::lock_guard l(i_->m);
  i_->change = std::move(f);
}
void Debugger::changed() {
  std::function<void()> f;
  {
    std::lock_guard l(i_->m);
    f = i_->change;
  }
  if (f) f();
}

namespace {
double extended(std::string_view s) {  // x87'nin 80 bitlik sayısı, 20 onaltılık harf
  u8 b[10];
  for (size_t i = 0; i < 10; i++) b[i] = (u8)num(s.substr(i * 2, 2));
  u64 m;
  std::memcpy(&m, b, 8);
  const int ex = (b[8] | b[9] << 8) & 0x7FFF;
  const double v = ex == 0x7FFF && m << 1 ? std::nan("") : !m ? 0 : std::ldexp((double)m, ex - 16383 - 63);
  return b[9] & 0x80 ? -v : v;
}
std::array<u8, 16> xmmOf(std::string_view s) {
  std::array<u8, 16> b;
  for (size_t i = 0; i < 16; i++) b[i] = (u8)num(s.substr(i * 2, 2));
  return b;
}
}  // namespace

// ---------------------------------------------------------------- boru

void Debugger::reader() {
  Impl& I = *i_;
  std::string buf;
  std::vector<char> b(1 << 16);
  const std::shared_ptr<HelperLink> link = [&] { std::lock_guard l(I.m); return I.link; }();
  for (int k; (k = link->read(b.data(), (int)b.size())) > 0;) {
    buf.append(b.data(), (size_t)k);
    size_t at = 0;
    for (size_t e; (e = buf.find('\n', at)) != buf.npos; at = e + 1) {
      size_t n = e;
      if (n > at && buf[n - 1] == '\r') n--;
      line(std::string_view(buf).substr(at, n - at));
    }
    buf.erase(0, at);
    data_->pulse();
    changed();
  }
  {
    const u32 crash = link->crashed();
    std::lock_guard l(I.m);
    I.gone = true;
    const bool lost = I.far_ && I.far_->lost();
    const std::string why = lost ? "öteki bilgisayarla bağlantı koptu" : crash ? std::format("hata ayıklama parçası çöktü ({:X})", crash) : "hata ayıklama parçası kapandı";
    if (lost || crash) I.log.push_back(why);
    for (auto& [id, r] : I.replies)
      if (!r.done) r.done = true, r.text = why;
    if (state_ != State::Idle) state_ = State::Ended, serial_++;
    if (lost) I.stop.why = "koptu";
  }
  I.cv.notify_all();
  data_->pulse(true);
  changed();
}

void Debugger::line(std::string_view s) {
  if (s.size() < 2) return;
  trace('<', s);
  Impl& I = *i_;
  if (s[0] == '=' && s[1] == '\t') {
    const size_t a = s.find('\t', 2), b = a == s.npos ? s.npos : s.find('\t', a + 1);
    const u32 id = (u32)strtoul(std::string(s.substr(2, a - 2)).c_str(), nullptr, 10);
    const bool ok = a != s.npos && s.substr(a + 1, 1) == "1";
    std::string text(b == s.npos ? std::string_view() : s.substr(b + 1));
    std::lock_guard l(I.m);
    if (!id) {
      I.ready = true;
      if (!ok) I.readyError = plain(text);
    } else if (auto it = I.replies.find(id); it != I.replies.end()) {
      it->second.done = true, it->second.ok = ok, it->second.text = std::move(text);
    }
    I.cv.notify_all();
    return;
  }
  if (s[1] == '\t') {
    const auto f = split(s, '\t');
    auto at = [&](size_t i) { return i < f.size() ? f[i] : std::string_view(); };
    switch (s[0]) {
      case 'D': {
        std::lock_guard l(I.m);
        if (at(1) == "calisiyor") state_ = State::Running;
        else if (at(1) == "durdu") I.stop = {std::string(at(2)), num(at(3)), (u32)num(at(4)), num(at(5))}, state_ = State::Paused, serial_++;
        else state_ = State::Ended, serial_++;
        I.cv.notify_all();
        break;
      }
      case 'P': {
        std::lock_guard l(I.m);
        pid_ = (u32)num(at(1));
        if (state_ == State::Starting) state_ = State::Running;
        break;
      }
      case 'p': {
        std::lock_guard l(I.m);
        I.exit = (u32)num(at(1));
        break;
      }
      case 'M': {
        std::lock_guard l(I.m);
        const std::string p = plain(at(3));
        I.modules.push_back({num(at(1)), (u32)num(at(2)), p, fileOf(p)});
        break;
      }
      case 'm': {
        std::lock_guard l(I.m);
        std::erase_if(I.modules, [&](const DebugModule& m) { return m.base == num(at(1)); });
        break;
      }
      case 'L': {
        std::lock_guard l(I.m);
        for (std::string t = plain(at(1)); !t.empty();) {
          const size_t k = std::min(t.find('\n'), t.size());
          // Sembol dosyası aranmaz: her modül için yazılan "bulunamadı" satırları kullanıcıya bir şey söylemez
          if (const std::string q = t.substr(0, k); !q.empty() && !q.starts_with("[DIA]") && !q.starts_with("No symbols loaded") && I.log.size() < 20000) I.log.push_back(q);
          t.erase(0, k + 1);
        }
        return;
      }
      case 'Q': {  // arama sonucu: no, satır, yüzde, başlık
        std::lock_guard l(I.m);
        const int no = (int)num(at(1));
        auto t = std::find_if(I.tables.begin(), I.tables.end(), [&](const DebugTable& x) { return x.id == no; });
        if (t == I.tables.end()) t = I.tables.insert(I.tables.end(), DebugTable{no, 0, 0, {}});
        t->rows = (size_t)num(at(2)), t->progress = (int)num(at(3)), t->title = plain(at(4));
        return;
      }
      case 'Y': {
        std::lock_guard l(I.m);
        I.script++;
        return;
      }
      case 'N': {
        std::lock_guard l(I.m);
        I.question = DebugQuestion{(int)num(at(1)), at(2) == "m", plain(at(3)), plain(at(4))};
        return;
      }
      case 'I': return;
      case 'K': {  // çağrının sonucu (ayikla/cagri.h)
        std::lock_guard l(I.m);
        DebugCalled r;
        r.ms = strtod(std::string(at(2)).c_str(), nullptr), r.tid = (u32)num(at(3));
        if (at(1) == "dondu") {
          r.kind = DebugCalled::Returned;
          for (auto x : split(at(4), ' '))
            if (!x.empty()) r.gpr.push_back(num(x));
          for (auto x : split(at(5), ' '))
            if (x.size() >= 32) r.xmm.push_back(xmmOf(x));
          if (at(6).size() >= 20) r.st0 = extended(at(6));
          r.error = (u32)num(at(7)), r.value = at(8);
        } else if (at(1) == "istisna") {
          r.kind = DebugCalled::Fault, r.code = num(at(4)), r.at = num(at(5)), r.a = num(at(6)), r.b = num(at(7));
          for (auto x : split(at(8), ' '))
            if (!x.empty()) r.from.push_back(num(x));
        } else if (at(1) == "birakildi") {
          r.kind = DebugCalled::Dropped, r.at = num(at(4)), r.waits = at(5) == "1";
        } else {
          r.kind = DebugCalled::Ended;
        }
        I.called = std::move(r);
        I.cv.notify_all();
        return;
      }
      case 'J': {
        std::lock_guard l(I.m);
        if (!at(1).empty()) I.wanted = std::pair(at(1)[0], num(at(2)));
        return;
      }
      default: break;
    }
  }
  data_->feed(s);
}

// Program öteki bilgisayardaysa dökümler de oradadır: buraya getirilir
void Debugger::fetchDumps() {
  std::shared_ptr<RemoteLink> away;
  {
    std::lock_guard l(i_->m);
    away = i_->far_;
  }
  if (!away) return;
  const std::string base = toUtf8(away->there(""));
  for (auto& p : data_->sieve().list)
    for (auto& f : p.found) {
      if (!f.dump.starts_with(base)) continue;
      std::string name = f.dump.substr(base.size()), err;
      std::replace(name.begin(), name.end(), '\\', '/');
      std::wstring to = toWide(fileOf(f.dump));
      for (wchar_t& c : to)
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
      const std::wstring dir = sieveFolder() + L"\\" + toWide(std::format("{}-{}", away->name(), p.pid));
      makeFolder(dir);
      const bool ok = away->get(name, dir + L"\\" + to, err);
      if (ok) away->erase(name);
      data_->feed("Z\tD\t" + escaped(f.dump) + "\t" + (ok ? escaped(toUtf8(dir + L"\\" + to)) : ""));
    }
}
bool Debugger::inspect(bool all, std::string& err) {
  std::string out;
  const bool ok = ask({"denetle", all ? "h" : ""}, out, 150000);
  if (!ok) err = out;
  else fetchDumps();
  data_->pulse(true);
  return ok;
}
void Debugger::skipInspect() {
  std::string out;
  ask({"denetle-kes"}, out, 3000);
}

bool Debugger::ask(const std::vector<std::string>& f, std::string& out, int ms) {
  Impl& I = *i_;
  out.clear();
  std::string text;
  for (auto& x : f) text += '\t' + escaped(x);
  u32 id;
  {
    std::lock_guard l(I.m);
    if (I.gone) return out = "program çalışmıyor", false;
    id = I.next++;
    I.replies[id];
  }
  text = std::to_string(id) + text;
  trace('>', text);
  text += '\n';
  bool sent = true;
  {
    std::lock_guard l(I.send);
    for (size_t i = 0; i < text.size() && sent;) {
      const int k = I.link ? I.link->write(text.data() + i, (int)std::min<size_t>(text.size() - i, 1 << 16)) : 0;
      sent = k > 0, i += (size_t)std::max(k, 0);
    }
  }
  std::unique_lock l(I.m);
  const bool done = sent && I.cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return I.replies[id].done; });
  Impl::Reply r = std::move(I.replies[id]);
  I.replies.erase(id);
  if (!done) return out = "hata ayıklayıcı yanıt vermedi", false;
  out = r.ok ? std::move(r.text) : plain(r.text);
  return r.ok;
}

// ---------------------------------------------------------------- başlatma

bool Debugger::start(const Session& s, const RunOptions& o, std::string& err) {
  std::unique_lock one(i_->starting, std::try_to_lock);
  if (!one) return err = "program zaten başlatılıyor", false;
  stop();
  const Image& img = *s.img;
  const bool x64 = img.x64;
  if (img.driver) return err = "Sürücüler (.sys) böyle çalıştırılamaz", false;
  if (img.kind != Image::Pe && !o.pid) return err = "Bu bir " + img.kindName() + ": tek başına çalıştırılamaz", false;
  if (img.path.empty()) return err = "Bu dosya diskte değil: önce dışa aktarıp öyle aç", false;
  if (!available(x64, &err)) return false;
  Impl& I = *i_;
  state_ = State::Starting, pid_ = 0, I.cancel = false;
  auto phase = [&](const std::string& t) {
    { std::lock_guard l(I.m); I.doing = t; }
    changed();
  };
  struct Done { decltype(phase)& f; ~Done() { f(""); } } done{phase};
  auto none = [&] { return state_ = State::Idle, changed(), false; };
  const DebugRemote where = remote();
  std::shared_ptr<HelperLink> link;
  std::shared_ptr<RemoteLink> rem;
  if (where.on()) {
    rem = std::make_shared<RemoteLink>();
    rem->progress = phase, rem->cancel = &I.cancel;
    if (!rem->open(where, err) || !rem->prepare(x64, fullPath(moduleDir()), err)) return none();
    link = rem;
  } else {
    // x64dbg'nin ayarları, durma noktaları ve eklenti ayarları burada durur
    const std::wstring dir = fullPath(userFolder() + (x64 ? L"\\x64dbg\\x64" : L"\\x64dbg\\x32"));
    makeFolder(dir);
    auto p = std::make_shared<HelperProcess>();
    if (!p->start(helperPath(x64), dir, err)) return none();
    link = p;
  }
  std::wstring title = o.pid ? std::format(L"süreç {}", o.pid) : o.args.empty() ? L"argümansız" : o.args;
  if (!o.call.empty()) title = o.call;
  if (o.aside) title = toWide(RunData::kAside);
  if (rem && !o.aside) title += L"  (" + toWide(rem->name()) + L")";
  SYSTEMTIME t;
  GetLocalTime(&t);
  data_->begin(std::format("{:02}.{:02}.{} {:02}:{:02}  {}", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute, toUtf8(title)));
  {
    std::scoped_lock l(I.closing, I.m);
    I.link = link, I.far_ = rem, I.farTrace.clear();
    I.gone = I.ready = false, I.readyError.clear(), I.exit.reset(), I.modules.clear(), I.log.clear(), I.replies.clear(), I.stop = {}, I.live = s.patches(), I.image = s.original;
    I.attached = o.pid != 0, I.tables.clear(), I.question.reset(), I.person = o.person, I.tracing = false, I.script++, I.call = {}, I.called = {};
    I.reader = std::thread([this] { reader(); });
  }
  auto fail = [&](const std::string& m) {
    err = m;
    I.close();
    data_->drop();
    state_ = State::Idle;
    return false;
  };
  {
    std::unique_lock l(I.m);
    if (!I.cv.wait_for(l, std::chrono::seconds(20), [&] { return I.ready || I.gone; }) || I.gone) return l.unlock(), fail("hata ayıklama parçası açılmadı");
    if (!I.readyError.empty()) {
      const std::string m = I.readyError;
      return l.unlock(), fail(m);
    }
  }
  std::string out;
  for (auto& p : o.plugins) {
    std::wstring at = p;
    if ((rem && !rem->plugin(p, x64, at, out)) || !ask({"eklenti", toUtf8(at)}, out)) {
      std::lock_guard l(I.m);
      I.log.push_back("Eklenti yüklenemedi: " + toUtf8(p) + "  " + out);
    }
  }
  if (o.collect)
    for (auto& row : runPlan(s)) {
      const auto f = split(row, '\t');
      std::vector<std::string> q(f.begin(), f.end());
      if (rem && !where.path.empty() && q.size() > 1 && q[0] == "plan") {  // modül adıyla tanınır; orada başka adla duruyor olabilir
        q[1] = fileOf(where.path);
        for (char& c : q[1]) c = (char)tolower((u8)c);
      }
      if (!ask(q, out)) return fail(out);
    }
  {
    const auto notes = s.overrides();
    std::map<u64, Overrides::Stop> on;
    for (auto& [va, stop] : notes->stops)
      if (stop.on) on[va] = stop;
    for (auto& [va, stop] : on)
      if (!ask({"plan-kes", hex(va - img.base), liveExpression(s, stop.condition), liveExpression(s, stop.log, true), stop.silent ? "1" : "", importName(s, va)}, out)) return fail(out);
    std::lock_guard g(I.m);
    I.stops = std::move(on);
  }
  // Go'nun zamanlayıcısı, durma noktasına yeni çarpmış iş parçacığının yerini değiştirebilir; Go'nun kendi hata ayıklayıcısı da bunu kapatır
  if (std::any_of(s.program->funcs.begin(), s.program->funcs.end(), [](const Function& f) { return f.go; })) {
    const wchar_t* was = _wgetenv(L"GODEBUG");
    ask({"ortam", "GODEBUG", (was && *was ? toUtf8(was) + "," : std::string()) + "asyncpreemptoff=1"}, out);
  }
  if (o.person) ask({"soru", "1"}, out);
  I.look = o.collect && !o.aside, closing_ = false;
  ask({"denetim", rem ? "" : toUtf8(fullPath(sieveFolder())), I.look ? "1" : "0"}, out);
  for (auto& ev : o.events) stopOn(ev, true);
  std::string flags = o.collect ? "t" : "";
  if (o.stopAtEntry) flags += 'g';
  if (std::find(o.events.begin(), o.events.end(), "SystemBreakpoint") != o.events.end()) flags += 'b';
  if (o.capture && (img.subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI || (img.dll && o.host.empty()))) flags += 'y';
  if (o.skipAntiCheat) flags += 's';
  std::wstring path = img.path, args = o.args, cwd = o.dir;
  path = fullPath(path);
  if (rem && !o.pid) {
    if (!where.path.empty()) {
      path = toWide(where.path);
      if (!rem->sameFile(img.path, where.path, x64, out)) return fail(out);
    } else if (!rem->target(path, path, out)) return fail(out);
  }
  const std::wstring target = path;
  if (img.dll && !o.pid) {
    if (o.host.empty()) {
      args = L"1500 " + inQuotes(path) + (o.call.empty() ? L"" : L" " + o.call), path = rem ? rem->there(x64 ? "x64dbg/x64/nester-yukle64.exe" : "x64dbg/x32/nester-yukle32.exe") : loaderPath(x64);
    } else {
      path = rem ? o.host : fullPath(o.host);
    }
  }
  if (cwd.empty()) {
    const std::wstring& of = o.host.empty() && img.dll ? target : path;
    if (const size_t k = of.find_last_of(L"\\/"); k != of.npos) cwd = of.substr(0, k);
  }
  phase("");
  const bool started = o.pid ? ask({"bagla", hex(o.pid), "", "", flags}, out, 30000) : ask({"baslat", toUtf8(path), toUtf8(args), toUtf8(cwd), flags}, out, 60000);
  if (!started) return fail(out.empty() ? "program başlatılamadı" : out);
  changed();
  return true;
}

void Debugger::stop(bool look) {
  Impl& I = *i_;
  if (!look) closing_ = true;
  {
    std::lock_guard l(I.m);
    if (!I.link) return;
  }
  std::string out;
  if (alive()) {
    if (closing_) ask({"denetim", "", "0"}, out), ask({"denetle-kes"}, out);
    I.attached ? ask({"ayir"}, out) : ask({"bitir"}, out, 20000);
    if (I.look && !I.attached && !closing_) {  // kapanan programın belleği denetleniyor
      std::unique_lock l(I.m);
      I.cv.wait_for(l, std::chrono::seconds(150), [&] { return state_ == State::Ended || state_ == State::Idle || I.gone; });
    }
    if (ask({"degisen"}, out) && !out.empty()) data_->feed("G\t" + out);
  }
  if (!closing_) fetchDumps();
  ask({"kapat"}, out, 2000);
  I.close();
  if (state_ != State::Idle) state_ = State::Ended;
  data_->pulse(true);
}
bool Debugger::detach(std::string& err) {
  std::string out;
  if (!ask({"ayir"}, out)) return err = out, false;
  {  // bıraktığı, hata ayıklama döngüsü bitince kesinleşir
    std::unique_lock l(i_->m);
    i_->cv.wait_for(l, std::chrono::seconds(5), [&] { return state_ == State::Ended || state_ == State::Idle; });
  }
  if (ask({"degisen"}, out) && !out.empty()) data_->feed("G\t" + out);
  return true;
}

void Debugger::setRemote(DebugRemote r) {
  std::lock_guard l(i_->m);
  i_->remote = std::move(r);
}
DebugRemote Debugger::remote() const {
  std::lock_guard l(i_->m);
  return i_->remote;
}
std::string Debugger::doing() const {
  std::lock_guard l(i_->m);
  return i_->doing;
}
void Debugger::cancelStart() { i_->cancel = true; }
std::string Debugger::place() const {
  const auto l = i_->away();
  return l ? l->name() : "";
}
bool Debugger::tryRemote(const DebugRemote& r, std::string& about, std::string& err) {
  RemoteLink l;
  if (!l.open(r, err)) return false;
  return about = l.about(), true;
}
std::vector<DebugProcess> Debugger::processes(std::string& err) const {
  const DebugRemote r = remote();
  std::vector<DebugProcess> v;
  if (const auto open = i_->away()) return open->processes(v, err), v;
  if (r.on()) {
    RemoteLink l;
    if (l.open(r, err)) l.processes(v, err);
    return v;
  }
  for (auto& p : processList()) v.push_back({p.pid, p.x64, toUtf8(p.name), toUtf8(p.title)});
  return v;
}

DebugStop Debugger::where() const {
  std::lock_guard l(i_->m);
  return i_->stop;
}
std::optional<u32> Debugger::exitCode() const {
  std::lock_guard l(i_->m);
  return i_->exit;
}
std::vector<DebugModule> Debugger::modules() const {
  std::lock_guard l(i_->m);
  return i_->modules;
}
void Debugger::flushLog() {
  std::string out;
  ask({"gunluk"}, out);
}
std::vector<std::string> Debugger::log(size_t from) const {
  std::lock_guard l(i_->m);
  if (from >= i_->log.size()) return {};
  return {i_->log.begin() + (ptrdiff_t)from, i_->log.end()};
}
bool Debugger::wait(int ms) const {
  std::unique_lock l(i_->m);
  auto still = [&] { return state_ == State::Running || state_ == State::Starting; };
  return i_->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return !still(); });
}

// ---------------------------------------------------------------- istekler

// Programı yürüten istek: yanıt gelmeden önce "çalışıyor" sayılır, yoksa hemen ardından gelen wait() eski durağı görürdü
bool Debugger::go(const std::vector<std::string>& f, std::string& err) {
  if (state_ != State::Paused) return err = state_ == State::Running ? "program zaten çalışıyor" : "program çalışmıyor", false;
  state_ = State::Running;
  const u64 before = serial_;
  if (ask(f, err)) return changed(), true;
  if (serial_ == before) state_ = State::Paused;
  return false;
}
bool Debugger::run(std::string& err) { return data_->onward(), go({"devam"}, err); }
bool Debugger::runTo(u64 live, std::string& err) { return go({"kadar", hex(live)}, err); }
bool Debugger::stepInto(std::string& err, int n) { return go({"gir", n > 1 ? hex((u64)n) : ""}, err); }
bool Debugger::stepOver(std::string& err, int n) { return go({"gec", n > 1 ? hex((u64)n) : ""}, err); }
bool Debugger::stepOut(std::string& err) { return go({"cik"}, err); }
bool Debugger::pause(std::string& err) {
  if (state_ != State::Running) return err = "program zaten çalışmıyor", false;
  return ask({"dur"}, err);
}

u64 Debugger::allocate(size_t size, std::string& err) {
  std::string out;
  return ask({"bellek-al", hex(size)}, out) ? num(out) : (err = out, 0);
}
bool Debugger::call(DebugCall c, std::string& err) {
  Impl& I = *i_;
  std::string g, x, w;
  for (auto& [r, v] : c.gpr) g += (g.empty() ? "" : " ") + hex((u64)r) + "=" + hex(v);
  for (auto& [r, v] : c.xmm) {
    x += (x.empty() ? "" : " ") + hex((u64)r) + "=";
    for (u8 b : v) x += std::format("{:02X}", b);
  }
  for (u64 v : c.stack) w += (w.empty() ? "" : " ") + hex(v);
  const std::string flags = std::string(c.inside ? "g" : "") + (c.fresh ? "y" : "") + (c.quiet ? "n" : "");
  DebugCall was;
  DebugCalled wasDone;
  std::vector<std::string> f;
  {
    std::lock_guard l(I.m);
    f = {"cagir", hex(c.fn), g, x, w, flags, std::string(1, returnOf(c.sig, I.image && I.image->x64))};
    was = std::exchange(I.call, std::move(c)), wasDone = std::exchange(I.called, {});  // sonuç, bu isteğin yanıtından önce de gelebilir
  }
  if (go(f, err)) return true;
  std::lock_guard l(I.m);
  I.call = std::move(was), I.called = std::move(wasDone);
  return false;
}
void Debugger::releaseThreads() {
  std::string out;
  ask({"cagri-coz"}, out);
}
bool Debugger::dropCall(std::string& err) {
  std::string out;
  return ask({"cagir-birak"}, out) || (err = out, false);
}
DebugCall Debugger::lastCall() const {
  std::lock_guard l(i_->m);
  return i_->call;
}
DebugCalled Debugger::called() const {
  std::lock_guard l(i_->m);
  return i_->called;
}

std::optional<DebugRegs> Debugger::registers() {
  std::string out;
  if (!ask({"yazmac"}, out)) return {};
  DebugRegs r;
  const auto f = split(out, '\t');
  for (auto x : split(f[0], ' '))
    if (const size_t k = x.find('='); k != x.npos) r.r.push_back({std::string(x.substr(0, k)), num(x.substr(k + 1))});
  if (f.size() > 1)
    for (auto x : split(f[1], ' ')) {
      if (x.size() >= 32) r.xmm.push_back(xmmOf(x));
    }
  if (f.size() > 2)
    for (auto x : split(f[2], ' ')) {
      if (x.size() >= 20) r.st.push_back(extended(x));
    }
  return r;
}
bool Debugger::setRegister(const std::string& name, u64 v, std::string& err) {
  if (!ask({"yazmac-yaz", name, hex(v)}, err)) return false;
  serial_++;
  return changed(), true;
}
std::vector<u8> Debugger::read(u64 at, size_t n, std::vector<u8>* ok) {
  std::string out;
  std::vector<u8> r(n);
  if (ok) ok->assign(n, 0);
  if (!n || !ask({"oku", hex(at), hex(n)}, out)) return ok ? r : std::vector<u8>();
  auto d = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (size_t i = 0; i < n && i * 2 + 1 < out.size(); i++)
    if (const int a = d(out[i * 2]), b = d(out[i * 2 + 1]); a >= 0 && b >= 0) {
      r[i] = (u8)(a << 4 | b);
      if (ok) (*ok)[i] = 1;
    } else if (!ok) {
      r.resize(i);
      break;
    }
  return r;
}
bool Debugger::write(u64 at, std::span<const u8> b, std::string& err) {
  std::string h;
  for (u8 x : b) h += std::format("{:02X}", x);
  if (!ask({"yaz", hex(at), h}, err)) return false;
  serial_++;
  return changed(), true;
}
std::vector<u64> Debugger::find(std::string_view pattern, size_t max, bool writable) {
  std::string p, out;
  for (char c : pattern)
    if (c != ' ') p += c;
  std::vector<u64> r;
  if (ask({"bul", p, hex(max), writable ? "1" : ""}, out, 60000))
    for (auto x : split(out, ' '))
      if (!x.empty()) r.push_back(num(x));
  return r;
}
std::vector<DebugRegion> Debugger::regions() {
  std::string out;
  std::vector<DebugRegion> r;
  if (ask({"harita"}, out))
    for (auto l : split(out, '\t')) {
      const auto f = split(l, ' ');
      if (f.size() < 5) continue;
      DebugRegion x{num(f[0]), num(f[1]), (u32)num(f[2]), (u32)num(f[3]), (u32)num(f[4]), {}};
      if (f.size() > 5) x.info = plain(l.substr((size_t)(f[5].data() - l.data())));
      r.push_back(std::move(x));
    }
  return r;
}
std::vector<DebugThread> Debugger::threads() {
  std::string out;
  std::vector<DebugThread> r;
  if (!ask({"isler"}, out)) return r;
  const auto v = split(out, '\t');
  const u32 cur = (u32)num(v[0]);
  for (size_t i = 1; i < v.size(); i++) {
    const auto f = split(v[i], ' ');
    if (f.size() < 5) continue;
    DebugThread t;
    t.tid = (u32)num(f[0]), t.ip = num(f[1]), t.start = num(f[2]), t.suspended = (u32)num(f[3]), t.current = t.tid == cur;
    if (f.size() > 5) t.name = plain(v[i].substr((size_t)(f[5].data() - v[i].data())));
    r.push_back(std::move(t));
  }
  // Durdurulmuşken hata ayıklayıcı hepsini bir kez askıya alır: o sayılmaz
  u32 all = r.empty() ? 0 : r[0].suspended;
  for (auto& t : r) all = std::min(all, t.suspended);
  for (auto& t : r) t.suspended -= all;
  return r;
}
std::vector<DebugFrame> Debugger::stack() {
  std::string out;
  std::vector<DebugFrame> r;
  if (ask({"yigin"}, out))
    for (auto l : split(out, '\t')) {
      const auto f = split(l, ' ');
      if (f.size() < 3) continue;
      DebugFrame x{num(f[0]), num(f[1]), num(f[2]), {}};
      if (f.size() > 3) x.text = plain(l.substr((size_t)(f[3].data() - l.data())));
      if (x.text == "*cagri") x.call = true, x.text = "Neşter'in çağrısı";
      r.push_back(std::move(x));
    }
  return r;
}
bool Debugger::protect(u64 at, u64 size, u32 protect, std::string& err) {
  if (!ask({"izin", hex(at), hex(size), hex(protect)}, err)) return false;
  serial_++;
  return changed(), true;
}
std::vector<DebugBreak> Debugger::breaks() {
  std::string out;
  std::vector<DebugBreak> r;
  if (ask({"kesler"}, out))
    for (auto l : split(out, '\t')) {
      const auto f = split(l, ' ');
      if (f.size() < 5) continue;
      DebugBreak x{num(f[0]), (int)num(f[1]), f[2] == "1", f[3] == "1", num(f[4]), {}};
      if (f.size() > 5) x.condition = plain(l.substr((size_t)(f[5].data() - l.data())));
      if (std::lock_guard g(i_->m); !x.condition.empty()) {  // adlarıyla yazılmış hâli
        if (auto k = i_->said.find(x.at); k != i_->said.end()) x.condition = k->second;
        else if (auto k2 = i_->stops.find(data_->toFile(x.at)); k2 != i_->stops.end()) x.condition = k2->second.condition;
      }
      r.push_back(std::move(x));
    }
  return r;
}
bool Debugger::setBreak(u64 at, const std::string& condition, const std::string& log, bool silent, std::string& err, const Session* s) {
  if (!ask({"kes", hex(at), s ? liveExpression(*s, condition) : condition, s ? liveExpression(*s, log, true) : log, silent ? "1" : ""}, err)) return false;
  {
    std::lock_guard l(i_->m);
    i_->said[at] = condition;
  }
  serial_++;
  return changed(), true;
}
bool Debugger::clearBreak(u64 at, std::string& err) {
  if (!ask({"kes-sil", hex(at)}, err)) return false;
  serial_++;
  return changed(), true;
}
void Debugger::setStops(const Session& s) {
  Impl& I = *i_;
  if (!alive() || !data_->liveBase()) return;
  std::map<u64, Overrides::Stop> want, was;
  for (auto& [va, t] : s.overrides()->stops)
    if (t.on) want[va] = t;
  {
    std::lock_guard l(I.m);
    was = std::exchange(I.stops, want);
  }
  std::string out;
  auto where = [&](u64 va) {  // API'ye konan noktanın yeri tablodan okunur
    const u64 at = data_->toLive(va);
    if (importName(s, va).empty()) return at;
    const auto b = read(at, s.img->x64 ? 8 : 4);
    u64 v = 0;
    std::memcpy(&v, b.data(), b.size());
    return v;
  };
  for (auto& [va, t] : was)
    if (auto it = want.find(va); it == want.end() || it->second != t) ask({"kes-sil", hex(where(va))}, out);
  for (auto& [va, t] : want)
    if (auto it = was.find(va); it == was.end() || it->second != t) ask({"kes", hex(where(va)), liveExpression(s, t.condition), liveExpression(s, t.log, true), t.silent ? "1" : ""}, out);
}
bool Debugger::watch(u64 at, int size, bool reads, std::string& err) { return ask({"izle", hex(at), hex((u64)size), reads ? "r" : "w"}, err); }
size_t numberSize(char type) { return type == '1' ? 1 : type == '2' ? 2 : type == '8' || type == 'd' ? 8 : 4; }
std::string liveExpression(const Session& s, const std::string& t, bool braces) {
  static const std::set<std::string, std::less<>> regs = [] {
    std::set<std::string, std::less<>> r = {"cip", "csp", "cax", "cbx", "ccx", "cdx", "cbp", "csi", "cdi", "cflags", "eflags", "rflags", "rip", "eip", "ip", "gs", "fs", "cs", "ds", "es", "ss"};
    for (const char* x : {"ax", "bx", "cx", "dx", "si", "di", "bp", "sp"}) r.insert({x, std::string("e") + x, std::string("r") + x, std::string(1, x[0]) + "l", std::string(1, x[0]) + "h", x + std::string("l")});
    for (int i = 8; i < 16; i++) for (const char* x : {"", "d", "w", "b"}) r.insert(std::format("r{}{}", i, x));
    return r;
  }();
  const Image& I = *s.img;
  auto part = [](char c) { return isalnum((u8)c) || c == '_' || c == '?' || c == '@' || c == '$'; };
  std::string r;
  int depth = braces ? 0 : 1;
  for (size_t i = 0; i < t.size();) {
    if (braces && (t[i] == '{' || t[i] == '}')) depth += t[i] == '{' ? 1 : -1;
    if (t[i] == '"' && depth > 0 && !braces) {  // tırnak içi olduğu gibi
      const size_t e = std::min(t.find('"', i + 1), t.size() - 1) + 1;
      r += t.substr(i, e - i), i = e;
      continue;
    }
    if (depth < 1 || !part(t[i])) { r += t[i++]; continue; }
    size_t e = i;
    while (e < t.size() && (part(t[e]) || (t.compare(e, 2, "::") == 0 && e + 2 < t.size() && part(t[e + 2]) && ++e))) e++;
    const std::string w = t.substr(i, e - i);
    // modül:ad, modül.ad ve işlev( ayıklayıcınındır; önünde nokta olan onluk sayıdır
    const char before = i ? t[i - 1] : 0, after = e < t.size() ? t[e] : 0;
    const bool number = w.find_first_not_of("0123456789abcdefABCDEF") == w.npos;
    u64 va = 0;
    if (before != ':' && before != '.' && after != ':' && after != '.' && after != '(' && !regs.count(w) && (!number || w.size() >= 6) && s.program->find(w, va) && I.contains(va) && (s.program->importIndex(va) < 0 || w.starts_with("__imp_")))
      r += '\1' + hex(va - I.base) + '\2';
    else r += w;
    i = e;
  }
  return r;
}
std::string numberText(char type, u64 b) {
  switch (type) {
    case '1': return std::to_string((i32)(signed char)b);
    case '2': return std::to_string((i32)(short)b);
    case '8': return std::to_string((i64)b);
    case 'f': { float f; const u32 x = (u32)b; std::memcpy(&f, &x, 4); return std::format("{}", f); }
    case 'd': { double f; std::memcpy(&f, &b, 8); return std::format("{}", f); }
    default: return std::to_string((i32)b);
  }
}
bool numberBits(char type, std::string t, u64& value, u64& lo, u64& hi, std::string& err) {
  std::erase(t, ' ');
  std::replace(t.begin(), t.end(), ',', '.');
  const bool minus = t.starts_with('-');
  const std::string d = t.substr(minus || t.starts_with('+'));
  const bool hex16 = d.starts_with("0x") || d.starts_with("0X");
  char* e = nullptr;
  auto bad = [&] { return err = "Sayı anlaşılmadı: " + t, false; };
  if (d.empty() || !isdigit((u8)d[0])) return bad();
  if (type == 'f' || type == 'd') {
    const double v = std::strtod(t.c_str(), &e);
    if (*e) return bad();
    const size_t dot = d.find('.');
    const double half = 0.5 * std::pow(10.0, dot == d.npos ? 0.0 : -(double)(d.size() - dot - 1));
    auto pack = [&](double x) { u64 r = 0; if (type == 'f') { const float f = (float)x; std::memcpy(&r, &f, 4); } else std::memcpy(&r, &x, 8); return r; };
    return value = pack(v), lo = pack(v - half), hi = pack(v + half), true;
  }
  errno = 0;
  const u64 v = std::strtoull(d.c_str(), &e, hex16 ? 16 : 10);
  if (*e || errno == ERANGE) return bad();
  const size_t n = numberSize(type) * 8;
  const u64 most = n == 64 ? ~0ull : (1ull << n) - 1;
  if (minus ? v > (most >> 1) + 1 : v > most) return err = std::format("{} sayısı {} bayta sığmıyor", t, n / 8), false;
  return value = lo = hi = (minus ? 0 - v : v) & most, true;
}
bool Debugger::scan(char type, char how, u64 lo, u64 hi, bool again, size_t& count, bool& cut, std::string& err) {
  if (!again) scanType_ = type;
  const std::string h(1, how);
  if (!(again ? ask({"tara-yine", h, hex(lo), hex(hi)}, err, 120000) : ask({"tara", std::string(1, type), h, hex(lo), hex(hi)}, err, 120000))) return false;
  const auto f = split(err, '\t');
  count = (size_t)num(f[0]), cut = f.size() > 1 && f[1] == "1";
  return true;
}
std::vector<DebugNumber> Debugger::scanned(size_t from, size_t most, size_t& total) {
  std::string out;
  std::vector<DebugNumber> r;
  total = 0;
  if (!ask({"tara-oku", hex(from), hex(most)}, out, 30000)) return r;
  const auto f = split(out, '\t');
  total = (size_t)num(f[0]);
  for (size_t i = 1; i < f.size(); i++)
    if (const auto w = split(f[i], ' '); w.size() == 3) r.push_back({num(w[0]), w[1] != "?", num(w[1]), num(w[2])});
  return r;
}
std::string Debugger::guards(u64 base) {
  const auto b = read(base, 0x1000);
  auto at = [&](size_t o, size_t n) { u64 v = 0; if (o + n <= b.size()) std::memcpy(&v, b.data() + o, n); return v; };
  const size_t pe = (size_t)at(0x3C, 4), opt = pe + 24;
  if (at(0, 2) != 0x5A4D || at(pe, 4) != 0x4550) return {};
  const bool x64 = at(opt, 2) == 0x20B;
  const u32 flags = (u32)at(opt + 70, 2), size = (u32)at(opt + (x64 ? 192 : 176) + 4, 4);
  const u64 config = at(opt + (x64 ? 192 : 176), 4);
  std::vector<u8> l;
  if (config && size) l = read(base + config, 0x70);
  auto of = [&](size_t o, size_t n) { u64 v = 0; if (o + n <= l.size() && o + n <= size) std::memcpy(&v, l.data() + o, n); return v; };
  std::string r;
  auto add = [&](bool on, const char* s) { if (on) r += (r.empty() ? "" : " ") + std::string(s); };
  add(flags & 0x40, "ASLR"), add(flags & 0x100, "DEP"), add(flags & 0x4000, "CFG");
  add(x64 ? of(88, 8) != 0 : of(60, 4) != 0, "GS");
  if (!x64) add((flags & 0x400) || (of(64, 4) && of(68, 4)), "SafeSEH");
  return r.empty() ? "yok" : r;
}
bool Debugger::unwatch(u64 at) {
  std::string out;
  return ask({"izle-sil", hex(at)}, out);
}
namespace {
// "kernel32.dll" -> "kernel32"
std::string bare(std::string mod) {
  if (const size_t k = mod.rfind('.'); k != mod.npos && k) mod.resize(k);
  return mod;
}
}  // namespace
std::string Debugger::addressName(u64 a) {
  std::string out;
  if (!ask({"ad", hex(a)}, out)) return {};
  const auto f = split(out, '\t');
  if (f.size() < 3 || f[1].empty()) return {};
  return bare(plain(f[1])) + (f[2].empty() ? "" : "." + plain(f[2]));
}
std::vector<DebugLook> Debugger::look(std::span<const u64> at, size_t bytes) {
  std::vector<DebugLook> r;
  for (size_t i = 0; i < at.size(); i += 512) {
    const auto part = at.subspan(i, std::min<size_t>(512, at.size() - i));
    std::string list, out;
    for (u64 a : part) list += hex(a) + ' ';
    const bool ok = ask({"bak", list, hex(bytes)}, out);
    const auto f = split(out, '\t');
    for (size_t k = 0; k < part.size(); k++) {
      DebugLook x;
      x.at = part[k];
      if (ok && k * 3 + 2 < f.size()) {
        x.module = plain(f[k * 3]), x.label = plain(f[k * 3 + 1]);
        const std::string_view h = f[k * 3 + 2];
        for (size_t j = 0; j + 1 < h.size(); j += 2) x.bytes.push_back((u8)num(h.substr(j, 2)));
        x.code = h.ends_with('!');
      }
      r.push_back(std::move(x));
    }
  }
  return r;
}

std::vector<DebugMeaning> Debugger::explain(const Session& s, std::span<const u64> v, u64 sp) {
  const Program& P = *s.program;
  const bool x64 = s.img->x64;
  std::vector<DebugMeaning> r(v.size());
  const auto seen = look(v);
  std::vector<u64> second;     // gösterdikleri: göstergenin göstergesi metinse o da yazılır
  std::vector<size_t> whose;
  auto first = [&](const DebugLook& l) {
    u64 q = 0;
    if (l.bytes.size() >= (x64 ? 8u : 4u)) std::memcpy(&q, l.bytes.data(), x64 ? 8 : 4);
    return q;
  };
  for (size_t i = 0; i < v.size(); i++) {
    DebugMeaning& m = r[i];
    const DebugLook& l = seen[i];
    const u64 va = data_->toFile(v[i]);
    const std::string text = l.code && !va ? "" : quotedText(l.bytes);  // başka modülün kod baytları metin sanılmasın
    if (va) {
      m.file = va;
      const int f = P.functionContaining(va);
      if (f >= 0) {
        const u64 off = va - P.funcs[(size_t)f].va;
        m.kind = DebugMeaning::Code, m.text = s.functionName((u32)f) + (off ? std::format("+0x{:X}", off) : "");
        continue;
      }
      const std::string label = P.label(va);
      if (!text.empty()) m.kind = DebugMeaning::Text, m.text = text;
      else m.kind = DebugMeaning::Data, m.text = label.empty() ? "veri" : label;
      continue;
    }
    if (!text.empty()) { m.kind = DebugMeaning::Text, m.text = text; continue; }
    if (!l.module.empty()) {
      m.kind = DebugMeaning::Api;
      const std::string mod = bare(l.module);
      if (!l.label.empty()) { m.text = mod + "." + l.label; continue; }
      m.text = mod;
      for (auto& q : modules())
        if (v[i] >= q.base && v[i] - q.base < q.size) m.text += std::format("+0x{:X}", v[i] - q.base);
      continue;
    }
    if (!l.bytes.empty()) {
      const bool stack = sp && (v[i] >= sp ? v[i] - sp < 0x100000 : sp - v[i] < 0x1000);
      m.kind = stack ? DebugMeaning::Stack : DebugMeaning::Data;
      const u64 q = first(l);
      m.text = (stack ? "yığın" : "→ ") + (stack ? std::string() : std::format("{:X}", q));
      if (q > 0xFFFF) second.push_back(q), whose.push_back(i);
      continue;
    }
    if (v[i] > 9 && v[i] <= 0xFFFFFF) {
      m.kind = DebugMeaning::Number, m.text = std::to_string(v[i]);
      if (v[i] >= 0x20 && v[i] < 0x7F) m.text += std::format("  '{}'", (char)v[i]);
    } else if (const i64 n = x64 ? (i64)v[i] : (i32)v[i]; n < 0 && n > -0x100000) {
      m.kind = DebugMeaning::Number, m.text = std::to_string(n);
    }
  }
  if (!second.empty()) {
    const auto two = look(second);
    for (size_t k = 0; k < two.size(); k++) {
      DebugMeaning& m = r[whose[k]];
      std::string t = quotedText(two[k].bytes);
      if (t.empty())
        if (const u64 va = data_->toFile(second[k])) t = P.label(va);
      if (t.empty() && !two[k].label.empty()) t = two[k].label;
      if (!t.empty()) m.text = (m.kind == DebugMeaning::Stack ? "yığın → " : "→ ") + t;
    }
  }
  return r;
}

namespace {
// Yazmaç numarası -> bu mimarideki adı
const char* registerName(int r, bool x64) {
  static const char* const a[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
  static const char* const b[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
  return r < 0 || r > (x64 ? 15 : 7) ? "" : x64 ? a[r] : b[r];
}
bool willJump(u8 cc, u64 flags) {
  const bool c = flags & 1, p = flags & 4, z = flags & 0x40, sf = flags & 0x80, o = flags & 0x800;
  const bool r[] = {o, c, z, c || z, sf, p, sf != o, z || sf != o};
  return r[cc >> 1 & 7] != (bool)(cc & 1);
}
}  // namespace

std::vector<std::string> Debugger::next(const Session& s, const DebugRegs& r) {
  std::vector<std::string> out;
  const bool x64 = s.img->x64;
  const u64 ip = r.ip(), file = data_->toFile(ip);
  const auto code = read(ip, 16);
  x86::Insn in;
  if (code.empty() || !x86::decode(code.data(), code.size(), ip, x64, in) || in.mn == x86::I_nop) return out;
  auto reg = [&](x86::Reg k, int size) -> std::optional<u64> {
    if (k.cls == x86::RC::Rip) return in.next();
    if (k.cls != x86::RC::Gpr && k.cls != x86::RC::GprHi) return {};
    u64 v = r.get(registerName(k.idx, x64));
    if (k.cls == x86::RC::GprHi) v >>= 8;
    return size >= 8 || size <= 0 ? v : v & ((1ull << (size * 8)) - 1);
  };
  auto address = [&](const x86::Operand& o) -> std::optional<u64> {
    if (o.type != x86::OT::Mem || o.seg == x86::SegFS || o.seg == x86::SegGS) return {};
    if (o.absMem()) return (u64)o.imm;
    u64 a = (u64)o.disp;
    if (o.base) {
      const auto b = reg(o.base, 8);
      if (!b) return {};
      a += *b;
    }
    if (o.index) {
      const auto b = reg(o.index, 8);
      if (!b) return {};
      a += *b * o.scale;
    }
    return x64 ? a : a & 0xFFFFFFFF;
  };
  std::vector<u64> ask_;
  std::vector<std::string> heads;
  auto say = [&](const std::string& head, u64 v) { heads.push_back(head), ask_.push_back(v); };
  u64 target = in.target();
  for (int i = 0; i < in.nops && i < 3; i++) {
    const x86::Operand& o = in.op[i];
    if (o.isGpr() && !(i == 0 && (in.mn == x86::I_mov || in.mn == x86::I_lea || in.mn == x86::I_movzx || in.mn == x86::I_movsx || in.mn == x86::I_movsxd || in.mn == x86::I_pop))) {
      if (const auto v = reg(o.reg, o.size)) {
        if (in.flow == x86::Flow::Call || in.flow == x86::Flow::Jump) target = *v;
        say(x86::regName(o.reg, o.size), *v);
      }
    } else if (o.type == x86::OT::Mem) {
      const auto a = address(o);
      if (!a) continue;
      if (in.mn == x86::I_lea) { say(x86::formatOperand(in, o), *a); continue; }
      const int n = std::clamp<int>(o.size, 1, 8);
      const auto b = read(*a, (size_t)n);
      if (b.size() < (size_t)n) { out.push_back(std::format("[{:X}] okunamıyor", *a)); continue; }
      u64 v = 0;
      std::memcpy(&v, b.data(), b.size());
      if (in.flow == x86::Flow::Call || in.flow == x86::Flow::Jump) target = v;
      if (o.size <= 8) say(std::format("[{:X}]", *a), v);
    }
  }
  const auto m = explain(s, ask_, r.sp());
  for (size_t i = 0; i < ask_.size(); i++) out.push_back(heads[i] + " = " + hex(ask_[i]) + (m[i].text.empty() ? "" : "   " + m[i].text));
  if (in.mn == x86::I_jcc) out.push_back(willJump(in.cc, r.get("eflags")) ? "Atlayacak" : "Atlamayacak, sıradaki komuta geçecek");
  if (in.flow == x86::Flow::Call && target) {
    const u64 one[] = {target};
    const auto t = look(one, 0);
    RunSample x;
    x.to = target, x.name = t[0].module + "." + t[0].label;
    if (const u64 va = data_->toFile(target)) x.to = va, x.inside = true;
    const std::string places = file || !t[0].label.empty() ? RunData::callPlaces(s, file, t[0].label) : "";
    // Argümanların bugünkü değerleri: yazmaçlardan ve yığından
    const u64 sp = r.sp();
    const auto st = read(sp, 16 * (x64 ? 8 : 4));
    static const char* const order = "ABCDEFGHIJKLMNOP";  // rax, rcx, rdx, rbx ...
    std::vector<u64> at;
    for (size_t i = 0; i + 1 < places.size(); i += 2) {
      RunValue v;
      v.place = places[i], v.type = places[i + 1];
      const char* gpr = strchr(order, v.place);
      const size_t slot = (size_t)(v.place - '0') * (x64 ? 8 : 4), xmm = (size_t)(v.place - 'a');
      if (gpr) v.v = r.get(registerName((int)(gpr - order), x64));
      else if (v.place >= 'a' && xmm < r.xmm.size()) std::memcpy(&v.v, r.xmm[xmm].data(), 8);
      else if (v.place < 'A' && slot + (x64 ? 8 : 4) <= st.size()) std::memcpy(&v.v, st.data() + slot, x64 ? 8 : 4);
      at.push_back(v.v), x.args.push_back(std::move(v));
    }
    const auto see = look(at, 128);
    for (size_t i = 0; i < x.args.size(); i++) {
      RunValue& v = x.args[i];
      if (strchr("fdxq", v.type)) continue;
      const std::vector<u8>& held = see[i].bytes;
      if (v.type != 'i' && !held.empty()) {
        bool wide = false;
        const std::string text = textIn(held, &wide, v.type == 's' || v.type == 'w' ? 1 : 4);
        if (!text.empty() || v.type == 's' || v.type == 'w') v.kind = wide || v.type == 'w' ? 'w' : 'a', v.text = text;
        else v.kind = 'b', v.text.assign(held.begin(), held.begin() + (ptrdiff_t)std::min<size_t>(held.size(), 64));
      }
      if (const u64 va = data_->toFile(v.v)) v.v = va, v.inside = true;
    }
    if (!places.empty() || x.inside) out.push_back(data_->showCall(s, file, x));
  }
  return out;
}

std::vector<DebugMenu> Debugger::menus() {
  std::string out;
  std::vector<DebugMenu> r;
  if (ask({"menu"}, out))
    for (auto l : split(out, '\t')) {
      const auto f = split(l, ' ');
      if (f.size() < 4) continue;
      r.push_back({(int)num(f[0]), (int)num(f[1]), f[2] == "1", plain(l.substr((size_t)(f[3].data() - l.data())))});
    }
  return r;
}
void Debugger::clickMenu(int id, u64 code, u64 memory) {
  std::string out;
  // Eklentinin menüsü kendi penceresini açabilir (ScyllaHide'ın ayarları): Windows onu Neşter'in arkasında bırakmasın
  if (const std::shared_ptr<HelperLink> link = [&] { std::lock_guard l(i_->m); return i_->link; }()) link->allowForeground();
  ask({"menu-tikla", hex((u64)id), hex(code), hex(memory)}, out);
}
bool Debugger::selectThread(u32 tid, std::string& err) {
  if (!ask({"is-sec", hex(tid)}, err)) return false;
  {
    std::lock_guard l(i_->m);
    i_->stop.tid = tid;
  }
  if (const auto r = registers()) {
    std::lock_guard l(i_->m);
    i_->stop.at = r->ip();
  }
  serial_++;
  return changed(), true;
}
bool Debugger::freezeThread(u32 tid, bool on, std::string& err) {
  if (!ask({on ? "is-dondur" : "is-coz", hex(tid)}, err)) return false;
  serial_++;
  return changed(), true;
}

std::optional<u64> Debugger::evaluate(const std::string& e, const Session* s) {
  std::string out;
  if (!ask({"deger", s ? liveExpression(*s, e) : e}, out)) return {};
  return num(out);
}
bool Debugger::command(const std::string& text, std::string& out) {
  const bool ok = ask({"komut", text}, out, 60000);
  if (ok) out = plain(out);  // komutun günlüğe yazdıkları
  serial_++;
  return changed(), ok;
}
bool Debugger::input(const std::string& text) {
  std::string out;
  return ask({"girdi", text}, out);
}
std::vector<std::wstring> Debugger::shippedPlugins(bool x64) {
  const std::wstring p = helperPath(x64);
  std::vector<std::wstring> v;
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(p).parent_path() / L"eklentiler", ec))
    if (_wcsicmp(e.path().extension().c_str(), x64 ? L".dp64" : L".dp32") == 0) v.push_back(e.path().wstring());
  return v;
}
bool Debugger::loadPlugin(const std::wstring& path, std::string& err) {
  std::wstring at = path;
  if (const auto rem = i_->away(); rem && !rem->plugin(path, !i_->image || i_->image->x64, at, err)) return false;
  return ask({"eklenti", toUtf8(at)}, err);
}

// ---------------------------------------------------------------- x64dbg'nin öteki pencereleri

std::span<const DebugEventKind> debugEventKinds() {
  static const DebugEventKind k[] = {
      {"TlsCallbacks", "TLS geri çağrıları (girişten önce çalışan kod)"},
      {"DllEntry", "Yüklenen DLL'lerin girişi (DllMain)"},
      {"DllLoad", "DLL yüklenince"},
      {"DllUnload", "DLL çıkarılınca"},
      {"ThreadEntry", "Yeni iş parçacığının ilk komutu"},
      {"ThreadStart", "İş parçacığı açılınca"},
      {"ThreadEnd", "İş parçacığı bitince"},
      {"DebugStrings", "Hata ayıklama metni yazılınca"},
      {"Exceptions", "Her istisnada (yakalansa da)"},
      {"SystemBreakpoint", "Sistemin ilk durağı"},
      {"NtTerminateProcess", "Program kapanırken"},
  };
  return k;
}
bool Debugger::stopOn(const std::string& event, bool on) {
  std::string out;
  if (event == "Exceptions") return ask({"ayar", event, "IgnoreRange", on ? "00000000-00000000:first:log:debuggee" : "00000000-00000000:second:nolog:debuggee"}, out);
  return ask({"ayar", "Events", event, on ? "1" : "0"}, out);
}

std::vector<DebugTable> Debugger::tables() const {
  std::lock_guard l(i_->m);
  return i_->tables;
}
DebugRows Debugger::rows(int table, size_t from, size_t most, const std::string& filter) {
  std::string out;
  DebugRows r;
  if (!ask({"tablo", hex((u64)table), hex(from), hex(most), filter}, out, 30000)) return r;
  const auto f = split(out, '\t');
  if (f.size() < 3) return r;
  r.total = (size_t)num(f[0]);
  const size_t cols = (size_t)num(f[1]), cmds = (size_t)num(f[2]);
  size_t i = 3;
  for (size_t k = 0; k < cols && i < f.size(); k++) r.cols.push_back(plain(f[i++]));
  for (size_t k = 0; k < cmds && i + 1 < f.size(); k++, i += 2) r.commands.push_back({plain(f[i]), plain(f[i + 1])});
  for (; cols && i + cols <= f.size(); i += cols) {
    auto& row = r.rows.emplace_back();
    for (size_t k = 0; k < cols; k++) row.push_back(plain(f[i + k]));
  }
  return r;
}
void Debugger::dropTable(int id) {
  std::string out;
  ask({"tablo-sil", hex((u64)id)}, out);
  std::lock_guard l(i_->m);
  std::erase_if(i_->tables, [&](const DebugTable& t) { return t.id == id; });
}

DebugScript Debugger::script() {
  std::string out;
  DebugScript r;
  if (!ask({"betik"}, out)) return r;
  const auto f = split(out, '\t');
  if (f.size() < 4) return r;
  r.ip = (int)num(f[0]), r.running = f[1] == "1", r.error = plain(f[2]), r.said = plain(f[3]);
  for (size_t i = 4; i + 4 <= f.size(); i += 4) r.lines.push_back({(int)num(f[i]), f[i + 1] == "1", plain(f[i + 2]), plain(f[i + 3])});
  return r;
}
u64 Debugger::scriptSerial() const {
  std::lock_guard l(i_->m);
  return i_->script;
}
bool Debugger::loadScript(const std::wstring& path, std::string& err) {
  std::wstring at = path;
  if (const auto rem = i_->away(); rem && !rem->put(path, "betik/" + toUtf8(std::filesystem::path(path).filename().wstring()), at, err)) return false;
  return ask({"betik-yukle", toUtf8(at)}, err);
}
bool Debugger::runScript(std::string& err, bool step, int to) {
  const bool ok = ask({step ? "betik-adim" : "betik-yurut", hex((u64)to)}, err, 24 * 3600 * 1000);
  serial_++;
  return changed(), ok;
}
void Debugger::stopScript() {
  std::string out;
  ask({"betik-dur"}, out);
}
void Debugger::closeScript() {
  std::string out;
  ask({"betik-kapat"}, out);
}
void Debugger::scriptStop(int line) {
  std::string out;
  ask({"betik-nokta", hex((u64)line)}, out);
  std::lock_guard l(i_->m);
  i_->script++;
}
void Debugger::scriptGo(int line) {
  std::string out;
  ask({"betik-yer", hex((u64)line)}, out);
}

std::vector<DebugSymbol> Debugger::symbols(const Session& s, u64 module, const std::string& filter, size_t most, size_t* total) {
  std::string out;
  std::vector<DebugSymbol> r;
  if (!ask({"semboller", hex(module), filter, hex(most)}, out, 60000)) return r;
  const auto v = split(out, '\t');
  if (total) *total = (size_t)num(v[0]);
  for (size_t i = 1; i < v.size(); i++) {
    const auto f = split(v[i], ' ');
    if (f.size() < 4) continue;
    r.push_back({num(f[0]), (int)num(f[1]), (u32)num(f[2]), plain(v[i].substr((size_t)(f[3].data() - v[i].data())))});
  }
  if (module && module == data_->liveBase()) {
    std::unordered_set<u64> have;
    for (auto& x : r) have.insert(x.at);
    auto low = [](std::string t) { for (char& c : t) c = (char)tolower((u8)c); return t; };
    const std::string want = low(filter);
    size_t more = 0;
    for (auto& f : s.program->funcs) {
      const u64 at = data_->toLive(f.va);
      if (!at || have.count(at)) continue;
      std::string n = s.program->functionName(f);
      if (n.starts_with("sub_") || (!want.empty() && low(n).find(want) == n.npos)) continue;
      if (more++, r.size() < most) r.push_back({at, 2, 0, std::move(n)});
    }
    if (total) *total += more;
  }
  return r;
}
std::vector<DebugHandle> Debugger::handles() {
  std::string out;
  std::vector<DebugHandle> r;
  if (!ask({"tutamaclar"}, out, 30000)) return r;
  const auto v = split(out, '\t');
  for (size_t i = 0; i + 2 <= v.size(); i += 2) {
    const auto f = split(v[i], ' ');  // türün adında boşluk olabilir
    if (f.size() >= 3) r.push_back({num(f[0]), (u32)num(f[1]), plain(v[i].substr((size_t)(f[2].data() - v[i].data()))), plain(v[i + 1])});
  }
  return r;
}
std::vector<DebugWindow> Debugger::windows() {
  std::string out;
  std::vector<DebugWindow> r;
  if (!ask({"pencereler"}, out)) return r;
  const auto v = split(out, '\t');
  for (size_t i = 0; i + 3 <= v.size(); i += 3) {
    const auto f = split(v[i], ' ');
    if (f.size() < 7) continue;
    DebugWindow w;
    w.handle = num(f[0]), w.parent = num(f[1]), w.tid = (u32)num(f[2]), w.style = (u32)num(f[3]), w.proc = num(f[4]), w.enabled = f[5] == "1", w.size = std::string(f[6]);
    w.cls = plain(v[i + 1]), w.title = plain(v[i + 2]);
    r.push_back(std::move(w));
  }
  return r;
}
std::vector<DebugLink> Debugger::links() {
  std::string out;
  std::vector<DebugLink> r;
  if (ask({"baglantilar"}, out))
    for (auto l : split(out, '\t')) {
      const auto f = split(l, ' ');
      if (f.size() < 5) continue;
      auto end = [&](size_t i) { return std::string(f[i]) + ":" + std::string(f[i + 1]); };
      r.push_back({end(0), end(2), plain(l.substr((size_t)(f[4].data() - l.data())))});
    }
  return r;
}
std::vector<std::pair<u64, u64>> Debugger::sehChain() {
  std::string out;
  std::vector<std::pair<u64, u64>> r;
  if (ask({"seh"}, out))
    for (auto l : split(out, '\t'))
      if (const auto f = split(l, ' '); f.size() >= 2) r.push_back({num(f[0]), num(f[1])});
  return r;
}

std::optional<std::pair<char, u64>> Debugger::wanted() {
  std::lock_guard l(i_->m);
  return std::exchange(i_->wanted, std::nullopt);
}
std::optional<DebugQuestion> Debugger::question() const {
  std::lock_guard l(i_->m);
  return i_->question;
}
void Debugger::answer(bool yes, const std::string& text) {
  {
    std::lock_guard l(i_->m);
    i_->question.reset();
  }
  std::string out;
  ask({"cevap", yes ? "1" : "0", text}, out);
}

// ---------------------------------------------------------------- iz kaydı

std::wstring Debugger::tracePath() const { return userFolder() + (i_->image && !i_->image->x64 ? L"\\calisma\\iz.trace32" : L"\\calisma\\iz.trace64"); }
bool Debugger::tracing() const {
  std::lock_guard l(i_->m);
  return i_->tracing;
}
void Debugger::stopTrace() {
  std::string out;
  ask({"iz-dur"}, out);
  const auto rem = i_->away();
  std::string name;
  {
    std::lock_guard l(i_->m);
    i_->tracing = false;
    name = std::exchange(i_->farTrace, "");
  }
  if (!rem || name.empty()) return;
  if (!rem->get(name, tracePath(), out)) {
    std::lock_guard l(i_->m);
    i_->log.push_back("Kayıt öteki bilgisayardan alınamadı: " + out);
  }
  rem->erase(name);
}
bool Debugger::startTrace(const Session& s, bool into, Scope scope, const std::string& until, u64 most, std::string& err) {
  if (scope == Scope::Own) {
    const Program& P = *s.program;
    // Program henüz başlangıç kodundaysa kayıt main'den başlar
    const int at = P.functionContaining(data_->toFile(where().at));
    if (at >= 0 && P.funcs[(size_t)at].library && P.funcs[(size_t)at].va == s.img->entry() && P.mainVa) {
      if (!runTo(data_->toLive(P.mainVa), err)) return false;
      if (!wait(60000)) return err = "program main'e gelmedi", false;
      if (!alive() || !paused()) return err = "program main'e gelmeden bitti", false;
    }
    struct Part { u64 a, b; bool library; };
    std::vector<Part> v;
    for (auto& f : P.funcs)
      for (auto& b : f.blocks) v.push_back({b.start, b.end, f.library && !f.thunk});
    std::sort(v.begin(), v.end(), [](const Part& x, const Part& y) { return x.a < y.a; });
    std::string list;
    for (size_t i = 0; i < v.size();) {
      size_t k = i + 1;
      while (k < v.size() && v[k].library == v[i].library) k++;
      if (v[i].library) list += std::format("{:X}:{:X} ", data_->toLive(v[i].a), data_->toLive(v[i].a) + (v[k - 1].b - v[i].a));
      i = k;
    }
    if (!ask({"iz-atla", list}, err)) return false;
  }
  if (scope != Scope::System) {  // sistem kodu adımlanmaz; iz oradan programın hangi yerlerine dönebilir
    const Program& P = *s.program;
    auto foreign = [&](u64 va) {
      const int f = P.functionContaining(va);
      return f >= 0 && P.funcs[(size_t)f].library && scope == Scope::Own;
    };
    auto listOf = [&](std::vector<u64>& v, size_t most) {
      std::string t;
      std::sort(v.begin(), v.end()), v.erase(std::unique(v.begin(), v.end()), v.end());
      if (v.size() > most) v.resize(most);
      for (u64 a : v) t += std::format("{:X} ", data_->toLive(a));
      return t;
    };
    // Windows'un ya da kitaplığın çağırabilecekleri: pencere işlevi, karşılaştırma, sanal fonksiyonlar
    std::vector<u64> called, table, blocks, bodies;
    for (auto& f : P.funcs) {
      if (f.thunk || f.ehOwner || (f.library && scope == Scope::Own)) continue;
      bool code = false, data = false;
      for (auto& r : P.xrefsTo(f.va)) code |= r.kind == XrefKind::Address, data |= r.kind == XrefKind::Pointer;
      if (code) called.push_back(f.va);
      else if (data) table.push_back(f.va);
    }
    if (called.size() < 2000) called.insert(called.end(), table.begin(), table.begin() + (ptrdiff_t)std::min(table.size(), 2000 - called.size()));
    // İstisna olunca: süzgeç, catch ve finally çağrılıp döner; __except gövdesine ve GCC'nin bloklarına atlanır
    for (auto& b : P.eh) {
      if (foreign(b.func)) continue;
      if (b.kind == EhBlock::Except || b.pad) bodies.push_back(b.handler);
      else blocks.push_back(b.handler);
      if (b.filter) blocks.push_back(b.filter);
    }
    // longjmp, setjmp'in döndüğü yere gelir
    auto after = [&](u64 target) {
      for (auto& r : P.xrefsTo(target)) {
        x86::Insn in;
        if (r.kind == XrefKind::Call && s.img->contains(r.from, 16) && !foreign(r.from) && x86::decode(s.img->at(r.from), 16, r.from, s.img->x64, in)) bodies.push_back(r.from + in.len);
      }
    };
    for (auto& m : s.img->imports)
      if (m.name.find("setjmp") != m.name.npos) after(m.iat);
    for (auto& f : P.funcs)
      if ((f.library || f.thunk) && P.symbol(f.va).find("setjmp") != std::string::npos) after(f.va);
    if (!ask({"iz-gir", listOf(called, 2000), listOf(blocks, 4000), listOf(bodies, 4000)}, err)) return false;
  }
  const std::wstring p = fullPath(tracePath());
  makeFolder(p.substr(0, p.rfind(L'\\')));
  removeFile(p);  // motor dosyanın sonuna ekler
  // Öteki bilgisayarda oraya yazılır, kayıt bitince buraya getirilir
  const auto rem = i_->away();
  const std::string name = rem ? std::format("iz/{}{}", randomKey(), toUtf8(std::filesystem::path(p).extension().wstring())) : "";
  if (!ask({"iz-basla", rem ? toUtf8(rem->there(name)) : toUtf8(p)}, err)) return false;
  {
    std::lock_guard l(i_->m);
    i_->tracing = true, i_->farTrace = name;
  }
  if (go({"iz-yurut", into ? "gir" : "gec", liveExpression(s, until), hex(most), scope == Scope::Own ? "own" : scope == Scope::File ? "user" : "none"}, err)) return true;
  return stopTrace(), false;
}

std::vector<TraceRow> Debugger::describe(const Session& s, const TraceFile& t, size_t from, size_t n) {
  const Program& P = *s.program;
  const bool x64 = t.x64();
  std::vector<TraceRow> r;
  std::vector<u64> want;            // anlamı sorulan değerler
  struct Part { size_t row; std::string head; };
  std::vector<Part> parts;          // want ile aynı sırada; başı boşsa satırın yeridir
  for (TraceStep& x : t.steps(from, n)) {
    const size_t k = r.size();
    TraceRow& y = r.emplace_back();
    y.file = data_->toFile(x.ip);
    x86::Insn in;
    bool stack = false;
    if (x86::decode(x.code.data(), x.code.size(), y.file ? y.file : x.ip, x64, in)) {
      if (y.file) toFileInsn(*data_, x64, in);
      y.text = y.file ? x86::format(in, P.formatOptions()) : x86::format(in);
      stack = in.mn == x86::I_push || in.mn == x86::I_pop || in.flow == x86::Flow::Call || in.flow == x86::Flow::Ret;
    }
    want.push_back(x.ip), parts.push_back({k, ""});
    bool any = false;
    for (int i = 0; i < 16; i++)
      if (x.regs[(size_t)i] != x.after[(size_t)i] && !(i == 4 && stack)) any = true, want.push_back(x.after[(size_t)i]), parts.push_back({k, std::format("{} = {:X}", TraceFile::regName(i, x64), x.after[(size_t)i])});
    for (auto& m : x.mem) {
      const u64 file = data_->toFile(m.at);
      const std::string at = file ? P.label(file) : "";
      const std::string head = "[" + (at.empty() ? hex(file ? file : m.at) : at) + "]";
      if (m.was != m.now) want.push_back(m.now), parts.push_back({k, head + std::format(" = {:X}", m.now)});
      else if (!any && !stack) want.push_back(m.now), parts.push_back({k, head + std::format(" içinde {:X}", m.now)});
    }
    y.step = std::move(x);
  }
  // Program kapandıysa başka modüllerin adları ve metinler okunamaz; dosyanın kendi adları yine çıkar
  const auto m = explain(s, want);
  for (size_t i = 0; i < parts.size(); i++) {
    TraceRow& y = r[parts[i].row];
    if (parts[i].head.empty()) {
      if (m[i].kind == DebugMeaning::Code || m[i].kind == DebugMeaning::Api) y.where = m[i].text;
      continue;
    }
    y.effect += (y.effect.empty() ? "" : ",  ") + parts[i].head;
    if (!m[i].text.empty() && m[i].kind != DebugMeaning::Number) y.effect += "  " + m[i].text;
  }
  return r;
}

void Debugger::setPatches(const Patches& list) {
  Impl& I = *i_;
  if (!alive() || !data_->liveBase()) return;
  Patches was;
  {
    std::lock_guard l(I.m);
    was = std::exchange(I.live, list);
  }
  std::string err;
  const auto a = was.empty() ? I.image : patchedImage(*I.image, was, err), b = list.empty() ? I.image : patchedImage(*I.image, list, err);
  if (!a || !b) return;
  // Adres taşıyan hücreler, yükleyicinin düzelttiği hâliyle karşılaştırılır ve yazılır; yalnız değişen baytlar yazılır
  const u64 slide = data_->liveBase() - I.image->base;
  const u32 w = (u32)I.image->ptrSize();
  auto byteOf = [&](const Image& m, u32 rva) -> u8 {
    const auto r = std::upper_bound(m.relocs.begin(), m.relocs.end(), rva);
    const bool cell = r != m.relocs.begin() && rva - r[-1] < w;
    const u8* p = m.at(m.base + (cell ? r[-1] : rva));
    if (!p || !cell) return p ? *p : 0;
    u64 v = 0;
    std::memcpy(&v, p, w);
    return (u8)((v + slide) >> 8 * (rva - r[-1]));
  };
  std::set<u32> touched;  // yamanın değdiği hücrenin kalanı da değişebilir
  for (const Patches* v : {(const Patches*)&was, &list})
    for (auto& p : *v)
      for (u32 at = p.rva - std::min(p.rva, w - 1); at < p.end() + w - 1; at++) touched.insert(at);
  for (auto it = touched.begin(); it != touched.end();) {
    const u32 at = *it;
    std::vector<u8> bytes;
    for (; it != touched.end() && *it == at + bytes.size() && byteOf(*a, *it) != byteOf(*b, *it); ++it) bytes.push_back(byteOf(*b, *it));
    if (bytes.empty()) ++it;
    else write(data_->liveBase() + at, bytes, err);
  }
}

}  // namespace nester
