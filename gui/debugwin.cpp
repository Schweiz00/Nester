// Neşter arayüzü - x64dbg'nin ayrı pencerelerinde duranlar, hata ayıklayıcı sayfasının sekmeleri olarak:
// arama sonuçları, iz kaydı, betik, tutamaçlar, modül adları, izlenen değerler
#include "app.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>

#include "debugwin.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

Worker scriptWork(1);  // betik bitene dek döner: ekranı besleyen kuyruğu tutmasın

Debugger& dbg() { return doc->s->debugger(); }
bool same(const std::shared_ptr<Doc>& d) { return doc && doc->s->run == d->s->run; }
bool isHex(std::string_view s) { return s.size() >= 6 && s.size() <= 16 && std::all_of(s.begin(), s.end(), [](char c) { return isxdigit((unsigned char)c) != 0; }); }
u64 num(const std::string& s) { return strtoull(s.c_str(), nullptr, 16); }
std::string clipped(const std::string& s, size_t n) {
  if ((size_t)cells(s) <= n) return s;
  return s.substr(0, byteAt(s, (int)n - 1)) + "…";
}
std::string fold(std::string s) {
  for (char& c : s) c = (char)tolower((unsigned char)c);
  return s;
}
bool fits(const std::string& s, const std::string& want) { return want.empty() || fold(s).find(want) != std::string::npos; }
float addrW() { return doc->img().x64 ? 150.0f : 100.0f; }

// Çalışan adresin adı: dosyanın içindeyse fonksiyon, değilse modül
std::string placeName(const Session& s, const std::vector<DebugModule>& mods, const RunData& R, u64 at) {
  if (const u64 va = R.toFile(at)) {
    const int f = s.program->functionContaining(va);
    if (f < 0) return s.program->label(va);
    const u64 off = va - s.program->funcs[(size_t)f].va;
    return s.functionName((u32)f) + (off ? std::format("+0x{:X}", off) : "");
  }
  for (auto& m : mods)
    if (at >= m.base && at - m.base < m.size) return m.name;
  return {};
}

void stopThere(u64 at) {
  if (const u64 va = dbg().data().toFile(at)) return toggleStop(va);
  act("", [at](Debugger& D, std::string& e) {
    for (auto& b : D.breaks())
      if (b.at == at) return D.clearBreak(at, e);
    return D.setBreak(at, "", "", false, e);
  });
}

}  // namespace

bool choice(const char* id, int& at, std::initializer_list<const char*> items, const char* t) {
  bool r = false;
  ImGui::PushID(id);
  if (button((std::string(items.begin()[at]) + "##ac").c_str(), Look::Outline, Ico::Down)) ImGui::OpenPopup("sec");
  if (t) tip(t);
  if (beginMenu("sec")) {
    int i = 0;
    for (const char* s : items) {
      if (ImGui::MenuItem(s, nullptr, at == i) && at != i) at = i, r = true;
      i++;
    }
    endMenu();
  }
  ImGui::PopID();
  return r;
}

namespace {
struct Values {
  std::string add;
  std::vector<std::string> ask;      // kullanıcının yazdığı ifadeler
  struct Got { bool ok = false; u64 v = 0; DebugMeaning m; };
  std::vector<Got> now, was;
  u64 serial = ~0ull;
  size_t count = 0;
  bool asked = false;
  Grid grid, writes;
} V;
}  // namespace

// ---------------------------------------------------------------- arama sonuçları

namespace {

struct Results {
  int kind = 0, place = 0, table = 0;
  std::string what, filter;
  bool busy = false;
  // gösterilen liste
  DebugRows got;
  std::vector<std::string> where;   // satırın çalışan programdaki yeri
  std::vector<std::string> code;    // dosyanın kodundaysa komutun Neşter'deki yazımı
  std::vector<char> addr;           // hangi sütunlar adres
  size_t codeCol = ~(size_t)0;
  std::vector<Column> cols;
  int gotTable = 0;
  size_t gotCount = ~(size_t)0;
  std::string gotFilter;
  bool asked = false, places = false;
  Grid grid;
} R;

void startSearch() {
  const Image& I = doc->img();
  const u64 base = dbg().data().liveBase();
  u64 at = base;
  u32 size = 0;
  for (auto& s : I.sections) {
    if (at == base && s.exec()) at = base + s.rva;
    size = std::max(size, s.rva + s.vsize);
  }
  const char* where = R.place == 0 ? "1" : R.place == 1 ? "3" : "2";  // CURRENT_MODULE, USER_MODULES, ALL_MODULES
  std::string c;
  switch (R.kind) {
    case 0: c = std::format("refstr {:X}, 0, {}", at, where); break;
    case 1: c = std::format("modcallfind {:X}, 0, {}", at, where); break;
    case 2: c = std::format("reffind {}, {:X}, 0, {}", R.what, at, where); break;
    case 3: c = R.place == 0 ? std::format("findallmem {:X}, {}, {:X}", base, R.what, size) : std::format("findallmem 0, {}", R.what); break;
    default: c = std::format("findasm \"{}\", {:X}, 0, {}", R.what, at, where); break;
  }
  R.busy = true;
  debugWork.post("arama", [d = doc, c] {
    Debugger& D = d->s->debugger();
    const auto was = D.tables();
    std::string out;
    const bool ok = D.command(c, out);
    const auto now = D.tables();
    const int id = !now.empty() && (was.empty() || was.back().id != now.back().id) ? now.back().id : 0;
    const size_t rows = id ? now.back().rows : 0;
    later([d, ok, id, rows, out] {
      if (!same(d)) return;
      R.busy = false;
      if (id) R.table = id, R.filter.clear(), R.grid.reset();
      if (!ok || !id) toast(out.empty() ? "Aranamadı" : out.substr(0, out.find('\n')), Ico::Warning);
      else if (!rows) toast("Bulunamadı", Ico::Info);
    });
  });
}

void fetchResults() {
  const auto all = dbg().tables();
  if (all.empty()) return;
  auto it = std::find_if(all.begin(), all.end(), [](const DebugTable& t) { return t.id == R.table; });
  if (it == all.end()) it = std::prev(all.end()), R.table = it->id;
  if (R.asked || (R.gotTable == it->id && R.gotCount == it->rows && R.gotFilter == R.filter)) return;
  R.asked = true;
  debugWork.post("sonuçlar", [d = doc, id = it->id, n = it->rows, q = R.filter] {
    Debugger& D = d->s->debugger();
    auto r = D.rows(id, 0, 50000, q);
    const auto mods = D.modules();
    std::vector<std::string> where, code;
    const bool places = std::all_of(r.rows.begin(), r.rows.end(), [](const auto& x) { return !x.empty() && isHex(x[0]); });
    const size_t codeCol = (size_t)(std::find(r.cols.begin(), r.cols.end(), "Komut") - r.cols.begin());
    if (places)
      for (auto& x : r.rows) {
        const u64 at = num(x[0]), va = D.data().toFile(at);
        x86::Insn in;
        where.push_back(placeName(*d->s, mods, D.data(), at));
        code.push_back(va && codeCol < x.size() && d->s->program->decode(va, in) ? x86::format(in, d->s->program->formatOptions()) : "");
      }
    later([d, id, n, q, places, codeCol, r = std::move(r), where = std::move(where), code = std::move(code)]() mutable {
      if (!same(d)) return;
      R.asked = false, R.got = std::move(r), R.where = std::move(where), R.code = std::move(code), R.codeCol = codeCol, R.places = places;
      R.gotTable = id, R.gotCount = n, R.gotFilter = q;
      R.addr.assign(R.got.cols.size(), 0);
      // Adres sütunları sabit, ötekiler içlerindeki yazının boyuna göre pay alır
      R.cols.clear();
      for (size_t k = 0; k < R.got.cols.size(); k++) {
        size_t len = 0, seen = 0;
        bool addr = true;
        for (auto& x : R.got.rows) {
          if (k >= x.size() || seen == 60) break;
          addr = addr && isHex(x[k]), len += x[k].size(), seen++;
        }
        R.addr[k] = addr && seen;
        R.cols.push_back({R.got.cols[k].c_str(), addr && seen ? addrW() : -std::clamp((float)len / (float)std::max<size_t>(1, seen) / 14.0f, 1.0f, 5.0f)});
        if (!k && places) R.cols.push_back({"Nerede", -2});
      }
    });
  });
}

// Eklentinin satır için verdiği komut: $0, $1 ... satırın sütunlarıdır
std::string filled(std::string c, const std::vector<std::string>& row) {
  for (size_t i = row.size(); i-- > 0;)
    for (size_t k; (k = c.find("$" + std::to_string(i))) != c.npos;) c.replace(k, 1 + std::to_string(i).size(), row[i]);
  return c;
}

}  // namespace

