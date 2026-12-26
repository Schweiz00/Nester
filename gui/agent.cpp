// Neşter arayüzü - yapay zekâ programlarını başlatma. Hepsi aynı düzende çalışır: ileti standart girdiden verilir, olaylar satır
// satır JSON olarak okunur, araç olarak yalnız "nester-cli mcp" tanıtılır; programların kendi dosya ve kabuk araçları kapatılır
#include "agent.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <map>
#include <thread>

#include "app.h"
#include "nester/mcp.h"

namespace app {
namespace fs = std::filesystem;
namespace {

std::wstring env(const wchar_t* n) {
  wchar_t* v = nullptr;
  size_t k = 0;
  std::wstring r;
  if (!_wdupenv_s(&v, &k, n) && v) r = v;
  free(v);
  return r;
}
bool there(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

std::vector<fs::path> folders() {
  std::vector<fs::path> v;
  const std::wstring path = env(L"PATH");
  for (size_t i = 0, j; i < path.size(); i = j + 1) {
    j = std::min(path.find(L';', i), path.size());
    if (j > i) v.push_back(path.substr(i, j - i));
  }
  // Kurulumdan sonra oturum yenilenmediyse PATH eski kalmış olabilir
  const fs::path home = env(L"USERPROFILE"), roaming = env(L"APPDATA");
  for (const fs::path& p : {home / L".local\\bin", roaming / L"npm", home / L".opencode\\bin", home / L".bun\\bin"}) v.push_back(p);
  return v;
}

std::wstring nodePath(const fs::path& beside) {
  if (there(beside / L"node.exe")) return (beside / L"node.exe").wstring();
  for (auto& d : folders())
    if (there(d / L"node.exe")) return (d / L"node.exe").wstring();
  const fs::path usual = fs::path(env(L"ProgramFiles")) / L"nodejs\\node.exe";
  return there(usual) ? usual.wstring() : L"";
}

// npm'in .cmd dosyası asıl programı gösterir: komut yorumlayıcısı araya girmesin diye o doğrudan başlatılır
bool fromShim(const fs::path& cmd, AiProgram& p) {
  std::vector<u8> d;
  std::string err;
  if (!readFile(cmd.wstring(), d, err) || d.size() > 1 << 16) return false;
  const std::string s(d.begin(), d.end());
  for (const char* mark : {"%dp0%\\", "%~dp0\\"})
    for (size_t i = s.rfind(mark); i != s.npos; i = i ? s.rfind(mark, i - 1) : s.npos) {
      const size_t a = i + strlen(mark), b = s.find('"', a);
      if (b == s.npos) continue;
      const fs::path to = cmd.parent_path() / toWide(s.substr(a, b - a));
      if (_wcsicmp(to.filename().c_str(), L"node.exe") == 0 || !there(to)) continue;
      if (_wcsicmp(to.extension().c_str(), L".exe") == 0) return p.exe = to.wstring(), true;
      p.exe = nodePath(cmd.parent_path()), p.first = {to.wstring()};
      return !p.exe.empty();
    }
  return false;
}

bool locate(const wchar_t* name, AiProgram& p) {
  for (auto& d : folders()) {
    if (there(d / (std::wstring(name) + L".exe"))) return p.exe = (d / (std::wstring(name) + L".exe")).wstring(), true;
    if (const fs::path c = d / (std::wstring(name) + L".cmd"); there(c) && fromShim(c, p)) return true;
  }
  return false;
}

// Codex uygulaması kendi komut satırı programını sürüm adlı bir klasöre koyar
bool codexApp(AiProgram& p) {
  std::error_code ec;
  fs::file_time_type best{};
  for (auto& d : fs::directory_iterator(fs::path(env(L"LOCALAPPDATA")) / L"OpenAI\\Codex\\bin", ec)) {
    const fs::path e = d.path() / L"codex.exe";
    if (!there(e)) continue;
    if (const auto t = fs::last_write_time(e, ec); p.exe.empty() || t > best) best = t, p.exe = e.wstring();
  }
  return !p.exe.empty();
}

using Version = std::array<int, 3>;
Version versionIn(const std::string& s) {  // yazıdaki ilk "2.6.4"
  Version v{};
  for (size_t i = s.find_first_of("0123456789"); i != s.npos; i = s.find_first_of("0123456789", s.find_first_not_of("0123456789", i)))
    if (sscanf_s(s.c_str() + i, "%d.%d.%d", &v[0], &v[1], &v[2]) == 3) return v;
  return {};
}

// Masaüstü uygulaması sürümü klasörün adına, npm paketin dosyasına yazar; tek başına indirilmişse programın kendisine sorulur
Version openCodeVersion(const AiProgram& p) {
  const fs::path f = p.first.empty() ? p.exe : p.first[0], folder = f.parent_path();
  if (const Version v = versionIn(toUtf8(folder.filename().wstring())); v != Version{}) return v;
  std::vector<u8> d;
  std::string err;
  Json j;
  if (readFile((folder.parent_path() / L"package.json").wstring(), d, err) && Json::parse({(const char*)d.data(), d.size()}, j) && j["name"].str() == "opencode-ai") return versionIn(j["version"].str());
  static std::map<std::wstring, Version> asked;
  const auto [i, fresh] = asked.try_emplace(f.wstring());
  if (!fresh) return i->second;
  AiRequest r;
  r.kind = AiRequest::Version, r.folder = dataDir() + L"\\asistan";
  AiRun run(p, r, [] {});
  for (int n = 0; run.running() && n < 1000; n++) Sleep(10);
  std::string s;
  for (auto& e : run.take()) s += e.text + "\n";
  return i->second = versionIn(s);
}

// opencode'un masaüstü uygulaması komut satırı programını sürüm adlı bir klasöre koyar: 2.6.4-x64-05c1634b320d
bool openCodeApp(AiProgram& p) {
  std::error_code ec;
  Version best{};
  for (auto& d : fs::directory_iterator(fs::path(env(L"APPDATA")) / L"rune-opencode.stable\\cli", ec)) {
    const fs::path e = d.path() / L"opencode-cli.exe";
    if (const Version v = versionIn(toUtf8(d.path().filename().wstring())); v > best && there(e)) best = v, p.exe = e.wstring();
  }
  return !p.exe.empty();
}

// Masaüstü uygulaması ile terminaldeki aynı sohbet veritabanını kullanır. Yenisi onu kendi biçimine çevirir, eskisi artık açamaz:
// ikisi de kuruluysa yeni olan seçilir
bool openCode(AiProgram& p) {
  AiProgram app = p;
  const bool a = openCodeApp(app), b = locate(L"opencode", p);
  if (!a && !b) return false;
  if (a && (!b || openCodeVersion(app) >= openCodeVersion(p))) p = app;
  p.version = openCodeVersion(p)[0];
  return true;
}

std::wstring quote(const std::wstring& a) {  // CommandLineToArgvW'nin okuduğu biçim
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == a.npos) return a;
  std::wstring r = L"\"";
  for (size_t i = 0;; i++) {
    size_t n = 0;
    while (i < a.size() && a[i] == L'\\') i++, n++;
    if (i == a.size()) return r.append(n * 2, L'\\') + L"\"";
    if (a[i] == L'"') r.append(n * 2 + 1, L'\\');
    else r.append(n, L'\\');
    r += a[i];
  }
}

std::string message(const Json& e) {  // hatanın okunur yazısı; programlar farklı yerlere koyar
  if (e.kind() == Json::Text) return e.str();
  for (const char* k : {"message", "error", "data", "name"})
    if (e.has(k))
      if (const std::string s = message(e[k]); !s.empty()) return s;
  return "";
}
std::string flat(const Json& c) {  // araç sonucu: metin ya da metin parçaları
  if (c.kind() == Json::Text) return c.str();
  std::string s;
  for (auto& x : c.items()) s += x["text"].str();
  return s;
}
std::string commandOf(const std::string& tool, const Json& input) {
  if (const std::string& s = input["komut"].str(); !s.empty()) return s;
  return tool + (input.null() ? "" : " " + input.dump().substr(0, 300));
}
std::string noColor(const std::string& s) {  // terminal için yazılmış renk kodları (ESC [ ... harf) atılır
  std::string r;
  for (size_t i = 0; i < s.size(); i++)
    if (s[i] != '\x1b') r += s[i];
    else if (i + 1 < s.size() && s[i + 1] == '[')
      for (i += 2; i < s.size() && (s[i] < '@' || s[i] > '~');) i++;
  return r;
}

}  // namespace

std::vector<AiProgram> findAi() {
  std::vector<AiProgram> v;
  if (hidden)
    if (const std::wstring fake = env(L"NESTER_DENEME_AI"); !fake.empty()) {  // deneme: "tür|program|betik"
      std::vector<std::wstring> f;
      for (size_t i = 0, j; i <= fake.size(); i = j + 1) j = std::min(fake.find(L'|', i), fake.size()), f.push_back(fake.substr(i, j - i));
      AiProgram p;
      p.kind = f[0] == L"codex" ? AiProgram::Codex : f[0] == L"qwen" ? AiProgram::Qwen : f[0] == L"opencode" ? AiProgram::OpenCode : AiProgram::Claude;
      p.id = toUtf8(f[0]), p.name = "Deneme AI", p.login = "echo giris", p.exe = f.size() > 1 ? f[1] : L"";
      if (f.size() > 2) p.first = {f[2]};
      return {p};
    }
  AiProgram c{AiProgram::Claude, "claude", "Claude Code", {}, {}, "claude auth login"}, x{AiProgram::Codex, "codex", "Codex", {}, {}, "codex login"}, q{AiProgram::Qwen, "qwen", "Qwen Code", {}, {}, "qwen"}, o{AiProgram::OpenCode, "opencode", "opencode", {}, {}, "opencode auth login"};
  if (locate(L"claude", c)) v.push_back(c);
  if (locate(L"codex", x) || codexApp(x)) v.push_back(x);
  if (locate(L"qwen", q)) v.push_back(q);
  if (openCode(o)) v.push_back(o);
  return v;
}

bool openLogin(const AiProgram& p) {
  // Komutun kendisi değil bulunan dosya başlatılır: program PATH'te olmayabilir
  std::wstring run = quote(p.exe);
  for (auto& a : p.first) run += L" " + quote(a);
  if (const size_t k = p.login.find(' '); k != p.login.npos) run += toWide(p.login.substr(k));
  std::wstring cmd = L"cmd.exe /k \"" + run + L"\"";
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi{};
  const std::wstring dir = env(L"USERPROFILE");
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi)) return false;
  CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
  return true;
}

