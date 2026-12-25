// Neşter arayüzü - çalışma sonucu: program çalışırken ne yaptı, hangi değerlerle, hangi metinler belirdi
#include <algorithm>

#include "app.h"
#include "debug.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return s;
}

struct EventLine {
  double ms = 0;
  u32 tid = 0;
  u64 at = 0;
  RunEvent::Kind kind = RunEvent::Call;
  bool inside = false;   // at dosyanın içinde
  std::string text;
};

struct Result {
  RunInfo info;
  std::vector<Step> steps;
  std::vector<RunText> texts;
  std::vector<RunData::LiveTrick> tricks;
  std::string output;
  SieveScan sieve;
};

struct RunPage {
  std::shared_ptr<const Result> r;
  std::vector<EventLine> lines;
  std::vector<u32> rows;
  std::string filter, used = "\x01";
  size_t usedCount = 0;
  u64 version = ~0ull;
  double when = -10;
  bool asked = false, calls = false, usedCalls = false;
  int tab = 0;
  Grid g;
};
RunPage P;

const char* eventName(RunEvent::Kind k) {
  static const char* const n[] = {"çağrı", "fonksiyon", "modül yüklendi", "modül çıktı", "iş parçacığı", "iş parçacığı bitti", "istisna", "hata ayıklayıcıya", "çıktı", "başladı", "bitti", "belleğe yazdı"};
  return n[k];
}

// Bir olayın okunur hâli; seen: aynı yerin örnekleri tek seferde alınır
std::string eventText(const Session& s, const RunEvent& e, std::unordered_map<u64, std::vector<RunSample>>& calls, std::unordered_map<u64, std::vector<RunSample>>& funcs) {
  const RunData& R = *s.run;
  if (e.kind == RunEvent::Call || e.kind == RunEvent::Enter) {
    auto& m = e.kind == RunEvent::Call ? calls : funcs;
    auto it = m.find(e.at);
    if (it == m.end()) it = m.emplace(e.at, e.kind == RunEvent::Call ? R.callsAt(e.at) : R.entriesOf(e.at)).first;
    if (e.sample >= it->second.size()) return "";
    const RunSample& x = it->second[e.sample];
    if (e.kind == RunEvent::Call) return R.showCall(s, e.at, x);
    const int f = s.program->functionIndex(e.at);
    std::string t = (f >= 0 ? s.functionName((u32)f) : s.program->label(e.at)) + "(";
    for (size_t i = 0; i < x.args.size(); i++) t += (i ? ", " : "") + R.show(s, x.args[i]);
    return t + ")" + (x.back && x.ret.type != 'v' ? " = " + R.show(s, x.ret) : "");
  }
  if (e.kind == RunEvent::Exit) return "çıkış kodu " + (e.at > 0xFFFF ? std::format("0x{:X}", e.at) : std::to_string(e.at));
  if (e.kind == RunEvent::Exception) return e.text.substr(0, e.text.find(';'));
  if (e.kind == RunEvent::Watch) return watchText(e);
  return e.text;
}

void refresh() {
  RunData& R = *doc->s->run;
  if (P.asked || P.version == R.version()) return;
  const double wait = ImGui::GetTime() - P.when;
  if (wait < 0.8) return plat::every((int)((0.82 - wait) * 1000));
  P.asked = true, P.when = ImGui::GetTime();
  // Son olayların dönüş değerleri sonradan gelir: onlar yeniden yazılır
  const size_t have = P.lines.size(), from = R.eventCount() < have ? 0 : have > 600 ? have - 600 : 0;
  slowWork.post("çalışma", [d = doc, from, v = R.version()] {
    const Session& s = *d->s;
    auto r = std::make_shared<Result>();
    r->info = runInfo(s), r->steps = s.run->behaviour(s), r->texts = s.run->texts(s), r->tricks = s.run->tricks(s), r->output = s.run->output(), r->sieve = s.run->sieve();
    std::vector<EventLine> l;
    std::unordered_map<u64, std::vector<RunSample>> calls, funcs;
    for (auto& e : s.run->events(from)) {
      EventLine x{e.ms, e.tid, e.at, e.kind, false, eventText(s, e, calls, funcs)};
      x.inside = s.img->contains(e.at) && e.kind != RunEvent::Exit;
      l.push_back(std::move(x));
    }
    later([d, r, from, v, l = std::move(l)]() mutable {
      if (!doc || doc->s->run != d->s->run) return;
      P.r = r, P.version = v, P.asked = false;
      P.lines.resize(std::min(P.lines.size(), from));
      P.lines.insert(P.lines.end(), std::make_move_iterator(l.begin()), std::make_move_iterator(l.end()));
    });
  });
}

