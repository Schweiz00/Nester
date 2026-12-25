// Neşter arayüzü - "Değerlerle çağır": bir fonksiyonu yazılan değerlerle gerçekten çağıran pencere.
// Yaptığı iş "cagir" komutunun aynısıdır; komut da gösterilir, betikte ve asistanda kullanılabilir.
#include "app.h"

#include <algorithm>
#include <map>

#include "bridge.h"
#include "debug.h"
#include "platform.h"

using namespace ui;

namespace app {
namespace {

struct Form {
  std::shared_ptr<Doc> doc;
  u64 va = 0;
  CallShape shape;
  std::string error, more;
  std::vector<std::string> values;
  bool ready = false, inside = false, fresh = false, focus = true;
  bool busy = false, ran = false, bad = false;
  bool mine = false;  // programı bu pencere başlattı: kapanınca biter
  double since = 0;
  std::vector<Row> rows;
  LineView view;
};
std::shared_ptr<Form> g_form;
struct Kept {
  std::vector<std::string> values;
  std::string more;
};
std::map<std::string, Kept> g_kept;  // fonksiyon başına son yazılanlar
std::string keyOf(const Form& f) { return f.doc->img().sha256 + hex(f.va); }

std::string trimmed(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
  return a == s.npos ? "" : s.substr(a, b - a + 1);
}
bool registerName(std::string v) {
  v = v.substr(0, v.find_first_of(" +-*"));
  static const char* const base[] = {"ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "ip"};
  if (v.size() == 3 && (v[0] == 'r' || v[0] == 'e')) return std::any_of(std::begin(base), std::end(base), [&](const char* b) { return !v.compare(1, 2, b); });
  return v.size() > 1 && v.size() < 4 && v[0] == 'r' && std::all_of(v.begin() + 1, v.end(), [](char c) { return c >= '0' && c <= '9'; });
}
// Metin isteyen yere tırnaksız yazılan yazı metindir; ad, adres, dizi gibi biçimler olduğu gibi kalır.
// Baytlar isteyen yere metin de yazılabilir: orada sayı bir adres, yazmaç adı da onun değeridir
std::string valueText(const Form& f, const CallShape::Field& x, const std::string& typed) {
  const std::string v = trimmed(typed);
  if (v.empty() || !x.text) return v;
  u64 va = 0;
  static const char* const words[] = {"0", "null", "NULL", "nullptr", "nil"};
  if (strchr("\"'[{&", v[0]) || v.starts_with("L\"") || v.starts_with("u8\"") || v.starts_with("std::") || std::any_of(std::begin(words), std::end(words), [&](const char* w) { return v == w; }) || f.doc->p().find(v, va)) return v;
  if (x.text == 'b' && ((v[0] >= '0' && v[0] <= '9') || registerName(v))) return v;
  std::string r = "\"";
  const bool path = v.size() > 3 && v[1] == ':' && v[2] == '\\' && v[3] != '\\';
  for (char c : v) {
    if (c == '"' || (c == '\\' && !path)) r += '\\';
    r += c;
  }
  return r + "\"";
}
std::string commandText(const Form& f) {
  u64 va = 0;
  std::string s = "cagir ";
  if (f.inside) s += "gir ";
  if (f.fresh) s += "yeni ";
  s += (f.doc->p().find(f.shape.name, va) && va == f.va && f.shape.name.find_first_of(" (") == f.shape.name.npos ? f.shape.name : hex(f.va)) + "(";
  for (size_t i = 0; i < f.values.size(); i++) {
    const std::string v = valueText(f, f.shape.fields[i], f.values[i]);
    s += (i ? ", " : "") + (v.empty() ? "?" : v);
  }
  if (const std::string m = trimmed(f.more); f.shape.open && !m.empty()) s += (f.values.empty() ? "" : ", ") + m;
  return s + ")";
}

void run(const std::shared_ptr<Form>& f) {
  if (f->busy || !f->ready || !f->error.empty()) return;
  for (size_t i = 0; i < f->values.size(); i++)
    if (trimmed(f->values[i]).empty()) return toast(std::format("{}. değer boş; hiçbir şey vermek istemiyorsan 0 yaz", i + 1), Ico::Info);
  if (bridgeRunning()) return toast("Asistan ya da betik programı çalıştırıyor; bitmesini bekle", Ico::Info);
  g_kept[keyOf(*f)] = {f->values, f->more};
  f->busy = true, f->since = ImGui::GetTime();
  if (!debugAlive()) f->mine = true, debugForCall(*f->doc);
  f->doc->s->interrupt = false;
  debugWork.post("çağır", [f, line = commandText(*f)] {
    std::string out;
    bool ok = false;
    try {
      ok = f->doc->s->command(line, out);
    } catch (const std::exception& e) {
      out = std::string("beklenmeyen hata: ") + e.what();
    }
    Debugger& D = f->doc->s->debugger();
    const bool within = ok && D.paused() && !D.lastCall().title.empty() && D.called().kind == DebugCalled::None;
    later([f, ok, out, within] {
      f->busy = false, f->ran = true, f->bad = !ok;
      f->rows.clear(), f->view.reset();
      for (size_t i = 0, e; i < out.size(); i = e + 1) {
        e = std::min(out.find('\n', i), out.size());
        const std::string_view row = std::string_view(out).substr(i, e - i);
        if (f->mine && row.ends_with("bitir kapatır.")) continue;  // programı bu pencere başlattı, kapanınca o bitirir
        f->rows.push_back(outputRow(row));
        if (Row& r = f->rows.back(); !ok && i == 0) r.spans.assign(1, {}), r.spans[0].len = (uint32_t)r.text.size(), r.spans[0].color = C.bad;
      }
      if (!within || g_form != f || doc != f->doc) return;
      // Fonksiyonun içinde duruyor: buradan sonrası hata ayıklayıcı sayfasında
      f->mine = false;
      if (dialogOpen("cagir")) closeDialog();
      debugFollow(), go(Page::Debug);
      toast("Fonksiyonun içinde duruyor; dönünce sonucu yazılır", Ico::Info);
    });
    plat::wake();
  });
}

void body(const std::shared_ptr<Form>& f, bool opening) {
  title("Değerlerle çağır");
  const float w = ImGui::GetContentRegionAvail().x;
  if (!f->ready) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({w, px(50)});
    spinner(ImGui::GetWindowDrawList(), {p.x + w / 2, p.y + px(25)}, px(10), C.dim);
    return plat::every(60);
  }
  if (!f->error.empty()) {
    dimText(f->error.c_str(), true), gap(8);
    if (button("Kapat", Look::Plain)) closeDialog();
    return;
  }
  { Use u(Face::Mono, 14); dimText(f->shape.proto.c_str(), true); }
  gap(6);
  bool ok = false;
  const float nameW = px(190), rowH = px(36);
  const size_t n = f->values.size();
  const bool scroll = n > 8;
  if (scroll) ImGui::BeginChild("degerler", {0, rowH * 8}, 0, ImGuiWindowFlags_NoNav);
  for (size_t i = 0; i < n; i++) {
    const auto& x = f->shape.fields[i];
    ImGui::PushID((int)i);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const std::string name = x.name.empty() ? std::format("{}. değer", i + 1) : x.name;
    textClip(d, {p.x, p.y + px(1)}, nameW - px(12), C.text, name, x.name.empty() ? Face::Text : Face::Mono, 14.5f);
    textClip(d, {p.x, p.y + px(17)}, nameW - px(12), C.off, x.type, Face::Mono, 12.5f);
    ImGui::SetCursorScreenPos({p.x + nameW, p.y + px(1)});
    if (opening || std::exchange(f->focus, false)) ImGui::SetKeyboardFocusHere();
    opening = false;
    ok |= input("##deger", x.hint.c_str(), f->values[i], -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::SetCursorScreenPos({p.x, p.y + rowH});
    ImGui::Dummy({0, 0});
    ImGui::PopID();
  }
  if (scroll) ImGui::EndChild();
  if (!n && !f->shape.open) dimText("Bu fonksiyon değer almıyor.");
  if (f->shape.open) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    textClip(ImGui::GetWindowDrawList(), {p.x, p.y + px(7)}, nameW - px(12), C.dim, "Ek değerler", Face::Text, 14.5f);
    ImGui::SetCursorScreenPos({p.x + nameW, p.y + px(1)});
    ok |= input("##ek", "gerekirse, virgülle: 5, \"metin\"", f->more, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue);
  }
  gap(4);
  toggle("Fonksiyonun ilk komutunda dur", f->inside, "Çağrının içinde adım adım ilerlemek için: hata ayıklayıcı sayfası açılır");
  ImGui::SameLine(0, px(22));
  toggle("Ayrı iş parçacığında", f->fresh, "Program beklerken yeni bir iş parçacığında çağırır; duran iş parçacığına dokunulmaz");
  gap(6);
  if (f->busy) {
    if (button("Durdur", Look::Outline, Ico::Stop)) f->doc->s->interrupt = true;
    ImGui::SameLine(0, px(12));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    spinner(ImGui::GetWindowDrawList(), {p.x + px(8), p.y + px(15)}, px(8), C.dim);
    ImGui::SetCursorScreenPos({p.x + px(26), p.y + px(6)});
    dimText(std::format("{:.0f} sn", ImGui::GetTime() - f->since).c_str());
    plat::every(100);
  } else {
    ok |= button("Çağır", Look::Primary, Ico::Play);
    ImGui::SameLine();
    if (button("Kapat", Look::Plain)) closeDialog();
    ImGui::SameLine(0, px(14));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const std::string line = commandText(*f);
    const float room = ImGui::GetContentRegionAvail().x, tw = std::min(room, ui::width(line, Face::Mono, 13));
    if (ImGui::InvisibleButton("komut", {std::max(1.0f, tw), px(30)})) plat::copyText(line);
    tip("Betikte ve asistanda kullanılabilen komut; tıklayınca kopyalanır");
    textClip(ImGui::GetWindowDrawList(), {p.x, p.y + (px(30) - lineOf(Face::Mono, 13)) / 2}, room, ImGui::IsItemHovered() ? C.dim : C.off, line, Face::Mono, 13);
  }
  if (f->ran) {
    gap(6);
    LineView::Source s;
    s.count = f->rows.size(), s.gutter = px(10);
    s.row = [&](size_t i) -> const Row& { return f->rows[i]; };
    const float lh = lineOf(Face::Mono) + px(6);
    const ImVec2 p = ImGui::GetCursorScreenPos(), z{w, std::min(lh * (float)(std::max<size_t>(1, f->rows.size()) + 2), px(260))};
    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + z.x, p.y + z.y}, C.panel, px(6));
    const auto e = f->view.draw("sonuc", z, s);
    if (e.doubled && e.span && e.span->kind == 1) {
      const u64 at = e.span->ref;
      closeDialog(), go(at);
    }
    if (e.context) ImGui::OpenPopup("sonucsag");
    if (beginMenu("sonucsag")) {
      if (f->view.hasSelection() && ImGui::MenuItem("Seçileni kopyala", "Ctrl+C")) plat::copyText(f->view.selection(s));
      if (ImGui::MenuItem("Sonucu kopyala")) {
        std::string all;
        for (auto& r : f->rows) all += r.text + "\n";
        plat::copyText(all);
      }
      endMenu();
    }
  }
  if (ok) run(f);
}

