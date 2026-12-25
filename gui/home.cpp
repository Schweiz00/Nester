// Neşter arayüzü - ana sayfa, özet ve ayarlar
#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app.h"
#include "bridge.h"
#include "nester/toolchain.h"
#include "platform.h"

using namespace ui;

namespace app {

// ---------------------------------------------------------------- ana sayfa

namespace {

// Kart içindeki geniş düğme: sola yaslı yazı, sağda simge
bool wide(const char* id, const std::string& label, Ico i, const char* note = nullptr, bool enabled = true) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x, h = px(40);
  ImGui::BeginDisabled(!enabled);
  const bool r = ImGui::InvisibleButton(id, {w, h});
  ImGui::EndDisabled();
  const bool hov = enabled && ImGui::IsItemHovered();
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, hov ? C.hover : C.panel, px(6));
  d->AddRect(p, {p.x + w, p.y + h}, C.border, px(6), px(1));
  textClip(d, {p.x + px(13), p.y + (h - lineOf(Face::Bold, 16)) / 2}, w - px(50), enabled ? C.text : C.off, label, Face::Bold, 16);
  icon(d, i, {p.x + w - px(22), p.y + h / 2}, 18, C.dim);
  if (note) tip(note);
  return r && enabled;
}

bool recentItem(const std::wstring& path, int id) {
  const std::filesystem::path q(path);
  const std::string name = toUtf8(q.filename().wstring()), dir = toUtf8(q.parent_path().wstring());
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x, h = px(28);
  ImGui::PushID(id);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(1)});
  const bool r = ImGui::InvisibleButton("son", {w, h});
  ImGui::PopStyleVar();
  ImGui::PopID();
  const bool hov = ImGui::IsItemHovered();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (hov) d->AddRectFilled({p.x - px(8), p.y}, {p.x + w + px(8), p.y + h}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  icon(d, Ico::Doc, {p.x + px(8), p.y + h / 2}, 16, C.dim);
  const float nw = std::min(ui::width(name, Face::Text, 15.5f), w * 0.5f);
  textClip(d, {p.x + px(24), p.y + (h - lineOf(Face::Text, 15.5f)) / 2}, w * 0.5f, C.text, name, Face::Text, 15.5f);
  textClip(d, {p.x + px(24) + nw + px(12), p.y + (h - lineOf(Face::Text, 14)) / 2}, w - px(24) - nw - px(16), C.off, dir, Face::Text, 14);
  return r;
}

}  // namespace

void drawHome() {
  const ImVec2 z = ImGui::GetContentRegionAvail(), at = ImGui::GetCursorScreenPos();
  if (sieveOpen() && !(loading && !loading->done)) return drawSieve(z);
  const float w = std::min(px(560), z.x - px(24));
  static float h = 0;  // önceki karenin boyu: kart dikeyde ortalanır
  ImGui::SetCursorScreenPos({at.x + std::floor((z.x - w) / 2), at.y + std::max(px(12), std::floor((z.y - h) * 0.45f))});
  beginCard("kart", {w, 0}, 24, ImGuiChildFlags_AutoResizeY);
  title("Dosya incele");
  gap(8);
  if (loading && !loading->done) {
    std::string text;
    {
      std::lock_guard g(loading->m);
      text = loading->text;
    }
    caption("ANALİZ EDİLİYOR");
    gap(2);
    const std::string n = loading->img ? loading->img->name : toUtf8(std::filesystem::path(loading->path).filename().wstring());
    {
      Use u(Face::Bold, 16);
      ImGui::TextUnformatted(n.c_str());
    }
    gap(2);
    static float shown = 0;  // çubuk geri gitmesin, yumuşak ilerlesin
    const float v = loading->at;
    if (v < shown - 0.2f) shown = 0;
    shown += (std::max(v, shown) - shown) * std::min(1.0f, ImGui::GetIO().DeltaTime * 8);
    bar({ImGui::GetContentRegionAvail().x, px(6)}, shown, C.accent);
    gap(1);
    const double t = ImGui::GetTime() - loading->since;
    dimText(std::format("%{:.0f}  {}{}", v * 100, text, t > 3 && !hidden ? std::format("  ({:.0f} sn)", t) : "").c_str());
    plat::every(40);
    gap(4);
    if (button("Vazgeç", Look::Outline, Ico::Close)) loading->cancel = true;
  } else {
    caption("PROGRAM AÇ");
    if (wide("ac", "Dosya seç", Ico::Folder)) later([] { askOpen(); });
    gap(1);
    dimText("exe, dll, sys, obj, lib ya da ham kod. Pencereye de bırakabilirsin. Dosya çalıştırılmaz.");
    if (loading && loading->done) {
      std::string err;
      {
        std::lock_guard g(loading->m);
        err = loading->err;
      }
      gap(4);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      icon(ImGui::GetWindowDrawList(), Ico::Warning, {p.x + px(9), p.y + px(11)}, 18, C.bad);
      ImGui::SetCursorScreenPos({p.x + px(26), p.y + px(1)});
      ImGui::BeginGroup();
      ImGui::PushStyleColor(ImGuiCol_Text, C.bad);
      ImGui::PushTextWrapPos(0);
      ImGui::TextUnformatted((toUtf8(std::filesystem::path(loading->path).filename().wstring()) + ": " + err).c_str());
      ImGui::PopTextWrapPos();
      ImGui::PopStyleColor();
      ImGui::EndGroup();
    }
    gap(4);
    if (wide("denetle", "Çalışan programları denetle", Ico::Shield, "Çalışan programların belleğinde, dosyalarında olmayan kodu arar")) openSieve();
    if (doc) {
      gap(4);
      if (wide("don", doc->name + " dosyasına dön", Ico::Right)) go(Page::Overview);
    }
  }
  if (!cfg.recent.empty()) {
    gap(8), line(), gap(8);
    caption("SON DOSYALAR");
    std::wstring pick;
    for (size_t i = 0; i < cfg.recent.size() && i < 6; i++)
      if (recentItem(cfg.recent[i], (int)i)) pick = cfg.recent[i];
    if (!pick.empty()) later([pick] { openFile(pick); });
  }
  gap(8), line(), gap(8);
  const std::pair<const char*, const char*> keys[] = {{"Ctrl+O", "aç"}, {"Ctrl+P", "ara"}, {"G", "git"}, {"Tab", "Assembly / C"}, {"Boşluk", "grafik"}, {"N", "adlandır"}, {"X", "kullananlar"}, {"Esc", "geri"}};
  float x = 0;
  const float full = ImGui::GetContentRegionAvail().x;
  for (auto& [k, what] : keys) {
    const float kw = ui::width(k, Face::Mono, 12.5f) + px(15) + ui::width(what, Face::Text, 14);
    if (x > 0 && x + px(14) + kw <= full) ImGui::SameLine(0, px(14)), x += px(14) + kw;
    else x = kw;
    hint(k, what);
  }
  h = ImGui::GetCursorPosY() + px(24);
  endCard();
}