std::string placeName(u64 at) {
  const int f = doc->p().functionContaining(at);
  return f < 0 ? hex(at) : funcTitle((u32)f) + (at == doc->fn((u32)f).va ? "" : std::format("+0x{:X}", at - doc->fn((u32)f).va));
}

// Tıklanabilir bilgi satırı: sığmayan yazı alt satıra iner
bool factRow(int id, ImU32 dot, const std::string& text, ImU32 color, Face face, u64 at, const std::string& note = {}) {
  const float w = ImGui::GetContentRegionAvail().x, right = std::min(px(230), w * 0.32f), tw = std::max(px(60), w - right - px(26));
  Use u(face, face == Face::Mono ? 14.0f : 15.0f);
  const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::CalcTextSize(text.c_str(), text.c_str() + text.size(), false, tw);
  const float h = z.y + px(6);
  ImGui::PushID(id);
  const bool r = ImGui::InvisibleButton("s", {std::max(1.0f, w), h});
  const bool hov = ImGui::IsItemHovered();
  ImGui::PopID();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (hov && at) d->AddRectFilled({p.x - px(6), p.y}, {p.x + w + px(6), p.y + h}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  d->AddCircleFilled({p.x + px(5), p.y + px(3) + ImGui::GetFontSize() / 2}, px(2.6f), dot);
  d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + px(16), p.y + px(3)}, color, text.c_str(), text.c_str() + text.size(), tw);
  textClip(d, {p.x + w - right + px(6), p.y + px(4)}, right - px(6), C.off, !note.empty() ? note : at ? placeName(at) : "", Face::Mono, 13.5f);
  return r && at;
}

void openPlace(u64 at) { go(at, doc->p().functionContaining(at) >= 0 ? Page::Code : Page::Asm); }

void tile(const char* name, const std::string& value, float w, float part = -1, ImU32 c = 0) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float h = px(78);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, C.panel, px(10));
  d->AddRect(p, {p.x + w, p.y + h}, C.border, px(10));
  ui::text(d, {p.x + px(16), p.y + px(11)}, C.dim, name, Face::Text, 14);
  textClip(d, {p.x + px(16), p.y + px(31)}, w - px(28), c ? c : C.text, value, Face::Bold, 21);
  if (part >= 0) {
    d->AddRectFilled({p.x + px(16), p.y + h - px(13)}, {p.x + w - px(16), p.y + h - px(9)}, C.key, px(2));
    if (part > 0) d->AddRectFilled({p.x + px(16), p.y + h - px(13)}, {p.x + px(16) + std::max(px(4), (w - px(32)) * std::min(1.0f, part)), p.y + h - px(9)}, C.good, px(2));
  }
  ImGui::Dummy({w, h});
}