// ---------------------------------------------------------------- bellekteki bir sayının yeri

namespace {
constexpr char kTypes[] = {'1', '2', '4', '8', 'f', 'd'};
constexpr char kHows[] = {'=', '!', '.', '>', '<'};
struct Scan {
  int type = 2, how = 0;            // kTypes, kHows
  std::string value;
  bool busy = false, done = false, cut = false, asked = false;
  size_t total = 0;
  std::vector<DebugNumber> v;
  std::vector<std::string> where;
  double readAt = -1;
  Grid grid;
} X;

void startScan(bool again) {
  const char type = kTypes[X.type], how = again ? kHows[X.how] : X.value.empty() ? '?' : '=';
  u64 v = 0, lo = 0, hi = 0;
  std::string err;
  if (how == '=' && !numberBits(type, X.value, v, lo, hi, err)) return toast(X.value.empty() ? "Şimdiki değerini yaz" : err, Ico::Warning);
  X.busy = true;
  debugWork.post("tara", [d = doc, type, how, lo, hi, again] {
    size_t n = 0;
    bool cut = false;
    std::string e;
    const bool ok = d->s->debugger().scan(type, how, lo, hi, again, n, cut, e);
    later([d, ok, n, cut, again, e] {
      if (!same(d)) return;
      X.busy = false;
      if (!ok) return toast(e.empty() ? "Aranamadı" : e, Ico::Warning);
      X.done = true, X.total = n, X.cut = again ? X.cut : cut, X.readAt = -1, X.v.clear(), X.where.clear(), X.grid.reset();
      if (!n) toast(again ? "Hiçbiri uymuyor. Baştan'a basıp yeniden arayabilirsin" : "Bulunamadı", Ico::Info);
    });
  });
}
void readScan() {
  X.asked = true;
  debugWork.post("taraoku", [d = doc] {
    Debugger& D = d->s->debugger();
    size_t n = 0;
    auto v = D.scanned(0, 2000, n);
    const auto mods = D.modules();
    std::vector<std::string> where;
    for (auto& x : v) where.push_back(placeName(*d->s, mods, D.data(), x.at));
    later([d, v = std::move(v), where = std::move(where)]() mutable {
      if (same(d)) X.asked = false, X.v = std::move(v), X.where = std::move(where), X.readAt = ImGui::GetTime();
    });
  });
}
void askNumber(char type, u64 at, u64 old) {
  auto t = std::make_shared<std::string>(numberText(type, old));
  openDialog("sayi", 420, [t, type, at](bool opening) {
    title("Değerini değiştir");
    dimText((hex(at) + " adresindeki sayı").c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##sayi", "100", *t, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    gap(6);
    ok |= button("Değiştir", Look::Primary);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok) return;
    u64 v = 0, lo = 0, hi = 0;
    std::string err;
    if (!numberBits(type, *t, v, lo, hi, err)) return toast(err, Ico::Warning);
    act("", [type, at, v](Debugger& D, std::string& e) { return D.write(at, {(const u8*)&v, numberSize(type)}, e); });
    X.readAt = -1, closeDialog();
  });
}

// p: sekmenin köşesi; imleç "ne aransın" düğmesinin yanında
void scanTab(ImVec2 p, ImVec2 z) {
  const bool live = dbg().alive();
  if (!live) X.done = false, X.busy = false;
  bool start = false;
  ImGui::SameLine(0, px(8));
  if (!X.done) {
    choice("tur", X.type, {"1 bayt", "2 bayt", "4 bayt", "8 bayt", "Kesirli (float)", "Kesirli (double)"}, "Sayının bellekteki boyu. Emin değilsen 4 bayt; kesirliyse float");
    ImGui::SameLine(0, px(8));
    start = input("##sayi", "Değeri (boş: bilinmiyor)", X.value, px(210), Face::Text, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine(0, px(8));
    start |= button("Ara", Look::Primary, Ico::Search, 0, live && !X.busy);
  } else {
    choice("nasil", X.how, {"Şimdi değeri", "Değişti", "Aynı kaldı", "Arttı", "Azaldı"}, "Son taramadan beri ne oldu");
    ImGui::SameLine(0, px(8));
    if (X.how == 0) start = input("##sayi", "Şimdiki değeri", X.value, px(150), Face::Text, ImGuiInputTextFlags_EnterReturnsTrue), ImGui::SameLine(0, px(8));
    start |= button("Daralt", Look::Primary, Ico::Filter, 0, live && !X.busy && X.total);
    ImGui::SameLine(0, px(8));
    if (button("Baştan", Look::Outline, Ico::Undo, 0, !X.busy)) X.done = false, X.v.clear(), X.how = 0;
    ImGui::SameLine(0, px(14)), ImGui::AlignTextToFramePadding();
    dimText(std::format("{} yer{}{}", X.total, X.total > 2000 ? ", ilk 2000'i görünüyor" : "", X.cut ? " (belleğin tamamına bakılamadı)" : "").c_str());
  }
  if (X.busy) {
    ImGui::SameLine(0, px(12));
    const ImVec2 q = ImGui::GetCursorScreenPos();
    spinner(ImGui::GetWindowDrawList(), {q.x + px(8), q.y + px(16)}, px(7), C.dim), plat::every(30);
  }
  if (start && live && !X.busy) startScan(X.done);
  const float top = px(44);
  if (!X.done || !X.total) {
    ImGui::SetCursorScreenPos({p.x + px(12), p.y + top + px(6)});
    ImGui::BeginChild("bos", {z.x - px(24), z.y - top - px(6)});
    dimText(!live ? "Program çalışırken bellekteki bir sayının yerini bulur."
                  : "Ekranda gördüğün bir sayının (can, para, süre) bellekteki yerini bul: değerini yazıp ara, programda değişmesini bekle, yeni değerini yazıp daralt. Tek yer kalana dek sürdür; sonra değiştirebilir ya da onu kimin yazdığını bulabilirsin. Program çalışmayı sürdürebilir.", true);
    return ImGui::EndChild();
  }
  // Değerler program yürürken de yenilenir
  if (!X.asked && live && (X.readAt < 0 || ImGui::GetTime() - X.readAt > 0.5)) readScan();
  plat::every(500);
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
  const char type = kTypes[X.type];
  const auto e = X.grid.draw("sayilar", {z.x - px(8), z.y - top - px(4)}, {{"Adres", 170}, {"Değer", 170}, {"Son taramada", 170}, {"Nerede", -1}}, X.v.size(), [&](size_t i, int c) -> Cell {
    const DebugNumber& n = X.v[i];
    if (c == 0) { const u64 va = dbg().data().toFile(n.at); return {hex(va ? va : n.at), C.dim, true}; }
    if (c == 1) return {n.ok ? numberText(type, n.now) : "okunamıyor", !n.ok ? C.off : n.now != n.was ? C.bad : C.text, true};
    if (c == 2) return {numberText(type, n.was), C.dim, true};
    return {X.where[i], C.func, true};
  });
  if (e.doubled >= 0 && X.v[(size_t)e.doubled].ok) askNumber(type, X.v[(size_t)e.doubled].at, X.v[(size_t)e.doubled].now);
  if (e.context >= 0) ImGui::OpenPopup("sayisag");
  if (X.grid.sel >= 0 && (size_t)X.grid.sel < X.v.size() && beginMenu("sayisag")) {
    const DebugNumber n = X.v[(size_t)X.grid.sel];
    const int size = (int)numberSize(type);
    if (ImGui::MenuItem("Değiştir...", "çift tıkla", false, n.ok)) askNumber(type, n.at, n.now);
    ImGui::Separator();
    if (ImGui::MenuItem("Buraya kim yazıyor?")) watchPlace(n.at, size, false);
    if (ImGui::MenuItem("Buraya kim dokunuyor? (okuyan da)")) watchPlace(n.at, size, true);
    if (ImGui::MenuItem("Bellekte göster")) liveMemory(n.at);
    if (ImGui::MenuItem("İzlenenlere ekle")) V.ask.push_back(std::format("{}:[{:X}]", size, n.at)), toast("İzlenenler sekmesine eklendi", Ico::Eye);
    if (ImGui::MenuItem("Adresini kopyala")) plat::copyText(hex(n.at));
    endMenu();
  }
}
}  // namespace

void resultsTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(6)});
  choice("ne", R.kind, {"Metinler", "Modüller arası çağrılar", "Bir değer", "Baytlar", "Bir komut", "Bellekteki bir sayı"}, "Ne aransın");
  if (R.kind == 5) return scanTab(p, z);
  static const char* const hint[] = {"", "", "1F4, rsp+20, kernel32.Sleep", "48 8B ?? 05", "mov eax, 5"};
  bool start = false;
  if (R.kind >= 2) ImGui::SameLine(0, px(8)), start = input("##ne", hint[R.kind], R.what, px(230), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine(0, px(8));
  choice("nerede", R.place, {"Bu dosyada", "Programın modüllerinde", "Her yerde"}, "Nerede aransın");
  ImGui::SameLine(0, px(8));
  const bool ready = !R.busy && (R.kind < 2 || !R.what.empty());
  start |= button("Ara", Look::Primary, Ico::Search, 0, ready);
  if (start && ready) startSearch();
  if (R.busy) {
    ImGui::SameLine(0, px(12));
    const ImVec2 q = ImGui::GetCursorScreenPos();
    spinner(ImGui::GetWindowDrawList(), {q.x + px(8), q.y + px(16)}, px(7), C.dim), plat::every(30);
  }
  const auto all = dbg().tables();
  if (all.empty()) {
    ImGui::SetCursorScreenPos({p.x + px(12), p.y + px(50)});
    ImGui::BeginChild("bos", {z.x - px(24), z.y - px(50)});
    dimText("Çalışan programda metinleri, modüller arası çağrıları, bir değeri, baytları ya da bir komutu ara. x64dbg komutlarının ve eklentilerin bulduğu listeler de burada görünür.", true);
    return ImGui::EndChild();
  }
  fetchResults();
  // Bulunan listeler: en yenisi solda
  const float y = p.y + px(44), fw = std::min(px(220), z.x * 0.3f), end = p.x + z.x - fw - px(20);
  ImGui::SetCursorScreenPos({p.x + px(10), y + px(5)});
  for (size_t i = all.size(); i-- > 0;) {
    const DebugTable& t = all[i];
    const std::string s = clipped(t.title, 40) + "  " + std::to_string(t.rows);
    const float w = ui::width(s, Face::Text, 13.5f) + px(14);
    if (ImGui::GetCursorScreenPos().x + w > end) break;
    if (chipButton(std::format("{}##{}", s, t.id).c_str(), t.id == R.table ? C.accent : C.dim)) R.table = t.id, R.filter.clear(), R.grid.reset();
    ImGui::SameLine(0, px(6));
  }
  ImGui::SetCursorScreenPos({end + px(10), y});
  search("##suz", "Süz", R.filter, fw);
  const float top = px(80);
  if (R.gotTable != R.table) return plat::every(30);
  if (R.cols.empty()) return;
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
  const auto& rows = R.got.rows;
  const auto e = R.grid.draw("sonuclar", {z.x - px(8), z.y - top - px(4)}, R.cols, rows.size(), [&](size_t i, int c) -> Cell {
    if (R.places && c == 1) return {R.where[i], C.func, true};
    const size_t k = (size_t)c - (R.places && c > 1);
    if (k >= rows[i].size()) return {};
    if (k == R.codeCol && i < R.code.size() && !R.code[i].empty()) return {R.code[i], 0, true};
    if (R.addr[k]) {  // sayfanın kalanı gibi: dosyanın içiyse dosyadaki adresi
      const u64 a = num(rows[i][k]), va = dbg().data().toFile(a);
      return {hex(va ? va : a), C.dim, true};
    }
    return {rows[i][k], rows[i][k].starts_with('"') || rows[i][k].starts_with("L\"") ? C.string : 0, true};
  });
  auto at = [&](int i) { return R.places ? num(rows[(size_t)i][0]) : 0; };
  if (e.clicked >= 0 && at(e.clicked)) liveCode(at(e.clicked));
  if (e.doubled >= 0 && at(e.doubled)) liveCode(at(e.doubled));
  if (e.context >= 0) ImGui::OpenPopup("sonucsag");
  if (R.grid.sel >= 0 && (size_t)R.grid.sel < rows.size() && beginMenu("sonucsag")) {
    const auto& row = rows[(size_t)R.grid.sel];
    if (const u64 a = at(R.grid.sel)) {
      if (ImGui::MenuItem("Koda git")) liveCode(a);
      if (ImGui::MenuItem("Bellekte göster")) liveMemory(a);
      if (ImGui::MenuItem("Burada dursun / durmasın")) stopThere(a);
      if (ImGui::MenuItem("Hepsinde dursun", nullptr, false, rows.size() <= 500))
        act("", [d = doc, rows](Debugger& D, std::string& e2) {
          for (auto& x : rows) if (!D.setBreak(num(x[0]), "", "", false, e2)) return false;
          return true;
        });
      ImGui::Separator();
    }
    for (auto& [name, c] : R.got.commands)
      if (ImGui::MenuItem(name.c_str())) act("", [c = filled(c, row)](Debugger& D, std::string& out) { return D.command(c, out); });
    if (!R.got.commands.empty()) ImGui::Separator();
    auto line = [](const std::vector<std::string>& x) { std::string s; for (auto& q : x) s += (s.empty() ? "" : "\t") + q; return s; };
    if (ImGui::MenuItem("Satırı kopyala")) plat::copyText(line(row));
    if (ImGui::MenuItem("Hepsini kopyala")) {
      std::string s;
      for (auto& x : rows) s += line(x) + "\r\n";
      plat::copyText(s);
    }
    if (ImGui::MenuItem("Bu listeyi sil")) act("", [id = R.table](Debugger& D, std::string&) { return D.dropTable(id), true; });
    endMenu();
  }
}