// ---------------------------------------------------------------- olaylar

void AiParser::line(std::string_view s, std::vector<AiEvent>& out) {
  while (!s.empty() && isspace((u8)s.back())) s.remove_suffix(1);
  if (plain_ && !s.empty()) return out.push_back({AiEvent::Text, "", std::string(s)});
  if (s.empty() || s[0] != '{') return;  // arada düz uyarı satırları da çıkabilir
  Json j;
  if (!Json::parse(s, j)) return;
  const size_t n = out.size();
  if (kind_ == AiProgram::Codex) codex(j, out);
  else if (kind_ == AiProgram::OpenCode) openCode(j, out);
  else claude(j, out);
  for (size_t i = n; i < out.size(); i++) failed_ |= out[i].kind == AiEvent::Error;
}

void AiParser::whole(const std::string& t, std::vector<AiEvent>& out) {
  const size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
  if (a == t.npos) return;
  const std::string s = t.substr(a, b - a + 1);
  if (const size_t k = streamed_.find(s); k != s.npos) return void(streamed_.erase(0, k + s.size()));
  out.push_back({AiEvent::Text, "", s}), out.push_back({AiEvent::TextEnd});
}

void AiParser::claude(const Json& j, std::vector<AiEvent>& out) {
  const std::string type = j["type"].str();
  if (!j["parent_tool_use_id"].str().empty()) return;  // alt ajanın işi
  if (type == "system") {
    const std::string sub = j["subtype"].str();
    if (sub == "init") {
      out.push_back({AiEvent::Session, j["session_id"].str(), j["model"].str()});
      for (auto& s : j["mcp_servers"].items())
        if (s["name"].str() == "nester" && s["status"].str() == "failed") out.push_back({AiEvent::Error, "", "Program Neşter'in aracına bağlanamadı"});
    } else if (sub == "api_retry") {
      out.push_back({AiEvent::Note, "", std::format("Sunucu yanıt vermedi, yeniden deneniyor ({:.0f}/{:.0f})", j["attempt"].num(), j["max_retries"].num())});
    }
  } else if (type == "stream_event") {
    const Json& e = j["event"];
    const std::string t = e["type"].str();
    if (t == "content_block_delta" && e["delta"]["type"].str() == "text_delta") out.push_back({AiEvent::Text, "", e["delta"]["text"].str()}), streamed_ += e["delta"]["text"].str();
    else if (t == "content_block_stop") out.push_back({AiEvent::TextEnd});
  } else if (type == "assistant") {
    for (auto& b : j["message"]["content"].items()) {
      const std::string t = b["type"].str();
      if (t == "text") whole(b["text"].str(), out);
      else if (t == "tool_use") out.push_back({AiEvent::Tool, b["id"].str(), commandOf(b["name"].str(), b["input"])});
    }
  } else if (type == "user") {
    for (auto& b : j["message"]["content"].items())
      if (b["type"].str() == "tool_result") out.push_back({AiEvent::Result, b["tool_use_id"].str(), flat(b["content"]), !b["is_error"].flag()});
  } else if (type == "result") {
    const Json& u = j["usage"];
    AiEvent e{AiEvent::Usage};
    e.cached = (u64)u["cache_read_input_tokens"].num(), e.out = (u64)u["output_tokens"].num(), e.in = (u64)u["input_tokens"].num();
    if (kind_ == AiProgram::Claude) e.in += e.cached + (u64)u["cache_creation_input_tokens"].num();  // Claude önbellekten okunanı ayrı sayar
    out.push_back(e);
    if (j["is_error"].flag()) {
      std::string s = j["result"].str().empty() ? message(j["error"]) : j["result"].str();
      if (s.empty() && !j["errors"].items().empty()) s = message(j["errors"].items()[0]);
      out.push_back({AiEvent::Error, "", s.empty() ? "Yapay zekâ programı işi bitiremedi: " + j["subtype"].str() : s});
    }
  }
}

