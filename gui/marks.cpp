// Neşter arayüzü - yer imleri sayfası, yer imi ve fonksiyon etiketi pencereleri
#include <sstream>

#include "app.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {
struct TextDialog {
  u64 va = 0;
  std::string text;
};
struct MarkPage {
  Grid g;
  std::vector<std::pair<u64, std::string>> rows;
  u64 version = ~0ull;
};
MarkPage g_marks;

const bool g_reg = [] {
  onDocChange([](bool) { g_marks = {}; });
  return true;
}();

std::string lineAt(u64 va) {
  x86::Insn in;
  if (doc->img().isCode(va) && doc->p().decode(va, in)) return x86::format(in, doc->p().formatOptions());
  return doc->p().label(va);
}
}  // namespace

bool isMarked(u64 va) { return doc->s->overrides()->marks.count(va) != 0; }

void toggleMark(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  const bool on = isMarked(va);
  doc->s->setMark(va, on ? std::optional<std::string>() : std::string());
  touched();
  toast(on ? "Yer imi kaldırıldı" : "Yer imi kondu", Ico::Flag);
}

void askMark(u64 va) {
  if (!doc->img().contains(va)) return;
  auto s = std::make_shared<TextDialog>();
  s->va = va;
  const auto o = doc->s->overrides();
  const bool had = o->marks.count(va) != 0;
  if (had) s->text = o->marks.at(va);
  openDialog("yerimi", 520, [s, had](bool opening) {
    title("Yer imi");
    dimText((hex(s->va) + "   " + lineAt(s->va)).c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##not", "Neden işaretledin? (boş kalabilir)", s->text, -1, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    gap(6);
    ok |= button("Kaydet", Look::Primary);
    ImGui::SameLine();
    if (had) {
      if (button("Kaldır", Look::Plain, Ico::Trash)) return doc->s->setMark(s->va, std::nullopt), touched(), closeDialog();
      ImGui::SameLine();
    }
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (ok) doc->s->setMark(s->va, s->text), touched(), closeDialog();
  });
}

void askTag(u32 f) {
  auto s = std::make_shared<TextDialog>();
  s->va = doc->fn(f).va;
  const auto o = doc->s->overrides();
  if (auto it = o->tags.find(s->va); it != o->tags.end()) s->text = it->second;
  openDialog("etiket", 520, [s](bool opening) {
    title("Fonksiyonun etiketleri");
    dimText("Boşlukla ayırarak birkaç etiket yazabilirsin. Listede etiketin adını arayınca hepsi çıkar.", true);
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##etiket", "ağ incelendi önemli", s->text, -1, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    // Daha önce kullanılanlar tek tıkla eklenir
    std::set<std::string> used;
    for (auto& [va, t] : doc->s->overrides()->tags) {
      std::istringstream in(t);
      for (std::string w; in >> w;) used.insert(w);
    }
    if (!used.empty()) gap(4);
    int n = 0;
    for (auto& t : used) {
      if (n++ >= 12) break;
      if (n > 1) ImGui::SameLine(0, px(6));
      if (chipButton(t.c_str(), C.accent) && (" " + s->text + " ").find(" " + t + " ") == std::string::npos) s->text += (s->text.empty() ? "" : " ") + t;
    }
    gap(6);
    ok |= button("Kaydet", Look::Primary);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok) return;
    std::string t;
    std::istringstream in(s->text);
    for (std::string w; in >> w;) t += (t.empty() ? "" : " ") + w;
    doc->s->setTag(s->va, t), touched(), closeDialog();
  });
}

void drawMarks() {
  MarkPage& P = g_marks;
  if (P.version != doc->s->version()) {
    P.version = doc->s->version(), P.rows.clear();
    for (auto& [va, t] : doc->s->overrides()->marks) P.rows.push_back({va, t});
    P.g.sortChanged = true;
  }
  pageHead("Yer imleri", P.rows.empty() ? "" : std::format("{} yer", P.rows.size()), [&] {
    if (button("Buraya koy", Look::Outline, Ico::Flag, 0, here.va != 0 && !isMarked(here.va))) askMark(here.va);
  });
  if (P.rows.empty()) return emptyState(Ico::Flag, "Henüz yer imi yok", "Assembly ya da C kodunda önemli bir satırdayken B tuşuna bas. Sağ tık menüsünden not da ekleyebilirsin.");
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(6)});
  ImGui::BeginChild("liste", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  const auto e = P.g.draw("yerimleri", ImGui::GetContentRegionAvail(), {{"Not", -4}, {"Adres", 130}, {"Fonksiyon", -3}, {"Satır", -4}}, P.rows.size(), [&](size_t i, int c) -> Cell {
    const auto& [va, t] = P.rows[i];
    const int f = doc->p().functionContaining(va);
    if (c == 0) return {t.empty() ? "" : t, C.text, false, Ico::Flag};
    if (c == 1) return {hex(va), C.dim, true};
    if (c == 2) return {f >= 0 ? funcTitle((u32)f) : "", C.func, true};
    return {lineAt(va), C.dim, true};
  });
  if (P.g.sortChanged) {
    std::stable_sort(P.rows.begin(), P.rows.end(), [&](auto& a, auto& b) {
      const auto &x = P.g.desc ? b : a, &y = P.g.desc ? a : b;
      return P.g.sort == 0 && x.second != y.second ? x.second < y.second : x.first < y.first;
    });
    P.g.sortChanged = false;
  }
  if (e.doubled >= 0) go(P.rows[(size_t)e.doubled].first, doc->p().functionContaining(P.rows[(size_t)e.doubled].first) >= 0 ? Page::Code : Page::Asm);
  static u64 at = 0;
  if (e.context >= 0) at = P.rows[(size_t)e.context].first, ImGui::OpenPopup("sag");
  if (beginMenu("sag")) {
    if (ImGui::MenuItem("C kodunda göster")) go(at, Page::Code);
    if (ImGui::MenuItem("Assembly'de göster")) go(at, Page::Asm);
    ImGui::Separator();
    if (ImGui::MenuItem("Notu değiştir...")) askMark(at);
    if (ImGui::MenuItem("Kaldır")) doc->s->setMark(at, std::nullopt), touched();
    endMenu();
  }
  ImGui::EndChild();
}

}  // namespace app
