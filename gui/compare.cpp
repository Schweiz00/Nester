// Neşter arayüzü - iki dosyayı karşılaştırma: fonksiyon listesi ve yan yana kod
#include <algorithm>
#include <filesystem>

#include "app.h"
#include "nester/diff.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

struct Job {
  std::thread th;
  std::atomic<bool> cancel = false, done = false;
  std::atomic<float> at = 0;
  std::mutex m;
  std::string text, err;
  std::shared_ptr<Doc> base, other;
  std::shared_ptr<const ProgramDiff> diff;
  ~Job() {
    cancel = true;
    if (th.joinable()) th.join();
  }
};

struct Compare {
  std::unique_ptr<Job> job;
  std::string err;
  std::shared_ptr<Doc> base, other;
  std::shared_ptr<const ProgramDiff> diff;
  bool original = false;    // öteki: bu dosyanın yamasız hâli
  bool has = false;         // ötekinde kullanıcının verdiği ad ya da tip var
  int show = 0;             // değişen, yalnız burada, yalnız ötekinde, aynı, hepsi
  std::string filter, used = "\x01";
  int usedShow = -1;
  std::vector<u32> rows;    // diff->funcs
  Grid grid;
  int open = -1;            // yan yana gösterilen: diff->funcs
  int mode = 0;             // 0 C, 1 Assembly
  // Yan yana görünüm
  struct Side {
    LineView view;
    std::vector<Row> rows;
    std::vector<int> number;
  } a, b;
  std::vector<size_t> hunks;  // farkların ilk satırları
  size_t changed = 0;
  int have = -1, haveMode = -1, asked = -1, askedMode = -1;
  bool dark = true;
  double synced = 0;
  float listW = 300;
};
Compare g_cmp;

void takeNames() {
  if (!g_cmp.diff || g_cmp.base != doc) return;
  const TransferResult t = doc->s->transfer(*g_cmp.other->s, *g_cmp.diff);
  if (!t.total()) return toast("Aktarılacak yeni bir şey yok", Ico::Info);
  touched();
  std::string s;
  auto add = [&](size_t n, const char* what) {
    if (n) s += (s.empty() ? "" : ", ") + std::format("{} {}", n, what);
  };
  add(t.functions, "fonksiyon adı"), add(t.data, "veri adı"), add(t.comments, "yorum"), add(t.protos, "imza"), add(t.locals, "değişken"), add(t.types, "tip");
  toast(s + " aktarıldı");
}

void start(const std::wstring& path, std::shared_ptr<const Image> img) {
  g_cmp = {};
  g_cmp.original = img != nullptr;
  g_cmp.job = std::make_unique<Job>();
  Job* j = g_cmp.job.get();
  j->base = doc;
  j->th = std::thread([j, path, img, fixes = doc->s->fixes()] {
    auto say = [j](float at, const std::string& t) {
      j->at = at;
      std::lock_guard g(j->m);
      if (j->text != t) j->text = t, plat::wake();
    };
    try {
      auto part = [&](float f, const std::string& t) { say(f * 0.8f, "Öteki dosya: " + t); };
      std::string err;
      std::shared_ptr<Session> s = img ? Session::open(img, Patches(), fixes, err, part, &j->cancel) : Session::open(path, err, part, &j->cancel);
      if (s) {
        auto d = std::make_shared<Doc>();
        d->path = path, d->name = img ? s->img->name + " (özgün)" : s->img->name;
        d->s = std::move(s);
        auto r = std::make_shared<ProgramDiff>(compare(j->base->p(), d->p(), [&](float f, const std::string& t) { say(0.8f + f * 0.2f, t); }, &j->cancel));
        if (!j->cancel) j->diff = std::move(r), j->other = std::move(d);
      }
      std::lock_guard g(j->m);
      j->err = err;
    } catch (const std::exception& e) {
      std::lock_guard g(j->m);
      j->err = std::string("Beklenmeyen hata: ") + e.what();
    }
    j->done = true;
    plat::wake();
  });
}
void ask() {
  const std::wstring p = plat::pickFile(L"Karşılaştırılacak dosyayı seç", {{L"Programlar (exe, dll, sys, ocx, scr)", L"*.exe;*.dll;*.sys;*.ocx;*.scr;*.cpl;*.drv;*.efi"}, {L"Nesne dosyaları, kitaplıklar ve ham kod (obj, lib, bin)", L"*.obj;*.o;*.lib;*.a;*.bin;*.raw"}, {L"Bütün dosyalar", L"*.*"}});
  if (!p.empty()) start(p, nullptr);
}