void AiParser::codex(const Json& j, std::vector<AiEvent>& out) {
  const std::string type = j["type"].str();
  if (type == "thread.started") return out.push_back({AiEvent::Session, j["thread_id"].str()});
  if (type == "turn.completed") {
    const Json& u = j["usage"];
    AiEvent e{AiEvent::Usage};
    e.in = (u64)u["input_tokens"].num(), e.cached = (u64)u["cached_input_tokens"].num(), e.out = (u64)u["output_tokens"].num();
    return out.push_back(e);
  }
  if (type == "turn.failed") return out.push_back({AiEvent::Error, "", message(j["error"])});
  if (type == "error") return out.push_back({AiEvent::Note, "", message(j)});  // geçici olabilir; kesin hata turn.failed ile gelir
  if (!type.starts_with("item.")) return;
  const Json& i = j["item"];
  const std::string t = i["type"].str(), id = i["id"].str();
  const bool done = type == "item.completed";
  if (t == "agent_message") {
    if (done) whole(i["text"].str(), out);
  } else if (t == "mcp_tool_call" || t == "command_execution") {
    if (type != "item.updated") {
      Json a = i["arguments"];
      if (a.kind() == Json::Text) Json::parse(i["arguments"].str(), a);
      out.push_back({AiEvent::Tool, id, t == "mcp_tool_call" ? commandOf(i["tool"].str(), a) : "kabuk: " + i["command"].str()});
    }
    if (done) out.push_back({AiEvent::Result, id, t == "command_execution" ? i["aggregated_output"].str() : i["error"].null() ? flat(i["result"]["content"]) : message(i["error"]), i["status"].str() == "completed"});
  } else if (t == "error" && done) {
    out.push_back({AiEvent::Note, "", message(i)});
  }
}