// ---------------------------------------------------------------- dışa aktarma

namespace {
template <class F>
void produce(const char* title_, const std::wstring& name, std::vector<std::pair<std::wstring, std::wstring>> types, F make) {
  const std::wstring path = plat::pickSave(toWide(title_).c_str(), name, types);
  if (path.empty()) return;
  toast("Hazırlanıyor", Ico::Clock);
  slowWork.post("", [path, make, d = doc] {
    const std::string s = make(*d->s);
    const bool ok = !s.empty() && writeFile(path, s);
    later([path, ok] {
      if (ok) toast(toUtf8(std::filesystem::path(path).filename().wstring()) + " yazıldı", Ico::Save), plat::showInFolder(path);
      else toast("Dosya yazılamadı", Ico::Warning);
    });
  });
}
std::wstring stem() { return std::filesystem::path(toWide(doc->name)).stem().wstring(); }
}  // namespace

void exportMenu(const char* id) {
  if (beginMenu(id)) {
    auto item = [](const char* t, std::function<void()> f) {
      if (ImGui::MenuItem(t)) later(std::move(f));
    };
    item("Rapor (web sayfası)...", [] { produce("Raporu kaydet", stem() + L"-rapor.html", {{L"Web sayfası", L"*.html"}}, [](const Session& s) { return s.reportHtml(); }); });
    item("Rapor (JSON)...", [] { produce("Raporu kaydet", stem() + L"-rapor.json", {{L"JSON", L"*.json"}}, [](const Session& s) { return s.reportJson(); }); });
    ImGui::Separator();
    item("Bütün C kodu...", [] { produce("C kodunu kaydet", stem() + L".c", {{L"C kaynağı", L"*.c"}}, [](const Session& s) { return s.allCode(false); }); });
    item("Assembly dökümü...", [] { produce("Dökümü kaydet", stem() + L".lst", {{L"Komut dökümü", L"*.lst"}}, [](const Session& s) { return s.listing(); }); });
    item("Fonksiyon adları...", [] { produce("Adları kaydet", stem() + L".map", {{L"Ad listesi", L"*.map"}}, [](const Session& s) { return s.symbolMap(); }); });
    ImGui::Separator();
    item("Hepsini bir klasöre aktar...", [] {
      const std::wstring dir = plat::pickFolder(L"Çıktıların yazılacağı klasör");
      if (dir.empty()) return;
      toast("Çıktılar hazırlanıyor", Ico::Clock);
      slowWork.post("", [dir, d = doc] {
        std::string err;
        const auto files = d->s->exportAll(dir, err);
        later([files, err] {
          if (err.empty() && !files.empty()) toast(std::format("{} dosya yazıldı", files.size()), Ico::Save), plat::showInFolder(files[0]);
          else toast(err.empty() ? "Dosyalar yazılamadı" : err, Ico::Warning);
        });
      });
    });
    endMenu();
  }
}

