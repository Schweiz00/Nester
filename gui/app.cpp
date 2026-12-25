#include "app.h"
#include "imgui_internal.h"

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>

#include "bridge.h"
#include "debug.h"
#include "platform.h"

using namespace ui;

namespace app {

Settings cfg;
std::shared_ptr<Doc> doc;
std::unique_ptr<Loading> loading;
Place here;
u64 jump = 0;
Worker codeWork(2), slowWork(1);
bool hidden = false;

// ---------------------------------------------------------------- arka plan

Worker::Worker(int n) {
  for (int i = 0; i < n; i++) threads_.emplace_back([this] { loop(); });
}
Worker::~Worker() {
  {
    std::lock_guard g(m_);
    stop_ = true, jobs_.clear();
  }
  cv_.notify_all();
  for (auto& t : threads_) t.join();
}
void Worker::post(const std::string& key, std::function<void()> job, bool front) {
  {
    std::lock_guard g(m_);
    if (!key.empty()) std::erase_if(jobs_, [&](auto& j) { return j.first == key; });
    front ? jobs_.push_front({key, std::move(job)}) : jobs_.push_back({key, std::move(job)});
    waiting_ = (int)jobs_.size();
  }
  cv_.notify_one();
}
void Worker::clear() {
  std::lock_guard g(m_);
  jobs_.clear(), waiting_ = 0;
}
void Worker::loop() {
  for (;;) {
    std::function<void()> f;
    {
      std::unique_lock g(m_);
      cv_.wait(g, [&] { return stop_ || !jobs_.empty(); });
      if (stop_) return;
      f = std::move(jobs_.front().second), jobs_.pop_front();
      running_++, waiting_ = (int)jobs_.size();
    }
    f();
    running_--;
    plat::wake();
  }
}

namespace {
std::mutex g_laterLock;
std::condition_variable g_laterCame;
std::vector<std::function<void()>> g_later;
std::vector<std::function<void(bool)>> g_docChange;
}  // namespace
void later(std::function<void()> f) {
  {
    std::lock_guard g(g_laterLock);
    g_later.push_back(std::move(f));
  }
  g_laterCame.notify_one();
  plat::wake();
}
void onDocChange(std::function<void(bool)> f) { g_docChange.push_back(std::move(f)); }
void docChanged(bool same) {
  for (auto& f : g_docChange) f(same);
}

std::shared_ptr<const Decompiled> Doc::code(u32 f, bool* fresh) {
  std::lock_guard g(m_);
  Entry& e = code_[f];
  const u64 v = s->version();
  e.used = ++tick_;
  if (fresh) *fresh = e.version == v;
  if (e.version != v && !e.asked) {
    e.asked = true;
    std::weak_ptr<Doc> w = weak_from_this();
    codeWork.post(std::format("kod{}", f), [w, f] {
      const auto d = w.lock();
      if (!d) return;
      const u64 now = d->s->version();
      auto c = d->s->code(f);
      std::lock_guard g2(d->m_);
      Entry& q = d->code_[f];
      q.d = std::move(c), q.version = now, q.asked = false;
      // Uzun gezintilerde bellek dolmasın: en eskiler bırakılır
      if (d->code_.size() > 400) {
        std::vector<std::pair<u64, u32>> old;
        for (auto& [k, x] : d->code_)
          if (!x.asked) old.push_back({x.used, k});
        std::sort(old.begin(), old.end());
        for (size_t i = 0; i < old.size() / 2; i++) d->code_.erase(old[i].second);
      }
    }, true);
  }
  return e.d;
}

// ---------------------------------------------------------------- ayarlar

std::wstring dataDir() { return userFolder(); }

namespace {
template <class F>
void eachSetting(F f) {
  f("koyu", cfg.dark), f("olcek", cfg.zoom), f("kod_boyu", cfg.code), f("baytlar", cfg.bytes), f("kitaplik", cfg.library), f("bilgi", cfg.info), f("yan_yana", cfg.split), f("onizleme", cfg.hints), f("menu", cfg.nav);
  f("menu_en", cfg.navW), f("liste_en", cfg.listW), f("bilgi_en", cfg.infoW), f("bolme", cfg.splitW), f("siralama", cfg.sort), f("grup1", cfg.grp[0]), f("grup2", cfg.grp[1]), f("grup3", cfg.grp[2]), f("grup4", cfg.grp[3]), f("grup5", cfg.grp[4]);
  f("ayikla_c", cfg.dbgC), f("ayikla_en", cfg.dbgW), f("ayikla_boy", cfg.dbgH);
}
plat::Placement g_place;
}  // namespace

void loadSettings() {
  if (hidden) return;
  std::ifstream in(std::filesystem::path(dataDir()) / L"ayarlar.txt", std::ios::binary);
  std::map<std::string, std::string> m;
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    const size_t e = l.find('=');
    if (e == l.npos) continue;
    if (l.substr(0, e) == "son") cfg.recent.push_back(toWide(l.substr(e + 1)));
    else if (l.substr(0, e) == "olayda_dur") cfg.stopEvents.push_back(l.substr(e + 1));
    else if (l.substr(0, e) == "asistan") cfg.ai = l.substr(e + 1);
    else if (l.substr(0, e) == "asistan_model") cfg.aiModel = l.substr(e + 1);
    else if (l.substr(0, e) == "asistan_dusunme") cfg.aiEffort = l.substr(e + 1);
    else if (l.substr(0, e) == "asistan_izin") cfg.trusted.push_back(l.substr(e + 1));
    else if (l.substr(0, e) == "uzak_adres") cfg.remote = l.substr(e + 1);
    else if (l.substr(0, e) == "eklenti" && l.size() > e + 3) cfg.plugins.push_back({toWide(l.substr(e + 3)), l[e + 1] == '1'});
    else m[l.substr(0, e)] = l.substr(e + 1);
  }
  eachSetting([&](const char* k, auto& v) {
    if (auto it = m.find(k); it != m.end()) {
      const double x = atof(it->second.c_str());
      v = (std::remove_reference_t<decltype(v)>)x;
    }
  });
  if (m.count("pencere")) {
    int max = 0;
    sscanf(m["pencere"].c_str(), "%d,%d,%d,%d,%d", &g_place.x, &g_place.y, &g_place.w, &g_place.h, &max);
    g_place.maximized = max != 0;
  }
  cfg.zoom = std::clamp(cfg.zoom, 0.7f, 2.0f), cfg.code = std::clamp(cfg.code, 10.0f, 30.0f);
  cfg.navW = std::clamp(cfg.navW, 180.0f, 400.0f), cfg.listW = std::clamp(cfg.listW, 160.0f, 700.0f), cfg.infoW = std::clamp(cfg.infoW, 220.0f, 700.0f), cfg.splitW = std::clamp(cfg.splitW, 0.15f, 0.85f);
  cfg.dbgW = std::clamp(cfg.dbgW, 260.0f, 800.0f), cfg.dbgH = std::clamp(cfg.dbgH, 120.0f, 700.0f);
}

void placementFromSettings(plat::Placement& p) { p = g_place; }

