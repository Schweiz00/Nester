// Neşter arayüzü - yapay zekâ köprüsü. Borudan gelen istekler tek iş parçacığında sırayla çalışır. Notları değiştiren kısa
// komutlar pencerenin iş parçacığında yapılır (arayüz de oradan okur); okuyan ve programı yürüten uzun komutlar burada.
#include "bridge.h"

#include <windows.h>

#include <sddl.h>

#include <chrono>
#include <filesystem>
#include <list>

#include "debug.h"
#include "nester/diff.h"
#include "nester/json.h"
#include "nester/mcp.h"
#include "nester/pipe.h"
#include "platform.h"

using namespace ui;

namespace app {
namespace {

struct Client {
  std::shared_ptr<LinePipe> pipe;
  std::string who;
  bool own = false, ready = false;  // own: Neşter'in kendi sohbeti
  std::thread th;
  std::atomic<bool> over = false;
};
struct Job {
  std::shared_ptr<Client> client;
  Json id;
  std::string text;
  ToolCall call;
  bool patched = false;  // yama yapıldı, yeni analiz bekleniyor
  std::shared_ptr<Doc> using_;
  std::shared_ptr<ScriptRun> script;  // betik sayfasından
};

std::mutex g_m;
std::condition_variable g_cv;
std::deque<std::shared_ptr<Job>> g_jobs;
std::shared_ptr<Job> g_job;       // çalışan
std::list<std::shared_ptr<Client>> g_clients;
std::shared_ptr<Doc> g_doc;       // açık dosya; öteki iş parçacıkları buradan okur
std::optional<BridgeAsk> g_ask;
int g_answer = 0;                 // 1 evet, 2 hayır
u64 g_no = 0;
std::set<std::string> g_always;   // "hep izin ver" denen dosyalar
std::string g_granted;            // izin verilen ve hâlâ çalışan dosya: adımlar için yeniden sorulmaz
std::deque<BridgeRow> g_rows;
std::string g_now;
std::atomic<bool> g_stop = false, g_over = false;
std::atomic<int> g_running = 0;
std::atomic<u64> g_used = 0;      // kullanıcı bu pencereyi en son ne zaman kullandı
HANDLE g_end = nullptr;
std::thread g_listen, g_work;

std::string firstWord(const std::string& s) { return s.substr(0, s.find_first_of(" \t\n")); }
std::string restOf(const std::string& s) {
  const size_t k = s.find_first_not_of(" \t\n", firstWord(s).size());
  return k == s.npos ? "" : s.substr(k);
}
std::string bare(std::string s) {
  if (s.size() > 1 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
  return s;
}
bool oneOf(const std::string& w, std::initializer_list<const char*> list) { return std::any_of(list.begin(), list.end(), [&](const char* k) { return w == k; }); }

std::shared_ptr<Doc> current() {
  std::lock_guard l(g_m);
  return g_doc;
}

void say(Job& j, const std::string& s) {
  if (j.call.status() == s) return;
  {
    std::lock_guard l(g_m);
    g_now = s;
  }
  j.call.status(s);
  if (j.client->pipe) j.client->pipe->write(Json::object({{"id", j.id}, {"durum", s}}).dump());
  plat::wake();
}

// İşi pencerenin iş parçacığında yaptırır; istek kesildiyse ya da pencere kapanıyorsa yapılmadan döner
bool onWindow(const ToolCall& call, std::function<void()> f) {
  struct Slot {
    std::mutex m;
    std::condition_variable cv;
    int state = 0;  // 0 bekliyor, 1 başladı, 2 bitti, 3 vazgeçildi
  };
  auto s = std::make_shared<Slot>();
  later([s, f = std::move(f)] {
    {
      std::lock_guard l(s->m);
      if (s->state) return;
      s->state = 1;
    }
    f();
    {
      std::lock_guard l(s->m);
      s->state = 2;
    }
    s->cv.notify_all();
  });
  std::unique_lock l(s->m);
  for (;;) {
    if (s->cv.wait_for(l, std::chrono::milliseconds(50), [&] { return s->state == 2; })) return true;
    if (!s->state && (g_stop || call.stopped())) return s->state = 3, false;
  }
}
bool pause(const ToolCall& call, int ms) {
  for (; ms > 0 && !g_stop && !call.stopped(); ms -= 20) Sleep(20);
  return !g_stop && !call.stopped();
}

// ---------------------------------------------------------------- izin

// "Hep izin ver" yalnız incelenen dosyanın klasörüne yazmayı kapsar: yapay zekâ başka yere program bırakamasın
bool besideFile(const Doc& d, const std::string& line) {
  std::error_code ec;
  const auto dir = std::filesystem::weakly_canonical(std::filesystem::path(d.path).parent_path(), ec), to = std::filesystem::weakly_canonical(std::filesystem::path(toWide(bare(restOf(line)))).parent_path(), ec);
  return !dir.empty() && !_wcsicmp(dir.c_str(), to.c_str());
}

bool allowed(Job& j, const Doc& d, Session::Need need, const std::string& line, std::string& out) {
  const std::string sha = d.img().sha256, w = firstWord(line);
  const bool elsewhere = need == Session::Need::Save && !besideFile(d, line);
  const bool starts = oneOf(w, {"calistir", "baslat"});
  {
    std::lock_guard l(g_m);
    if (need != Session::Need::Outside && !elsewhere && g_always.count(sha)) return true;
    if (need == Session::Need::Run && !starts && g_granted == sha && d.s->debugging()) return true;
    g_ask = BridgeAsk{++g_no, need, line, j.client->who, d.name, sha}, g_answer = 0;
  }
  say(j, "kullanıcının izni bekleniyor");
  if (HWND h = (HWND)plat::handle(); h && !plat::focused()) {
    FLASHWINFO f{sizeof f, h, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
    FlashWindowEx(&f);
  }
  std::unique_lock l(g_m);
  while (!g_answer && !g_stop && !j.call.stopped()) g_cv.wait_for(l, std::chrono::milliseconds(100));
  g_ask.reset(), g_now.clear();
  if (g_answer == 1) {
    if (need == Session::Need::Run || w == "baglan") g_granted = sha;
    return true;
  }
  out = "kullanıcı izin vermedi";
  return false;
}

// Betik bir dosyaya yazmak istiyor
bool allowedFile(Job& j, const std::wstring& path, std::string& err) {
  const auto d = current();
  if (d && allowed(j, *d, Session::Need::Save, "dosyayayaz " + toUtf8(path), err)) return true;
  if (err.empty()) err = "açık dosya yok";
  return false;
}

// ---------------------------------------------------------------- pencereye özgü komutlar

const char* const kWindowHelp =
    "ekran                       kullanıcının baktığı sayfa, adres ve fonksiyon\n"
    "goster ADRES [kod|asm|grafik|hex]   kullanıcının ekranını oraya götürür\n"
    "ac DOSYA                    başka bir dosyayı açar\n"
    "sonuc                       uzun süren işin çıktısını verir\n";

std::string screen() {
  if (loading && !loading->done) return "bir dosya açılıyor\n";
  if (!doc) return "açık dosya yok\n";
  std::string s = "dosya: " + doc->name + (doc->path.empty() ? "" : "  " + toUtf8(doc->path)) + "\nsayfa: " + pageName(here.page) + "\n";
  s += "adres: " + hex(here.va);
  if (const int f = curFunc(); f >= 0) s += "  " + funcTitle((u32)f);
  s += "\n";
  if (debugAlive()) s += "çalışan program: " + debugNote() + "\n";
  if (const size_t n = doc->s->patches().size()) s += std::format("yama: {}\n", n);
  return s;
}

bool show(Job& j, const std::string& what, std::string& out) {
  bool ok = false;
  onWindow(j.call, [&] {
    if (!doc) return void(out = "açık dosya yok");
    std::string w = what;
    Page p = Page::Count;
    if (const size_t k = w.find_last_of(" \t"); k != w.npos) {
      const std::string t = w.substr(k + 1);
      p = t == "kod" || t == "c" ? Page::Code : t == "asm" ? Page::Asm : t == "grafik" ? Page::Graph : t == "hex" ? Page::Hex : Page::Count;
      if (p != Page::Count) w = w.substr(0, w.find_last_not_of(" \t", k) + 1);
    }
    u64 va = 0;
    if (!doc->p().find(bare(w), va) || !doc->img().contains(va)) return void(out = "bulunamadı: " + w);
    if (p == Page::Count) p = doc->img().isCode(va) && doc->p().functionContaining(va) >= 0 ? Page::Code : doc->img().isCode(va) ? Page::Asm : Page::Hex;
    go(va, p), ok = true;
    out = "gösterildi: " + std::string(pageName(p)) + ", " + hex(va);
  });
  return ok;
}

bool openIt(Job& j, const std::string& path, std::string& out) {
  std::error_code ec;
  std::optional<Image::RawCode> as;
  const std::wstring p = Session::rawArgs(toWide(path), as);
  if (p.empty() || !std::filesystem::is_regular_file(p, ec)) return out = "böyle bir dosya yok: " + toUtf8(p), false;
  bool refused = false, chat = false;
  const bool sent = onWindow(j.call, [&] {
    if (debugAlive()) return void(refused = true);
    chat = here.page == Page::Assistant;
    openFile(p, as, false);
    if (chat) here.page = Page::Assistant;
  });
  if (refused) return out = "program çalışıyor; önce bitir", false;
  if (!sent) return out = "kullanıcı durdurdu", false;
  for (;;) {
    bool wait = false;
    std::string note;
    if (!pause(j.call, 100) || !onWindow(j.call, [&] {
          if (!loading) {
            if (chat && here.page == Page::Overview) here.page = Page::Assistant;
            return;
          }
          std::lock_guard l(loading->m);
          wait = !loading->done || loading->doc;
          note = loading->done ? loading->err : std::format("dosya inceleniyor %{:.0f}", loading->at * 100);
        })) {
      later([] { if (loading) loading->cancel = true; });
      return out = "kullanıcı durdurdu", false;
    }
    if (wait) {
      say(j, note);
      continue;
    }
    if (!note.empty()) return out = note, false;
    const auto d = current();
    if (!d || _wcsicmp(d->path.c_str(), p.c_str())) return out = "dosya açılmadı", false;
    return d->s->command("ozet", out);
  }
}

// ---------------------------------------------------------------- komut

// Yamadan sonra dosya arka planda yeniden incelenir: yeni hâli gelene dek bekler
bool settle(Job& j, std::string& out) {
  if (!j.patched) return true;
  for (bool first = true;; first = false) {
    bool busy = false;
    std::string err;
    if (!onWindow(j.call, [&] {
          float at = 0;
          busy = doc && (doc->s->stale() || patching(at));
          if (!busy) err = takePatchError();
        }))
      return true;
    if (!busy) return j.patched = false, err.empty() || (out = "yama uygulanamadı: " + err, false);
    if (first) say(j, "dosya yeniden inceleniyor");
    if (!pause(j.call, 60)) return true;
  }
}

// Eski sürümün adlarını taşımak: iki dosyayı incelemek uzun, yazması kısa
bool transferFrom(Job& j, const Doc& d, const std::string& path, std::string& out) {
  std::string err;
  std::optional<Image::RawCode> as;
  const std::wstring from = Session::rawArgs(toWide(path), as);
  const auto img = Session::image(from, err, as ? &*as : nullptr);
  const std::shared_ptr<Session> old = img ? Session::open(img, err) : nullptr;
  if (!old) return out = err, false;
  const ProgramDiff diff = compare(d.p(), *old->program);
  return onWindow(j.call, [&] {
           const TransferResult t = d.s->transfer(*old, diff);
           touched();
           out = std::format("{} fonksiyon adı, {} veri adı, {} yorum, {} imza, {} değişken, {} tip", t.functions, t.data, t.comments, t.protos, t.locals, t.types);
         }) ||
         (out = "kullanıcı durdurdu", false);
}

bool run(Job& j, std::string line, std::string& out, bool& halt) {
  const std::string w = firstWord(line), a = bare(restOf(line));
  const bool patches = oneOf(w, {"yama", "yama-sil", "geri", "ileri", "yamalar"}) || Session::worksStale(line);
  if (!patches)
    if (std::string err; !settle(j, err)) return halt = true, out = err, false;
  if (w == "ekran") return onWindow(j.call, [&] { out = screen(); }), true;
  if (w == "goster") return show(j, a, out);
  if (w == "ac") return openIt(j, a, out);
  const std::shared_ptr<Doc> d = current();
  if (!d) return out = "Neşter'de açık dosya yok: ac DOSYA ile aç ya da kullanıcıdan açmasını iste", false;
  Session& s = *d->s;
  // Klasörsüz yazılmış ad, incelenen dosyanın yanına yazılır
  if (const std::filesystem::path to = toWide(a); w == "yama-yaz" && !a.empty() && to.is_relative()) line = w + " " + toUtf8((std::filesystem::path(d->path).parent_path() / to).wstring());
  if (const Session::Need need = s.need(line); need != Session::Need::None && !allowed(j, *d, need, line, out)) return halt = true, false;
  {
    std::lock_guard l(g_m);
    j.using_ = d;
  }
  say(j, line.substr(0, line.find('\n')).substr(0, 160));
  s.interrupt = false;
  if (w == "aktar") return transferFrom(j, *d, a, out);
  const bool edits = patches || oneOf(w, {"ad", "yorum", "tip", "tip-dosya", "tip-sil", "imza", "genel", "yerel", "yerel-tip", "sayi", "isaret", "isaret-sil", "etiket", "kaydet", "kes", "kes-yaz", "kes-sil", "calisma-sil", "yama-yaz"});
  if (edits) {
    if (oneOf(w, {"imza", "yerel", "yerel-tip"})) {  // bunlar fonksiyonun C kodunu ister: pencereyi bekletmesin
      u64 va = 0;
      if (s.program->find(firstWord(a), va))
        if (const int f = s.program->functionContaining(va); f >= 0) s.code((u32)f);
    }
    bool ok = false;
    if (!onWindow(j.call, [&] {  // bu arada yeniden inceleme bitmiş olabilir: o anki oturuma yapılır
          if (!doc || doc->img().sha256 != d->img().sha256) return void(out = "dosya değişti");
          ok = doc->s->command(line, out);
          if (ok && doc->s->dirty()) touched();
          j.patched |= patches && doc->s->stale();
        }))
      return out = "kullanıcı durdurdu", false;
    return ok;
  }
  // cagir programı bulduğu yerde bırakır: kullanıcının baktığı yer değişmez
  const bool calls = w == "cagir" && firstWord(a) != "gir";
  const bool runs = oneOf(w, {"calistir", "baslat", "baglan"}) || (w == "cagir" && !s.debugging()), moves = runs || oneOf(w, {"devam", "dur", "bekle", "gir", "gec", "cik", "git-kadar", "bitir", "birak", "kayit-al", "betik-calistir", "x64dbg", "cagir", "cagir-birak"});
  if (moves && !onWindow(j.call, [&] {
        if (runs) debugForAssistant(*d, !calls);
        else if (!calls) debugFollow();
      }))
    return out = "kullanıcı durdurdu", false;
  if (moves) g_running++;
  j.call.whenStopped([d] { d->s->interrupt = true; });
  bool ok = false;
  try {
    ok = s.command(line, out);
  } catch (const std::exception& e) {
    out = std::string("beklenmeyen hata: ") + e.what();
  }
  j.call.whenStopped({});
  if (moves) g_running--;
  if (w == "yardim") {
    const std::string more = a.empty() ? kWindowHelp : "";
    std::string rows = more;
    for (std::string_view h = kWindowHelp; !a.empty() && !h.empty();) {
      const size_t e = h.find('\n');
      if (h.substr(0, e).find(a) != h.npos) rows += std::string(h.substr(0, e + 1));
      h.remove_prefix(e + 1);
    }
    if (!ok && !rows.empty()) out.clear(), ok = true;
    out += rows;
  }
  plat::wake();
  return ok;
}

// Betiğin baktığı oturum: yama yapıldıysa yeni hâli beklenir
std::shared_ptr<Session> sessionOf(Job& j, std::string& err) {
  settle(j, err);
  const auto d = current();
  std::lock_guard l(g_m);
  j.using_ = d;
  return d ? d->s : nullptr;
}
void runLocal(const std::shared_ptr<Job>& j) {
  ScriptRun& r = *j->script;
  ScriptHost h;
  h.echo = !isScript(j->text);
  h.session = [&](std::string& err) { return sessionOf(*j, err); };
  h.stopped = [&] { return j->call.stopped() || g_stop; };
  h.file = [&](const std::wstring& p, bool write, std::string& err) { return !write || allowedFile(*j, p, err); };
  h.command = [&](const std::string& line, std::string& out, bool& halt) { return run(*j, line, out, halt); };
  h.print = [&](const std::string& s) {
    {
      std::lock_guard l(r.m);
      if (r.out.size() > 32 << 20) return;
      r.out += s;
      if (r.out.size() > 32 << 20) r.out += "\n... çıktı çok uzadı, kalanı yazılmadı\n";
    }
    plat::wake();
  };
  r.result = runScript(j->text, h);
  if (std::string err; !settle(*j, err) && r.result.error.empty()) r.result.error = err;
}

void work() {
  for (;;) {
    std::shared_ptr<Job> j;
    u64 no = 0;
    {
      std::unique_lock l(g_m);
      g_cv.wait(l, [] { return g_stop || !g_jobs.empty(); });
      if (g_stop) break;
      j = g_jobs.front(), g_jobs.pop_front(), g_job = j, no = ++g_no;
      if (!j->client->own) g_rows.push_back({no, j->client->who, j->text.substr(0, 1000), "", false, false});
      if (g_rows.size() > 8) g_rows.pop_front();
    }
    if (j->script) {
      try {
        runLocal(j);
      } catch (const std::exception& e) {
        j->script->result.error = std::string("beklenmeyen hata: ") + e.what();
      }
      {
        std::lock_guard l(g_m);
        g_job = nullptr, g_now.clear();
      }
      j->script->done = true;
      plat::wake();
      continue;
    }
    ToolAnswer a = j->call.stopped() ? ToolAnswer{false, "kullanıcı durdurdu"} : runLines(j->text, [&](const std::string& line, std::string& out, bool& halt) { return run(*j, line, out, halt); }, j->call, 16000, [&](std::string& err) { return sessionOf(*j, err); });
    if (std::string err; !settle(*j, err)) a.ok = false, a.text += (a.text.empty() || a.text.back() == '\n' ? "" : "\n") + err;
    {
      std::lock_guard l(g_m);
      g_job = nullptr, g_now.clear();
      for (auto& r : g_rows)
        if (r.no == no) r.done = true, r.ok = a.ok, r.text = cleanUtf8(a.text.substr(0, 700));
    }
    j->client->pipe->write(Json::object({{"id", j->id}, {"ok", a.ok}, {"cikti", cleanUtf8(a.text)}}).dump());
    plat::wake();
  }
  g_over = true;
}

// ---------------------------------------------------------------- boru

void serve(const std::shared_ptr<Client>& c) {
  const auto d = current();
  c->pipe->write(Json::object({{"nester", 1}, {"dosya", d ? d->name : std::string()}, {"son", (u64)g_used}}).dump());
  std::string line;
  while (c->pipe->read(line)) {
    Json m;
    if (!Json::parse(line, m)) continue;
    if (m.has("selam")) {
      std::lock_guard l(g_m);
      c->own = m["selam"].str() == "asistan", c->who = c->own ? "Asistan" : m["ad"].str().empty() ? "Dış program" : m["ad"].str().substr(0, 60), c->ready = true;
    } else if (m.has("komut")) {
      auto j = std::make_shared<Job>();
      j->client = c, j->id = m["id"], j->text = m["komut"].str();
      {
        std::lock_guard l(g_m);
        g_jobs.push_back(std::move(j));
      }
      g_cv.notify_all();
    } else if (m.has("iptal")) {
      const std::string id = m["iptal"].dump();
      std::vector<std::shared_ptr<Job>> v;
      {
        std::lock_guard l(g_m);
        if (g_job && g_job->client == c && g_job->id.dump() == id) v.push_back(g_job);
        for (auto& j : g_jobs)
          if (j->client == c && j->id.dump() == id) v.push_back(j);
      }
      for (auto& j : v) j->call.cancel();
      g_cv.notify_all();
    }
    plat::wake();
  }
  std::vector<std::shared_ptr<Job>> v;  // bağlantı koptu: işleri de biter
  {
    std::lock_guard l(g_m);
    if (g_job && g_job->client == c) v.push_back(g_job);
    std::erase_if(g_jobs, [&](auto& j) { return j->client == c; });
  }
  for (auto& j : v) j->call.cancel();
  g_cv.notify_all();
  c->over = true;
  plat::wake();
}

void listen() {
  // Yalnız bu kullanıcı bağlanabilir; bağlanan da yanımızdaki nester-cli olmalı
  PSECURITY_DESCRIPTOR sd = nullptr;
  ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sd, nullptr);
  SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
  const std::wstring name = bridgeName(GetCurrentProcessId());
  const HANDLE came = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  for (bool first = true; !g_stop; first = false) {
    const HANDLE h = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0), PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 1 << 16, 1 << 16, 0, sd ? &sa : nullptr);
    if (h == INVALID_HANDLE_VALUE) break;
    OVERLAPPED o{};
    o.hEvent = came;
    ResetEvent(came);
    bool ok = ConnectNamedPipe(h, &o) || GetLastError() == ERROR_PIPE_CONNECTED;
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
      const HANDLE both[2] = {came, g_end};
      if (WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(h, &o);
      DWORD k = 0;
      ok = GetOverlappedResult(h, &o, &k, TRUE);
    }
    ULONG pid = 0;
    if (!ok || g_stop || !GetNamedPipeClientProcessId(h, &pid) || !isOurs(pid, L"nester-cli.exe")) {
      CloseHandle(h);
      continue;
    }
    auto c = std::make_shared<Client>();
    c->pipe = std::make_shared<LinePipe>(h);
    std::lock_guard l(g_m);
    for (auto it = g_clients.begin(); it != g_clients.end();)
      if ((*it)->over) (*it)->th.join(), it = g_clients.erase(it);
      else ++it;
    g_clients.push_back(c);
    c->th = std::thread([c] { serve(c); });
  }
  CloseHandle(came);
  if (sd) LocalFree(sd);
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    {
      std::lock_guard l(g_m);
      g_doc = doc;
      if (!same && g_ask) g_answer = 2;  // sorulan dosya kapandı
    }
    g_cv.notify_all();
  });
  return true;
}();

}  // namespace