// ---------------------------------------------------------------- özet

namespace {

struct Wrap {  // yan yana dizilip taşınca alta inen parçalar
  float full, x = 0, space;
  explicit Wrap(float gap_ = 6) : full(ImGui::GetContentRegionAvail().x), space(px(gap_)) {}
  void next(float w) {
    if (x > 0 && x + space + w <= full) ImGui::SameLine(0, space), x += space + w;
    else x = w;
  }
};

// Yarım daire gösterge
void gauge(ImVec2 c, float r, int v) {
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float a0 = kPi * 0.86f, a1 = kPi * 2.14f, t = (float)v / 100;
  d->PathArcTo(c, r, a0, a1, 48), d->PathStroke(C.key, px(7));
  if (v > 0) d->PathArcTo(c, r, a0, a0 + (a1 - a0) * std::max(0.02f, t), 48), d->PathStroke(v >= 60 ? C.bad : v >= 25 ? C.warn : C.good, px(7));
  const std::string s = std::to_string(v);
  ui::text(d, {c.x - ui::width(s, Face::Bold, 26) / 2, c.y - lineOf(Face::Bold, 26) * 0.62f}, C.text, s, Face::Bold, 26);
}

u32 g_capAt = 0;  // açılan yetenek

void capabilities() {
  const auto& v = doc->s->capabilities;
  if (v.empty()) return dimText("API kullanımından bir yetenek çıkarılamadı.");
  for (u32 i = 0; i < v.size(); i++) {
    const Capability& c = v[i];
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = px(44);
    ImGui::PushID((int)i);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(1)});
    if (ImGui::InvisibleButton("y", {w, h})) g_capAt = i, ImGui::OpenPopup("fonks");
    ImGui::PopStyleVar();
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (hov) d->AddRectFilled({p.x - px(8), p.y}, {p.x + w + px(8), p.y + h}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const std::string n = std::format("{} fonksiyon", c.funcs.size());
    const float nw = ui::width(n, Face::Text, 14);
    textClip(d, {p.x, p.y + px(4)}, w - nw - px(12), C.text, c.tag ? c.tag->title : "", Face::Bold, 15.5f);
    ui::text(d, {p.x + w - nw, p.y + px(5)}, C.dim, n, Face::Text, 14);
    std::string a;
    for (size_t k = 0; k < c.apis.size() && a.size() < 300; k++) a += (k ? ", " : "") + c.apis[k];
    textClip(d, {p.x, p.y + px(24)}, w, C.dim, a, Face::Mono, 13);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(14), px(10)});
    ImGui::SetNextWindowSize({px(520), std::min(px(460), px(60) + (float)c.funcs.size() * px(44))});
    if (ImGui::BeginPopup("fonks")) {
      caption("BUNU YAPAN FONKSİYONLAR");
      for (size_t k = 0; k < c.funcs.size() && k < 300; k++) {
        ImGui::PushID((int)k);
        if (funcLink(c.funcs[k].first, 0, true)) ImGui::CloseCurrentPopup();
        ImGui::PopID();
      }
      ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
  }
}