std::string nameA(const FuncMatch& f) { return f.a < 0 ? "" : g_cmp.base->s->functionName((u32)f.a); }
std::string nameB(const FuncMatch& f) { return f.b < 0 ? "" : g_cmp.other->s->functionName((u32)f.b); }

void fill() {
  Compare& P = g_cmp;
  P.used = P.filter, P.usedShow = P.show;
  std::string q = P.filter;
  for (char& c : q) c = (char)tolower((unsigned char)c);
  P.rows.clear();
  for (u32 i = 0; i < P.diff->funcs.size(); i++) {
    const FuncMatch& f = P.diff->funcs[i];
    const int kind = f.b < 0 ? 1 : f.a < 0 ? 2 : f.same < 1 ? 0 : 3;
    if (P.show < 4 && kind != P.show) continue;
    if (!q.empty()) {
      std::string t = nameA(f) + "\n" + nameB(f);
      for (char& c : t) c = (char)tolower((unsigned char)c);
      if (t.find(q) == t.npos) continue;
    }
    P.rows.push_back(i);
  }
  P.grid.sel = -1;
}

// Kod hazır olunca satırlara çevrilir
void take(const CodeDiff& c) {
  Compare& P = g_cmp;
  P.dark = cfg.dark, P.changed = c.changed;
  P.hunks.clear();
  P.a.rows.clear(), P.b.rows.clear(), P.a.number.clear(), P.b.number.clear();
  auto row = [](const std::vector<CodeLine>& v, i32 i, const Doc& d) {
    Row r;
    if (i < 0) return r;
    const CodeLine& l = v[(size_t)i];
    r.text = l.text, r.va = l.va;
    for (auto& t : l.tokens) {
      Span s;
      s.pos = t.pos, s.len = t.len, s.color = tokColor(t.kind), s.kind = (int)t.kind;
      s.ref = t.kind == Tok::Func || t.kind == Tok::Global || t.kind == Tok::String || t.kind == Tok::Label ? t.ref : 0;
      if (t.kind == Tok::Func && t.ref && d.p().importIndex(t.ref) >= 0) s.color = C.import;
      r.spans.push_back(s);
    }
    return r;
  };
  bool inside = false;
  for (auto& q : c.rows) {
    Row x = row(c.a, q.a, *P.base), y = row(c.b, q.b, *P.other);
    const bool diff = q.changed || q.a < 0 || q.b < 0;
    if (diff && !inside) P.hunks.push_back(P.a.rows.size());
    inside = diff;
    if (q.changed) {
      x.back = alpha(C.bad, 0.10f), y.back = alpha(C.good, 0.10f);
      x.markColor = alpha(C.bad, 0.30f), y.markColor = alpha(C.good, 0.30f);
      x.marks = q.da, y.marks = q.db;
    } else if (q.b < 0) {
      x.back = alpha(C.bad, 0.18f), y.back = C.dark ? alpha(C.text, 0.03f) : alpha(C.text, 0.05f);
    } else if (q.a < 0) {
      y.back = alpha(C.good, 0.18f), x.back = C.dark ? alpha(C.text, 0.03f) : alpha(C.text, 0.05f);
    }
    P.a.rows.push_back(std::move(x)), P.b.rows.push_back(std::move(y));
    P.a.number.push_back(q.a), P.b.number.push_back(q.b);
  }
}

void openRow(int k, int mode) {
  Compare& P = g_cmp;
  P.open = k, P.mode = mode;
  if (k == P.asked && mode == P.askedMode) return;
  P.asked = k, P.askedMode = mode;
  slowWork.post("karsilastir", [k, mode, a = P.base, b = P.other, d = P.diff] {
    const FuncMatch f = d->funcs[(size_t)k];
    auto c = std::make_shared<CodeDiff>(diffCode(*d, *a->s, *b->s, f.a, f.b, mode == 1));
    later([k, mode, c, d] {
      Compare& Q = g_cmp;
      if (Q.diff != d || Q.asked != k || Q.askedMode != mode) return;
      const bool same = Q.have == k;
      take(*c);
      Q.have = k, Q.haveMode = mode;
      Q.a.view.reset(), Q.b.view.reset(), Q.synced = 0;
      if (!same || !Q.hunks.empty()) {
        const size_t h = Q.hunks.empty() ? 0 : Q.hunks[0];
        Q.a.view.openAt(h > 6 ? h - 5 : 0), Q.b.view.openAt(h > 6 ? h - 5 : 0);
      }
    });
  });
}

