// nester-cli mcp: yapay zekâ programı ile Neşter arasındaki köprü (standart girdi/çıktı <-> boru)
//   nester-cli mcp [--pencere SÜREÇNO] [--asistan] [--sure SN]   açık pencereye bağlanır; numara verilmezse en son kullanılana
//   nester-cli mcp [--izin] [--sure SN] DOSYA                    pencere olmadan; --izin: dosyayı çalıştırabilir, yamalı kopya yazabilir
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>

#include "nester/debugger.h"
#include "nester/json.h"
#include "nester/mcp.h"
#include "nester/pipe.h"
#include "nester/session.h"

using namespace nester;

namespace {

// ---------------------------------------------------------------- açık pencere

std::shared_ptr<LinePipe> connectTo(u32 pid) {
  const std::wstring name = bridgeName(pid);
  for (int i = 0; i < 20; i++) {
    const HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      ULONG of = 0;  // borunun sahibi gerçekten Neşter mi
      if (GetNamedPipeServerProcessId(h, &of) && of == pid && isOurs(pid, L"Nester.exe")) return std::make_shared<LinePipe>(h);
      CloseHandle(h);
      return nullptr;
    }
    if (GetLastError() != ERROR_PIPE_BUSY) return nullptr;
    WaitNamedPipeW(name.c_str(), 250);
  }
  return nullptr;
}
std::vector<u32> windows() {
  std::vector<u32> v;
  const std::wstring head = L"nester-asistan-";
  WIN32_FIND_DATAW d;
  const HANDLE h = FindFirstFileW(L"\\\\.\\pipe\\*", &d);
  if (h == INVALID_HANDLE_VALUE) return v;
  do {
    if (!wcsncmp(d.cFileName, head.c_str(), head.size())) v.push_back((u32)wcstoul(d.cFileName + head.size(), nullptr, 10));
  } while (FindNextFileW(h, &d));
  FindClose(h);
  return v;
}

// Pencere kapanıp yeniden açılabilir: bağlantı gerekince kurulur
class Window {
 public:
  Window(u32 pid, bool own) : pid_(pid), own_(own) {}
  ~Window() {
    {
      std::lock_guard l(m_);
      if (pipe_) pipe_->close();
    }
    if (reader_.joinable()) reader_.join();
  }
  void name(const std::string& n) {
    std::lock_guard l(m_);
    client_ = n;
  }
  ToolAnswer run(const std::string& text, ToolCall& call) {
    std::shared_ptr<LinePipe> p;
    Wait w{&call, {}, false};
    u64 id = 0;
    {
      std::lock_guard one(opening_);
      std::string err;
      if (!open(err)) return {false, err};
      std::lock_guard l(m_);
      if (!pipe_) return {false, kGone};
      p = pipe_, id = next_++, waiting_[id] = &w;
    }
    if (!p->write(Json::object({{"id", id}, {"komut", text}}).dump())) p->close();  // okuyan uyanır, bekleyenlere haber verir
    call.whenStopped([&] { p->write(Json::object({{"iptal", id}}).dump()); });
    {
      std::unique_lock l(m_);
      for (auto since = std::chrono::steady_clock::now(); !w.done;) {
        cv_.wait_for(l, std::chrono::milliseconds(200));
        const auto now = std::chrono::steady_clock::now();
        if (!call.stopped()) since = now;
        else if (now - since > std::chrono::seconds(10)) break;
      }
    }
    call.whenStopped({});
    std::lock_guard l(m_);
    waiting_.erase(id);
    return w.done ? w.answer : ToolAnswer{false, "kullanıcı durdurdu"};
  }

 private:
  static constexpr const char* kGone = "Neşter penceresi kapandı";
  struct Wait {
    ToolCall* call;
    ToolAnswer answer;
    bool done;
  };

  bool open(std::string& err) {
    {
      std::lock_guard l(m_);
      if (pipe_) return true;
    }
    if (reader_.joinable()) reader_.join();
    std::shared_ptr<LinePipe> best;
    double last = -1;
    for (u32 pid : pid_ ? std::vector<u32>{pid_} : windows()) {
      const auto p = connectTo(pid);
      std::string line;
      Json j;
      if (!p || !p->read(line, 5000) || !Json::parse(line, j) || !j.has("nester")) continue;
      if (const double t = j["son"].num(); t > last) last = t, best = p;
    }
    if (!best) return err = pid_ ? kGone : "Neşter açık değil. Kullanıcıya söyle: Neşter'i açsın, incelenecek dosyayı seçsin; sonra yeniden dene.", false;
    std::lock_guard l(m_);
    best->write(Json::object({{"selam", own_ ? "asistan" : "dis"}, {"ad", client_}}).dump());
    pipe_ = best;
    reader_ = std::thread([this, best] { read(best); });
    return true;
  }
  void read(const std::shared_ptr<LinePipe>& p) {
    std::string line;
    while (p->read(line)) {
      Json j;
      if (!Json::parse(line, j)) continue;
      std::lock_guard l(m_);
      const auto it = waiting_.find((u64)j["id"].num());
      if (it == waiting_.end()) continue;
      Wait& w = *it->second;
      if (j.has("durum")) w.call->status(j["durum"].str());
      else w.answer = {j["ok"].flag(), j["cikti"].str()}, w.done = true;
      cv_.notify_all();
    }
    std::lock_guard l(m_);
    pipe_ = nullptr;
    for (auto& [id, w] : waiting_)
      if (!w->done) w->answer = {false, kGone}, w->done = true;
    cv_.notify_all();
  }