void saveSettings() {
  if (hidden) return;
  std::string s;
  eachSetting([&](const char* k, auto& v) { s += std::format("{}={}\n", k, (double)v); });
  const plat::Placement p = plat::placement();
  if (p.w > 0) s += std::format("pencere={},{},{},{},{}\n", p.x, p.y, p.w, p.h, p.maximized ? 1 : 0);
  for (auto& r : cfg.recent) s += "son=" + toUtf8(r) + "\n";
  for (auto& x : cfg.stopEvents) s += "olayda_dur=" + x + "\n";
  if (!cfg.ai.empty()) s += "asistan=" + cfg.ai + "\n";
  if (!cfg.aiModel.empty()) s += "asistan_model=" + cfg.aiModel + "\n";
  if (!cfg.aiEffort.empty()) s += "asistan_dusunme=" + cfg.aiEffort + "\n";
  for (auto& x : cfg.trusted) s += "asistan_izin=" + x + "\n";
  if (!cfg.remote.empty()) s += "uzak_adres=" + cfg.remote + "\n";
  for (auto& [p2, on] : cfg.plugins) s += std::string("eklenti=") + (on ? "1|" : "0|") + toUtf8(p2) + "\n";
  std::error_code ec;
  std::filesystem::create_directories(dataDir(), ec);
  writeFile(dataDir() + L"\\ayarlar.txt", s);
}

// ---------------------------------------------------------------- dosya

namespace {

std::vector<Place> g_back, g_fwd;
double g_dirtyAt = 0;  // notlar en son ne zaman değişti
struct Toast {
  std::string s;
  Ico i;
  double at;
};
std::vector<Toast> g_toasts;

void remember(const std::wstring& path) {
  std::erase_if(cfg.recent, [&](const std::wstring& r) { return _wcsicmp(r.c_str(), path.c_str()) == 0; });
  cfg.recent.insert(cfg.recent.begin(), path);
  if (cfg.recent.size() > 12) cfg.recent.resize(12);
  saveSettings();
}

void saveNotesNow(bool say) {
  if (!doc || !doc->s->dirty()) {
    if (say) toast("Kaydedilecek değişiklik yok", Ico::Info);
    return;
  }
  if (hidden) return;
  if (doc->s->saveNotes()) {
    if (say) toast("Adlar ve yorumlar kaydedildi", Ico::Save);
  } else {
    toast("Notlar kaydedilemedi", Ico::Warning);
  }
}

void finishLoading() {
  if (!loading || !loading->done) return;
  if (loading->th.joinable()) loading->th.join();
  if (loading->doc) {
    saveNotesNow(false);
    leaveDebug();
    codeWork.clear(), slowWork.clear();
    doc = loading->doc;
    g_back.clear(), g_fwd.clear();
    docChanged();
    const u64 at = doc->p().mainVa ? doc->p().mainVa : doc->img().entry();
    here = {Page::Overview, at}, jump++;
    if (!doc->path.empty()) remember(doc->path);
    if (doc->img().kind == Image::Raw && !loading->as && !doc->path.empty()) toast(std::format("Ham kod: {} bit sayıldı. Özet sayfasından değiştirebilirsin.", doc->img().x64 ? 64 : 32), Ico::Info);
    plat::setTitle(L"Neşter - " + toWide(doc->name));
    loading.reset();
  } else if (loading->cancel) {
    loading.reset();
  } else if (loading->unknown && loading->ask) {
    const std::wstring p = loading->path;
    loading.reset(), askRaw(p);
  } else {
    here.page = Page::Home;  // hata kartta görünür
  }
}

}  // namespace

void toast(const std::string& s, Ico i) {
  g_toasts.push_back({s, i, ImGui::GetTime()});
  if (g_toasts.size() > 4) g_toasts.erase(g_toasts.begin());
  plat::animate(3);
}

namespace {
void startLoading(const std::wstring& path, std::shared_ptr<const Image> img, std::optional<Image::RawCode> as = {}, bool ask = true) {
  if (loading && !loading->done) loading->cancel = true;
  loading.reset();
  loading = std::make_unique<Loading>();
  Loading* l = loading.get();
  l->path = path, l->img = std::move(img), l->as = as, l->ask = ask, l->since = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
  here.page = Page::Home;
  l->th = std::thread([l] {
    auto say = [l](float at, const std::string& t) {
      l->at = at;
      std::lock_guard g(l->m);
      if (l->text != t) l->text = t, plat::wake();
    };
    std::string err;
    std::shared_ptr<Doc> d;
    try {
      if (std::shared_ptr<Session> s = l->img ? Session::open(l->img, err, say, &l->cancel) : Session::open(l->path, err, say, &l->cancel, l->as ? &*l->as : nullptr, &l->unknown)) {
        d = std::make_shared<Doc>();
        d->path = l->path, d->name = s->img->name;
        say(0.99f, "Komut dökümü hazırlanıyor");
        d->lst = std::make_shared<Listing>(*s->program);
        d->s = std::move(s);
      }
    } catch (const std::exception& e) {
      err = std::string("Beklenmeyen hata: ") + e.what();
    }
    {
      std::lock_guard g(l->m);
      l->err = d ? "" : err.empty() ? "Dosya açılamadı" : err;
    }
    if (!l->cancel) l->doc = std::move(d);
    l->done = true;
    plat::wake();
  });
}
}  // namespace
void openFile(const std::wstring& path, std::optional<Image::RawCode> as, bool ask) { startLoading(path, nullptr, as, ask); }
void openImage(std::shared_ptr<const Image> img) { startLoading(L"", std::move(img)); }

void askOpen() {
  const std::wstring p = plat::pickFile(L"İncelenecek dosyayı seç", {{L"Programlar (exe, dll, sys, ocx, scr)", L"*.exe;*.dll;*.sys;*.ocx;*.scr;*.cpl;*.drv;*.efi"}, {L"Nesne dosyaları, kitaplıklar ve ham kod (obj, lib, bin)", L"*.obj;*.o;*.lib;*.a;*.bin;*.raw"}, {L"Bütün dosyalar", L"*.*"}});
  if (!p.empty()) openFile(p);
}

void closeFile() {
  if (!doc) return;
  saveNotesNow(false);
  leaveDebug();
  codeWork.clear(), slowWork.clear();
  doc.reset();
  g_back.clear(), g_fwd.clear();
  here = {};
  docChanged();
  plat::setTitle(L"Neşter");
}

// ---------------------------------------------------------------- gezinme

namespace {
bool needsDoc(Page p) { return p != Page::Home && p != Page::Settings && p != Page::Plugins && p != Page::Assistant; }
void push() {
  if (!doc) return;
  if (g_back.empty() || !(g_back.back() == here)) g_back.push_back(here);
  if (g_back.size() > 500) g_back.erase(g_back.begin());
  g_fwd.clear();
}
}  // namespace

void go(Page p) {
  if (needsDoc(p) && !doc) return;
  if (p == here.page) return;
  push();
  here.page = p, jump++;
  plat::animate(3);
}
void go(u64 va, Page p, bool keep) {
  if (!doc) return;
  if (!doc->img().contains(va)) return toast("Bu adres dosyanın dışında", Ico::Warning);
  if (here.page == Page::Debug && (p == Page::Count || p == Page::Debug)) {
    // Çalışan programda veri, bellek bölümünde gösterilir
    if (!doc->img().isCode(va) && debugAlive() && debugMemory(va)) return;
    p = Page::Debug;
  }
  if (p == Page::Count) {
    const bool code = doc->img().isCode(va) && doc->p().functionContaining(va) >= 0;
    p = here.page == Page::Hex ? Page::Hex : (here.page == Page::Code || here.page == Page::Graph) && code ? here.page : Page::Asm;
  }
  if (keep && !(here == Place{p, va})) push();
  here = {p, va}, jump++;
  plat::animate(3);
}
void setCursor(u64 va) { here.va = va; }
bool canBack() { return !g_back.empty(); }
bool canForward() { return !g_fwd.empty(); }
void back() {
  if (g_back.empty()) return;
  g_fwd.push_back(here), here = g_back.back(), g_back.pop_back(), jump++;
  plat::animate(3);
}
void forward() {
  if (g_fwd.empty()) return;
  g_back.push_back(here), here = g_fwd.back(), g_fwd.pop_back(), jump++;
  plat::animate(3);
}
int curFunc() { return doc ? doc->p().functionContaining(here.va) : -1; }