void jumpHunk(int dir) {
  Compare& P = g_cmp;
  if (P.hunks.empty()) return;
  const size_t at = P.a.view.cursor();
  size_t to = dir > 0 ? P.hunks.front() : P.hunks.back();
  if (dir > 0) {
    for (size_t h : P.hunks)
      if (h > at) { to = h; break; }
  } else {
    for (size_t i = P.hunks.size(); i--;)
      if (P.hunks[i] < at) { to = P.hunks[i]; break; }
  }
  P.a.view.reveal(to), P.b.view.reveal(to);
}

void drawSides(ImVec2 z) {
  Compare& P = g_cmp;
  const FuncMatch& f = P.diff->funcs[(size_t)P.open];
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  // Üst satır: adlar, benzerlik, C / Assembly
  const float top = px(46);
  float x = p.x + px(14);
  auto name = [&](const std::string& s, ImU32 c) {
    const float w = std::min(ui::width(s, Face::Mono, 15), z.x * 0.24f);
    textClip(d, {x, p.y + (top - lineOf(Face::Mono, 15)) / 2}, w + px(1), c, s, Face::Mono, 15);
    x += w + px(10);
  };
  if (f.a >= 0) name(nameA(f), C.func);
  if (f.a >= 0 && f.b >= 0) {
    if (nameA(f) != nameB(f)) icon(d, Ico::Forward, {x + px(4), p.y + top / 2}, 15, C.off), x += px(20), name(nameB(f), C.func);
  } else if (f.b >= 0) {
    name(nameB(f), C.func);
  }
  const std::string info = f.a < 0 ? "yalnız ötekinde var" : f.b < 0 ? "yalnız burada var" : std::format("%{:.0f} benziyor, {}", std::floor(f.same * 100), f.same >= 1 ? "kod değişmemiş" : std::format("{} satır farklı", P.changed));
  const float right = px(270);
  textClip(d, {x + px(4), p.y + (top - lineOf(Face::Text, 14.5f)) / 2}, std::max(px(20), p.x + z.x - right - x), C.dim, info, Face::Text, 14.5f);
  ImGui::SetCursorScreenPos({p.x + z.x - right + px(8), p.y + px(8)});
  int m = P.mode;
  if (segmented("tur", m, {"C kodu", "Assembly"})) openRow(P.open, m);
  ImGui::SameLine(0, px(10));
  if (iconButton("onceki", Ico::Up, "Önceki fark (Shift+F3)", !P.hunks.empty())) jumpHunk(-1);
  ImGui::SameLine(0, px(2));
  if (iconButton("sonraki", Ico::Down, "Sonraki fark (F3)", !P.hunks.empty())) jumpHunk(1);
  d->AddRectFilled({p.x, p.y + top}, {p.x + z.x, p.y + top + std::max(1.0f, px(1))}, C.border);
  if (!popupOpen() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F3)) jumpHunk(ImGui::GetIO().KeyShift ? -1 : 1);

  const ImVec2 q{p.x, p.y + top + px(1)};
  const float h = z.y - top - px(1);
  if (P.have != P.open || P.haveMode != P.mode) {
    spinner(d, {q.x + z.x / 2, q.y + h / 2}, px(13), C.dim);
    if (P.asked != P.open || P.askedMode != P.mode) openRow(P.open, P.mode);
    return;
  }
  if (P.dark != cfg.dark) return void((P.have = -1, P.asked = -1));
  const float w = std::floor(z.x / 2);
  auto side = [&](const char* id, Compare::Side& s, ImVec2 at, float sw) {
    LineView::Source src;
    const float nw = (float)std::max<size_t>(3, std::to_string(s.rows.size()).size()) * cellW();
    src.count = s.rows.size(), src.gutter = nw + px(20);
    src.row = [&s](size_t i) -> const Row& { return s.rows[i]; };
    src.paintGutter = [&s, nw](ImDrawList* dl, size_t i, ImVec2 g, float lh) {
      if (s.number[i] < 0) return;
      const std::string n = std::to_string(s.number[i] + 1);
      ui::text(dl, {g.x + px(10) + nw - (float)n.size() * cellW(), g.y + (lh - lineOf(Face::Mono)) / 2}, C.off, n, Face::Mono);
    };
    ImGui::SetCursorScreenPos(at);
    return s.view.draw(id, {sw, h}, src);
  };
  const auto ea = side("sol", P.a, q, w);
  if (P.a.view.top() != P.synced) P.b.view.setTop(P.synced = P.a.view.top());
  const auto eb = side("sag", P.b, {q.x + w + px(1), q.y}, z.x - w - px(1));
  if (P.b.view.top() != P.synced) P.a.view.setTop(P.synced = P.b.view.top()), plat::animate(2);
  d->AddRectFilled({q.x + w, q.y}, {q.x + w + std::max(1.0f, px(1)), q.y + h}, C.border);
  // Soldaki kod açık dosyanındır: çift tıklanınca oraya gidilir
  if (P.base == doc && (ea.doubled || ea.enter)) {
    const u64 va = ea.span && ea.span->ref ? ea.span->ref : P.a.rows[ea.line].va;
    if (va) go(va, P.mode ? Page::Asm : Page::Code);
  }
  (void)eb;
}