void open(u64 va) {
  auto f = std::make_shared<Form>();
  f->doc = doc, f->va = va;
  g_form = f;
  codeWork.post("çağrı", [f] {
    CallShape c;
    std::string err;
    const bool ok = callShape(*f->doc->s, hex(f->va), c, err);
    later([f, ok, c, err] {
      f->ready = true, f->shape = c;
      if (!ok) f->error = err;
      f->values.resize(c.fields.size());
      if (const auto it = g_kept.find(keyOf(*f)); it != g_kept.end() && it->second.values.size() == f->values.size()) f->values = it->second.values, f->more = it->second.more;
    });
    plat::wake();
  });
  openDialog("cagir", 680, [f](bool opening) { body(f, opening); });
}

}  // namespace

bool callable(u64 va) { return doc && (doc->p().functionIndex(va) >= 0 || doc->p().importIndex(va) >= 0); }
void askCall(u64 va) {
  if (!callable(va)) return toast("Burada bir fonksiyon başlamıyor", Ico::Info);
  if (const std::string why = debugAlive() ? "" : whyNotRun(); !why.empty()) return toast(why, Ico::Info);
  if (bridgeRunning()) return toast("Asistan ya da betik programı çalıştırıyor; bitmesini bekle", Ico::Info);
  if (debugAlive() && !debugPaused()) return toast("Program çalışıyor; önce duraklat", Ico::Info);
  allowRun([va] { open(va); });
}
bool callBusy() { return g_form && g_form->busy; }

// Her karede: pencere kapandıysa süren çağrıdan vazgeçilir, programı o başlattıysa program da kapanır
void pumpCall() {
  if (!g_form || dialogOpen("cagir")) return;
  const std::shared_ptr<Form> f = g_form;
  if (f->busy) return void(f->doc->s->interrupt = true);
  g_form = nullptr;
  if (f->mine && f->doc == doc && debugAlive()) debugEnd();
}

}  // namespace app