const char* pageName(Page p) {
  static const char* const n[] = {"Ana sayfa", "Özet", "Assembly", "C kodu", "Grafik", "Hex", "Bulgular", "Metinler", "API'ler", "Sınıflar", "Tipler", "Yer imleri", "Yamalar", "Karşılaştır", "Betik", "Hata ayıklayıcı", "Çalışma sonucu", "Eklentiler", "Asistan", "Arama", "Ayarlar"};
  return n[(size_t)p];
}
Ico pageIcon(Page p) {
  static const Ico i[] = {Ico::Home, Ico::Doc, Ico::Code, Ico::Braces, Ico::Graph, Ico::Binary, Ico::Shield, Ico::Text, Ico::Plug, Ico::Cube, Ico::Layers, Ico::Flag, Ico::Pencil, Ico::Compare, Ico::Func, Ico::Bug, Ico::Play, Ico::Link, Ico::Spark, Ico::Search, Ico::Gear};
  return i[(size_t)p];
}

// ---------------------------------------------------------------- ortak çizimler

std::string human(u64 n) {
  if (n < 1024) return std::format("{} bayt", n);
  if (n < 1024 * 1024) return std::format("{:.1f} KB", (double)n / 1024);
  if (n < 1024ull * 1024 * 1024) return std::format("{:.1f} MB", (double)n / 1048576);
  return std::format("{:.2f} GB", (double)n / 1073741824);
}
std::string hex(u64 v) { return std::format("{:X}", v); }
ImU32 levelColor(Finding::Level l) { return l == Finding::Danger ? C.bad : l == Finding::Warning ? C.warn : l == Finding::Notice ? C.note : C.off; }
ImU32 kindColor(FuncKind k, bool lib) {
  if (lib || k == FuncKind::Library || k == FuncKind::Startup) return C.off;
  switch (k) {
    case FuncKind::Thunk: case FuncKind::Wrapper: case FuncKind::Empty: case FuncKind::Constant: case FuncKind::Getter: case FuncKind::Setter: return C.dim;
    case FuncKind::Ctor: case FuncKind::Dtor: case FuncKind::Virtual: return C.type;
    default: return C.func;
  }
}
ImU32 tokColor(Tok k) {
  switch (k) {
    case Tok::Keyword: return C.keyword;
    case Tok::Type: return C.type;
    case Tok::Number: return C.number;
    case Tok::String: return C.string;
    case Tok::Comment: return C.comment;
    case Tok::Func: return C.func;
    case Tok::Global: return C.global;
    case Tok::Var: return C.var;
    case Tok::Label: return C.label;
    case Tok::Field: return C.member;
    case Tok::Live: return C.good;
    default: return C.dim;
  }
}
ImU32 asmColor(AsmToken::Kind k) {
  switch (k) {
    case AsmToken::Mnemonic: return C.mnem;
    case AsmToken::Branch: return C.branch;
    case AsmToken::CallOp: return C.call;
    case AsmToken::Register: return C.reg;
    case AsmToken::Number: return C.number;
    case AsmToken::Func: return C.func;
    case AsmToken::Label: return C.label;
    case AsmToken::Data: return C.global;
    case AsmToken::String: return C.string;
    case AsmToken::Import: return C.import;
    case AsmToken::Comment: return C.good;
    case AsmToken::Note: return C.remark;
    case AsmToken::Directive: return C.off;
    default: return C.text;
  }
}

std::string funcTitle(u32 f) { return doc->s->functionName(f); }
std::string funcNote(u32 f) {
  std::string s = f < doc->s->map->info.size() ? doc->info(f).role : std::string();
  return s;
}

namespace {
// Ön izlemede en çok bu kadar satır
void codePreview(const Decompiled& d, size_t max) {
  Use u(Face::Mono, 14);
  size_t n = 0, first = 0;
  // Baştaki struct tanımları değil, fonksiyonun kendisi gösterilir
  for (size_t i = 0; i < d.lines.size(); i++)
    if (const std::string& t = d.lines[i].text; !t.empty() && t[0] != ' ' && t[0] != '}' && t.back() == '{' && t.find('(') != t.npos) {
      first = i;
      break;
    }
  for (size_t i = first; i < d.lines.size(); i++) {
    const auto& l = d.lines[i];
    if (n++ >= max) {
      dimText("...");
      break;
    }
    const ImVec2 p = ImGui::GetCursorScreenPos();
    size_t at = 0;
    float x = p.x;
    auto put = [&](size_t a, size_t b, ImU32 c) {
      if (b <= a) return;
      const std::string_view v = std::string_view(l.text).substr(a, b - a);
      ui::text(ImGui::GetWindowDrawList(), {x, p.y}, c, v, Face::Mono, 14);
      x += ui::width(v, Face::Mono, 14);
    };
    for (auto& t : l.tokens) {
      put(at, t.pos, C.text), put(t.pos, (size_t)t.pos + t.len, tokColor(t.kind));
      at = (size_t)t.pos + t.len;
    }
    put(at, l.text.size(), C.text);
    ImGui::Dummy({std::min(x - p.x, px(700)), lineOf(Face::Mono, 14)});
  }
}
}  // namespace

void funcTip(u32 f) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(9)});
  ImGui::SetNextWindowSizeConstraints({0, 0}, {px(760), px(480)});
  if (ImGui::BeginTooltip()) {
    const Function& fn = doc->fn(f);
    {
      Use u(Face::Bold, 15.5f);
      ImGui::PushStyleColor(ImGuiCol_Text, kindColor(doc->info(f).kind, fn.library));
      ImGui::TextUnformatted(funcTitle(f).c_str());
      ImGui::PopStyleColor();
    }
    {
      Use u(Face::Text, 14);
      dimText(std::format("{:X}   {} bayt, {} blok, {} yerden çağrılıyor", fn.va, fn.bytes, fn.blocks.size(), doc->s->map->in(f).size()).c_str());
      const std::string n = funcNote(f);
      if (!n.empty()) {
        ImGui::PushTextWrapPos(px(560));
        ImGui::TextUnformatted(n.c_str());
        ImGui::PopTextWrapPos();
      }
    }
    if (cfg.hints)
      if (const auto d = doc->code(f); d && d->ok) gap(2), codePreview(*d, 14);
    ImGui::EndTooltip();
  }
  ImGui::PopStyleVar();
}