void summary(ImVec2 z) {
  Compare& P = g_cmp;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(22), px(18)});
  ImGui::BeginChild("ozet", z, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const ProgramDiff& D = *P.diff;
  {
    Use u(Face::Bold, 20);
    ImGui::TextUnformatted(D.changed || D.onlyA || D.onlyB ? "Özet" : "İki dosyanın kodu aynı");
  }
  dimText(std::format("Soldaki kod {}, sağdaki {}. Listeden bir fonksiyon seçince iki hâli yan yana açılır.", P.base->name, P.other->name).c_str(), true);
  gap(8);
  auto size = [](const Doc& d) { return human(d.img().file.size()); };
  field("Boy", size(*P.base) + "  /  " + size(*P.other), 170);
  field("Derlenme", P.base->img().buildDate() + "  /  " + P.other->img().buildDate(), 170);
  field("Fonksiyon", std::format("{}  /  {}", P.base->p().funcs.size(), P.other->p().funcs.size()), 170);
  field("Aynı kalan", std::to_string(D.equal), 170);
  field("Değişen", std::to_string(D.changed), 170);
  field("Yalnız birinde olan", std::format("{} burada, {} ötekinde", D.onlyA, D.onlyB), 170);
  auto list = [&](const char* id, const char* head, const std::vector<std::string>& v, ImU32 c) {
    if (v.empty()) return;
    gap(10);
    title(std::format("{} ({})", head, v.size()).c_str());
    gap(2);
    ImGui::PushID(id);
    const float w = ImGui::GetContentRegionAvail().x;
    for (size_t i = 0; i < v.size() && i < 200; i++) {
      const ImVec2 q = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddCircleFilled({q.x + px(4), q.y + px(11)}, px(2.5f), c);
      textClip(ImGui::GetWindowDrawList(), {q.x + px(16), q.y + (px(22) - lineOf(Face::Mono, 14)) / 2}, w - px(20), C.text, shown(v[i]), Face::Mono, 14);
      ImGui::Dummy({w, px(18)});
    }
    if (v.size() > 200) dimText(std::format("ve {} tane daha", v.size() - 200).c_str());
    ImGui::PopID();
  };
  list("ia", "Yalnız burada kullanılan API'ler", D.importsA, C.bad);
  list("ib", "Yalnız ötekinde kullanılan API'ler", D.importsB, C.good);
  list("sa", "Yalnız burada geçen metinler", D.stringsA, C.bad);
  list("sb", "Yalnız ötekinde geçen metinler", D.stringsB, C.good);
  ImGui::EndChild();
}