void AiParser::openCode(const Json& j, std::vector<AiEvent>& out) {
  if (const std::string s = j["sessionID"].str(); !s.empty() && s != session_) session_ = s, out.push_back({AiEvent::Session, s});
  const std::string type = j["type"].str();
  const Json& p = j["part"];
  if (type == "text") whole(p["text"].str(), out);
  else if (type == "tool_use") {
    const Json& s = p["state"];
    const std::string id = p["callID"].str().empty() ? p["id"].str() : p["callID"].str();
    const bool ok = s["status"].str() == "completed";
    out.push_back({AiEvent::Tool, id, commandOf(p["tool"].str(), s["input"])});
    out.push_back({AiEvent::Result, id, ok ? s["output"].str() : message(s["error"]), ok});
  } else if (type == "step_finish") {
    const Json& u = p["tokens"];
    AiEvent e{AiEvent::Usage};
    e.cached = (u64)u["cache"]["read"].num(), e.in = (u64)(u["input"].num() + u["cache"]["read"].num() + u["cache"]["write"].num()), e.out = (u64)(u["output"].num() + u["reasoning"].num());
    out.push_back(e);
  } else if (type == "retry") {
    out.push_back({AiEvent::Note, "", std::format("Sunucu yanıt vermedi, yeniden deneniyor ({:.0f}): {}", j["attempt"].num(), message(j["error"]))});
  } else if (type == "error") {
    out.push_back({AiEvent::Error, "", message(j["error"])});
  }
}