void refTip(u64 va) {
  if (!doc->img().contains(va)) return;
  const int f = doc->p().functionIndex(va);
  if (f >= 0) return funcTip((u32)f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(9)});
  if (ImGui::BeginTooltip()) {
    const std::string l = doc->p().label(va);
    {
      Use u(Face::Mono, 14);
      ImGui::PushTextWrapPos(px(700));
      ImGui::TextUnformatted(l.empty() ? hex(va).c_str() : l.size() > 1500 ? (l.substr(0, 1500) + "...").c_str() : l.c_str());
      ImGui::PopTextWrapPos();
    }
    Use u(Face::Text, 14);
    std::string s = hex(va);
    if (const Section* q = doc->img().sectionAt(va)) s += "  " + q->name;
    const size_t n = doc->p().xrefsTo(va).size();
    if (n) s += std::format("  {} yerden kullanılıyor", n);
    dimText(s.c_str());
    if (const Import* i = doc->p().importAt(va)) {
      dimText(i->dll.c_str());
      if (const ApiProto* a = findApi(i->name)) {
        std::string t = a->ret.type + " " + a->name + "(";
        for (size_t k = 0; k < a->params.size(); k++) t += (k ? ", " : "") + a->params[k].type + (a->params[k].name.empty() ? "" : " " + a->params[k].name);
        Use m(Face::Mono, 14);
        ImGui::PushTextWrapPos(px(700));
        ImGui::TextUnformatted((t + ")").c_str());
        ImGui::PopTextWrapPos();
      }
    } else if (!doc->img().isCode(va) && !doc->p().stringAt(va)) {
      u64 v = 0;
      if (doc->img().readPtr(va, v)) {
        const std::string t = doc->img().contains(v) ? doc->p().label(v) : std::string();
        dimText(std::format("değeri: {:#x}{}", v, t.empty() ? "" : "  " + t.substr(0, 200)).c_str());
      }
    }
    u.done();
    ImGui::EndTooltip();
  }
  ImGui::PopStyleVar();
}

bool addrLink(u64 va, Page p, const char* t) {
  const std::string s = t ? t : hex(va);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float w = ui::width(s, Face::Mono, 14), h = px(20);
  ImGui::PushID((const void*)(uintptr_t)va);
  const bool r = ImGui::InvisibleButton(s.c_str(), {std::max(1.0f, w), h});
  const bool hov = ImGui::IsItemHovered();
  ImGui::PopID();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImU32 c = hov ? C.text : C.accent;
  ui::text(d, {at.x, at.y + (h - lineOf(Face::Mono, 14)) / 2}, c, s, Face::Mono, 14);
  if (hov) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    d->AddRectFilled({at.x, at.y + h - px(2)}, {at.x + w, at.y + h - px(1)}, c);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) refTip(va);
  }
  if (r) go(va, p);
  return r;
}

bool funcLink(u32 f, float w, bool note) {
  const Function& fn = doc->fn(f);
  const std::string n = funcTitle(f);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (w <= 0) w = ImGui::GetContentRegionAvail().x;
  const std::string s = note ? funcNote(f) : std::string();
  const float h = px(s.empty() ? 24 : 42);
  ImGui::PushID((int)f);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(1)});
  const bool r = ImGui::InvisibleButton("fn", {std::max(1.0f, w), h});
  ImGui::PopStyleVar();
  const bool hov = ImGui::IsItemHovered();
  ImGui::PopID();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (hov) d->AddRectFilled({at.x - px(6), at.y}, {at.x + w + px(6), at.y + h}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  textClip(d, {at.x, at.y + px(3)}, w, kindColor(doc->info(f).kind, fn.library), n, Face::Mono, 14);
  if (!s.empty()) textClip(d, {at.x, at.y + px(21)}, w, C.dim, s, Face::Text, 14);
  if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) funcTip(f);
  if (r) go(fn.va, here.page == Page::Code || here.page == Page::Graph || here.page == Page::Asm ? here.page : Page::Code);
  return r;
}

// ---------------------------------------------------------------- ortak pencereler

namespace {

struct Popup {
  enum Kind { None, Rename, Comment, Xrefs, Palette, Custom } kind = None;
  bool opening = false;
  u64 va = 0;
  std::string text, error;
  // Kullanıldığı yerler
  struct Use {
    u64 at;
    int func;
    std::string kind, line;
  };
  std::vector<Use> uses;
  // Palet
  struct Hit {
    std::string text, note;
    Ico icon;
    std::function<void()> run;
  };
  std::vector<Hit> hits;
  std::string asked = "\x01";
  int sel = 0;
  // Başka sayfaların penceresi
  std::string id;
  float w = 0;
  std::function<void(bool)> body;
};
Popup g_pop;

void openPopup(Popup::Kind k, u64 va) {
  g_pop = {};
  g_pop.kind = k, g_pop.va = va, g_pop.opening = true;
  plat::animate(3);
}

bool beginDialog(const char* name, float w) {
  const ImVec2 z = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({z.x / 2, z.y * 0.24f}, ImGuiCond_Always, {0.5f, 0});
  ImGui::SetNextWindowSize({px(w), 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(16), px(14)});
  if (g_pop.opening) ImGui::OpenPopup(name);
  const bool r = ImGui::BeginPopup(name, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
  ImGui::PopStyleVar();
  if (!r) g_pop.kind = Popup::None;
  return r;
}

bool validName(const std::string& s) {
  for (unsigned char c : s)
    if (c < 0x20 || c == 0x7F) return false;
  return s.size() < 400;
}

void drawRename() {
  if (!beginDialog("ad", 460)) return;
  title("Ad değiştir");
  dimText(std::format("{:X}  {}", g_pop.va, doc->p().functionIndex(g_pop.va) >= 0 ? "fonksiyon" : doc->img().isCode(g_pop.va) ? "etiket" : "veri").c_str());
  gap(4);
  if (g_pop.opening) ImGui::SetKeyboardFocusHere();
  const bool ok = input("##ad", "Boş bırakırsan özgün adına döner", g_pop.text, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
  gap(6);
  const bool save = button("Kaydet", Look::Primary);
  ImGui::SameLine();
  if (button("Vazgeç", Look::Plain)) closeDialog();
  if ((ok || save) && validName(g_pop.text)) {
    std::string t = g_pop.text;
    while (!t.empty() && t.back() == ' ') t.pop_back();
    while (!t.empty() && t.front() == ' ') t.erase(0, 1);
    // Değişmediyse kullanıcı adı olarak yazmaya gerek yok
    if (t != doc->p().label(g_pop.va)) doc->s->rename(g_pop.va, t), g_dirtyAt = ImGui::GetTime();
    closeDialog();
  }
  ImGui::EndPopup();
}

void drawComment() {
  if (!beginDialog("yorum", 520)) return;
  title("Yorum");
  dimText(hex(g_pop.va).c_str());
  gap(4);
  if (g_pop.opening) ImGui::SetKeyboardFocusHere();
  const bool ok = input("##yorum", "Bu satırla ilgili notun", g_pop.text, -1, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
  gap(6);
  const bool save = button("Kaydet", Look::Primary);
  ImGui::SameLine();
  if (button("Vazgeç", Look::Plain)) closeDialog();
  if (ok || save) doc->s->comment(g_pop.va, g_pop.text), g_dirtyAt = ImGui::GetTime(), closeDialog();
  ImGui::EndPopup();
}

void drawXrefs() {
  if (!beginDialog("kullanan", 860)) return;
  const std::string l = doc->p().label(g_pop.va);
  {
    Use u(Face::Bold, 17);
    ImGui::TextUnformatted(("Kullanıldığı yerler: " + (l.size() > 60 ? l.substr(0, 60) + "..." : l)).c_str());
  }
  dimText(g_pop.uses.empty() ? "Kodda doğrudan kullanan bulunamadı. Dolaylı kullanılıyor olabilir." : std::format("{} yer", g_pop.uses.size()).c_str());
  gap(4);
  int run = -1;
  if (!g_pop.uses.empty()) {
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) g_pop.sel = std::min(g_pop.sel + 1, (int)g_pop.uses.size() - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) g_pop.sel = std::max(g_pop.sel - 1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !g_pop.opening) run = g_pop.sel;
    const float rh = px(26), h = std::min(rh * (float)g_pop.uses.size() + px(4), px(420));
    ImGui::BeginChild("liste", {0, h}, 0, ImGuiWindowFlags_NoNav);
    ImGuiListClipper c;
    c.Begin((int)g_pop.uses.size(), rh);
    while (c.Step())
      for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
        auto& u = g_pop.uses[(size_t)i];
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::PushID(i);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        if (ImGui::InvisibleButton("u", {w, rh})) run = i;
        ImGui::PopStyleVar();
        ImGui::PopID();
        ImDrawList* d = ImGui::GetWindowDrawList();
        if (i == g_pop.sel || ImGui::IsItemHovered()) d->AddRectFilled(p, {p.x + w, p.y + rh}, i == g_pop.sel ? C.select : C.hover, px(5));
        const float y = p.y + (rh - lineOf(Face::Mono, 14)) / 2;
        ui::text(d, {p.x + px(8), y}, C.dim, hex(u.at), Face::Mono, 14);
        ui::text(d, {p.x + px(124), y}, C.off, u.kind, Face::Text, 14);
        textClip(d, {p.x + px(196), y}, px(220), C.func, u.func >= 0 ? funcTitle((u32)u.func) : "", Face::Mono, 14);
        textClip(d, {p.x + px(426), y}, w - px(434), C.text, u.line, Face::Mono, 14);
      }
    if (g_pop.sel >= 0 && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow))) {
      const float y = (float)g_pop.sel * rh;
      if (y < ImGui::GetScrollY()) ImGui::SetScrollY(y);
      else if (y + rh > ImGui::GetScrollY() + h) ImGui::SetScrollY(y + rh - h);
    }
    ImGui::EndChild();
  }
  if (run >= 0) {
    const u64 at = g_pop.uses[(size_t)run].at;
    const bool code = doc->p().functionContaining(at) >= 0;
    closeDialog();
    go(at, code ? (here.page == Page::Code ? Page::Code : here.page == Page::Hex ? Page::Hex : Page::Asm) : Page::Asm);
  }
  ImGui::EndPopup();
}

