// Motorun pencerelere yolladıkları: tablolar, betik, sorular. Ve pencerelerin motordan istedikleri: semboller, tutamaçlar, SEH, iz.
#include "pencere.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>

#include "dbg/_dbgfunctions.h"
#include "dbg/_plugins.h"
#include "nokta.h"

using namespace nokta;
using Strings = std::vector<std::string>;

namespace pencere {
namespace {

std::mutex g_lock;

// ---------------------------------------------------------------- arama sonuçları

struct Table {
  int id = 0, progress = 0;
  std::string title;
  Strings cols;
  std::vector<Strings> rows;
  std::vector<std::pair<std::string, std::string>> commands;  // eklentilerin sağ tık menüsüne koydukları
};
std::deque<Table> g_tables;  // motor hep sonuncusunu doldurur
int g_nextTable = 0;
constexpr size_t kMostRows = 1000000;

void changed(const Table& t) { send("Q\t" + hex((u64)t.id) + '\t' + hex(t.rows.size()) + '\t' + hex((u64)t.progress) + '\t' + escape(t.title)); }
void newTable(const char* title) {
  if (g_tables.size() >= 24) g_tables.pop_front();
  g_tables.push_back({++g_nextTable, 0, title ? title : "", {}, {}, {}});
  changed(g_tables.back());
}
Table* tableOf(int id) {
  for (Table& t : g_tables)
    if (t.id == id) return &t;
  return nullptr;
}
bool hasText(const std::string& s, const std::string& low) {  // büyük küçük harf ayırmadan
  return std::search(s.begin(), s.end(), low.begin(), low.end(), [](char a, char b) { return tolower((u8)a) == (u8)b; }) != s.end();
}
std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((u8)c);
  return s;
}

// ---------------------------------------------------------------- betik

struct Script {
  Strings lines;
  int ip = 0;
  bool running = false;
  std::string error, said;
  std::map<int, std::string> info;  // satırın günlüğe yazdığı
} g_script;
void scriptChanged() { send("Y\t" + hex((u64)g_script.ip) + '\t' + (g_script.running ? '1' : '0') + '\t' + hex(g_script.lines.size())); }
void running(bool on) {
  std::lock_guard l(g_lock);
  g_script.running = on;
  scriptChanged();
}

// ---------------------------------------------------------------- sorular: yanıtı kullanıcı verir

std::mutex g_askLock;
std::condition_variable g_askCv;
int g_askNext = 0, g_askOpen = 0;
bool g_askYes = false, g_person = false;  // karşıda yanıt verecek biri var mı
std::string g_askText;
DWORD g_reader = 0;

bool question(char kind, const std::string& title, std::string* text) {
  std::unique_lock l(g_askLock);
  if (!g_person || GetCurrentThreadId() == g_reader) {
    l.unlock();
    _plugin_logputs(("Soru yanıtsız kaldı, hayır sayıldı: " + title).c_str());
    return false;
  }
  const int id = g_askOpen = ++g_askNext;
  g_askYes = false, g_askText.clear();
  send("N\t" + hex((u64)id) + '\t' + kind + '\t' + escape(title) + '\t' + (text ? escape(*text) : ""), true);
  g_askCv.wait(l, [&] { return g_askOpen != id; });
  if (g_askYes && text) *text = g_askText;
  return g_askYes;
}
void answer(bool yes, const std::string& text) {
  std::lock_guard l(g_askLock);
  g_askYes = yes, g_askText = text, g_askOpen = 0;
  g_askCv.notify_all();
}

char* alloc(const std::string& s) {
  char* r = (char*)BridgeAlloc(s.size() + 1);
  std::memcpy(r, s.c_str(), s.size() + 1);
  return r;
}

std::atomic<bool> g_trace = false;

}  // namespace

void setReader() { g_reader = GetCurrentThreadId(); }
bool tracing() { return g_trace; }