// ---------------------------------------------------------------- dışarıya açık

void bridgeStart() {
  g_end = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_used = GetTickCount64();
  g_always.insert(cfg.trusted.begin(), cfg.trusted.end());
  g_listen = std::thread(listen), g_work = std::thread(work);
}

void bridgeStop() {
  if (!g_end) return;
  g_stop = true;
  SetEvent(g_end);
  bridgeCancel();
  std::shared_ptr<Doc> d;
  for (int i = 1; !g_over; i++) {  // süren komut kısa keser; program başlatmanın ortasındaysa kapatmak gerekir
    Sleep(10);
    if (i % 30) continue;
    {
      std::lock_guard l(g_m);
      d = g_job ? g_job->using_ : nullptr;
    }
    if (d && d->s->debugging()) d->s->debugger().stop();
  }
  g_work.join(), g_listen.join();
  std::list<std::shared_ptr<Client>> v;
  {
    std::lock_guard l(g_m);
    v.swap(g_clients), g_jobs.clear(), g_doc = nullptr;
  }
  for (auto& c : v) c->pipe->close(), c->th.join();
  CloseHandle(g_end), g_end = nullptr;
}

bool bridgeRunning() { return g_running > 0; }
bool bridgeBusy() {
  std::lock_guard l(g_m);
  return g_job || !g_jobs.empty();
}
std::string bridgeNow() {
  std::lock_guard l(g_m);
  return g_now;
}
std::optional<BridgeAsk> bridgeAsk() {
  std::lock_guard l(g_m);
  return g_answer ? std::nullopt : g_ask;
}
void bridgeAnswer(u64 no, bool yes, bool always) {
  {
    std::lock_guard l(g_m);
    if (!g_ask || g_ask->no != no) return;
    g_answer = yes ? 1 : 2;
    if (yes && always && g_always.insert(g_ask->sha).second) cfg.trusted.push_back(g_ask->sha);
  }
  g_cv.notify_all();
  if (yes && always) saveSettings();
}
void bridgeRevoke(const std::string& sha) {
  {
    std::lock_guard l(g_m);
    g_always.erase(sha), g_granted.clear();
  }
  std::erase(cfg.trusted, sha), saveSettings();
}
std::vector<BridgeRow> bridgeRows() {
  std::lock_guard l(g_m);
  return {g_rows.begin(), g_rows.end()};
}
std::vector<std::string> bridgeClients() {
  std::lock_guard l(g_m);
  std::vector<std::string> v;
  for (auto& c : g_clients)
    if (c->ready && !c->over && !c->own) v.push_back(c->who);
  return v;
}
void bridgeCancel() {
  std::vector<std::shared_ptr<Job>> v;
  {
    std::lock_guard l(g_m);
    v.assign(g_jobs.begin(), g_jobs.end());
    if (g_job) v.push_back(g_job);
  }
  for (auto& j : v) j->call.cancel();
  g_cv.notify_all();
}