// Harfleri sırayla geçiyorsa puan verir: "crfl" -> "CreateFileW"
int fuzzy(const std::string& what, const std::string& in) {
  if (what.empty()) return 1;
  size_t k = 0;
  int score = 0, run = 0;
  for (size_t i = 0; i < in.size() && k < what.size(); i++) {
    const char a = (char)tolower((unsigned char)in[i]), b = (char)tolower((unsigned char)what[k]);
    if (a == b) {
      const bool start = !i || in[i - 1] == '_' || in[i - 1] == ':' || in[i - 1] == ' ' || (isupper((unsigned char)in[i]) && !isupper((unsigned char)in[i - 1]));
      score += 4 + run * 3 + (start ? 6 : 0) + (i == k ? 8 : 0), run++, k++;
    } else {
      run = 0;
    }
  }
  return k == what.size() ? score * 100 / (int)(in.size() + 20) + (in.size() == what.size() ? 1000 : 0) + 1 : 0;
}

void fillPalette() {
  g_pop.asked = g_pop.text, g_pop.hits.clear(), g_pop.sel = 0;
  std::string q = g_pop.text;
  while (!q.empty() && q.back() == ' ') q.pop_back();
  while (!q.empty() && q.front() == ' ') q.erase(0, 1);
  std::vector<std::pair<int, Popup::Hit>> v;
  auto cmd = [&](const char* t, const char* note, Ico i, std::function<void()> f) {
    if (const int s = fuzzy(q, t)) v.push_back({s + (q.empty() ? 0 : 20), {t, note, i, std::move(f)}});
  };
  if (doc && !q.empty()) {
    // Adres
    char* e = nullptr;
    const std::string h = q.starts_with("0x") || q.starts_with("0X") ? q.substr(2) : q;
    const u64 a = strtoull(h.c_str(), &e, 16);
    if (e && !*e && !h.empty()) {
      u64 at = a;
      if (!doc->img().contains(at) && doc->img().contains(doc->img().base + a)) at = doc->img().base + a;  // göreli adres
      if (doc->img().contains(at)) v.push_back({100000, {std::format("{:X} adresine git", at), doc->p().label(at).substr(0, 80), Ico::Target, [at] { go(at); }}});
    }
    const auto& p = doc->p();
    for (u32 i = 0; i < p.funcs.size(); i++) {
      const std::string n = funcTitle(i);
      const int s = fuzzy(q, n);
      if (s > 0) v.push_back({s + (p.funcs[i].library ? 0 : 6), {n, funcNote(i), Ico::Func, [va = p.funcs[i].va] { go(va, here.page == Page::Asm || here.page == Page::Graph ? here.page : Page::Code); }}});
    }
    if (q.size() > 1) {
      for (auto& m : p.img->imports)
        if (const int s = fuzzy(q, m.name)) v.push_back({s, {m.name, m.dll, Ico::Plug, [va = m.iat] { askXrefs(va); }}});
      std::string lq = q;
      for (char& c : lq) c = (char)tolower((unsigned char)c);
      size_t n = 0;
      for (auto& s : p.strings) {
        if (n > 60) break;
        std::string t = s.text.substr(0, 200);
        for (char& c : t) c = (char)tolower((unsigned char)c);
        if (t.find(lq) != t.npos) v.push_back({10, {"\"" + s.text.substr(0, 90) + "\"", hex(s.va), Ico::Text, [va = s.va] { go(va, Page::Asm); }}}), n++;
      }
    }
  }
  cmd("Dosya aç", "Ctrl+O", Ico::Folder, [] { askOpen(); });
  if (doc) {
    for (int i = (int)Page::Overview; i < (int)Page::Count; i++) cmd(pageName((Page)i), "sayfa", pageIcon((Page)i), [i] { go((Page)i); });
    if (doc->p().mainVa) cmd("main fonksiyonuna git", hex(doc->p().mainVa).c_str(), Ico::Target, [va = doc->p().mainVa] { go(va, Page::Code); });
    if (const int f = curFunc(); f >= 0 && (here.page == Page::Code || here.page == Page::Asm || here.page == Page::Graph || here.page == Page::Debug))
      cmd("Bu fonksiyonu değerlerle çağır", funcTitle((u32)f).c_str(), Ico::Play, [va = doc->fn((u32)f).va] { askCall(va); });
    if (doc->img().entry()) cmd("Giriş noktasına git", hex(doc->img().entry()).c_str(), Ico::Target, [va = doc->img().entry()] { go(va, Page::Asm); });
    cmd("Notları kaydet", "Ctrl+S", Ico::Save, [] { saveNotesNow(true); });
    cmd("Geri al", "Ctrl+Z", Ico::Undo, [] { if (doc->s->undo()) toast("Geri alındı", Ico::Undo); });
    cmd("Yinele", "Ctrl+Y", Ico::Redo, [] { if (doc->s->redo()) toast("Yinelendi", Ico::Redo); });
    cmd("Dosyayı kapat", "", Ico::Close, [] { closeFile(); });
  } else {
    cmd("Asistan", "sayfa", Ico::Spark, [] { go(Page::Assistant); });
  }
  cmd(cfg.dark ? "Açık temaya geç" : "Koyu temaya geç", "görünüm", Ico::Eye, [] { cfg.dark = !cfg.dark, theme(cfg.dark), apply(plat::dpi() * cfg.zoom); });
  std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
  if (v.size() > 200) v.resize(200);
  for (auto& [s, h] : v) g_pop.hits.push_back(std::move(h));
}