// ---------------------------------------------------------------- iz kaydı

namespace {

constexpr size_t kPage = 100;
struct Record {
  bool into = true, show = false;
  int scope = 0;
  std::string most = "20000", until, value;
  enum { None, Starting, Running, Reading } phase = None;
  double since = 0;
  std::shared_ptr<const TraceFile> file;
  std::map<size_t, std::vector<TraceRow>> pages;
  std::set<size_t> asked;
  std::vector<size_t> hits;         // aranan değerin göründüğü adımlar
  std::string hitsFor;
  int step = -1;                    // seçili adım
  int meansFor = -1;
  std::vector<DebugMeaning> means;  // o adımın sonundaki yazmaçların anlamı
  Grid grid;
} T;

const TraceRow* rowAt(size_t i) {
  const size_t p = i / kPage;
  if (auto it = T.pages.find(p); it != T.pages.end()) return i % kPage < it->second.size() ? &it->second[i % kPage] : nullptr;
  if (T.asked.insert(p).second)
    debugWork.post("", [d = doc, f = T.file, p] {
      auto v = d->s->debugger().describe(*d->s, *f, p * kPage, kPage);
      later([d, f, p, v = std::move(v)]() mutable {
        if (!same(d) || T.file != f) return;
        if (T.pages.size() > 300) T.pages.clear(), T.asked.clear();
        T.pages[p] = std::move(v), T.asked.erase(p);
      });
    });
  return nullptr;
}

void pick(int i) {
  T.step = i;
  if (i < 0) return;
  if (const TraceRow* r = rowAt((size_t)i)) liveCode(r->step.ip, r->file);
}

void startRecord() {
  T.phase = Record::Starting, T.since = ImGui::GetTime(), T.step = -1;
  moved();
  const u64 most = std::clamp<u64>(strtoull(T.most.c_str(), nullptr, 10), 1, 5000000);
  T.most = std::to_string(most);
  debugWork.post("kayıt", [d = doc, into = T.into, scope = T.scope, until = T.until, most] {
    std::string err;
    const bool ok = d->s->debugger().startTrace(*d->s, into, scope == 0 ? Debugger::Scope::Own : scope == 1 ? Debugger::Scope::File : Debugger::Scope::System, until, most, err);
    later([d, ok, err] {
      if (!same(d)) return;
      T.phase = ok ? Record::Running : Record::None;
      if (!ok) toast(err, Ico::Warning);
    });
  });
}

void readRecord() {
  T.phase = Record::Reading;
  debugWork.post("kayıt", [d = doc] {
    Debugger& D = d->s->debugger();
    D.stopTrace();
    std::string err;
    auto f = TraceFile::open(D.tracePath(), err);
    later([d, f, err] {
      if (!same(d)) return;
      T.phase = Record::None, T.pages.clear(), T.asked.clear(), T.hits.clear(), T.hitsFor.clear(), T.step = -1, T.grid.reset();
      if (!f || !f->size()) return toast(f ? "Hiç komut kaydedilmedi" : err, Ico::Warning);
      T.file = f, T.show = true;
      toast(std::format("{} komut kaydedildi", f->size()));
    });
  });
}

// Değerin göründüğü adımlar bulununca then çağrılır
void findValue(const std::string& text, std::function<void()> then) {
  if (!T.file || text.empty()) return;
  debugWork.post("değer", [d = doc, f = T.file, text, then] {
    u64 v = 0;
    char* e = nullptr;
    v = strtoull(text.c_str(), &e, 16);
    if (*e)
      if (const auto x = d->s->debugger().evaluate(text, d->s.get())) v = *x;
    auto hits = f->find(v, 5000);
    later([d, f, text, then, hits = std::move(hits)]() mutable {
      if (!same(d) || T.file != f) return;
      T.hits = std::move(hits), T.hitsFor = text;
      then();
    });
  });
}
void showHit(int dir) {  // bulunanlar arasında: -1 önceki, 1 sonraki
  if (T.hits.empty()) return toast("Bu değer kayıtta görünmüyor", Ico::Info);
  const size_t at = T.step < 0 ? 0 : (size_t)T.step;
  size_t to;
  if (dir > 0) {
    auto it = std::upper_bound(T.hits.begin(), T.hits.end(), at);
    if (T.step < 0) it = T.hits.begin();
    to = it == T.hits.end() ? T.hits.front() : *it;
  } else {
    auto it = std::lower_bound(T.hits.begin(), T.hits.end(), at);
    to = it == T.hits.begin() ? T.hits.back() : *std::prev(it);
  }
  T.grid.reveal((int)to), pick((int)to);
}

void exportRecord() {
  const std::wstring p = plat::pickSave(L"Kaydı metin olarak kaydet", toWide(doc->name) + L" kaydı.txt", {{L"Metin", L"*.txt"}});
  if (p.empty()) return;
  slowWork.post("kayıt yaz", [d = doc, f = T.file, p] {
    std::ofstream o(std::filesystem::path(p), std::ios::binary);
    for (size_t i = 0; i < f->size() && o; i += 1000)
      for (auto& r : d->s->debugger().describe(*d->s, *f, i, 1000)) o << std::format("{}\t{:X}\t{}\t{}\t{}\r\n", r.step.no, r.file ? r.file : r.step.ip, r.where, r.text, r.effect);
    later([ok = o.good()] { ok ? toast("Kayıt yazıldı", Ico::Save) : toast("Dosya yazılamadı", Ico::Warning); });
  });
}

}  // namespace