void sections() {
  const Image& I = doc->img();
  const float w = ImGui::GetContentRegionAvail().x;
  for (auto& s : I.sections) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = px(26);
    ImGui::PushID(&s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    if (ImGui::InvisibleButton("b", {w, h})) go(I.base + s.rva, s.exec() ? Page::Asm : Page::Hex);
    ImGui::PopStyleVar();
    ImGui::PopID();
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (hov) d->AddRectFilled({p.x - px(8), p.y}, {p.x + w + px(8), p.y + h}, C.hover, px(5)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const float y = p.y + (h - lineOf(Face::Mono, 14)) / 2;
    const bool odd = s.exec() && s.write();
    textClip(d, {p.x, y}, px(86), odd ? C.warn : C.text, s.name, Face::Mono, 14);
    ui::text(d, {p.x + px(92), y}, C.dim, std::string(s.read() ? "o" : "-") + (s.write() ? "y" : "-") + (s.exec() ? "ç" : "-"), Face::Mono, 14);
    ui::text(d, {p.x + px(128), y}, C.dim, human(s.vsize), Face::Text, 14);
    // Entropi çubuğu
    const float bx = p.x + px(206), bw = w - px(206) - px(38);
    if (bw > px(20)) {
      const float t = (float)(s.entropy / 8), by = p.y + h / 2 - px(2.5f);
      d->AddRectFilled({bx, by}, {bx + bw, by + px(5)}, C.key, px(3));
      d->AddRectFilled({bx, by}, {bx + std::max(px(4), bw * t), by + px(5)}, s.entropy > 7.2 ? C.warn : mix(C.key, C.accent, 0.7f), px(3));
    }
    ui::text(d, {p.x + w - px(28), y}, C.dim, std::format("{:.1f}", s.entropy), Face::Text, 14);
    if (hov) tip(std::format("{}  {:X}\nBellekte {}, dosyada {}\n{}{}{}\nEntropi {:.2f} (8'e yakınsa sıkıştırılmış ya da şifreli)", s.name, I.base + s.rva, human(s.vsize), human(s.rawSize), s.read() ? "okunur " : "", s.write() ? "yazılır " : "", s.exec() ? "çalıştırılır" : "", s.entropy).c_str());
  }
}

template <class F>
void card(const char* id, const char* head, F body) {
  beginCard(id, {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
  if (head) {
    Use u(Face::Bold, 16);
    ImGui::TextUnformatted(head);
  }
  if (head) gap(2);
  body();
  endCard();
  gap(4);
}

}  // namespace

void drawOverview() {
  const Session& s = *doc->s;
  const Image& I = doc->img();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(22), px(18)});
  ImGui::BeginChild("ozet", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const float full = ImGui::GetContentRegionAvail().x;
  const ImVec2 p0 = ImGui::GetCursorScreenPos();

  // Başlık
  ImGui::BeginGroup();
  {
    Use u(Face::Bold, 25);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    textClip(ImGui::GetWindowDrawList(), p, full - px(330), C.text, doc->name, Face::Bold, 25);
    ImGui::Dummy({full - px(330), lineOf(Face::Bold, 25) + px(3)});
  }
  {
    std::vector<std::pair<std::string, ImU32>> tags;
    tags.push_back({I.x64 ? "64 bit" : "32 bit", C.accent});
    tags.push_back({I.kind != Image::Pe ? I.kindName() : I.driver ? "sürücü" : I.dll ? "kitaplık (DLL)" : "program (EXE)", C.accent});
    if (I.managed) tags.push_back({".NET", C.keyword});
    if (!s.compiler.empty()) tags.push_back({s.compiler, C.dim});
    if (!s.packer.empty()) tags.push_back({s.packer, C.warn});
    if (s.signature.valid) tags.push_back({"imzası geçerli", C.good});
    else if (s.signature.present) tags.push_back({"imzası geçersiz", C.bad});
    if (I.pdbPath.size()) tags.push_back({doc->p().hasPdb ? "sembolleri yüklendi" : "sembolleri yok", doc->p().hasPdb ? C.good : C.off});
    float x = 0;
    for (auto& [t, c] : tags) {
      const float w = ui::width(t, Face::Text, 13.5f) + px(14);
      if (x > 0 && x + w + px(6) < full - px(330)) ImGui::SameLine(0, px(6)), x += px(6) + w;
      else x = w;
      chip(t.c_str(), c);
    }
  }
  gap(4);
  if (doc->p().mainVa) {
    if (button("main'e git", Look::Primary, Ico::Target)) go(doc->p().mainVa, Page::Code);
  } else if (I.entry()) {
    if (button("Giriş noktasına git", Look::Primary, Ico::Target)) go(I.entry(), Page::Code);
  }
  if (doc->p().mainVa || I.entry()) ImGui::SameLine();
  if (I.kind == Image::Raw && !doc->path.empty()) {
    if (button("Okunuşu değiştir...", Look::Outline, Ico::Refresh)) askRaw(doc->path);
    tip("Kaç bit olduğu ve başlangıç adresi");
    ImGui::SameLine();
  }
  if (button("Dışa aktar", Look::Outline, Ico::Export)) ImGui::OpenPopup("disari");
  ImGui::SetNextWindowPos({ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + px(5)});
  exportMenu("disari");
  ImGui::EndGroup();
  // Dikkat göstergesi
  {
    const float bottom = ImGui::GetItemRectMax().y;
    const ImVec2 c{p0.x + full - px(248), p0.y + px(52)};
    gauge(c, px(42), s.attention);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const char* head = s.attention >= 60 ? "Dikkat istiyor" : s.attention >= 25 ? "Bakılması gereken yerler var" : "Olağandışı bir şey az";
    const float tx = c.x + px(58);
    d->AddText(F.bold, 15.5f * scale, {tx, c.y - px(26)}, C.text, head, nullptr, px(180));
    d->AddText(F.text, 14 * scale, {tx, c.y - px(26) + F.bold->CalcTextSizeA(15.5f * scale, FLT_MAX, px(180), head).y + px(3)}, C.dim, "Zararlı olduğunun kanıtı değildir", nullptr, px(180));
    ImGui::SetCursorScreenPos({p0.x, std::max(bottom, p0.y + px(104)) + px(8)});
  }

  // Sayılar
  {
    struct Num { std::string n; const char* what; Page to; };
    size_t own = 0;
    for (u32 i = 0; i < doc->p().funcs.size(); i++) own += !doc->fn(i).library && doc->info(i).kind != FuncKind::Library && doc->info(i).kind != FuncKind::Startup;
    const Num v[] = {{std::to_string(own), "kendi fonksiyonu", Page::Code}, {std::to_string(doc->p().funcs.size() - own), "kitaplık fonksiyonu", Page::Asm}, {std::to_string(I.imports.size()), "API", Page::Apis}, {std::to_string(doc->p().strings.size()), "metin", Page::Strings}, {std::to_string(s.classes->classes.size()), "sınıf", Page::Classes}, {std::to_string(s.findings.size()), "bulgu", Page::Findings}};
    const float gw = px(8), w = std::floor((full - gw * 5) / 6), h = px(62);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gw, px(8)});
    for (int i = 0; i < 6; i++) {
      if (i) ImGui::SameLine();
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::PushID(i);
      if (ImGui::InvisibleButton("n", {w, h})) go(v[i].to);
      ImGui::PopID();
      const bool hov = ImGui::IsItemHovered();
      if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ImDrawList* d = ImGui::GetWindowDrawList();
      d->AddRectFilled(p, {p.x + w, p.y + h}, hov ? C.hover : C.panel, px(10)), d->AddRect(p, {p.x + w, p.y + h}, C.border, px(10), px(1));
      textClip(d, {p.x + px(14), p.y + px(9)}, w - px(18), C.text, v[i].n, Face::Bold, 21);
      textClip(d, {p.x + px(14), p.y + px(36)}, w - px(18), C.dim, v[i].what, Face::Text, 14);
    }
    ImGui::PopStyleVar();
    gap(4);
  }

  const float gapW = px(12), left = std::floor((full - gapW) * 0.56f);
  ImGui::BeginChild("sol", {left, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  card("bulgu", "Öne çıkan bulgular", [&] {
    size_t n = 0;
    for (auto& f : s.findings) {
      if (f.level == Finding::Info && n) continue;
      if (n++ >= 6) break;
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const float w = ImGui::GetContentRegionAvail().x;
      const float th = F.text->CalcTextSizeA(15.5f * scale, FLT_MAX, w - px(20), f.title.c_str()).y;
      ImGui::PushID((int)n);
      if (ImGui::InvisibleButton("b", {w, th + px(8)})) f.at.empty() ? go(Page::Findings) : go(f.at[0]);
      ImGui::PopID();
      const bool hov = ImGui::IsItemHovered();
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (hov) d->AddRectFilled({p.x - px(8), p.y}, {p.x + w + px(8), p.y + th + px(8)}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      d->AddCircleFilled({p.x + px(5), p.y + px(4) + lineOf(Face::Text, 15.5f) * 0.62f}, px(3.5f), levelColor(f.level));
      d->AddText(F.text, 15.5f * scale, {p.x + px(18), p.y + px(4)}, C.text, f.title.c_str(), nullptr, w - px(20));
      if (hov && !f.detail.empty()) tip(f.detail.c_str());
    }
    if (!n) dimText("Bulgu yok.");
    if (s.findings.size() > n) {
      gap(2);
      if (button("Hepsini gör", Look::Plain, Ico::Right)) go(Page::Findings);
    }
  });
  card("yetenek", "Neler yapabiliyor", [] { capabilities(); });
  card("onemli", "Önemli fonksiyonlar", [&] {
    static std::vector<u32> rank;
    static const void* of = nullptr;
    if (of != doc.get()) of = doc.get(), rank = doc->s->map->ranking();
    size_t n = 0;
    for (u32 f : rank) {
      if (doc->fn(f).library || doc->info(f).kind == FuncKind::Library || doc->info(f).kind == FuncKind::Startup || doc->info(f).role.empty()) continue;
      if (n++ >= 14) break;
      ImGui::PushID((int)f);
      funcLink(f, 0, true);
      ImGui::PopID();
    }
    if (!n) dimText("Öne çıkan bir fonksiyon yok.");
  });
  ImGui::EndChild();
  ImGui::SameLine(0, gapW);
  ImGui::BeginChild("sag", {0, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  card("dosya", "Dosya", [&] {
    const float nw = 104;
    if (!doc->path.empty()) field("Yol", toUtf8(doc->path), nw);
    field("Boy", std::format("{} ({} bayt)", human(I.file.size()), I.file.size()), nw);
    field("Tür", I.subsystemName(), nw);
    field("Derlenme", I.buildDate(), nw);
    if (!s.compiler.empty()) field("Derleyici", s.compiler, nw);
    for (auto& [k, v] : s.program->build->facts) field(k.c_str(), v, nw);
    if (const auto& pk = s.program->build->packages; !pk.empty()) {
      std::string all;
      for (auto& p : pk) all += (all.empty() ? "" : ", ") + p;
      field("Paketler", std::format("{}: {}", pk.size(), all), nw), tip("Programın içine derlenen dış paketler");
    }
    if (const std::string o = I.objectSummary(); !o.empty()) field("Nesne dosyaları", o, nw), tip("Bağlayıcının Rich kaydına göre programı oluşturan derlenmiş kaynak dosyaları");
    if (!s.packer.empty()) field("Paketleyici", s.packer, nw, false, C.warn);
    if (s.signature.present) field("İmza", (s.signature.valid ? "geçerli, " : "geçersiz, ") + s.signature.signer, nw, false, s.signature.valid ? C.good : C.bad);
    field("Taban adresi", app::hex(I.base), nw, true);
    if (I.entry()) field("Giriş noktası", app::hex(I.entry()), nw, true);
    if (!I.pdbPath.empty()) field("PDB", I.pdbPath, nw);
    field("MD5", I.md5, nw, true), field("SHA-1", I.sha1, nw, true), field("SHA-256", I.sha256, nw, true);
    if (!I.imphash.empty()) field("Imphash", I.imphash, nw, true);
  });
  if (std::any_of(s.rules.hits.begin(), s.rules.hits.end(), ruleShown) || s.rules.cut || !s.rules.err.empty())
    card("taninan", "Tanınanlar", [&] {
      int n = 0;
      for (auto& h : s.rules.hits) {
        if (!ruleShown(h)) continue;
        const bool pack = h.type == "packer" || h.type == "protector" || h.type == "cryptor" || h.type == "obfuscator";
        ImGui::PushID(n++);
        field(ruleTypeName(h.type).c_str(), h.text() + (h.guess ? " (tahmin)" : ""), 130, false, pack ? C.warn : C.text), tip("Detect It Easy kuralı tanıdı");
        ImGui::PopID();
      }
      if (s.rules.cut) dimText("Süre doldu, liste eksik olabilir.");
      if (!s.rules.err.empty()) dimText(("Kurallar çalışmadı: " + s.rules.err).c_str());
    });
  card("bolum", "Bölümler", [] { sections(); });
  if (!I.version.empty())
    card("surum", "Sürüm bilgisi", [&] {
      for (auto& [k, v] : I.version) field(k.c_str(), v, 130);
    });
  if (!s.map->roots.empty())
    card("bas", "Çalışmaya buradan başlar", [&] {
      size_t n = 0;
      for (auto& r : s.map->roots) {
        if (n++ >= 12) break;
        ImGui::PushID((int)n);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ui::textClip(ImGui::GetWindowDrawList(), {p.x + w * 0.55f, p.y + px(4)}, w * 0.45f, C.dim, r.why, Face::Text, 14);
        funcLink(r.func, w * 0.53f);
        ImGui::PopID();
      }
      if (s.map->roots.size() > 12) dimText(std::format("ve {} tane daha", s.map->roots.size() - 12).c_str());
    });
  if (!I.resources.empty())
    card("kaynak", "Kaynaklar", [&] {
      size_t n = 0;
      std::unordered_map<i32, std::pair<u64, size_t>> users;  // kaynak -> ilk kullanan çağrı, kaç yerden
      for (auto& u : s.resourceUses)
        if (auto& q = users[u.index]; !q.second++) q.first = u.at;
      for (auto& r : I.resources) {
        if (n++ >= 24) break;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = px(24);
        ImGui::PushID((int)n);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        if (ImGui::InvisibleButton("k", {w, h})) go(I.base + r.rva, Page::Hex);
        ImGui::PopStyleVar();
        ImGui::PopID();
        ImDrawList* d = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered()) d->AddRectFilled({p.x - px(8), p.y}, {p.x + w + px(8), p.y + h}, C.hover, px(5)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const float y = p.y + (h - lineOf(Face::Text, 14.5f)) / 2;
        const auto use = users.find((i32)(&r - I.resources.data()));
        textClip(d, {p.x, y}, w * 0.30f, C.text, r.type, Face::Text, 14.5f);
        textClip(d, {p.x + w * 0.32f, y}, w * 0.16f, C.dim, r.name, Face::Text, 14.5f);
        if (use != users.end()) {  // kullanan fonksiyon: tıklayınca çağrıya gider
          const int f = doc->p().functionContaining(use->second.first);
          const std::string t = (f >= 0 ? funcTitle((u32)f) : app::hex(use->second.first)) + (use->second.second > 1 ? std::format("  +{}", use->second.second - 1) : "");
          const ImVec2 a{p.x + w * 0.50f, p.y}, b{p.x + w * 0.82f, p.y + h};
          const bool on = ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered();
          textClip(d, {a.x, y}, w * 0.32f, on ? C.accent : C.func, t, Face::Mono, 14);
          if (on && ImGui::IsMouseClicked(0)) later([at = use->second.first] { go(at, Page::Code); });
        }
        const std::string z = human(r.size);
        ui::text(d, {p.x + w - ui::width(z, Face::Text, 14), y}, r.entropy > 7.6 && r.size > 4096 ? C.warn : C.dim, z, Face::Text, 14);
      }
      if (I.resources.size() > 24) dimText(std::format("ve {} tane daha", I.resources.size() - 24).c_str());
    });
  ImGui::EndChild();
  gap(12);
  ImGui::EndChild();
}

// ---------------------------------------------------------------- ayarlar

namespace {
bool stepper(const char* id, const char* label, float& v, float lo, float hi, float step, const std::string& shown) {
  bool r = false;
  ImGui::PushID(id);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  ui::text(d, {p.x, p.y + (px(30) - lineOf(Face::Text, 15.5f)) / 2}, C.text, label, Face::Text, 15.5f);
  ImGui::Dummy({px(210), px(30)});
  ImGui::SameLine(0, 0);
  if (iconButton("az", Ico::Left, "Küçült", v > lo, false, 30)) v = std::max(lo, v - step), r = true;
  ImGui::SameLine(0, px(2));
  const ImVec2 q = ImGui::GetCursorScreenPos();
  ui::text(d, {q.x + (px(54) - ui::width(shown, Face::Bold, 15.5f)) / 2, q.y + (px(30) - lineOf(Face::Bold, 15.5f)) / 2}, C.text, shown, Face::Bold, 15.5f);
  ImGui::Dummy({px(54), px(30)});
  ImGui::SameLine(0, px(2));
  if (iconButton("cok", Ico::Right, "Büyüt", v < hi, false, 30)) v = std::min(hi, v + step), r = true;
  ImGui::PopID();
  return r;
}
const char* const kLicense =
    "The MIT License (MIT)\n\nCopyright (c) 2014-2026 Omar Cornut\n\n"
    "Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \"Software\"), to deal in the Software without restriction, including without "
    "limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following "
    "conditions:\n\nThe above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.\n\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO "
    "EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR "
    "THE USE OR OTHER DEALINGS IN THE SOFTWARE.";
}  // namespace

void drawSettings() {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(22), px(18)});
  ImGui::BeginChild("ayar", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const float w = std::min(px(720), ImGui::GetContentRegionAvail().x);
  {
    Use u(Face::Bold, 24);
    ImGui::TextUnformatted("Ayarlar");
  }
  gap(6);
  ImGui::BeginChild("kol", {w, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  card("gorunum", "Görünüm", [] {
    int t = cfg.dark ? 0 : 1;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ui::text(ImGui::GetWindowDrawList(), {p.x, p.y + (px(30) - lineOf(Face::Text, 15.5f)) / 2}, C.text, "Tema", Face::Text, 15.5f);
    ImGui::Dummy({px(210), px(30)});
    ImGui::SameLine(0, 0);
    if (segmented("tema", t, {"Koyu", "Açık"})) later([t] { cfg.dark = !t, theme(cfg.dark), apply(plat::dpi() * cfg.zoom); });
    if (stepper("olcek", "Arayüz boyu", cfg.zoom, 0.7f, 2.0f, 0.1f, std::format("%{:.0f}", cfg.zoom * 100))) later([] { apply(plat::dpi() * cfg.zoom); });
    if (stepper("kod", "Kod yazısının boyu", cfg.code, 10, 30, 1, std::format("{:.0f}", cfg.code))) codeSize = cfg.code;
  });
  card("kodgor", "Kod görünümü", [] {
    toggle("Assembly'de komutların baytlarını göster", cfg.bytes);
    toggle("C kodunun yanında Assembly'yi de göster", cfg.split);
    toggle("Sağda bilgi panelini göster", cfg.info);
    toggle("Adların üstünde bekleyince kodunu göster", cfg.hints);
    toggle("Fonksiyon listesinde kitaplık kodunu da göster", cfg.library);
  });
  card("notlar", "Notların", [] {
    dimText("Verdiğin adlar ve yazdığın yorumlar kendiliğinden kaydedilir; dosyayı yeniden açtığında geri gelir.", true);
    gap(2);
    if (button("Notların klasörünü aç", Look::Outline, Ico::Folder)) {
      std::error_code ec;
      std::filesystem::create_directories(dataDir() + L"\\notlar", ec);
      plat::showInFolder(dataDir() + L"\\notlar");
    }
    ImGui::SameLine();
    if (button("Son dosyaları unut", Look::Outline, Ico::Trash, 0, !cfg.recent.empty())) cfg.recent.clear(), saveSettings();
  });
  card("asistan", "Asistan", [] {
    dimText("Kurduğun bir AI programıyla konuşarak inceleme. Programı çalıştırmadan ve dosyaya yazmadan önce sana sorulur.", true);
    if (const size_t n = cfg.trusted.size()) dimText(std::format("{} dosya için hep izin verdin: onlarda sorulmuyor.", n).c_str(), true);
    gap(2);
    if (button("Asistan sayfasını aç", Look::Outline, Ico::Spark)) go(Page::Assistant);
    ImGui::SameLine();
    if (button("Verilen izinleri geri al", Look::Outline, Ico::Lock, 0, !cfg.trusted.empty()))
      for (const std::string& s : std::vector<std::string>(cfg.trusted)) bridgeRevoke(s);
  });
  card("kisayol", "Kısayollar", [] {
    static const std::pair<const char*, const char*> keys[] = {
        {"Ctrl+O", "Dosya aç"}, {"Ctrl+P", "Her şeyi ara: fonksiyon, adres, metin, API, komut"}, {"G", "Adrese ya da ada git"}, {"Enter", "İşaretli ada git (çift tıklama da olur)"}, {"Esc", "Geri dön (Alt+Sol, farenin geri tuşu)"},
        {"Tab", "Assembly ile C kodu arasında geç"}, {"Boşluk", "Grafiği aç / kapat"}, {"H", "Hex görünümü"}, {"N", "Ad değiştir"}, {"Y", "Tipini ya da imzasını değiştir"}, {";", "Yorum yaz"}, {"X", "Kullanıldığı yerler"}, {"B", "Yer imi koy / kaldır"}, {"E", "Komutu ya da baytları değiştir (yama)"}, {"Ctrl+Z", "Son değişikliği geri al (ad, yorum, yama)"},
        {"Ctrl+S", "Notları kaydet"}, {"Ctrl+F", "Arama sayfası"}, {"Ctrl+J", "Asistan"}, {"Ctrl+B", "Menüyü daralt"}, {"Ctrl+1..9", "Sayfalar"}, {"Ctrl++", "Arayüzü büyüt"},
        {"F2", "Durma noktası koy / kaldır"}, {"F9", "Çalıştır, devam et"}, {"F7", "Bir komut ilerle, çağrının içine gir"}, {"F8", "Bir komut (C kodunda bir satır) ilerle"}, {"Ctrl+F9", "Fonksiyondan çıkana kadar çalıştır"}, {"F4", "İmlecin satırına kadar çalıştır"}, {"F12", "Duraklat"}, {"Ctrl+F2", "Programı bitir"}};
    for (auto& [k, what] : keys) {
      const ImVec2 p = ImGui::GetCursorScreenPos();
      keyCap(k);
      ImGui::SetCursorScreenPos({p.x + px(96), p.y});
      ui::text(ImGui::GetWindowDrawList(), {p.x + px(96), p.y + (px(20) - lineOf(Face::Text, 15)) / 2}, C.dim, what, Face::Text, 15);
      ImGui::Dummy({1, px(20)});
    }
  });
  card("hakkinda", "Neşter hakkında", [] {
    static bool lic = false;
    dimText("Windows programlarını inceler: makine kodunu çözer, C'ye çevirir, ne yaptığını Türkçe anlatır. İstersen çalıştırıp gerçek değerleri de toplar.", true);
    gap(2);
    dimText("Kod çözücü, C çevirici ve analiz bu programın kendi kodudur. API, yapı ve sabit bilgileri Windows SDK başlıklarından çıkarıldı.", true);
    gap(2);
    dimText("İkinci çözücü motoru, işlemci tanımları, MFC ve Rich tabloları Ghidra'dan alındı (Apache 2.0; This product includes software developed at National Security Agency, https://www.nsa.gov). Motorun içinde zlib (zlib lisansı), arayüzde Dear ImGui (MIT lisansı) var.", true);
    gap(2);
    dimText("Hata ayıklayıcı x64dbg ile çalışır: x64dbg (GPLv3, https://x64dbg.com) ve TitanEngine (LGPLv3) motorun kendisidir; onların kullandığı Zydis, distorm, btparser, jansson ve concurrentqueue da içindedir. Altı eklentisi de birlikte gelir. Neşter bu yüzden GPLv3 ile dağıtılan açık kaynak bir programdır.", true);
    gap(2);
    if (button("Lisans metinlerini aç", Look::Outline, Ico::Folder)) plat::showInFolder(moduleDir() + L"\\data\\lisanslar\\ghidra-LICENSE.txt");
    ImGui::SameLine();
    if (button(lic ? "Dear ImGui lisansını gizle" : "Dear ImGui lisansını göster", Look::Plain, Ico::Doc)) lic = !lic;
    if (lic) {
      Use u(Face::Mono, 13);
      dimText(kLicense, true);
    }
  });
  ImGui::EndChild();
  gap(12);
  ImGui::EndChild();
}

}  // namespace app