void drawPalette() {
  if (!beginDialog("palet", 660)) return;
  if (g_pop.asked != g_pop.text) fillPalette();
  // Oklar yazı alanı açıkken de listede gezer
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) g_pop.sel = std::min(g_pop.sel + 1, (int)g_pop.hits.size() - 1);
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) g_pop.sel = std::max(g_pop.sel - 1, 0);
  const bool moved = ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow);
  if (g_pop.opening) ImGui::SetKeyboardFocusHere();
  int run = -1;
  if (input("##palet", doc ? "Fonksiyon, adres, metin, API ya da komut" : "Komut ara", g_pop.text, -1, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue)) {
    if (g_pop.asked != g_pop.text) fillPalette();
    run = g_pop.sel;
  }
  gap(2);
  const float rh = px(30), h = std::min(rh * (float)std::max<size_t>(1, g_pop.hits.size()), rh * 11);
  ImGui::BeginChild("sonuc", {0, h}, 0, ImGuiWindowFlags_NoNav);
  if (g_pop.hits.empty()) dimText("Eşleşen bir şey yok");
  ImGuiListClipper c;
  c.Begin((int)g_pop.hits.size(), rh);
  while (c.Step())
    for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
      auto& x = g_pop.hits[(size_t)i];
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const float w = ImGui::GetContentRegionAvail().x;
      ImGui::PushID(i);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
      if (ImGui::InvisibleButton("h", {w, rh})) run = i;
      ImGui::PopStyleVar();
      ImGui::PopID();
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (i == g_pop.sel || ImGui::IsItemHovered()) d->AddRectFilled(p, {p.x + w, p.y + rh}, i == g_pop.sel ? C.select : C.hover, px(6));
      icon(d, x.icon, {p.x + px(17), p.y + rh / 2}, 16, C.dim);
      const float y = p.y + (rh - lineOf(Face::Text, 15)) / 2, tw = std::min(ui::width(x.text, Face::Text, 15), w * 0.6f);
      textClip(d, {p.x + px(34), y}, w * 0.6f, C.text, x.text, Face::Text, 15);
      textClip(d, {p.x + px(34) + tw + px(14), y}, w - px(34) - tw - px(22), C.off, x.note, Face::Text, 14.5f);
    }
  if (moved) {
    const float y = (float)g_pop.sel * rh;
    if (y < ImGui::GetScrollY()) ImGui::SetScrollY(y);
    else if (y + rh > ImGui::GetScrollY() + h) ImGui::SetScrollY(y + rh - h);
  }
  ImGui::EndChild();
  if (run >= 0 && run < (int)g_pop.hits.size()) {
    const auto f = g_pop.hits[(size_t)run].run;
    closeDialog();
    ImGui::EndPopup();
    f();
    return;
  }
  ImGui::EndPopup();
}

void drawCustom() {
  const std::string id = g_pop.id;
  if (!beginDialog(id.c_str(), g_pop.w)) return;
  const auto f = g_pop.body;  // içeriden kapatılırsa da yaşasın
  f(g_pop.opening);
  ImGui::EndPopup();
}

}  // namespace

void closeDialog() { ImGui::CloseCurrentPopup(), g_pop.kind = Popup::None; }
void openDialog(const char* id, float w, std::function<void(bool)> body) {
  openPopup(Popup::Custom, 0);
  g_pop.id = id, g_pop.w = w, g_pop.body = std::move(body);
}
bool dialogOpen(const char* id) { return g_pop.kind == Popup::Custom && g_pop.id == id; }
void touched() { g_dirtyAt = ImGui::GetTime(); }
bool popupOpen() { return g_pop.kind != Popup::None || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup); }
void askRename(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  openPopup(Popup::Rename, va);
  const std::string l = doc->p().label(va);
  g_pop.text = doc->p().symbol(va).empty() ? (l.empty() || l[0] == '"' || l.starts_with("L\"") ? "" : l) : doc->p().symbol(va);
}
void askComment(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  openPopup(Popup::Comment, va);
  g_pop.text = doc->p().comment(va);
}
void askXrefs(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  openPopup(Popup::Xrefs, va);
  const Program& p = doc->p();
  std::set<u64> seen;
  for (auto& x : p.xrefsTo(va)) {
    if (!seen.insert(x.from).second) continue;
    Popup::Use u{x.from, p.functionContaining(x.from), xrefKindName(x.kind), {}};
    x86::Insn in;
    if (u.func >= 0 && p.decode(x.from, in)) u.line = x86::format(in, p.formatOptions());
    else u.line = p.label(x.from);
    g_pop.uses.push_back(std::move(u));
    if (g_pop.uses.size() >= 20000) break;
  }
  // Haritanın bildiği dolaylı çağrılar: sanal metot, tablo, geri çağrı
  if (const int f = p.functionIndex(va); f >= 0)
    for (u32 k : doc->s->map->in((u32)f)) {
      const MapEdge& e = doc->s->map->edges[k];
      if (e.kind == EdgeKind::Call || e.kind == EdgeKind::Tail || !e.at || !seen.insert(e.at).second) continue;
      Popup::Use u{e.at, (int)e.from, edgeKindName(e.kind), {}};
      x86::Insn in;
      if (p.decode(e.at, in)) u.line = x86::format(in, p.formatOptions());
      g_pop.uses.push_back(std::move(u));
    }
}
void askPalette(const std::string& s) {
  openPopup(Popup::Palette, 0);
  g_pop.text = s;
}

// ---------------------------------------------------------------- pencere