void pump() {
  Compare& P = g_cmp;
  if (!P.job) return;
  if (P.job->base != doc) P.job->cancel = true;
  if (!P.job->done) return;
  const std::unique_ptr<Job> j = std::move(P.job);
  if (j->th.joinable()) j->th.join();
  if (j->cancel) return;
  if (!j->diff) return void(P.err = j->err.empty() ? "Dosya açılamadı" : j->err);
  P.base = j->base, P.other = j->other, P.diff = j->diff;
  P.has = !P.other->s->overrides()->empty() || std::any_of(P.other->p().funcs.begin(), P.other->p().funcs.end(), [&](const Function& f) { return P.other->p().isUserNamed(f.va); });
  P.show = P.diff->changed ? 0 : P.diff->onlyB ? 2 : P.diff->onlyA ? 1 : 3;
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    // Yama yapılınca soldaki dosya değişmiş demektir: özgün hâliyle karşılaştırma kendiliğinden yenilenir
    if (same && g_cmp.original && (g_cmp.diff || g_cmp.job)) {
      if (doc->s->patches().empty()) g_cmp = {};
      else start(L"", doc->s->original);
    } else {
      g_cmp = {};
    }
  });
  return true;
}();

}  // namespace

void compareWith(const std::wstring& path) {
  if (!doc) return;
  go(Page::Compare);
  start(path, nullptr);
}
void compareOriginal() {
  if (!doc || doc->s->patches().empty()) return;
  go(Page::Compare);
  start(L"", doc->s->original);
}

bool comparing() { return g_cmp.job != nullptr; }