bool recordOpen() { return T.file && T.show; }
void recordShow(bool on) { T.show = on && T.file, T.step = on ? T.step : -1; }
size_t recordSize() { return T.file ? T.file->size() : 0; }
bool recordStep() { return T.file && T.step >= 0 && (size_t)T.step < T.file->size(); }

void recordTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const bool alive = debugAlive(), paused = alive && dbg().paused();
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(6)});
  if (T.phase == Record::Running || T.phase == Record::Starting) {
    if (button("Kaydı bitir", Look::Danger, Ico::Stop))
      std::thread([d = doc] { std::string e; d->s->debugger().pause(e); }).detach();
    ImGui::SameLine(0, px(12)), ImGui::AlignTextToFramePadding();
    dimText(std::format("Kaydediliyor  {:.0f} sn", ImGui::GetTime() - T.since).c_str());
    plat::every(200);
  } else if (alive) {
    if (button("Kaydet", Look::Primary, Ico::Dot, 0, paused && T.phase == Record::None)) startRecord();
    tip("Durduğu yerden adım adım yürütür; her komutu ve değiştirdiği değerleri yazar");
    ImGui::SameLine(0, px(8));
    input("##kac", "20000", T.most, px(84), Face::Text, ImGuiInputTextFlags_CharsDecimal);
    tip("En çok kaç komut kaydedilsin");
    ImGui::SameLine(0, px(8));
    choice("kapsam", T.scope, {"Kendi kodu", "Kitaplıklarla", "Windows ile"}, "Hangi kod kaydedilsin: programın kendi fonksiyonları, içindeki hazır kitaplıklar da, Windows'un kodu da");
    ImGui::SameLine(0, px(8));
    input("##dur", "Dursun: rax==5", T.until, px(150), Face::Mono);
    tip("Bu koşul doğru olunca kayıt biter; boşsa sayı dolunca");
    ImGui::SameLine(0, px(10));
    toggle("Çağrılara gir", T.into, "Kapalıysa çağrılan fonksiyonların içi kaydedilmez");
  } else {
    ImGui::AlignTextToFramePadding();
    dimText(std::format("Son kayıt: {} komut. Bir satır seç: kodu ve o andaki yazmaçlar gösterilir.", recordSize()).c_str());
  }
  if (!T.file) {
    ImGui::SetCursorScreenPos({p.x + px(12), p.y + px(50)});
    ImGui::BeginChild("bos", {z.x - px(24), z.y - px(50)});
    dimText("Kaydet: program durduğu yerden adım adım yürür, her komutun değiştirdiği yazmaç ve bellek yazılır. Sonra kayıtta ileri geri gezebilir, bir değerin hangi komutta oluştuğunu bulabilirsin.", true);
    return ImGui::EndChild();
  }
  // Değer araması sağda
  const float fw = std::min(px(210), z.x * 0.3f);
  float y = p.y + px(6);
  const bool second = z.x < px(980);
  if (second) y += px(38);
  ImGui::SetCursorScreenPos({p.x + z.x - fw - px(80), y});
  if (input("##deger", "Değer ara: 1F4", T.value, fw, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !T.value.empty()) {
    if (T.value == T.hitsFor) showHit(ImGui::GetIO().KeyShift ? -1 : 1);
    else findValue(T.value, [] { showHit(1); });
  }
  tip("Enter: değerin göründüğü sonraki adım, Shift+Enter: önceki");
  ImGui::SameLine(0, px(4));
  const bool have = !T.hits.empty() && T.hitsFor == T.value;
  if (iconButton("once", Ico::Up, "Önceki", have, false, 30)) showHit(-1);
  ImGui::SameLine(0, px(2));
  if (iconButton("sonra", Ico::Down, have ? std::format("Sonraki ({} adımda var)", T.hits.size()).c_str() : "Sonraki", have, false, 30)) showHit(1);
  const float top = second ? px(82) : px(44);
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
  const auto e = T.grid.draw("kayit", {z.x - px(8), z.y - top - px(4)}, {{"Adım", 76}, {"Adres", addrW()}, {"Nerede", -2}, {"Komut", -3}, {"Ne değişti", -4}}, T.file->size(), [&](size_t i, int c) -> Cell {
    if (!c) return {std::to_string(i), have && std::binary_search(T.hits.begin(), T.hits.end(), i) ? C.accent : C.off, true};
    const TraceRow* r = rowAt(i);
    if (!r) return {c == 1 ? "..." : "", C.off};
    if (c == 1) return {hex(r->file ? r->file : r->step.ip), C.dim, true};
    if (c == 2) return {r->where, r->file ? C.func : C.import, true};
    if (c == 3) return {r->text, 0, true};
    return {r->effect, C.string, true};
  });
  if (e.clicked >= 0) pick(e.clicked);
  if (e.doubled >= 0) pick(e.doubled);
  if (e.context >= 0) T.step = e.context, ImGui::OpenPopup("kayitsag");
  if (recordStep() && beginMenu("kayitsag")) {
    const TraceRow* r = rowAt((size_t)T.step);
    if (ImGui::MenuItem("Koda git", nullptr, false, r != nullptr)) pick(T.step);
    if (ImGui::MenuItem("Burada dursun / durmasın", nullptr, false, r != nullptr && (alive || r->file))) r->file ? toggleStop(r->file) : stopThere(r->step.ip);
    if (ImGui::MenuItem("Satırı kopyala", nullptr, false, r != nullptr)) plat::copyText(std::format("{}\t{:X}\t{}\t{}\t{}", r->step.no, r->file ? r->file : r->step.ip, r->where, r->text, r->effect));
    ImGui::Separator();
    if (ImGui::MenuItem("Kaydı metin dosyasına yaz...")) later([] { exportRecord(); });
    endMenu();
  }
  if (T.phase == Record::Reading) plat::every(50);
}