namespace {

void sidebar(float w, float h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(6), px(10)});
  ImGui::BeginChild("menu", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float in = ImGui::GetContentRegionAvail().x;
  // Açık dosyanın adı; tıklanınca son dosyalar
  const std::string name = doc ? doc->name : "Neşter";
  const float nw = std::min(ui::width(name, Face::Bold, 21), in - px(98));
  if (ImGui::InvisibleButton("ad", {nw + px(30), px(34)})) ImGui::OpenPopup("dosyalar");
  const bool hov = ImGui::IsItemHovered();
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  textClip(d, {p.x + px(7), p.y + (px(34) - lineOf(Face::Bold, 21)) / 2}, nw + px(1), hov ? C.text : mix(C.text, C.dim, 0.35f), name, Face::Bold, 21);
  icon(d, Ico::Down, {p.x + px(7) + nw + px(13), p.y + px(18)}, 16, C.dim);
  if (doc) tip(toUtf8(doc->path).c_str());
  ImGui::SetCursorScreenPos({p.x + in - px(62), p.y + px(3)});
  if (iconButton("ev", Ico::Home, "Ana sayfa", true, here.page == Page::Home)) go(Page::Home);
  ImGui::SameLine(0, px(4));
  if (iconButton("gizle", Ico::Panel, "Menüyü daralt (Ctrl+B)")) cfg.nav = false;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(6), px(6)});
  ImGui::SetNextWindowPos({p.x + px(4), p.y + px(38)});
  if (ImGui::BeginPopup("dosyalar")) {
    if (navItem("ac", Ico::Folder, "Dosya aç...", false, true, "Ctrl+O")) ImGui::CloseCurrentPopup(), later([] { askOpen(); });
    if (doc && navItem("kapat", Ico::Close, "Bu dosyayı kapat", false, true)) ImGui::CloseCurrentPopup(), later([] { closeFile(); });
    if (!cfg.recent.empty()) {
      gap(4), line(), gap(4);
      int i = 0;
      for (auto& r : cfg.recent) {
        ImGui::PushID(i++);
        const std::string n = toUtf8(std::filesystem::path(r).filename().wstring());
        ImGui::Dummy({px(330), 0});
        if (navItem("son", Ico::Clock, n.c_str(), false, true)) ImGui::CloseCurrentPopup(), later([r] { openFile(r); });
        tip(toUtf8(r).c_str());
        ImGui::PopID();
      }
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos({p.x, p.y + px(46)});

  const bool on = doc != nullptr;
  // Kısa pencerede satırlar sıklaşır: alttaki sayfalar da görünsün
  static float fixed = 0, dense = 8;  // satır araları dışındaki yükseklik
  static int rows = 1;
  int now = 0;
  const float room = ImGui::GetContentRegionAvail().y, from = ImGui::GetCursorScreenPos().y;
  dense = std::clamp((room - fixed) / (float)rows / scale, 0.0f, 8.0f);
  navGap = dense;
  auto item = [&](Page q, const std::string& badge = {}) {
    now++;
    ImGui::PushID((int)q);
    if (navItem("s", pageIcon(q), pageName(q), here.page == q, on || !needsDoc(q), badge.c_str())) go(q);
    ImGui::PopID();
  };
  auto num = [&](size_t n) { return !on || !n ? std::string() : n < 10000 ? std::to_string(n) : std::format("{}b", n / 1000); };
  item(Page::Assistant, assistantBadge());
  gap(4);
  if (navGroup("g0", "İnceleme", cfg.grp[0]), cfg.grp[0]) item(Page::Overview), item(Page::Asm), item(Page::Code), item(Page::Graph), item(Page::Hex);
  gap(6);
  if (navGroup("g4", "Çalıştırma", cfg.grp[4]), cfg.grp[4]) item(Page::Debug, on && debugAlive() ? debugPaused() ? "durdu" : "çalışıyor" : ""), item(Page::Run), item(Page::Plugins);
  gap(6);
  if (navGroup("g1", "Bulunanlar", cfg.grp[1]), cfg.grp[1]) {
    item(Page::Findings, num(on ? doc->s->findings.size() : 0)), item(Page::Strings, num(on ? doc->p().strings.size() : 0)), item(Page::Apis, num(on ? doc->img().imports.size() : 0)), item(Page::Classes, num(on ? doc->s->classes->classes.size() : 0));
  }
  gap(6);
  if (navGroup("g3", "Araçlar", cfg.grp[3]), cfg.grp[3]) item(Page::Types, num(on && doc->s->overrides()->types ? doc->s->overrides()->types->list().size() : 0)), item(Page::Marks, num(on ? doc->s->overrides()->marks.size() : 0)), item(Page::Patches, num(on ? doc->s->patches().size() : 0)), item(Page::Compare), item(Page::Script, scriptOver() ? "" : "çalışıyor");
  // Alttaki grup pencerenin dibinde durur
  const float need = cfg.grp[2] ? px(30) + 2 * px(28 + navGap) : px(30);
  const float left = ImGui::GetContentRegionAvail().y;
  float spare = 0;
  if (left > need) ImGui::Dummy({1, spare = left - need - px(4)});
  if (navGroup("g2", "Neşter", cfg.grp[2]), cfg.grp[2]) item(Page::Search), item(Page::Settings);
  rows = std::max(1, now), fixed = ImGui::GetCursorScreenPos().y - from - spare - (float)rows * px(navGap);
  navGap = 8;
  ImGui::EndChild();
}

// Daraltılmış menü: yalnız simgeler
void rail(float w, float h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(6), px(10)});
  ImGui::BeginChild("ray", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(5)});
  if (iconButton("goster", Ico::Panel, "Menüyü göster (Ctrl+B)", true, false, 34)) cfg.nav = true;
  gap(6);
  auto item = [](Page p) {
    ImGui::PushID((int)p);
    if (iconButton("s", pageIcon(p), pageName(p), doc || !needsDoc(p), here.page == p, 34)) go(p);
    ImGui::PopID();
  };
  item(Page::Assistant);
  for (int i = 0; i < (int)Page::Count; i++) {
    const Page p = (Page)i;
    if (p == Page::Assistant) continue;
    if (p == Page::Home || p == Page::Findings || p == Page::Types || p == Page::Debug || p == Page::Search) gap(8);
    item(p);
  }
  ImGui::PopStyleVar();
  ImGui::EndChild();
}

void statusBar(float h) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x;
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, C.panel);
  d->AddRectFilled(p, {p.x + w, p.y + std::max(1.0f, px(1))}, C.border);
  const float y = p.y + (h - lineOf(Face::Text, 13.5f)) / 2 + px(0.5f);
  float x = p.x + px(10);
  auto put = [&](const std::string& s, ImU32 c = 0) { ui::text(d, {x, y}, c ? c : C.dim, s, Face::Text, 13.5f), x += ui::width(s, Face::Text, 13.5f) + px(16); };
  const plat::Usage u = plat::usage();
  if (hidden) put("RAM 512.0 MB"), put("CPU 0%");
  else put(std::format("RAM {:.1f} MB", u.ramMb)), put(std::format("CPU {:.0f}%", u.cpu)), put(std::format("FPS {:.0f}", plat::fps()));
  if (doc) {
    put(hex(here.va), C.text);
    if (const Section* s = doc->img().sectionAt(here.va)) put(s->name);
    if (const auto o = doc->img().fileOffset(here.va)) put(std::format("dosyada {:X}", *o));
    if (const int f = curFunc(); f >= 0) {
      const Function& fn = doc->fn((u32)f);
      put(funcTitle((u32)f).substr(0, 60) + (here.va > fn.va ? std::format("+{:X}", here.va - fn.va) : ""), C.func);
    }
  }
  // Sağda: ne yapılıyor
  std::string s;
  bool busy = false;
  if (loading && !loading->done) {
    std::lock_guard g(loading->m);
    s = std::format("%{:.0f}  {}", loading->at * 100, loading->text), busy = true;
  } else if (float at = 0; patching(at)) {
    s = std::format("Yeniden inceleniyor  %{:.0f}", at * 100), busy = true;
  } else if (debugAlive()) {
    s = debugNote();
  } else if (codeWork.busy() || slowWork.busy()) {
    s = "Çalışıyor", busy = true;
  } else if (doc) {
    s = std::format("Analiz {:.1f} sn", doc->s->seconds);
  }
  if (doc && doc->s->dirty()) s = "Kaydediliyor    " + s;
  const float sw = ui::width(s, Face::Text, 13.5f);
  ui::text(d, {p.x + w - sw - px(12), y}, C.dim, s, Face::Text, 13.5f);
  if (busy) spinner(d, {p.x + w - sw - px(24), p.y + h / 2}, px(5), C.dim);
  ImGui::Dummy({w, h});
}

void toasts() {
  const double now = ImGui::GetTime();
  std::erase_if(g_toasts, [&](const Toast& t) { return now - t.at > 2.6; });
  if (g_toasts.empty()) return;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const ImVec2 z = ImGui::GetIO().DisplaySize;
  float y = z.y - px(here.page == Page::Assistant ? 130 : 44);  // yazı kutusunun üstünde dursun
  for (size_t i = g_toasts.size(); i-- > 0;) {
    const Toast& t = g_toasts[i];
    const float age = (float)(now - t.at), a = std::clamp(std::min(age / 0.12f, (2.6f - age) / 0.35f), 0.0f, 1.0f);
    const float w = ui::width(t.s, Face::Text, 15) + px(48), h = px(36), x = (z.x - w) / 2;
    y -= h + px(8);
    d->AddRectFilled({x, y}, {x + w, y + h}, alpha(C.dark ? mix(C.panel, C.text, 0.06f) : C.panel, a), px(9));
    d->AddRect({x, y}, {x + w, y + h}, alpha(C.border, a), px(9), px(1));
    icon(d, t.i, {x + px(20), y + h / 2}, 17, alpha(t.i == Ico::Warning ? C.warn : C.good, a));
    ui::text(d, {x + px(36), y + (h - lineOf(Face::Text, 15)) / 2}, alpha(C.text, a), t.s, Face::Text, 15);
  }
  plat::every(40);
}