void summary() {
  const Result& r = *P.r;
  const RunInfo& I = r.info;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("ozet", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const float w = std::min(ImGui::GetContentRegionAvail().x, px(1100));
  ImGui::BeginChild("kol", {w, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  const float gapX = px(10), tw = std::floor((w - gapX * 3) / 4);
  tile("Çıkış kodu", I.exit.empty() ? debugAlive() ? "çalışıyor" : "kapatıldı" : I.exit, tw);
  ImGui::SameLine(0, gapX);
  tile("Yürüyen fonksiyonlar", std::format("{} / {}", I.funcsRan, I.funcs), tw, I.funcs ? (float)I.funcsRan / (float)I.funcs : 0);
  ImGui::SameLine(0, gapX);
  tile("Yürüyen kod parçaları", std::format("{} / {}", I.blocksRan, I.blocks), tw, I.blocks ? (float)I.blocksRan / (float)I.blocks : 0);
  ImGui::SameLine(0, gapX);
  tile("Görülen çağrılar", std::to_string(I.calls), tw);
  gap(8);
  auto card = [&](const char* id, const std::string& name, size_t n, size_t most, const std::function<void(size_t)>& row, const char* note = nullptr) {
    if (!n) return;
    beginCard(id, {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
    title(std::format("{}  ({})", name, n).c_str());
    if (note) dimText(note, true);
    gap(2);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    for (size_t i = 0; i < std::min(n, most); i++) row(i);
    ImGui::PopStyleVar();
    if (n > most) dimText(std::format("ve {} tane daha; hepsi Olaylar bölümünde", n - most).c_str());
    endCard();
    gap(4);
  };
  if (sieveFound(r.sieve)) {
    beginCard("denetim", {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
    title("Belleğinde bulunanlar");
    dimText("Program kapanırken belleğinde olup diskteki dosyasında olmayan kod.", true);
    gap(6);
    sieveFindings(r.sieve, 0);
    endCard();
    gap(4);
  }
  card("tuzak", "İncelemeyi zorlaştıran denemeler", r.tricks.size(), 60, [&](size_t i) {
    const auto& t = r.tricks[i];
    if (factRow((int)i, C.bad, t.t.title + ": " + t.t.detail + (t.live ? "  (yalnız çalışırken görüldü)" : ""), C.text, Face::Text, t.t.at)) openPlace(t.t.at);
  });
  card("istisna", "İstisnalar", I.faults.size(), 40, [&](size_t i) {
    const auto& x = I.faults[i];
    if (factRow((int)i, x.last ? C.bad : C.warn, x.code + (x.last ? "  yakalanmadı, program bundan kapandı" : ""), C.text, Face::Text, x.inside ? x.at : 0, x.inside ? "" : hex(x.at))) openPlace(x.at);
  });
  card("yapti", "Ne yaptı", r.steps.size(), 300, [&](size_t i) {
    const Step& s = r.steps[i];
    if (factRow((int)i, s.weight > 2 ? C.warn : s.weight > 1 ? C.accent : C.off, s.text, C.text, Face::Text, s.at)) openPlace(s.at);
  }, "Gerçek değerleriyle, oluş sırasıyla. Tıklayınca kodunu açar.");
  card("metin", "Çalışırken beliren metinler", r.texts.size(), 300, [&](size_t i) {
    const RunText& t = r.texts[i];
    if (factRow((int)i, C.string, (t.wide ? "L\"" : "\"") + cEscape(t.text.size() > 600 ? t.text.substr(0, 600) : t.text) + "\"", C.string, Face::Mono, t.at)) openPlace(t.at);
  }, "Dosyada açık durmayan, ancak çalışırken çözülen ya da kurulan metinler.");
  card("modul", "Çalışırken yüklenen modüller", I.modules.size(), 80, [&](size_t i) { factRow((int)i, C.off, I.modules[i], C.text, Face::Text, 0); });
  card("yazdi", "Hata ayıklayıcıya yazdıkları", I.prints.size(), 80, [&](size_t i) { factRow((int)i, C.off, shown(I.prints[i]), C.text, Face::Mono, 0); });
  if (r.tricks.empty() && r.steps.empty() && r.texts.empty()) dimText("Anlatılacak bir iş görülmedi. Program pencere açıp beklemiş ya da kendi içinde hesap yapmış olabilir; ayrıntısı Olaylar bölümünde.", true);
  ImGui::EndChild();
  gap(10);
  ImGui::EndChild();
}

void eventList() {
  if (P.used != P.filter || P.usedCount != P.lines.size() || P.usedCalls != P.calls) {
    if (P.used != P.filter || P.usedCalls != P.calls || P.usedCount > P.lines.size()) P.rows.clear(), P.usedCount = 0, P.g.reset();
    P.used = P.filter, P.usedCalls = P.calls;
    const std::string q = lower(P.filter);
    for (size_t i = P.usedCount; i < P.lines.size(); i++) {
      const EventLine& e = P.lines[i];
      if (P.calls && e.kind != RunEvent::Call) continue;
      if (q.empty() || lower(e.text).find(q) != std::string::npos || lower(eventName(e.kind)).find(q) != std::string::npos) P.rows.push_back((u32)i);
    }
    P.usedCount = P.lines.size();
  }
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(8)});
  ImGui::BeginChild("olaylar", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  search("##olay", "Olaylarda ara: API adı, değer, metin", P.filter, px(380));
  ImGui::SameLine(0, px(14));
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(2));
  toggle("Yalnız çağrılar", P.calls);
  gap(2);
  const auto e = P.g.draw("olay", ImGui::GetContentRegionAvail(), {{"Zaman", 90}, {"İş", 76}, {"Tür", 150}, {"Ne oldu", -5}, {"Yer", -2}}, P.rows.size(), [&](size_t i, int c) -> Cell {
    const EventLine& x = P.lines[P.rows[i]];
    if (c == 0) return {std::format("{:.2f}", x.ms), C.off, true};
    if (c == 1) return {x.tid ? std::to_string(x.tid) : "", C.off, true};
    if (c == 2) return {eventName(x.kind), x.kind == RunEvent::Exception ? C.bad : x.kind == RunEvent::Call ? C.import : x.kind == RunEvent::Enter ? C.func : C.dim};
    if (c == 3) return {shown(x.text), C.text, true};
    return {x.inside ? placeName(x.at) : "", C.dim, true};
  });
  if (e.doubled >= 0)
    if (const EventLine& x = P.lines[P.rows[(size_t)e.doubled]]; x.inside) openPlace(x.at);
  if (e.context >= 0) ImGui::OpenPopup("olaysag");
  if (P.g.sel >= 0 && (size_t)P.g.sel < P.rows.size() && beginMenu("olaysag")) {
    const EventLine& x = P.lines[P.rows[(size_t)P.g.sel]];
    if (ImGui::MenuItem("C kodunda göster", nullptr, false, x.inside)) go(x.at, Page::Code);
    if (ImGui::MenuItem("Assembly'de göster", nullptr, false, x.inside)) go(x.at, Page::Asm);
    if (x.inside && ImGui::MenuItem(hasStop(x.at) ? "Durma noktasını kaldır" : "Burada dur")) toggleStop(x.at);
    if (ImGui::MenuItem("Satırı kopyala")) plat::copyText(x.text);
    endMenu();
  }
  ImGui::EndChild();
}

void outputView() {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("cikti", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav | ImGuiWindowFlags_HorizontalScrollbar);
  ImGui::PopStyleVar();
  if (P.r->output.empty()) return emptyState(Ico::Text, "Program bir şey yazmadı", "Burada konsol programlarının ekrana yazdıkları görünür."), ImGui::EndChild();
  if (button("Kopyala", Look::Outline, Ico::Copy)) plat::copyText(P.r->output);
  gap(4);
  Use u(Face::Mono, 14.5f);
  ImGui::TextUnformatted(P.r->output.c_str(), P.r->output.c_str() + P.r->output.size());
  u.done();
  ImGui::EndChild();
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    if (!same) P = {};
    else P.version = ~0ull, P.asked = false, P.lines.clear(), P.used = "\x01";  // adlar değişmiş olabilir
  });
  return true;
}();

}  // namespace

void drawRun() {
  const RunData& R = *doc->s->run;
  const bool alive = debugAlive();
  if (!R.empty()) refresh();
  pageHead("Çalışma sonucu", R.empty() || !P.r ? "" : P.r->info.title, [&] {
    if (!R.empty() && P.r) {
      const std::string a = std::format("Olaylar  {}", P.lines.size());
      segmented("bolum", P.tab, {"Özet", a.c_str(), "Çıktı"});
      ImGui::SameLine(0, px(14));
    }
    if (alive) {
      if (button("Hata ayıklayıcıya geç", Look::Outline, Ico::Bug)) go(Page::Debug);
      return;
    }
    if (button(R.empty() ? "Otomatik çalıştır" : "Yeniden çalıştır", R.empty() ? Look::Primary : Look::Outline, Ico::Play)) debugStart(true);
    if (R.empty()) return;
    ImGui::SameLine(0, px(6));
    if (iconButton("sil", Ico::Trash, "Toplanan her şeyi sil", true, false, 32))
      openDialog("calismasil", 420, [](bool) {
        title("Toplananlar silinsin mi?");
        dimText("Bu dosyanın bütün çalıştırmalarında görülen değerler, metinler ve olaylar silinir. C kodundaki notları da kaybolur.", true);
        gap(8);
        std::string out;
        if (button("Sil", Look::Danger, Ico::Trash)) doc->s->command("calisma-sil", out), P = {}, closeDialog();
        ImGui::SameLine();
        if (button("Vazgeç", Look::Plain)) closeDialog();
      });
  });
  if (R.empty()) return emptyState(Ico::Play, "Bu dosya daha çalıştırılmadı", "Otomatik çalıştır dersen program sonuna kadar çalışır. Hangi API'leri hangi değerlerle çağırdığı, çözdüğü gizli metinler ve denediği tuzaklar burada toplanır, C koduna da yazılır.");
  if (!P.r) {
    const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
    spinner(ImGui::GetWindowDrawList(), {p.x + z.x / 2, p.y + z.y / 2}, px(13), C.dim);
    return plat::every(30);
  }
  switch (P.tab) {
    case 0: summary(); break;
    case 1: eventList(); break;
    default: outputView(); break;
  }
}

}  // namespace app