// ---------------------------------------------------------------- süreç

struct AiRun::Impl {
  Impl(AiProgram::Kind k, bool plain) : parser(k, plain) {}
  HANDLE process = nullptr, job = nullptr, in = nullptr, out = nullptr, err = nullptr;
  std::thread feeder, reader, errors;
  std::mutex m;
  std::vector<AiEvent> events;
  std::string tail;  // hata çıkışının sonu
  AiParser parser;
  std::atomic<bool> over = false, stopped = false;
  HANDLE quiet = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // çıktı bitti
  std::function<void()> wake;
  std::vector<std::wstring> files;

  void fail(const std::string& s) {
    std::lock_guard l(m);
    events.push_back({AiEvent::Error, "", s});
  }
  void read() {
    std::string buf;
    std::vector<char> b(1 << 16);
    DWORD k = 0;
    while (ReadFile(out, b.data(), (DWORD)b.size(), &k, nullptr) && k) {
      buf.append(b.data(), k);
      size_t at = 0;
      {
        std::lock_guard l(m);
        for (size_t e; (e = buf.find('\n', at)) != buf.npos; at = e + 1) parser.line(std::string_view(buf).substr(at, e - at), events);
      }
      buf.erase(0, at);
      wake();
    }
    SetEvent(quiet);
    errors.join(), feeder.join();
    DWORD code = 0;
    GetExitCodeProcess(process, &code);
    {
      std::lock_guard l(m);
      parser.line(buf, events);
      tail = noColor(tail);
      while (!tail.empty() && isspace((u8)tail.back())) tail.pop_back();
      if (code && !stopped && !parser.failed()) events.push_back({AiEvent::Error, "", tail.empty() ? std::format("Yapay zekâ programı {} koduyla kapandı", code) : cleanUtf8(tail.size() > 1200 ? tail.substr(tail.size() - 1200) : tail)});
    }
    over = true;
    wake();
  }
  void readErrors() {
    char b[4096];
    DWORD k = 0;
    while (ReadFile(err, b, sizeof b, &k, nullptr) && k) {
      std::lock_guard l(m);
      tail.append(b, k);
      if (tail.size() > 8192) tail.erase(0, tail.size() - 4096);
    }
  }
  // İletiyi verir, program bitince arkasında bıraktığı süreçleri kapatır: borular onlarda açık kalmasın
  void feed(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
      DWORD k = 0;
      if (!WriteFile(in, s.data() + i, (DWORD)std::min<size_t>(s.size() - i, 1 << 16), &k, nullptr) || !k) break;
      i += k;
    }
    CloseHandle(in), in = nullptr;
    WaitForSingleObject(process, INFINITE);
    WaitForSingleObject(quiet, 200);
    TerminateJobObject(job, 0);
  }
};