void recordRegisters(ImVec2 z) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(8)});
  ImGui::BeginChild("yazmaclar", z, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const TraceRow* r = recordStep() ? rowAt((size_t)T.step) : nullptr;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float w = ImGui::GetContentRegionAvail().x, rh = px(22);
  const ImVec2 h = ImGui::GetCursorScreenPos();
  textClip(d, {h.x, h.y + px(3)}, w - px(120), C.accent, std::format("Kayıttaki {}. adımdan sonra", T.step), Face::Bold, 15);
  if (debugAlive()) {
    ImGui::SetCursorScreenPos({h.x + w - px(104), h.y - px(2)});
    if (button("Şimdiki hâl", Look::Outline, Ico::None, px(104))) T.step = -1;
    tip("Yazmaçların programın şu an durduğu yerdeki değerleri");
  }
  ImGui::SetCursorScreenPos({h.x, h.y + px(32)});
  if (!r) return plat::every(30), ImGui::EndChild();
  const bool x64 = T.file->x64();
  if (T.meansFor != T.step) {
    T.meansFor = T.step, T.means.clear();
    debugWork.post("kayıt yazmaçları", [dd = doc, f = T.file, step = T.step, v = std::vector<u64>(r->step.after.begin(), r->step.after.begin() + 16)] {
      auto m = dd->s->debugger().explain(*dd->s, v, v[4]);
      later([dd, f, step, m = std::move(m)]() mutable { if (same(dd) && T.file == f && T.step == step) T.means = std::move(m); });
    });
  }
  const int wide = x64 ? 16 : 8;
  const float vx = px(40), mx = vx + ui::width(std::string((size_t)wide, '0'), Face::Mono, 14) + px(12);
  std::string from;
  int dir = 0;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  for (int i = 0; i < (x64 ? 16 : 8); i++) {
    const u64 v = r->step.after[(size_t)i], was = r->step.regs[(size_t)i];
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(i);
    ImGui::InvisibleButton("y", {w, rh}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered();
    if (hov) d->AddRectFilled({p.x - px(4), p.y}, {p.x + w + px(4), p.y + rh}, C.hover, px(4));
    const float y = p.y + (rh - lineOf(Face::Mono, 14)) / 2;
    ui::text(d, {p.x, y}, C.dim, TraceFile::regName(i, x64), Face::Mono, 14);
    ui::text(d, {p.x + vx, y}, v != was ? C.bad : v ? C.text : C.off, std::format("{:0{}X}", v, wide), Face::Mono, 14);
    std::string say = v != was ? std::format("önce {:X}  ", was) : "";
    const DebugMeaning* m = (size_t)i < T.means.size() ? &T.means[(size_t)i] : nullptr;
    if (m) say += m->text;
    textClip(d, {p.x + mx, y}, w - mx, m && v == was ? meaningColor(m->kind) : C.dim, say, Face::Mono, 14);
    if (hov && say.size() > 20) tip(say.c_str());
    if (hov && ImGui::IsMouseDoubleClicked(0)) from = hex(v), dir = -1;
    if (ImGui::IsItemClicked(1)) ImGui::OpenPopup("gecmis");
    if (beginMenu("gecmis")) {
      dimText((std::string(TraceFile::regName(i, x64)) + " = " + hex(v)).c_str());
      ImGui::Separator();
      if (ImGui::MenuItem("Bu değer nereden geldi?", "çift tıkla")) from = hex(v), dir = -1;
      if (ImGui::MenuItem("Sonra nerede görünüyor?")) from = hex(v), dir = 1;
      if (debugAlive() && ImGui::MenuItem("Bellekte göster")) liveMemory(v);
      if (ImGui::MenuItem("Değeri kopyala")) plat::copyText(hex(v));
      endMenu();
    }
    ImGui::PopID();
  }
  ImGui::PopStyleVar();
  if (!r->step.mem.empty()) {
    gap(10);
    caption("DOKUNDUĞU BELLEK");
    for (auto& m : r->step.mem) {
      const u64 file = doc->s->run->toFile(m.at);
      const std::string name = file ? doc->p().label(file) : "";
      dimText(std::format("{}  {:X}{}", name.empty() ? hex(m.at) : name, m.now, m.was != m.now ? std::format("   önce {:X}", m.was) : "").c_str());
    }
  }
  ImGui::EndChild();
  if (dir) {
    T.value = from;
    if (T.hitsFor == from) showHit(dir);
    else findValue(from, [dir] { showHit(dir); });
  }
}

// ---------------------------------------------------------------- betik

namespace {
struct ScriptUi {
  u64 serial = ~0ull;
  bool asked = false, busy = false;
  DebugScript s;
  std::vector<Row> rows;
  LineView view;
} K;

void takeScript(DebugScript s) {
  const bool moved_ = s.ip != K.s.ip || s.lines.size() != K.s.lines.size();
  K.s = std::move(s), K.rows.clear();
  for (auto& l : K.s.lines) {
    Row r;
    r.text = shown(l.text);
    const uint32_t n = (uint32_t)r.text.size();
    size_t a = r.text.find_first_not_of(' ');
    if (a == r.text.npos) a = 0;
    const size_t b = std::min(r.text.find(' ', a), r.text.size());
    if (l.type == 3) r.spans.push_back({0, n, C.comment});
    else if (l.type == 2) r.spans.push_back({0, n, C.label});
    else if (l.type == 1) r.spans.push_back({(uint32_t)a, (uint32_t)(b - a), C.branch}), r.spans.push_back({(uint32_t)b, n - (uint32_t)b, C.label});
    else r.spans.push_back({(uint32_t)a, (uint32_t)(b - a), C.mnem});
    if (!l.said.empty()) {
      while (cells(r.text) < 48) r.text += ' ';
      const uint32_t at = (uint32_t)r.text.size();
      r.text += "  ; " + shown(l.said);
      r.spans.push_back({at, (uint32_t)r.text.size() - at, C.remark});
    }
    K.rows.push_back(std::move(r));
  }
  if (moved_ && K.s.ip > 0) K.view.reveal((size_t)K.s.ip - 1);
}
void runScript(bool step, int to = 0) {
  K.busy = true, moved();
  scriptWork.post("", [d = doc, step, to] {
    std::string err;
    const bool ok = d->s->debugger().runScript(err, step, to);
    later([d, ok, err] {
      if (!same(d)) return;
      K.busy = false;
      if (!ok && !err.empty()) toast(err, Ico::Warning);
    });
  });
}
}  // namespace

void loadScript(const std::wstring& p) {
  act("betik yükle", [p](Debugger& D, std::string& e) { return D.loadScript(p, e); });
}

void scriptTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  Debugger& D = dbg();
  if (const u64 n = D.scriptSerial(); K.serial != n && !K.asked) {
    K.asked = true;
    debugWork.post("betik", [d = doc, n] {
      auto s = d->s->debugger().script();
      later([d, n, s = std::move(s)]() mutable { if (same(d)) K.asked = false, K.serial = n, takeScript(std::move(s)); });
    });
  }
  const bool loaded = !K.s.lines.empty(), idle = loaded && !K.busy && !K.s.running;
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(6)});
  if (button("Aç...", Look::Outline, Ico::Folder, 0, !K.busy)) later([] {
    if (const auto f = plat::pickFile(L"x64dbg betiği seç", {{L"Betikler", L"*.txt;*.scr;*.x64;*.x32"}, {L"Bütün dosyalar", L"*.*"}}); !f.empty()) loadScript(f);
  });
  ImGui::SameLine(0, px(6));
  if (button("Yapıştır", Look::Outline, Ico::Copy, 0, !K.busy)) {
    const char* s = ImGui::GetClipboardText();
    if (!s || !*s) toast("Panoda metin yok", Ico::Info);
    else {
      const std::wstring f = dataDir() + L"\\calisma\\betik.txt";
      std::error_code ec;
      std::filesystem::create_directories(dataDir() + L"\\calisma", ec);
      writeFile(f, std::string(s)) ? loadScript(f) : toast("Betik yazılamadı", Ico::Warning);
    }
  }
  tip("Panodaki betiği yükler");
  ImGui::SameLine(0, px(14));
  if (button("Çalıştır", Look::Primary, Ico::Play, 0, idle && D.paused())) runScript(false);
  ImGui::SameLine(0, px(6));
  if (button("Bir satır", Look::Outline, Ico::StepOver, 0, idle && D.paused())) runScript(true);
  ImGui::SameLine(0, px(6));
  if (button("Durdur", Look::Outline, Ico::Stop, 0, K.busy)) std::thread([d = doc] { d->s->debugger().stopScript(); }).detach();
  ImGui::SameLine(0, px(12));
  const ImVec2 q = ImGui::GetCursorScreenPos();
  const std::string say = !K.s.error.empty() ? K.s.error : K.busy ? "Çalışıyor" : K.s.said;
  textClip(ImGui::GetWindowDrawList(), {q.x, q.y + px(8)}, p.x + z.x - q.x - px(10), K.s.error.empty() ? C.dim : C.bad, say);
  if (K.busy) plat::every(200);
  const float top = px(44);
  ImGui::SetCursorScreenPos({p.x, p.y + top});
  if (!loaded) {
    ImGui::SetCursorScreenPos({p.x + px(12), p.y + top + px(6)});
    ImGui::BeginChild("bos", {z.x - px(24), z.y - top - px(6)});
    dimText("x64dbg için yazılmış betikler burada çalışır: dosyasını aç ya da metnini kopyalayıp yapıştır. Betik, programı kendisi yürütüp durdurabilir, bellek ve yazmaç değiştirebilir.", true);
    return ImGui::EndChild();
  }
  LineView::Source s;
  s.count = K.rows.size(), s.gutter = px(66);
  s.row = [](size_t i) -> const Row& { return K.rows[i]; };
  s.paintGutter = [&](ImDrawList* g, size_t i, ImVec2 a, float lh) {
    if ((int)i + 1 == K.s.ip) {
      g->AddRectFilled(a, {a.x + z.x, a.y + lh}, alpha(C.warn, 0.16f));
      g->AddTriangleFilled({a.x + px(20), a.y + lh / 2 - px(5)}, {a.x + px(28), a.y + lh / 2}, {a.x + px(20), a.y + lh / 2 + px(5)}, C.warn);
    }
    if (K.s.lines[i].stop) g->AddCircleFilled({a.x + px(11), a.y + lh / 2}, px(5), C.bad);
    ui::text(g, {a.x + px(32), a.y + (lh - lineOf(Face::Mono, 13)) / 2}, C.off, std::format("{:3}", i + 1), Face::Mono, 13);
  };
  const auto e = K.view.draw("satirlar", {z.x, z.y - top}, s);
  auto stop = [](size_t i) { act("", [n = (int)i + 1](Debugger& E, std::string&) { return E.scriptStop(n), true; }); };
  if (e.doubled) stop(e.line);
  if (e.context) ImGui::OpenPopup("betiksag");
  if (beginMenu("betiksag")) {
    const size_t i = K.view.cursor();
    if (i < K.s.lines.size()) {
      if (ImGui::MenuItem(K.s.lines[i].stop ? "Burada durmasın" : "Burada dursun", "çift tıkla")) stop(i);
      if (ImGui::MenuItem("Buraya kadar çalıştır", nullptr, false, idle && D.paused())) runScript(false, (int)i + 1);
      if (ImGui::MenuItem("Sıradaki satır bu olsun", nullptr, false, idle)) act("", [n = (int)i + 1](Debugger& E, std::string&) { return E.scriptGo(n), true; });
      ImGui::Separator();
      if (ImGui::MenuItem("Betiği kapat", nullptr, false, !K.busy)) act("", [](Debugger& E, std::string&) { return E.closeScript(), true; });
    }
    endMenu();
  }
}