  std::mutex m_, opening_;
  std::condition_variable cv_;
  std::shared_ptr<LinePipe> pipe_;
  std::thread reader_;
  std::map<u64, Wait*> waiting_;
  u64 next_ = 1;
  const u32 pid_;
  const bool own_;
  std::string client_;
};

// ---------------------------------------------------------------- penceresiz

class Alone {
 public:
  Alone(std::wstring path, bool allow, std::optional<Image::RawCode> as) : path_(std::move(path)), allow_(allow), as_(as) {}
  ~Alone() {
    if (!s_) return;
    if (s_->debugging()) s_->debugger().stop(), s_->saveRun();
    if (s_->dirty()) s_->saveNotes();
  }
  ToolAnswer run(const std::string& text, ToolCall& call) {
    std::lock_guard one(m_);
    std::string err;
    if (!s_) {
      call.status("dosya inceleniyor");
      if (!(s_ = Session::open(path_, err, {}, nullptr, as_ ? &*as_ : nullptr))) return {false, err};
    }
    // Yama ya da düzeltmeden sonra yeni hâli incelenir, adlar ve çalışan program devralınır
    auto fresh = [&](std::string& e) {
      if (!s_->stale()) return true;
      if (auto n = s_->renewed(e)) return s_ = std::move(n), true;
      return s_->rejectPatches(), e = "yama uygulanamadı: " + e, false;
    };
    const ToolAnswer r = runLines(text, [&](const std::string& line, std::string& out, bool& halt) {
      const bool wait = Session::worksStale(line);  // arka arkaya düzeltmeler tek seferde işlenir
      if (std::string e; !wait && !fresh(e)) return out = e, false;
      const Session::Need need = s_->need(line);
      if (need == Session::Need::Outside) return out = "bu komut yalnız açık pencerede, kullanıcıya sorularak çalışır", false;
      if (need != Session::Need::None && !allow_) return halt = true, out = "bu komut programı çalıştırır ya da dosyaya yazar; nester-cli mcp --izin ile başlatılmadıkça yapılmaz", false;
      call.status(line.substr(0, 100));
      s_->interrupt = false;
      call.whenStopped([&] { s_->interrupt = true; });
      const bool ok = s_->command(line, out);
      call.whenStopped({});
      std::string e;
      return (wait || fresh(e)) && ok || (out += e, false);
    }, call, 16000, [&](std::string& e) { return fresh(e), std::shared_ptr<Session>(std::shared_ptr<void>(), s_.get()); });
    fresh(err);
    return r;
  }

 private:
  const std::wstring path_;
  const bool allow_;
  const std::optional<Image::RawCode> as_;
  std::mutex m_;
  std::unique_ptr<Session> s_;
};

}  // namespace

int mcpMain(int argc, wchar_t** argv) {
  u32 pid = 0;
  bool own = false, allow = false;
  int limit = 50;  // çoğu istemci bir dakikada vazgeçer
  std::wstring file;
  std::optional<Image::RawCode> as;
  for (int i = 2; i < argc; i++) {
    const std::wstring a = argv[i];
    if (a.starts_with(L"-64") || a.starts_with(L"-32")) {  // ham kod: -32@401000
      as = Image::RawCode{a[1] == L'6'};
      if (a.size() > 4 && a[3] == L'@') as->at = wcstoull(a.c_str() + 4, nullptr, 16);
      continue;
    }
    if (a == L"--pencere" && i + 1 < argc) pid = (u32)wcstoul(argv[++i], nullptr, 10);
    else if (a == L"--sure" && i + 1 < argc) limit = _wtoi(argv[++i]);
    else if (a == L"--asistan") own = true, limit = 0;
    else if (a == L"--izin") allow = true;
    else file = a;
  }
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (DWORD mode = 0; GetConsoleMode(in, &mode))
    fprintf(stderr, "Bunu elle değil, yapay zekâ programı başlatır. Ayarına şunu ekle: komut \"%s\", argüman mcp\n", toUtf8(moduleDir() + L"\\nester-cli.exe").c_str());
  auto send = [out](const std::string& s) {
    const std::string l = s + "\n";
    for (size_t i = 0; i < l.size();) {
      DWORD k = 0;
      if (!WriteFile(out, l.data() + i, (DWORD)(l.size() - i), &k, nullptr) || !k) return;
      i += k;
    }
  };
  std::unique_ptr<Window> window;
  std::unique_ptr<Alone> alone;
  if (file.empty()) window = std::make_unique<Window>(pid, own);
  else alone = std::make_unique<Alone>(file, allow, as);
  McpServer server([&](const std::string& text, ToolCall& call) { return window ? window->run(text, call) : alone->run(text, call); }, send, limit, !own);
  server.onClient = [&](const std::string& n) { if (window) window->name(n); };
  std::string buf;
  std::vector<char> b(1 << 16);
  DWORD k = 0;
  while (ReadFile(in, b.data(), (DWORD)b.size(), &k, nullptr) && k) {
    buf.append(b.data(), k);
    size_t at = 0;
    for (size_t e; (e = buf.find('\n', at)) != buf.npos; at = e + 1) server.line(std::string_view(buf).substr(at, e - at));
    buf.erase(0, at);
  }
  return 0;
}