bool message(GUIMSG type, void* a, void* b, void*& r) {
  r = nullptr;
  if (type == GUI_SCRIPT_MSGYN) return r = (void*)(size_t)question('e', a ? (const char*)a : "", nullptr), true;
  if (type == GUI_GETLINE_WINDOW) {
    std::string s = b ? (const char*)b : "";
    if (!question('m', a ? (const char*)a : "", &s) || !b) return true;
    strncpy_s((char*)b, GUI_MAX_LINE_SIZE, s.c_str(), _TRUNCATE);
    return r = (void*)1, true;
  }
  std::lock_guard l(g_lock);
  Table* t = g_tables.empty() ? nullptr : &g_tables.back();
  switch (type) {
    case GUI_REF_INITIALIZE: newTable((const char*)a); return true;
    case GUI_REF_DELETEALLCOLUMNS: newTable("Başvurular"); return true;
    case GUI_REF_ADDCOLUMN: if (t) t->cols.push_back(b ? (const char*)b : ""); return true;
    case GUI_REF_SETROWCOUNT: if (t) t->rows.resize(std::min((size_t)a, kMostRows)); return true;
    case GUI_REF_GETROWCOUNT:
    case GUI_REF_SEARCH_GETROWCOUNT: r = (void*)(t ? t->rows.size() : 0); return true;
    case GUI_REF_SETCELLCONTENT: {
      const CELLINFO& c = *(const CELLINFO*)a;
      if (!t || c.row < 0 || c.col < 0 || c.col > 64 || (size_t)c.row >= t->rows.size()) return true;
      Strings& row = t->rows[(size_t)c.row];
      if (row.size() <= (size_t)c.col) row.resize((size_t)c.col + 1);
      row[(size_t)c.col] = c.str ? c.str : "";
      return true;
    }
    case GUI_REF_GETCELLCONTENT:
    case GUI_REF_SEARCH_GETCELLCONTENT: {
      const size_t row = (size_t)a, col = (size_t)b;
      r = alloc(t && row < t->rows.size() && col < t->rows[row].size() ? t->rows[row][col] : std::string());
      return true;
    }
    case GUI_REF_RELOADDATA: if (t) changed(*t); return true;
    case GUI_REF_SETPROGRESS: if (t && t->progress != (int)(size_t)a) t->progress = (int)(size_t)a, changed(*t); return true;
    case GUI_REF_ADDCOMMAND: if (t && b) t->commands.push_back({a ? (const char*)a : (const char*)b, (const char*)b}); return true;
    case GUI_REF_SETCURRENTTASKPROGRESS:
    case GUI_REF_SETSEARCHSTARTCOL:
    case GUI_REF_SETSINGLESELECTION: return true;

    case GUI_SCRIPT_CLEAR: g_script = {}; scriptChanged(); return true;
    case GUI_SCRIPT_ADD: {
      const char** v = (const char**)b;
      g_script.lines.assign(v, v + (size_t)a);
      BridgeFree(v);
      scriptChanged();
      return true;
    }
    case GUI_SCRIPT_SETIP: g_script.ip = (int)(size_t)a; scriptChanged(); return true;
    case GUI_SCRIPT_ERROR: g_script.error = (b ? (const char*)b : "") + (a ? " (satır " + std::to_string((size_t)a) + ")" : std::string()); _plugin_logputs(("Betik: " + g_script.error).c_str()); scriptChanged(); return true;
    case GUI_SCRIPT_MESSAGE: g_script.said = a ? (const char*)a : ""; _plugin_logputs((g_script.said.starts_with("Betik") ? g_script.said : "Betik: " + g_script.said).c_str()); scriptChanged(); return true;
    case GUI_SCRIPT_SETINFOLINE: if (g_script.info.size() < 20000) g_script.info[(int)(size_t)a] = b ? (const char*)b : ""; return true;
    case GUI_SCRIPT_SETTITLE:
    case GUI_SCRIPT_ENABLEHIGHLIGHTING: return true;
    case GUI_OPEN_TRACE_FILE: send("I\t" + escape(a ? (const char*)a : ""), true); return true;
    default: return false;
  }
}