// ---------------------------------------------------------------- tutamaçlar, pencereler, bağlantılar

namespace {
struct Things {
  int kind = 0;
  bool nameless = false, asked = false;
  u64 serial = ~0ull;
  std::string filter;
  std::vector<DebugHandle> handles;
  std::vector<DebugWindow> windows;
  std::vector<DebugMeaning> procs;
  std::vector<DebugLink> links;
  Grid grid[3];
} H;
void readThings() {
  H.asked = true;
  debugWork.post("tutamaçlar", [d = doc] {
    Debugger& D = d->s->debugger();
    const u64 n = D.serial();
    auto h = D.handles();
    auto w = D.windows();
    auto l = D.links();
    std::vector<u64> at;
    for (auto& x : w) at.push_back(x.proc);
    auto m = D.explain(*d->s, at);
    later([d, n, h = std::move(h), w = std::move(w), l = std::move(l), m = std::move(m)]() mutable {
      if (!same(d)) return;
      H.asked = false, H.serial = n, H.handles = std::move(h), H.windows = std::move(w), H.links = std::move(l), H.procs = std::move(m);
    });
  });
}
// Nesne türlerinin Windows'taki adları olduğu gibi durur; sık görülenlerin ne olduğu yazılır
const char* kindText(const std::string& t) {
  static const std::map<std::string_view, const char*> m = {{"File", "dosya ya da aygıt"}, {"Key", "kayıt defteri"}, {"Mutant", "kilit (mutex)"}, {"Event", "olay"}, {"Semaphore", "sayaçlı kilit"}, {"Section", "paylaşılan bellek"}, {"Thread", "iş parçacığı"}, {"Process", "program"}, {"Directory", "ad klasörü"}, {"Desktop", "masaüstü"}, {"WindowStation", "oturum"}, {"Token", "yetki belgesi"}, {"ALPC Port", "programlar arası bağlantı"}, {"Timer", "zamanlayıcı"}, {"IoCompletion", "giriş/çıkış sırası"}};
  const auto it = m.find(t);
  return it == m.end() ? "" : it->second;
}
}  // namespace

void thingsTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  if (H.serial != dbg().serial() && !H.asked && dbg().paused()) readThings();
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(7)});
  segmented("tur", H.kind, {"Dosya ve nesneler", "Pencereler", "Bağlantılar"});
  ImGui::SameLine(0, px(8));
  if (iconButton("yenile", Ico::Refresh, "Yeniden oku", !H.asked, false, 30)) readThings();
  if (H.kind == 0) ImGui::SameLine(0, px(8)), toggle("Adsızlar da", H.nameless);
  const float fw = std::min(px(220), z.x * 0.3f), top = px(44);
  ImGui::SetCursorScreenPos({p.x + z.x - fw - px(10), p.y + px(7)});
  search("##suz", "Süz", H.filter, fw);
  const std::string want = fold(H.filter);
  const ImVec2 size{z.x - px(8), z.y - top - px(4)};
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
  auto none = [&](const char* s) { ImGui::SetCursorScreenPos({p.x + px(12), p.y + top + px(8)}), dimText(s); };
  if (H.kind == 0) {
    std::vector<const DebugHandle*> v;
    for (auto& h : H.handles)
      if ((H.nameless || !h.name.empty()) && fits(h.type + " " + h.name, want)) v.push_back(&h);
    if (v.empty()) return none(H.asked ? "Okunuyor..." : "Bulunamadı");
    const auto e = H.grid[0].draw("tutamaclar", size, {{"No", 80}, {"Tür", 130}, {"Ne", 190}, {"Ad", -1}}, v.size(), [&](size_t i, int c) -> Cell {
      if (c == 0) return {hex(v[i]->handle), C.dim, true};
      if (c == 1) return {v[i]->type, 0};
      if (c == 2) return {kindText(v[i]->type), C.dim};
      return {v[i]->name, C.string, true};
    });
    if (e.context >= 0) ImGui::OpenPopup("tutsag");
    if (H.grid[0].sel >= 0 && (size_t)H.grid[0].sel < v.size() && beginMenu("tutsag")) {
      const DebugHandle h = *v[(size_t)H.grid[0].sel];
      if (ImGui::MenuItem("Adını kopyala", nullptr, false, !h.name.empty())) plat::copyText(h.name);
      if (ImGui::MenuItem("Programda kapat")) act("", [h](Debugger& D, std::string& err) { return D.command("handleclose " + hex(h.handle), err); });
      endMenu();
    }
  } else if (H.kind == 1) {
    std::vector<size_t> v;
    for (size_t i = 0; i < H.windows.size(); i++)
      if (fits(H.windows[i].cls + " " + H.windows[i].title, want)) v.push_back(i);
    if (v.empty()) return none(H.asked ? "Okunuyor..." : "Programın açtığı pencere yok");
    const auto e = H.grid[1].draw("pencereler", size, {{"Başlık", -3}, {"Sınıf", -2}, {"İletilerini işleyen kod", -3}, {"Boy", 100}, {"No", 90}, {"İş parçacığı", 100}}, v.size(), [&](size_t i, int c) -> Cell {
      const DebugWindow& w = H.windows[v[i]];
      const DebugMeaning* m = v[i] < H.procs.size() ? &H.procs[v[i]] : nullptr;
      if (c == 0) return {w.title, w.enabled ? 0 : C.off};
      if (c == 1) return {w.cls, C.dim, true};
      if (c == 2) return {m && !m->text.empty() ? m->text : w.proc ? hex(w.proc) : "", m ? meaningColor(m->kind) : C.dim, true};
      if (c == 3) return {w.size, C.dim};
      if (c == 4) return {hex(w.handle), C.dim, true};
      return {std::to_string(w.tid), C.dim, true};
    });
    if (e.doubled >= 0 && H.windows[v[(size_t)e.doubled]].proc) liveCode(H.windows[v[(size_t)e.doubled]].proc);
    if (e.context >= 0) ImGui::OpenPopup("pensag");
    if (H.grid[1].sel >= 0 && (size_t)H.grid[1].sel < v.size() && beginMenu("pensag")) {
      const DebugWindow& w = H.windows[v[(size_t)H.grid[1].sel]];
      if (ImGui::MenuItem("İletilerini işleyen koda git", "çift tıkla", false, w.proc != 0)) liveCode(w.proc);
      if (ImGui::MenuItem("Her iletide dursun / durmasın", nullptr, false, w.proc != 0)) stopThere(w.proc);
      if (ImGui::MenuItem("Başlığını kopyala")) plat::copyText(w.title);
      endMenu();
    }
  } else {
    std::vector<const DebugLink*> v;
    for (auto& l : H.links)
      if (fits(l.local + " " + l.remote + " " + l.state, want)) v.push_back(&l);
    if (v.empty()) return none(H.asked ? "Okunuyor..." : "Programın açık TCP bağlantısı yok");
    H.grid[2].draw("baglantilar", size, {{"Bu bilgisayarda", -1}, {"Karşı taraf", -1}, {"Durum", -1}}, v.size(), [&](size_t i, int c) -> Cell {
      return {c == 0 ? v[i]->local : c == 1 ? v[i]->remote : v[i]->state, c == 1 ? 0 : C.dim, c < 2};
    });
  }
}