void drawCompare() {
  Compare& P = g_cmp;
  pump();
  const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (P.job) {
    ImGui::SetCursorScreenPos({p.x + z.x / 2 - px(210), p.y + z.y * 0.36f});
    ImGui::BeginGroup();
    title("Karşılaştırılıyor");
    gap(4);
    bar({px(420), px(6)}, P.job->at, C.accent);
    gap(4);
    std::string t;
    {
      std::lock_guard g(P.job->m);
      t = P.job->text;
    }
    dimText(std::format("%{:.0f}  {}", P.job->at * 100, t).c_str());
    gap(6);
    if (button("Durdur", Look::Outline, Ico::Stop)) P.job->cancel = true;
    ImGui::EndGroup();
    plat::every(60);
    return;
  }
  if (!P.diff) {
    ImGui::SetCursorScreenPos({p.x + std::max(px(20), z.x / 2 - px(270)), p.y + z.y * 0.26f});
    ImGui::BeginGroup();
    {
      Use u(Face::Bold, 22);
      ImGui::TextUnformatted("İki dosyayı karşılaştır");
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(540));
    ImGui::PushStyleColor(ImGuiCol_Text, C.dim);
    ImGui::TextUnformatted("Aynı programın iki sürümünü ya da yamalı ve özgün hâlini yan yana koyar. Hangi fonksiyonun değiştiğini, eklendiğini ya da silindiğini bulur ve kodunu satır satır karşılaştırır.");
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    gap(8);
    if (button("Dosya seç...", Look::Primary, Ico::Folder)) later([] { ask(); });
    if (!doc->s->patches().empty()) {
      ImGui::SameLine();
      if (button("Yamasız hâliyle karşılaştır", Look::Outline, Ico::Pencil)) later([] { compareOriginal(); });
    }
    if (!P.err.empty()) {
      gap(6);
      ImGui::PushStyleColor(ImGuiCol_Text, C.bad);
      ImGui::TextUnformatted(P.err.c_str());
      ImGui::PopStyleColor();
    }
    if (cfg.recent.size() > 1) {
      gap(12);
      dimText("Son açtıkların");
      gap(2);
      int i = 0;
      for (auto& r : cfg.recent) {
        if (r == doc->path || i >= 6) continue;
        ImGui::PushID(i++);
        ImGui::Dummy({px(540), 0});
        if (navItem("son", Ico::Clock, toUtf8(std::filesystem::path(r).filename().wstring()).c_str(), false, true)) later([r] { start(r, nullptr); });
        tip(toUtf8(r).c_str());
        ImGui::PopID();
      }
    }
    ImGui::EndGroup();
    return;
  }

  // Üst çubuk
  const float bh = px(52), line = std::max(1.0f, px(1));
  ImGui::SetCursorScreenPos({p.x + px(14), p.y + px(10)});
  const ProgramDiff& D = *P.diff;
  const std::string s0 = std::format("Değişen {}", D.changed), s1 = std::format("Yalnız burada {}", D.onlyA), s2 = std::format("Yalnız ötekinde {}", D.onlyB), s3 = std::format("Aynı {}", D.equal);
  segmented("hangi", P.show, {s0.c_str(), s1.c_str(), s2.c_str(), s3.c_str(), "Hepsi"});
  // Ötekinde verilmiş ad, yorum ya da tip varsa buraya taşınabilir
  const bool give = !P.original && P.has;
  const float want = ui::width("Başka dosya...", Face::Text, 15.5f) + px(150) + (give ? ui::width("Adları aktar", Face::Text, 15.5f) + px(64) : 0);
  ImGui::SameLine(0, px(14));
  const float left = p.x + z.x - want - ImGui::GetCursorScreenPos().x;
  if (left > px(60)) textClip(d, {ImGui::GetCursorScreenPos().x, p.y + (bh - lineOf(Face::Text, 14.5f)) / 2}, left, C.dim, "Öteki: " + P.other->name, Face::Text, 14.5f);
  ImGui::SetCursorScreenPos({p.x + z.x - want + px(8), p.y + px(10)});
  if (give) {
    if (button("Adları aktar", Look::Primary, Ico::Export)) later([] { takeNames(); });
    tip("Öteki dosyada verdiğin adları, yorumları ve tipleri eşleşen fonksiyonlara taşır. Burada verdiklerinin üstüne yazmaz; tek adımda geri alınır.");
    ImGui::SameLine(0, px(8));
  }
  if (button("Başka dosya...", Look::Outline)) later([] { ask(); });
  ImGui::SameLine(0, px(6));
  if (iconButton("ozet", Ico::Info, "Özet", true, P.open < 0, 32)) P.open = -1;
  ImGui::SameLine(0, px(2));
  if (iconButton("bitir", Ico::Close, "Karşılaştırmayı kapat", true, false, 32)) return void(g_cmp = {});
  d->AddRectFilled({p.x, p.y + bh}, {p.x + z.x, p.y + bh + line}, C.border);

  // Sol: fonksiyonlar
  const float y = p.y + bh + line, h = z.y - bh - line, lw = std::min(px(P.listW), z.x * 0.45f);
  ImGui::SetCursorScreenPos({p.x + px(12), y + px(10)});
  search("##ara", "Fonksiyon ara", P.filter, lw - px(24));
  if (P.used != P.filter || P.usedShow != P.show) fill();
  ImGui::SetCursorScreenPos({p.x + px(12), y + px(50)});
  const auto e = P.grid.draw("liste", {lw - px(16), h - px(52)}, {{"Fonksiyon", -1}, {"Benzerlik", 86}}, P.rows.size(), [&](size_t i, int c) -> Cell {
    const FuncMatch& f = D.funcs[P.rows[i]];
    if (c == 1) return {f.a < 0 ? "yeni" : f.b < 0 ? "yok" : std::format("%{:.0f}", std::floor(f.same * 100)), f.a < 0 ? C.good : f.b < 0 ? C.bad : f.same < 1 ? C.warn : C.off, false};
    const std::string n = f.a >= 0 ? nameA(f) : nameB(f);
    return {n, C.func, true};
  });
  if (e.clicked >= 0 || e.doubled >= 0) openRow((int)P.rows[(size_t)(e.clicked >= 0 ? e.clicked : e.doubled)], P.mode);
  if (e.hovered >= 0) {
    const FuncMatch& f = D.funcs[P.rows[(size_t)e.hovered]];
    if (f.a >= 0 && f.b >= 0) tip(std::format("{}\n{}\nEşleşme: {}", nameA(f), nameB(f), matchHowName(f.how)).c_str());
  }
  if (P.rows.empty()) ui::text(d, {p.x + px(20), y + px(96)}, C.off, P.show == 0 && P.filter.empty() ? "Değişen fonksiyon yok" : "Eşleşen fonksiyon yok");
  ImGui::SetCursorScreenPos({p.x + lw, y});
  splitter("bol", P.listW, 200, 700);
  const float cx = p.x + lw + px(7);
  ImGui::SetCursorScreenPos({cx, y});
  if (P.open < 0) summary({p.x + z.x - cx, h});
  else drawSides({p.x + z.x - cx, h});
}

}  // namespace app