void shortcuts() {
  ImGuiIO& io = ImGui::GetIO();
  const bool ctrl = io.KeyCtrl && !io.KeyAlt;
  auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
  if (popupOpen()) {
    // Esc yalnızca en üstteki menüyü ya da pencereyi kapatır
    if (key(ImGuiKey_Escape) && !ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->OpenPopupStack.Size - 1, true), ImGui::ClearActiveID();
    return;
  }
  if (ctrl) {
    if (key(ImGuiKey_O)) return later([] { askOpen(); });
    if (key(ImGuiKey_P)) return askPalette();
    if (key(ImGuiKey_B)) cfg.nav = !cfg.nav;
    if (key(ImGuiKey_J)) return go(Page::Assistant);
    if (key(ImGuiKey_S)) saveNotesNow(true);
    if (key(ImGuiKey_W) && doc) return later([] { closeFile(); });
    if (key(ImGuiKey_Equal) || key(ImGuiKey_KeypadAdd)) cfg.zoom = std::min(2.0f, cfg.zoom + 0.1f), apply(plat::dpi() * cfg.zoom);
    if (key(ImGuiKey_Minus) || key(ImGuiKey_KeypadSubtract)) cfg.zoom = std::max(0.7f, cfg.zoom - 0.1f), apply(plat::dpi() * cfg.zoom);
    if (key(ImGuiKey_0)) cfg.zoom = 1, apply(plat::dpi());
    if (io.MouseWheel != 0 && here.page != Page::Graph) codeSize = cfg.code = std::clamp(cfg.code + (io.MouseWheel > 0 ? 1.0f : -1.0f), 10.0f, 30.0f);
  }
  if (!doc) return;
  if (ImGui::IsMouseClicked(3)) back();
  if (ImGui::IsMouseClicked(4)) forward();
  if (io.KeyAlt && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) back();
  if (io.KeyAlt && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) forward();
  if (debugKeys()) return;
  if (io.WantTextInput) return;
  if (ctrl) {
    if (key(ImGuiKey_Z) && !io.KeyShift) toast(doc->s->undo() ? (g_dirtyAt = ImGui::GetTime(), "Geri alındı") : "Geri alınacak bir şey yok", Ico::Undo);
    if (key(ImGuiKey_Y) || (key(ImGuiKey_Z) && io.KeyShift)) toast(doc->s->redo() ? (g_dirtyAt = ImGui::GetTime(), "Yinelendi") : "Yinelenecek bir şey yok", Ico::Redo);
    if (key(ImGuiKey_F)) go(Page::Search);
    for (int i = 0; i < 9; i++)
      if (key((ImGuiKey)(ImGuiKey_1 + i)) && 1 + i < (int)Page::Count) go((Page)(1 + i));
    return;
  }
  if (io.KeyAlt) return;
  if (key(ImGuiKey_G)) return askPalette();
  if (key(ImGuiKey_Escape) || key(ImGuiKey_Backspace)) back();
}

void autoSave() {
  if (!doc || !doc->s->dirty()) return;
  if (ImGui::GetTime() - g_dirtyAt > 1.5) saveNotesNow(false);
  else plat::every(500);
}

}  // namespace

void start() {
  theme(cfg.dark);
  codeSize = cfg.code;
  init();
  apply(plat::dpi() * cfg.zoom);
  plat::onDpi = [] { apply(plat::dpi() * cfg.zoom); };
  plat::onFile = [](const std::wstring& p) { openFile(p); };
  plat::onClose = [] { return finish(); };
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigInputTextCursorBlink = true;
  io.ConfigWindowsMoveFromTitleBarOnly = true;
}

bool finish() {
  scriptKeep(), assistantStop(), bridgeStop();  // önce: süren komut dosyayı ve çalışan programı kullanıyor
  saveNotesNow(false);
  leaveDebug(true);
  saveSettings();
  return true;
}

void frame() {
  // Betik ya da yapay zekâ art arda ad verirken her değişiklik bir kare beklemesin: aynı karede sıradakiler de yapılır
  using clock = std::chrono::steady_clock;
  const auto until = clock::now() + std::chrono::milliseconds(12);
  for (bool more = false;;) {
    std::vector<std::function<void()>> v;
    {
      std::unique_lock g(g_laterLock);
      if (more) g_laterCame.wait_for(g, std::chrono::milliseconds(1), [] { return !g_later.empty(); });
      v.swap(g_later);
    }
    for (auto& f : v) f();
    if (more = !v.empty() && bridgeBusy() && clock::now() < until; !more) break;
  }
  finishLoading();
  pumpPatches();
  pumpDebug(), pumpCall();
  pumpAssistant();
  if (needsDoc(here.page) && !doc) here.page = Page::Home;
  shortcuts();
  autoSave();

  const ImVec2 z = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(z);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  ImGui::Begin("nester", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float top = std::max(1.0f, px(1)), sh = px(25), h = z.y - top - sh;
  d->AddRectFilled({0, 0}, {z.x, top}, C.border);
  ImGui::Dummy({1, top});
  const ImVec2 at = ImGui::GetCursorScreenPos();
  float side = cfg.nav ? px(cfg.navW) : px(46);
  if (cfg.nav) sidebar(side, h);
  else rail(side, h);
  ImGui::SetCursorScreenPos({at.x + side, at.y});
  if (cfg.nav) splitter("ayrac", cfg.navW, 190, 400), side += px(7);
  else d->AddRectFilled({at.x + side, at.y}, {at.x + side + top, at.y + h}, C.border), side += top;
  ImGui::SetCursorScreenPos({at.x + side, at.y});
  ImGui::BeginChild("sayfa", {z.x - side, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), px(6)});
  switch (here.page) {
    case Page::Home: drawHome(); break;
    case Page::Overview: drawOverview(); break;
    case Page::Asm: drawAsm(); break;
    case Page::Code: drawCode(); break;
    case Page::Graph: drawGraph(); break;
    case Page::Hex: drawHex(); break;
    case Page::Findings: drawFindings(); break;
    case Page::Strings: drawStrings(); break;
    case Page::Apis: drawApis(); break;
    case Page::Classes: drawClasses(); break;
    case Page::Types: drawTypes(); break;
    case Page::Marks: drawMarks(); break;
    case Page::Patches: drawPatches(); break;
    case Page::Compare: drawCompare(); break;
    case Page::Script: drawScript(); break;
    case Page::Debug: drawDebug(); break;
    case Page::Run: drawRun(); break;
    case Page::Plugins: drawPlugins(); break;
    case Page::Assistant: drawAssistant(); break;
    case Page::Search: drawSearch(); break;
    case Page::Settings: drawSettings(); break;
    default: break;
  }
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({0, z.y - sh});
  statusBar(sh);
  ImGui::PopStyleVar(4);
  const bool first = g_pop.opening;  // paletin açtığı pencere bir sonraki karede ilk kez çizilecek
  switch (g_pop.kind) {
    case Popup::Rename: drawRename(); break;
    case Popup::Comment: drawComment(); break;
    case Popup::Xrefs: drawXrefs(); break;
    case Popup::Palette: drawPalette(); break;
    case Popup::Custom: drawCustom(); break;
    default: break;
  }
  if (first) g_pop.opening = false;
  ImGui::End();
  pumpBridge();
  toasts();
}

}  // namespace app