// ---------------------------------------------------------------- modüller ve adları

namespace {
struct Names {
  Grid modules, grid;
  std::map<std::string, std::string> guards;  // modülün yolu -> korumaları
  std::set<std::string> guardsAsked;
  u64 module = 0;                // adları gösterilen
  std::string name, filter, got;
  bool asked = false;
  u64 gotModule = 0;
  std::vector<DebugSymbol> v;
  size_t total = 0;
} N;
void openNames(const DebugModule& m) { N.module = m.base, N.name = m.name, N.filter.clear(), N.v.clear(), N.gotModule = 0, N.grid.reset(); }
}  // namespace

void modulesTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  if (!N.module) {
    const auto v = dbg().modules();
    ImGui::SetCursorScreenPos({p.x + px(4), p.y + px(2)});
    const auto e = N.modules.draw("moduller", {z.x - px(8), z.y - px(4)}, {{"Modül", 220}, {"Yüklendiği yer", 170}, {"Boy", 100}, {"Korumaları", 190}, {"Yol", -1}}, v.size(), [&](size_t i, int c) -> Cell {
      if (c == 0) return {v[i].name, dbg().data().liveBase() == v[i].base ? C.accent : C.text};
      if (c == 1) return {hex(v[i].base), C.dim, true};
      if (c == 2) return {human(v[i].size), C.dim};
      if (c == 3) { const auto it = N.guards.find(v[i].path); return {it == N.guards.end() ? "" : it->second, it != N.guards.end() && it->second == "yok" ? C.warn : C.dim}; }
      return {v[i].path, C.dim};
    });
    std::vector<DebugModule> ask;
    for (auto& m : v)
      if (dbg().alive() && N.guardsAsked.insert(m.path).second) ask.push_back(m);
    if (!ask.empty())
      debugWork.post("", [d = doc, ask] {
        std::map<std::string, std::string> r;
        for (auto& m : ask) r[m.path] = d->s->debugger().guards(m.base);
        later([d, r] { if (same(d)) for (auto& x : r) N.guards[x.first] = x.second; });
      });
    if (e.doubled >= 0) openNames(v[(size_t)e.doubled]);
    if (e.context >= 0) ImGui::OpenPopup("modulsag");
    if (N.modules.sel >= 0 && (size_t)N.modules.sel < v.size() && beginMenu("modulsag")) {
      const auto& m = v[(size_t)N.modules.sel];
      if (ImGui::MenuItem("Adlarını göster", "çift tıkla")) openNames(m);
      if (ImGui::MenuItem("Bellekte göster")) liveMemory(m.base);
      const bool local = !m.path.empty() && dbg().place().empty();  // öteki bilgisayardaki dosyaya buradan ulaşılamaz
      if (ImGui::MenuItem("Neşter'de aç", nullptr, false, local && dbg().data().liveBase() != m.base))
        later([path = toWide(m.path)] { openFile(path); });
      tip("Bu dosyanın çalıştırılması bırakılır, seçtiğin modül açılır");
      ImGui::Separator();
      if (ImGui::MenuItem("Klasörünü aç", nullptr, false, local)) plat::showInFolder(toWide(m.path));
      if (ImGui::MenuItem("Yolunu kopyala")) plat::copyText(m.path);
      endMenu();
    }
    return;
  }
  if (!N.asked && (N.gotModule != N.module || N.got != N.filter)) {
    N.asked = true;
    debugWork.post("adlar", [d = doc, m = N.module, q = N.filter] {
      size_t total = 0;
      auto v = d->s->debugger().symbols(*d->s, m, q, 20000, &total);
      std::stable_sort(v.begin(), v.end(), [](const DebugSymbol& a, const DebugSymbol& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
      later([d, m, q, total, v = std::move(v)]() mutable { if (same(d)) N.asked = false, N.gotModule = m, N.got = q, N.total = total, N.v = std::move(v); });
    });
  }
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(6)});
  if (button("Modüller", Look::Outline, Ico::Back)) return void(N.module = 0);
  ImGui::SameLine(0, px(12)), ImGui::AlignTextToFramePadding();
  dimText(std::format("{}   {}", N.name, N.gotModule != N.module ? "okunuyor..." : N.total > N.v.size() ? std::format("{} addan ilk {}", N.total, N.v.size()) : std::format("{} ad", N.total)).c_str());
  const float fw = std::min(px(260), z.x * 0.35f), top = px(44);
  ImGui::SetCursorScreenPos({p.x + z.x - fw - px(10), p.y + px(7)});
  search("##suz", "Ad ara: CreateFile", N.filter, fw);
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
  const auto e = N.grid.draw("adlar", {z.x - px(8), z.y - top - px(4)}, {{"Ad", -1}, {"Tür", 130}, {"Adres", addrW()}}, N.v.size(), [&](size_t i, int c) -> Cell {
    const auto& s = N.v[i];
    if (c == 0) return {s.name.empty() ? std::format("#{}", s.ordinal) : s.name, s.type == 0 ? C.import : C.func, true};
    if (c == 1) return {s.type == 0 ? "içe aktarılan" : s.type == 1 ? "dışa aktarılan" : "sembol", C.dim};
    return {hex(s.at), C.dim, true};
  });
  if (e.doubled >= 0) liveCode(N.v[(size_t)e.doubled].at);
  if (e.context >= 0) ImGui::OpenPopup("adsag");
  if (N.grid.sel >= 0 && (size_t)N.grid.sel < N.v.size() && beginMenu("adsag")) {
    const auto& s = N.v[(size_t)N.grid.sel];
    if (ImGui::MenuItem("Koda git", "çift tıkla")) liveCode(s.at);
    if (ImGui::MenuItem("Çağrılınca dursun / durmasın", nullptr, false, s.type != 0)) stopThere(s.at);
    if (ImGui::MenuItem("Bellekte göster")) liveMemory(s.at);
    if (ImGui::MenuItem("Adını kopyala")) plat::copyText(s.name);
    if (ImGui::MenuItem("Adresini kopyala")) plat::copyText(hex(s.at));
    endMenu();
  }
}

// ---------------------------------------------------------------- izlenen değerler

void valuesTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  if (!V.ask.empty() && !V.asked && dbg().paused() && (V.serial != dbg().serial() || V.count != V.ask.size())) {
    V.asked = true;
    debugWork.post("ifadeler", [d = doc, ask = V.ask] {
      Debugger& D = d->s->debugger();
      const u64 n = D.serial();
      std::vector<Values::Got> r;
      std::vector<u64> v;
      for (auto& x : ask) {
        const auto a = D.evaluate(x, d->s.get());
        r.push_back({a.has_value(), a.value_or(0), {}}), v.push_back(a.value_or(0));
      }
      const auto m = D.explain(*d->s, v);
      for (size_t i = 0; i < r.size(); i++) r[i].m = m[i];
      later([d, n, ask, r = std::move(r)]() mutable {
        if (!same(d)) return;
        V.asked = false;
        if (V.serial != n) V.was = V.now;
        V.serial = n, V.now = std::move(r), V.count = ask.size();
      });
    });
  }
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(5)});
  if (input("##ifade", "İzlenecek ifade: rcx, [rsp+20], [[esi+4]+10]", V.add, std::min(px(420), z.x - px(20)), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !V.add.empty())
    V.ask.push_back(V.add), V.add.clear(), ImGui::SetKeyboardFocusHere(-1);
  // Bellekte bir yere dokunan komutlar: aynı komutun en son sayısı
  struct Hit { std::string what; u64 ip; u32 n; };
  std::vector<Hit> v;
  for (auto& e : doc->s->run->events())
    if (e.kind == RunEvent::Watch) {
      const u64 at = doc->img().contains(e.at) ? doc->p().insnAt(e.at) : e.at;
      auto it = std::find_if(v.begin(), v.end(), [&](const Hit& x) { return x.ip == at && x.what == e.text; });
      if (it == v.end()) v.push_back({e.text, at, e.sample});
      else it->n = e.sample;
    }
  const float top = px(44), rest = z.y - top;
  if (V.ask.empty() && v.empty()) {
    ImGui::SetCursorScreenPos({p.x + px(12), p.y + top + px(6)});
    ImGui::BeginChild("bos", {z.x - px(24), rest - px(6)});
    dimText("Yazdığın ifadeler program her durduğunda yeniden hesaplanır; değişen değer kırmızı olur. Bir bellek yerini kimin yazdığını ya da okuduğunu görmek için Bellek bölümünde oraya sağ tıkla.", true);
    return ImGui::EndChild();
  }
  const float a = V.ask.empty() ? 0 : v.empty() ? rest : std::floor(rest * 0.5f);
  if (a > 0) {
    ImGui::SetCursorScreenPos({p.x + px(4), p.y + top});
    const auto e = V.grid.draw("ifadeler", {z.x - px(8), a - px(4)}, {{"İfade", -2}, {"Değer", 170}, {"Onluk", 150}, {"Anlamı", -3}}, V.ask.size(), [&](size_t i, int c) -> Cell {
      if (c == 0) return {V.ask[i], 0, true};
      if (i >= V.now.size()) return {};
      const auto& g = V.now[i];
      if (!g.ok) return {c == 1 ? "hesaplanamadı" : "", C.off};
      const bool changed = i < V.was.size() && V.was[i].ok && V.was[i].v != g.v;
      if (c == 1) return {hex(g.v), changed ? C.bad : C.text, true};
      if (c == 2) return {std::to_string(doc->img().x64 ? (i64)g.v : (i64)(i32)g.v), C.dim, true};
      return {g.m.text, meaningColor(g.m.kind), true};
    });
    if (e.context >= 0) ImGui::OpenPopup("ifsag");
    if (V.grid.sel >= 0 && (size_t)V.grid.sel < V.ask.size() && beginMenu("ifsag")) {
      const size_t i = (size_t)V.grid.sel;
      const bool ok = i < V.now.size() && V.now[i].ok;
      if (ImGui::MenuItem("Bellekte göster", nullptr, false, ok)) liveMemory(V.now[i].v);
      if (ImGui::MenuItem("Değeri kopyala", nullptr, false, ok)) plat::copyText(hex(V.now[i].v));
      if (ImGui::MenuItem("Sil")) V.ask.erase(V.ask.begin() + (ptrdiff_t)i), V.serial = ~0ull;
      endMenu();
    }
  }
  if (v.empty()) return;
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + top + a});
  const auto mods = dbg().modules();
  const auto e = V.writes.draw("izlenen", {z.x - px(8), rest - a - px(4)}, {{"İzlenen yer", 170}, {"Ne yaptı", 110}, {"Adres", 170}, {"Komut", -2}, {"Fonksiyon", -2}, {"Kaç kez", 90}}, v.size(), [&](size_t i, int c) -> Cell {
    const size_t k = v[i].what.find(';');
    if (c == 0) return {v[i].what.substr(0, k), C.dim, true};
    if (c == 1) return {k == std::string::npos ? "yazdı" : v[i].what.ends_with("rw") ? "okuyup yazdı" : "okudu", k == std::string::npos || v[i].what.ends_with("rw") ? C.warn : C.dim};
    if (c == 2) return {hex(v[i].ip), C.text, true};
    if (c == 3) { x86::Insn in; return {doc->img().contains(v[i].ip) && doc->p().decode(v[i].ip, in) ? x86::format(in, doc->p().formatOptions()) : "", 0, true}; }
    const int f = doc->p().functionContaining(v[i].ip);
    if (c == 4) return {f >= 0 ? funcTitle((u32)f) : placeName(*doc->s, mods, dbg().data(), v[i].ip), C.func, true};
    return {std::to_string(v[i].n), C.dim};
  });
  if (e.doubled >= 0) {
    const u64 ip = v[(size_t)e.doubled].ip;
    doc->img().contains(ip) ? liveCode(0, ip) : liveCode(ip);
  }
}

// ---------------------------------------------------------------- olaylar, sorular

void eventsButton() {
  const size_t n = cfg.stopEvents.size();
  if (button((n ? std::format("Olaylar  {}##olay", n) : std::string("Olaylar##olay")).c_str(), n ? Look::Primary : Look::Outline, Ico::Down)) ImGui::OpenPopup("olaylar");
  tip("Program hangi olaylarda kendiliğinden dursun");
  if (!beginMenu("olaylar")) return;
  dimText("Bunlar olunca da dur:");
  ImGui::Separator();
  ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
  for (auto& k : debugEventKinds()) {
    auto it = std::find(cfg.stopEvents.begin(), cfg.stopEvents.end(), k.name);
    const bool on = it != cfg.stopEvents.end();
    if (!ImGui::MenuItem(k.text, nullptr, on)) continue;
    if (on) cfg.stopEvents.erase(it);
    else cfg.stopEvents.push_back(k.name);
    saveSettings();
    if (debugAlive()) act("", [name = std::string(k.name), on](Debugger& D, std::string&) { return D.stopOn(name, !on); });
  }
  ImGui::PopItemFlag();
  endMenu();
}

namespace {
int g_question = 0;    // ekrandaki soru
bool g_answered = true;

// Motor ya da eklenti yanıt bekler: kuyruk dolu olabilir, yanıt kendi iş parçacığında gider
void reply(bool yes, const std::string& text) {
  g_answered = true;
  std::thread([d = doc, yes, text] { d->s->debugger().answer(yes, text); }).detach();
}
}  // namespace

void pumpWindows() {
  Debugger& D = dbg();
  if (T.phase == Record::Running && (D.paused() || !D.alive())) readRecord();
  if (const auto w = D.wanted()) w->first == 'k' ? liveCode(w->second) : liveMemory(w->second);
  const auto q = D.question();
  if (!q) return void(g_answered = true);
  if (q->id != g_question) {
    g_question = q->id, g_answered = false;
    auto s = std::make_shared<std::string>(q->text);
    openDialog("soru", 480, [q = *q, s](bool opening) {
      title("Soruyor");
      dimText(q.title.c_str(), true);
      gap(8);
      bool ok = false;
      if (q.wantsText) {
        if (opening) ImGui::SetKeyboardFocusHere();
        ok = input("##yanit", "", *s, -1, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue);
        gap(8);
      }
      ok |= button(q.wantsText ? "Tamam" : "Evet", Look::Primary);
      ImGui::SameLine();
      const bool no = button(q.wantsText ? "Vazgeç" : "Hayır", Look::Outline);
      if (ok || no) reply(ok, *s), closeDialog();
    });
  } else if (!g_answered && !popupOpen()) {
    reply(false, "");  // pencere yanıtlanmadan kapatıldı
  }
}

namespace {
const bool g_reg = [] {
  onDocChange([](bool keep) {
    if (keep) return;
    R = {}, T = {}, K = {}, H = {}, N = {}, V = {}, X = {};
  });
  return true;
}();
}  // namespace

}  // namespace app