namespace {

// Başka bir Claude Code oturumunun içinden başlatıldıysak onun ortamı (ve kimliği) aktarılmaz
std::wstring environment(const std::vector<std::pair<std::wstring, std::wstring>>& extra) {
  const bool inside = !env(L"CLAUDECODE").empty();
  std::vector<std::wstring> v;
  wchar_t* all = GetEnvironmentStringsW();
  for (const wchar_t* p = all; *p; p += wcslen(p) + 1) {
    const std::wstring s = p;
    const std::wstring name = s.substr(0, s.find(L'=', 1));
    if (inside && (!_wcsnicmp(name.c_str(), L"CLAUDE", 6) || !_wcsnicmp(name.c_str(), L"ANTHROPIC_", 10))) continue;
    if (std::any_of(extra.begin(), extra.end(), [&](auto& e) { return !_wcsicmp(e.first.c_str(), name.c_str()); })) continue;
    v.push_back(s);
  }
  FreeEnvironmentStringsW(all);
  for (auto& [n, x] : extra) v.push_back(n + L"=" + x);
  std::sort(v.begin(), v.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
  std::wstring r;
  for (auto& s : v) r += s, r += L'\0';
  return r + L'\0';
}

std::string toml(const std::string& s) { return "\"" + jsonEscape(s) + "\""; }

// Bu programlar bulundukları klasörün üstlerinde de depo ve yönerge arar, bulduklarının durumunu sunucuya yollar. Kullanıcının
// ilgisiz bir deposu karışmasın diye çalışma klasörü kendi başına boş bir git deposudur
void prepareFolder(const std::wstring& d) {
  for (const wchar_t* s : {L"\\.git\\objects", L"\\.git\\refs\\heads", L"\\.git\\info", L"\\.qwen"}) makeFolder(d + s);
  writeFile(d + L"\\.git\\HEAD", "ref: refs/heads/main\n");
  writeFile(d + L"\\.git\\config", "[core]\n\trepositoryformatversion = 0\n\tfilemode = false\n\tbare = false\n");
  writeFile(d + L"\\.git\\info\\exclude", "*\n");
  // Qwen Code her sohbetten sonra kendine bellek yazdırmak için bir istek daha yollar: burada gereksiz token
  writeFile(d + L"\\.qwen\\settings.json", R"({"memory":{"enableManagedAutoMemory":false,"enableManagedAutoDream":false,"enableAutoSkill":false}})");
}

}  // namespace

AiRun::AiRun(const AiProgram& p, const AiRequest& r, std::function<void()> wake) : i_(std::make_unique<Impl>(p.kind, r.kind != AiRequest::Message)) {
  Impl& I = *i_;
  I.wake = std::move(wake);
  prepareFolder(r.folder);
  const std::wstring cli = moduleDir() + L"\\nester-cli.exe", config = r.folder + std::format(L"\\baglanti-{}.json", r.window), guide = r.folder + std::format(L"\\yonerge-{}.txt", r.window);
  const std::string pid = std::to_string(r.window), program = toUtf8(cli);
  Json args = Json::array();
  for (const std::string& a : {std::string("mcp"), std::string("--pencere"), pid, std::string("--asistan")}) args.add(a);
  std::vector<std::wstring> a = p.first;
  auto add = [&](std::initializer_list<std::wstring> v) { a.insert(a.end(), v.begin(), v.end()); };
  std::vector<std::pair<std::wstring, std::wstring>> extra = {{L"NO_COLOR", L"1"}};
  const std::wstring model = toWide(r.model), session = toWide(r.session);
  const std::string whole = std::to_string(24 * 3600 * 1000);  // araç, kullanıcının iznini de bekleyebilir: bir gün
  switch (p.kind) {
    case AiProgram::Claude: {
      const Json server = Json::object({{"command", program}, {"args", args}, {"alwaysLoad", true}});
      writeFile(config, Json::object({{"mcpServers", Json::object({{"nester", server}})}}).dump()), writeFile(guide, aiGuide());
      I.files = {config, guide};
      add({L"-p", L"--output-format", L"stream-json", L"--verbose", L"--include-partial-messages", L"--strict-mcp-config", L"--mcp-config", config, L"--tools", L"", L"--allowedTools", L"mcp__nester__nester", L"--permission-mode", L"dontAsk"});
      add({L"--system-prompt-file", guide, L"--disable-slash-commands"});
      if (!session.empty()) add({L"--resume", session});
      if (!model.empty()) add({L"--model", model});
      if (!r.effort.empty()) add({L"--effort", toWide(r.effort)});
      // Araç, izin beklerken uzun süre susabilir; sayfa yayınlama aracı burada gereksiz
      extra.push_back({L"MCP_TOOL_TIMEOUT", toWide(whole)}), extra.push_back({L"CLAUDE_CODE_MCP_TOOL_IDLE_TIMEOUT", L"0"}), extra.push_back({L"CLAUDE_CODE_DISABLE_ARTIFACT", L"1"});
      break;
    }
    case AiProgram::Qwen: {
      Json server = Json::object({{"command", program}, {"args", args}, {"trust", true}, {"alwaysLoadTools", true}});
      server.set("timeout", 24 * 3600 * 1000);
      writeFile(config, Json::object({{"mcpServers", Json::object({{"nester", server}})}}).dump());
      I.files = {config};
      add({L"--output-format", L"stream-json", L"--include-partial-messages", L"--mcp-config", config, L"--allowed-mcp-server-names", L"nester", L"--allowed-tools", L"mcp__nester__nester"});
      add({L"--core-tools", L"yok", L"--exclude-tools", L"skill,agent,tool_search,tool_call,get_goal,update_goal,report_findings,enter_worktree,exit_worktree,record_artifact,list_agents,send_message,task_stop"});  // yok: olmayan bir ad, dosya ve kabuk araçlarının hepsi kapanır
      add({L"--approval-mode", L"default", L"--chat-recording", L"--system-prompt", toWide(aiGuide())});
      if (!session.empty()) add({L"--resume", session});
      if (!model.empty()) add({L"--model", model});
      break;
    }
    case AiProgram::Codex: {
      add({L"exec", L"-C", r.folder, L"-s", L"read-only"});
      if (!session.empty()) add({L"resume"});
      add({L"--skip-git-repo-check", L"--json", L"--ignore-user-config"});
      auto set = [&](const std::string& s) { add({L"-c", toWide(s)}); };
      set("mcp_servers.nester.command=" + toml(program)), set("mcp_servers.nester.args=" + args.dump());
      set("mcp_servers.nester.startup_timeout_sec=30"), set("mcp_servers.nester.tool_timeout_sec=86400"), set("mcp_servers.nester.default_tools_approval_mode=\"approve\"");
      set("web_search=\"disabled\"");
      // Kod yazma yönergesi, beceri listesi ve ortam bilgisi burada işe yaramaz: her iletide binlerce token
      writeFile(guide, aiGuide()), I.files = {guide};
      set("model_instructions_file=" + toml(toUtf8(guide)));
      for (const char* k : {"skills.include_instructions", "include_permissions_instructions", "include_apps_instructions", "include_collaboration_mode_instructions", "include_environment_context"}) set(std::string(k) + "=false");
      for (const char* f : {"shell_tool", "unified_exec", "apps", "plugins", "hooks", "multi_agent", "image_generation", "view_image", "browser_use", "computer_use", "in_app_browser", "skill_search", "tool_suggest", "goals", "sleep_tool"}) set(std::string("features.") + f + "=false");
      if (!model.empty()) add({L"-m", model});
      if (!r.effort.empty()) set("model_reasoning_effort=" + toml(r.effort == "max" ? "xhigh" : r.effort));
      if (!session.empty()) add({session});
      add({L"-"});
      break;
    }
    case AiProgram::OpenCode: {
      extra.push_back({L"OPENCODE_DISABLE_AUTOUPDATE", L"1"}), extra.push_back({L"OPENCODE_DISABLE_TERMINAL_TITLE", L"1"}), extra.push_back({L"OPENCODE_DISABLE_CLAUDE_CODE", L"1"});
      if (r.kind == AiRequest::Join) {  // 2. sürüm --global verilmezse bulunduğu klasörün ayarına yazar, 1. sürüm bu seçeneği tanımaz
        add({L"mcp", L"add"});
        if (p.version >= 2) add({L"--global"});
        add({L"nester", L"--", cli, L"mcp"});
        break;
      }
      // 2. sürümün komutları arka plandaki ortak sunucuya gider, o da aşağıda verilen ayarı görmez: kendi sunucusuyla çalışsın
      if (p.version >= 2) add({L"--standalone"});
      if (r.kind != AiRequest::Message) {
        add({r.kind == AiRequest::Models ? L"models" : L"--version"});
        break;
      }
      Json command = Json::array().add(program);
      for (auto& x : args.items()) command.add(x);
      Json server = Json::object({{"type", "local"}, {"command", command}, {"enabled", true}});
      server.set("timeout", 24 * 3600 * 1000);
      const Json only = Json::object({{"*", "deny"}, {"nester_*", "allow"}});
      const Json agent = Json::object({{"mode", "primary"}, {"description", "Neşter"}, {"prompt", aiGuide()}, {"permission", only}});
      Json c = Json::object({{"share", "disabled"}, {"autoupdate", false}, {"snapshot", false}, {"permission", only}});
      c.set("mcp", Json::object({{"nester", server}})).set("agent", Json::object({{"nester", agent}}));
      extra.push_back({L"OPENCODE_CONFIG_CONTENT", toWide(c.dump())});
      add({L"run", L"--format", L"json", L"--agent", L"nester"});
      if (!session.empty()) add({L"-s", session});
      if (!model.empty()) add({L"-m", model});
      break;
    }
  }
  std::wstring cmd = quote(p.exe), block = environment(extra);
  for (auto& x : a) cmd += L" " + quote(x);

  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inR = nullptr, outW = nullptr, errW = nullptr;
  if (!CreatePipe(&inR, &I.in, &sa, 1 << 16) || !CreatePipe(&I.out, &outW, &sa, 1 << 16) || !CreatePipe(&I.err, &errW, &sa, 1 << 16)) {
    I.fail("boru açılamadı"), I.over = true;
    return;
  }
  for (HANDLE h : {I.in, I.out, I.err}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
  HANDLE pass[3] = {inR, outW, errW};
  SIZE_T room = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &room);
  std::vector<u8> list(room);
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si, si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = inR, si.StartupInfo.hStdOutput = outW, si.StartupInfo.hStdError = errW;
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
  I.job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;  // Neşter kapanırsa arkada bir şey kalmaz
  SetInformationJobObject(I.job, JobObjectExtendedLimitInformation, &li, sizeof li);
  PROCESS_INFORMATION pi{};
  const BOOL ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &room) &&
                  UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, nullptr, nullptr) &&
                  CreateProcessW(p.exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, block.data(), r.folder.c_str(), &si.StartupInfo, &pi);
  const DWORD e = GetLastError();
  DeleteProcThreadAttributeList(si.lpAttributeList);
  for (HANDLE h : pass) CloseHandle(h);
  if (!ok) {
    I.fail(std::format("{} başlatılamadı ({})", p.name, e)), I.over = true;
    return;
  }
  AssignProcessToJobObject(I.job, pi.hProcess);
  ResumeThread(pi.hThread), CloseHandle(pi.hThread);
  I.process = pi.hProcess;
  I.errors = std::thread([&I] { I.readErrors(); });
  I.feeder = std::thread([&I, prompt = r.prompt] { I.feed(prompt); });
  I.reader = std::thread([&I] { I.read(); });
}

AiRun::~AiRun() {
  Impl& I = *i_;
  stop();
  if (I.reader.joinable()) I.reader.join();  // ötekileri o bekler
  for (HANDLE h : {I.process, I.job, I.in, I.out, I.err, I.quiet})
    if (h) CloseHandle(h);
  for (auto& f : I.files) removeFile(f);
}
std::vector<AiEvent> AiRun::take() {
  std::lock_guard l(i_->m);
  return std::exchange(i_->events, {});
}
bool AiRun::running() const { return !i_->over; }
void AiRun::stop() {
  i_->stopped = true;
  if (i_->job) TerminateJobObject(i_->job, 1);
}

}  // namespace app