std::shared_ptr<ScriptRun> bridgeScript(const std::string& text) {
  auto j = std::make_shared<Job>();
  j->client = std::make_shared<Client>(), j->client->own = true, j->client->who = "Betik";
  j->text = text, j->script = std::make_shared<ScriptRun>();
  {
    std::lock_guard l(g_m);
    g_jobs.push_back(j);
  }
  g_cv.notify_all();
  return j->script;
}
void bridgeCancel(const std::shared_ptr<ScriptRun>& r) {
  std::shared_ptr<Job> j;
  {
    std::lock_guard l(g_m);
    if (g_job && g_job->script == r) j = g_job;
    for (auto& q : g_jobs)
      if (q->script == r) j = q;
  }
  if (r && j) j->call.cancel();
  g_cv.notify_all();
}

void askCard(const BridgeAsk& a) {
  const bool live = a.need == Session::Need::Run, save = a.need == Session::Need::Save;
  beginCard("izin", {0, 0}, 14, ImGuiChildFlags_AutoResizeY);
  title(live ? "Program çalıştırılsın mı?" : save ? "Dosyaya yazılsın mı?" : "Bu komuta izin veriyor musun?");
  gap(2);
  const std::string at = live ? runPlace() : "";
  dimText((live   ? a.who + ", " + a.name + " dosyasını " + (at.empty() ? "bu bilgisayarda" : at + " adresindeki bilgisayarda") + " çalıştırmak ya da çalışırken değiştirmek istiyor. Program " + (at.empty() ? "senin yetkilerinle" : "orada") + " gerçekten çalışır; tanımadığın bir dosyayı yalnız sanal makinede çalıştır."
           : a.command.starts_with("dosyayayaz") ? a.who + ", aşağıdaki dosyaya yazmak istiyor. O adda bir dosya varsa içeriği değişir."
           : save ? a.who + ", yamalı kopyayı yeni bir dosyaya yazmak istiyor. Özgün dosya değişmez."
                  : a.who + ", incelenen dosyanın dışına çıkan bir komut vermek istiyor: başka bir sürece bağlanabilir, başka dosyaları okuyup yazabilir ya da dışarıdan kod yükleyebilir.")
              .c_str(),
          true);
  gap(4);
  {
    Use u(Face::Mono, 14);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(a.command.substr(0, 600).c_str());
    ImGui::PopTextWrapPos();
  }
  gap(6);
  if (button("İzin ver", Look::Primary, Ico::Check)) bridgeAnswer(a.no, true);
  if (live || save) {
    ImGui::SameLine();
    if (button("Bu dosya için hep izin ver", Look::Outline)) bridgeAnswer(a.no, true, true);
    tip("Bu dosya için bir daha sorulmaz: çalıştırma, çalışırken değiştirme ve kendi klasörüne yamalı kopya yazma. Başka klasöre yazarken yine sorulur. Asistan sayfasından geri alabilirsin.");
  }
  ImGui::SameLine();
  if (button("İzin verme", Look::Plain)) bridgeAnswer(a.no, false);
  endCard();
}

void pumpBridge() {
  if (plat::focused()) g_used = GetTickCount64();
  const auto a = bridgeAsk();
  if (!a || here.page == Page::Assistant) return;
  const ImVec2 z = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({z.x - px(18), z.y - px(40)}, ImGuiCond_Always, {1, 1});
  ImGui::SetNextWindowSize({px(480), 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::Begin("izin penceresi", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar(2);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), px(6)});
  askCard(*a);
  ImGui::PopStyleVar();
  ImGui::End();
}

}  // namespace app