bool command(const Strings& f, std::string& out, bool& ok) {
  const std::string& c = f[1];
  auto arg = [&](size_t i) -> const std::string& { static const std::string none; return i + 2 < f.size() ? f[i + 2] : none; };
  auto num = [&](size_t i) { return std::strtoull(arg(i).c_str(), nullptr, 16); };
  auto alive = [&] { return DbgIsDebugging() || (out = "program çalışmıyor", ok = false); };
  ok = true;

  if (c == "soru") { std::lock_guard l(g_askLock); g_person = arg(0) == "1"; return true; }
  if (c == "cevap") return answer(arg(0) == "1", arg(1)), true;

  // Tablolar
  if (c == "tablolar") {
    std::lock_guard l(g_lock);
    for (const Table& t : g_tables) out += hex((u64)t.id) + ' ' + hex(t.rows.size()) + ' ' + hex((u64)t.progress) + ' ' + escape(t.title) + '\t';
    return true;
  }
  if (c == "tablo") {  // no, ilk satır, en çok, süzgeç: uyan satır sayısı, sütunlar, komutlar, satırlar
    std::lock_guard l(g_lock);
    const Table* t = tableOf((int)num(0));
    if (!t) return out = "böyle bir sonuç yok", ok = false, true;
    const size_t from = (size_t)num(1), most = (size_t)num(2);
    const std::string want = lower(arg(3));
    size_t n = 0;
    std::string rows;
    for (size_t i = 0; i < t->rows.size(); i++) {
      if (!want.empty() && std::none_of(t->rows[i].begin(), t->rows[i].end(), [&](const std::string& s) { return hasText(s, want); })) continue;
      if (n >= from && n - from < most)
        for (size_t k = 0; k < std::max<size_t>(1, t->cols.size()); k++) rows += '\t' + (k < t->rows[i].size() ? escape(t->rows[i][k]) : "");
      n++;
    }
    out = hex(n) + '\t' + hex(std::max<size_t>(1, t->cols.size())) + '\t' + hex(t->commands.size());
    if (t->cols.empty()) out += '\t';
    for (auto& s : t->cols) out += '\t' + escape(s);
    for (auto& [title, cmd] : t->commands) out += '\t' + escape(title) + '\t' + escape(cmd);
    out += rows;
    return true;
  }
  if (c == "tablo-sil") {
    std::lock_guard l(g_lock);
    std::erase_if(g_tables, [&](const Table& t) { return t.id == (int)num(0); });
    return true;
  }

  // Betik
  if (c == "betik") {  // yer, çalışıyor mu, hata, söylediği; sonra satırlar: tür nokta bilgi metin
    Strings lines;
    {
      std::lock_guard l(g_lock);
      out = hex((u64)g_script.ip) + '\t' + (g_script.running ? '1' : '0') + '\t' + escape(g_script.error) + '\t' + escape(g_script.said);
      lines = g_script.lines;
    }
    for (int i = 1; i <= (int)lines.size(); i++) {
      std::string info;
      { std::lock_guard l(g_lock); if (auto it = g_script.info.find(i); it != g_script.info.end()) info = it->second; }
      out += '\t' + hex((u64)DbgScriptGetLineType(i)) + '\t' + (DbgScriptBpGet(i) ? '1' : '0') + '\t' + escape(info) + '\t' + escape(lines[(size_t)i - 1]);
    }
    return true;
  }
  if (c == "betik-yukle") {
    DbgScriptLoad(arg(0).c_str());
    std::lock_guard l(g_lock);
    if (g_script.lines.empty()) out = g_script.error.empty() ? "betik okunamadı" : g_script.error, ok = false;
    return true;
  }
  if (c == "betik-kapat") return DbgScriptUnload(), true;
  if (c == "betik-yurut" || c == "betik-adim") {  // durana dek döner; durdurma isteği öteki iş parçacığından gelir
    {
      std::lock_guard l(g_lock);
      if (g_script.lines.empty()) return out = "yüklü betik yok", ok = false, true;
      if (g_script.running) return out = "betik zaten çalışıyor", ok = false, true;
      g_script.error.clear(), g_script.said.clear();
    }
    running(true);
    c == "betik-adim" ? DbgScriptStep() : DbgScriptRun((int)num(0));
    DbgScriptCmdExec("nop");  // sıraya girer: önceki bitmeden dönmez
    running(false);
    std::lock_guard l(g_lock);
    if (!g_script.error.empty()) out = g_script.error, ok = false;
    return true;
  }
  if (c == "betik-dur") return answer(false, ""), DbgScriptAbort(), true;
  if (c == "betik-nokta") return ok = DbgScriptBpToggle((int)num(0)), true;
  if (c == "betik-yer") return DbgScriptSetIp((int)num(0)), true;

  // Bir modülün sembolleri
  if (c == "semboller") {  // taban, süzgeç, en çok: uyan sayısı, sonra adres tür sıra ad
    if (!alive()) return true;
    struct Take { std::string want, *out; size_t n = 0, most = 0; } t{lower(arg(1)), nullptr, 0, (size_t)num(2)};
    std::string rows;
    t.out = &rows;
    DbgSymbolEnum((duint)num(0), [](const SYMBOLPTR* p, void* u) {
      Take& t = *(Take*)u;
      SYMBOLINFO s{};
      DbgGetSymbolInfo(p, &s);
      const std::string plain = s.undecoratedSymbol && *s.undecoratedSymbol ? s.undecoratedSymbol : "", raw = s.decoratedSymbol ? s.decoratedSymbol : "";
      if (t.want.empty() || hasText(plain, t.want) || hasText(raw, t.want))
        if (t.n++ < t.most) *t.out += '\t' + hex(s.addr) + ' ' + hex((u64)s.type) + ' ' + hex(s.ordinal) + ' ' + escape(plain.empty() ? raw : plain);
      if (s.freeDecorated) BridgeFree(s.decoratedSymbol);
      if (s.freeUndecorated) BridgeFree(s.undecoratedSymbol);
      return true;
    }, &t);
    out = hex(t.n) + rows;
    return true;
  }

  // Tutamaçlar, pencereler, yığın bellekler, bağlantılar
  if (c == "tutamaclar") {
    if (!alive()) return true;
    BridgeList<HANDLEINFO> v;
    if (!DbgFunctions()->EnumHandles(&v)) return true;
    for (int i = 0; i < v.Count(); i++) {
      char name[MAX_STRING_SIZE] = "", kind[MAX_STRING_SIZE] = "";
      DbgFunctions()->GetHandleName(v[i].Handle, name, sizeof name, kind, sizeof kind);
      out += hex(v[i].Handle) + ' ' + hex(v[i].GrantedAccess) + ' ' + (kind[0] ? escape(kind) : "?") + '\t' + escape(name) + '\t';
    }
    return true;
  }
  if (c == "tutamac-kapat") return alive() && (ok = DbgCmdExecDirect(("handleclose " + hex(num(0))).c_str())), true;
  if (c == "pencereler") {
    if (!alive()) return true;
    BridgeList<WINDOW_INFO> v;
    if (!DbgFunctions()->EnumWindows(&v)) return true;
    for (int i = 0; i < v.Count(); i++) {
      const WINDOW_INFO& w = v[i];
      out += hex(w.handle) + ' ' + hex(w.parent) + ' ' + hex(w.threadId) + ' ' + hex(w.style) + ' ' + hex(w.wndProc) + ' ' + (w.enabled ? '1' : '0') + ' ' + std::to_string(w.position.right - w.position.left) + 'x' + std::to_string(w.position.bottom - w.position.top) + '\t' + escape(w.windowClass) + '\t' + escape(w.windowTitle) + '\t';
    }
    return true;
  }
  if (c == "baglantilar") {
    if (!alive()) return true;
    BridgeList<TCPCONNECTIONINFO> v;
    if (!DbgFunctions()->EnumTcpConnections(&v)) return true;
    for (int i = 0; i < v.Count(); i++) out += std::string(v[i].LocalAddress) + ' ' + std::to_string(v[i].LocalPort) + ' ' + v[i].RemoteAddress + ' ' + std::to_string(v[i].RemotePort) + ' ' + escape(v[i].StateText) + '\t';
    return true;
  }
  if (c == "seh") {
    if (!alive()) return true;
    DBGSEHCHAIN s{};
    DbgFunctions()->GetSEHChain(&s);
    for (duint i = 0; i < s.total; i++) out += hex(s.records[i].addr) + ' ' + hex(s.records[i].handler) + '\t';
    if (s.records) BridgeFree(s.records);
    return true;
  }

  // İz kaydı: motor yürüttüğü her komutu, yazmaçları ve belleğiyle dosyaya yazar
  if (c == "iz-basla") {
    if (!alive()) return true;
    std::vector<char> b(arg(0).size() * 4 + 16);
    const std::string path = DbgFunctions()->CommandEscape(arg(0).c_str(), b.data(), b.size()) ? b.data() : arg(0);
    g_trace = ok = DbgCmdExecDirect(("StartTraceRecording \"" + path + "\"").c_str());
    if (!ok) out = "iz dosyası açılamadı";
    return true;
  }
  if (c == "iz-dur") return g_trace = false, DbgCmdExecDirect("StopTraceRecording"), true;
  return false;
}

}  // namespace pencere
