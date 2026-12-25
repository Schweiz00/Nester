// Neşter arayüzü - betik sayfası: solda betik, sağda çıktısı. Betik, yapay zekânın komutlarıyla aynı kuyrukta çalışır (bridge.cpp)
#include <filesystem>

#include "app.h"
#include "bridge.h"
#include "imgui_internal.h"
#include "nester/script.h"
#include "platform.h"
#include "rich.h"

using namespace ui;

namespace app {
namespace {

void showHelp();

struct ScriptPage {
  bool ready = false;
  std::string text, disk;  // disk: dosyadaki hâli
  std::wstring path;
  std::shared_ptr<ScriptRun> run;
  std::string said;        // sonuç satırı
  bool bad = false, over = true;
  size_t took = 0;         // çıktının satırlara çevrilen kısmı
  std::vector<Row> rows;
  LineView view;
  double since = 0;
} P;

std::wstring folder() { return dataDir() + L"\\betikler"; }
std::wstring lastOne() { return folder() + L"\\son.txt"; }

bool readText(const std::wstring& p, std::string& s) {
  std::vector<u8> d;
  std::string err;
  if (!readFile(p, d, err)) return false;
  s.assign((const char*)d.data(), d.size());
  if (s.starts_with("\xEF\xBB\xBF")) s.erase(0, 3);
  std::erase(s, '\r');
  return true;
}
void ready() {
  if (P.ready) return;
  P.ready = true;
  if (!readText(lastOne(), P.text) || P.text.empty()) P.text = scriptExamples()[0].second;
  P.disk = P.text;
  showHelp();
}
void open(const std::wstring& p) {
  if (std::string s; readText(p, s)) P.text = P.disk = std::move(s), P.path = p;
  else toast("Dosya okunamadı", Ico::Warning);
}
bool save(bool ask) {
  std::wstring p = P.path;
  if (p.empty() || ask) {
    makeFolder(folder());
    p = plat::pickSave(L"Betiği kaydet", folder() + L"\\betik.txt", {{L"Betikler", L"*.txt"}, {L"Bütün dosyalar", L"*.*"}});
    if (p.empty()) return false;
  }
  if (!writeFile(p, P.text)) return toast("Betik yazılamadı", Ico::Warning), false;
  P.path = p, P.disk = P.text;
  return toast("Betik kaydedildi", Ico::Save), true;
}

void addRow(std::string_view t) { P.rows.push_back(outputRow(t)); }
void take() {
  if (!P.run) return;
  std::string now;
  const bool done = P.run->done;
  {
    std::lock_guard l(P.run->m);
    now = P.run->out.substr(P.took);
  }
  size_t used = 0;
  for (size_t e; (e = now.find('\n', used)) != now.npos; used = e + 1) addRow(std::string_view(now).substr(used, e - used));
  if (done && used < now.size()) addRow(std::string_view(now).substr(used)), used = now.size();
  P.took += used;
  if (used && !P.over) P.view.setTop(1e9);
  if (!done || P.over) return;
  P.over = true;
  const ScriptResult& r = P.run->result;
  P.bad = !r.error.empty();
  const double s = ImGui::GetTime() - P.since;
  P.said = P.bad ? r.error : std::format("Bitti: {}{:.1f} sn", r.commands ? std::format("{} komut{}, ", r.commands, r.bad ? std::format(" ({} tanesi olmadı)", r.bad) : "") : "", s);
}

void runNow() {
  if (!P.over || P.text.find_first_not_of(" \t\n") == P.text.npos) return;
  scriptKeep();
  P.rows.clear(), P.view.reset(), P.took = 0, P.said.clear(), P.bad = false, P.over = false, P.since = ImGui::GetTime();
  P.run = bridgeScript(P.text);
}

void showHelp() {
  if (!P.over) return;
  P.run = nullptr, P.rows.clear(), P.view.reset(), P.said = "Betik dili", P.bad = false;
  const std::string h = scriptHelp();
  for (size_t i = 0, e; i < h.size(); i = e + 1) {
    e = std::min(h.find('\n', i), h.size());
    P.rows.push_back({h.substr(i, e - i), {}, 0, 0, {}, 0});
  }
}

}  // namespace

void scriptKeep() {
  if (!P.ready || P.text.empty()) return;
  makeFolder(folder());
  writeFile(lastOne(), P.text);
}
bool scriptOver() { return P.over; }
// Çıktıdaki adresler ve adlar renkli olur, çift tıklayınca oraya gidilir
Row outputRow(std::string_view t) {
  Row r;
  r.text = cleanUtf8(t.substr(0, 2000));
  for (size_t i = 0; i < r.text.size();) {
    while (i < r.text.size() && strchr(" \t,()[]\"", r.text[i])) i++;
    size_t e = i;
    while (e < r.text.size() && !strchr(" \t,()[]\"", r.text[e])) e++;
    if (e > i && r.spans.size() < 40)
      if (const u64 va = placeOf(std::string_view(r.text).substr(i, e - i), false)) {
        Span s;
        s.pos = (uint32_t)i, s.len = (uint32_t)(e - i), s.color = C.func, s.kind = 1, s.ref = va;
        r.spans.push_back(s);
      }
    i = e;
  }
  if (r.text.starts_with("HATA")) r.spans.assign(1, {}), r.spans[0].len = (uint32_t)r.text.size(), r.spans[0].color = C.bad;
  return r;
}
void openScript(const std::wstring& path) { ready(), open(path); }

void drawScript() {
  ready();
  take();
  if (!P.over) plat::every(100);
  const std::string name = P.path.empty() ? "" : toUtf8(std::filesystem::path(P.path).filename().wstring()) + (P.text != P.disk ? " *" : "");
  pageHead("Betik", name, [&] {
    if (button("Çalıştır", Look::Primary, Ico::Play, 0, P.over)) runNow();
    tip("Ctrl+Enter. Her satır bir Neşter komutudur; aralarına değişken, koşul ve döngü yazılır.");
    ImGui::SameLine();
    if (button("Durdur", Look::Outline, Ico::Stop, 0, !P.over)) bridgeCancel(P.run);
    ImGui::SameLine(0, px(18));
    if (button("Aç...", Look::Outline, Ico::Folder)) later([] {
      if (const auto f = plat::pickFile(L"Betik aç", {{L"Betikler", L"*.txt;*.nes"}, {L"Bütün dosyalar", L"*.*"}}); !f.empty()) open(f);
    });
    ImGui::SameLine();
    if (button("Kaydet...", Look::Outline, Ico::Save)) later([] { save(true); });
    ImGui::SameLine();
    if (button("Örnekler", Look::Outline, Ico::Doc)) ImGui::OpenPopup("ornekler");
    if (beginMenu("ornekler")) {
      for (auto& [n, t] : scriptExamples())
        if (ImGui::MenuItem(n.c_str())) P.text = t, P.path.clear(), P.disk = t, ImGui::ClearActiveID();
      endMenu();
    }
    ImGui::SameLine();
    if (button("Yardım", Look::Plain, Ico::Info, 0, P.over)) showHelp();
  });
  const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
  static float left = 560;
  const float lw = std::min(px(left), z.x - px(260)), sw = px(7);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(10)});
  ImGui::BeginChild("yazi", {lw, z.y}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  editor("##betik", P.text, ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x + lw, p.y});
  splitter("bol", left, 260, 1400);
  const ImVec2 q{p.x + lw + sw, p.y};
  const float bar = px(34), w = z.x - lw - sw;
  ImGui::SetCursorScreenPos(q);
  LineView::Source s;
  s.count = P.rows.size(), s.gutter = px(12);
  s.row = [](size_t i) -> const Row& { return P.rows[i]; };
  const auto e = P.view.draw("cikti", {w, z.y - bar}, s);
  if (e.doubled && e.span && e.span->kind == 1) go(e.span->ref);
  if (e.context) ImGui::OpenPopup("ciktisag");
  if (beginMenu("ciktisag")) {
    static u64 at = 0;
    if (e.context) at = e.span && e.span->kind == 1 ? e.span->ref : 0;
    if (at && ImGui::MenuItem("Oraya git", "çift tıkla")) go(at);
    if (P.view.hasSelection() && ImGui::MenuItem("Seçileni kopyala", "Ctrl+C")) ImGui::SetClipboardText(P.view.selection(s).c_str());
    if (ImGui::MenuItem("Bütün çıktıyı kopyala")) {
      std::string all;
      for (auto& r : P.rows) all += r.text + "\n";
      ImGui::SetClipboardText(all.c_str()), toast("Çıktı kopyalandı", Ico::Copy);
    }
    endMenu();
  }
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 b{q.x, p.y + z.y - bar};
  d->AddRectFilled(b, {b.x + w, b.y + 1}, C.border);
  std::string say = P.said;
  if (!P.over) say = bridgeAsk() ? "İzin bekliyor" : bridgeNow().empty() ? "Çalışıyor" : "Çalışıyor: " + bridgeNow();
  if (P.bad) {  // hatalı satırın kendisi de görünsün
    const int no = P.run ? P.run->result.line : 0;
    size_t i = 0;
    for (int k = 1; k < no && i != P.text.npos; k++) i = P.text.find('\n', i), i += i != P.text.npos;
    if (no && i < P.text.size()) say += "     " + P.text.substr(i, std::min(P.text.find('\n', i), P.text.size()) - i);
  }
  textClip(d, {b.x + px(12), b.y + (bar - lineOf(Face::Text, 15)) / 2}, w - px(24), P.bad ? C.bad : C.dim, say, Face::Text, 15);
  if (!popupOpen() && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) runNow();
}

}  // namespace app
