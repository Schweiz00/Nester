// Neşter arayüzü - renkler, yazı tipleri, simgeler ve ortak parçalar
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"

namespace ui {

// ---------------------------------------------------------------- renkler

struct Palette {
  bool dark = true;
  // Yüzeyler
  ImU32 bg, panel, field, key, border, hover, select, text, dim, off;
  ImU32 accent, onAccent, good, note, warn, bad;
  // Kod
  ImU32 keyword, type, number, string, comment, remark, func, global, var, label, member, reg, mnem, branch, call, import;
  ImU32 lineCur, pick, same, patched;
};
extern Palette C;
void theme(bool dark);
ImU32 mix(ImU32 a, ImU32 b, float t);
ImU32 alpha(ImU32 c, float a);
ImVec4 vec(ImU32 c);

// ---------------------------------------------------------------- ölçü ve yazı

extern float scale;               // ekran ölçeği x kullanıcının seçtiği ölçek
inline float px(float v) { return (float)(int)(v * scale + 0.5f); }
inline float px(int v) { return px((float)v); }
inline constexpr float kPi = 3.14159265f;

struct Fonts {
  ImFont *text = nullptr, *bold = nullptr, *mono = nullptr;
};
extern Fonts F;
extern float textSize, codeSize;  // ölçeksiz

void init();                      // yazı tipleri; bir kez
void apply(float newScale);       // ölçek ya da tema değişince ImGui biçemini yeniler

enum class Face { Text, Bold, Mono };
struct Use {  // kapsam boyunca yazı tipi; aynı kapsamda açılan pencere kapanacaksa önce done()
  Use(Face f, float size = 0);
  ~Use() { done(); }
  void done();

 private:
  bool on_ = true;
};
float width(std::string_view s, Face f = Face::Text, float size = 0);  // piksel
void text(ImDrawList* d, ImVec2 at, ImU32 c, std::string_view s, Face f = Face::Text, float size = 0);
// Sığmazsa sonuna "..." koyar
void textClip(ImDrawList* d, ImVec2 at, float w, ImU32 c, std::string_view s, Face f = Face::Text, float size = 0);
float lineOf(Face f, float size = 0);  // satır yüksekliği

// Sabit genişlikli yazı
float cellW();  // bir karakterin eni
size_t fitting(std::string_view s, float w, Face f = Face::Text, float size = 0);  // w'ye sığan baştaki baytların sayısı
int cells(std::string_view s);                     // kaç hücre
size_t byteAt(std::string_view s, int cell);       // hücrenin baytı
std::string_view wordAt(std::string_view s, size_t byte, size_t& pos);

// ---------------------------------------------------------------- simgeler

enum class Ico {
  None, Home, Panel, Down, Right, Up, Left, Bug, Doc, Code, Braces, Graph, Pencil, Binary, Text, Plug, Cube, Shield, Compare, Layers, Search, Gear, Folder, Save, Close, Plus, Check, Copy, Play, Pause, Stop,
  StepOver, StepInto, StepOut, Back, Forward, Filter, Clock, Export, Refresh, Trash, Lock, Globe, Func, Split, Chip, Spark, Dot, Link, Eye, Undo, Redo, Flag, Memory, Warning, Info, More, Target, Send,
};
void icon(ImDrawList* d, Ico i, ImVec2 center, float size, ImU32 c, float thick = 1.6f);

// ---------------------------------------------------------------- parçalar

// Soldaki listenin satırı
bool navItem(const char* id, Ico i, const char* label, bool selected, bool enabled, const char* badge = nullptr, float indent = 0);
extern float navGap;  // satırların arası; ölçeksiz
bool navGroup(const char* id, const char* label, bool& open);
bool iconButton(const char* id, Ico i, const char* tip, bool enabled = true, bool on = false, float size = 28);
enum class Look { Plain, Outline, Primary, Danger };
bool button(const char* label, Look l = Look::Outline, Ico i = Ico::None, float w = 0, bool enabled = true);
// Bölünmüş seçenek düğmesi; seçilen değişirse true
bool segmented(const char* id, int& at, std::initializer_list<const char*> items);
bool toggle(const char* label, bool& v, const char* tip = nullptr);
void keyCap(const char* k);
void hint(const char* key, const char* what);          // [F5] devam et
void chip(const char* s, ImU32 c, const char* tip = nullptr);
bool chipButton(const char* s, ImU32 c, const char* tip = nullptr);
void caption(const char* s);                            // BÜYÜK HARFLİ küçük başlık
void title(const char* s);
void dimText(const char* s, bool wrap = false);
void tip(const char* s);
bool beginMenu(const char* id);  // sağ tık menüsü; true dönerse endMenu() çağrılmalı
void endMenu();
std::string shown(std::string_view s);  // satır sonu gibi görünmeyen harfleri yazıya çevirir                                // son öğe için ipucu
void line();                                            // yatay ayraç
void gap(float h);
bool search(const char* id, const char* hint, std::string& s, float w, bool focus = false);
bool input(const char* id, const char* hint, std::string& s, float w, Face f = Face::Text, int flags = 0);
bool message(const char* id, const char* hint, std::string& s, ImVec2 size, bool focus = false);  // ene göre kırılan çok satırlı yazı; Enter: true, Shift+Enter: yeni satır
float messageHeight(const std::string& s, float w);                                              // yazının sığacağı yükseklik
bool editor(const char* id, std::string& s, ImVec2 size);  // çok satırlı metin, sabit genişlikli yazı
bool beginCard(const char* id, ImVec2 size, float pad = 16, int childFlags = 0);
void endCard();
void bar(ImVec2 size, float v, ImU32 c);                // ilerleme çubuğu
void spinner(ImDrawList* d, ImVec2 center, float r, ImU32 c);
// İki sütunlu bilgi satırı; tıklanınca değer kopyalanır
void field(const char* name, const std::string& value, float nameW, bool mono = false, ImU32 c = 0);
void emptyState(Ico i, const char* head, const char* body);  // sayfanın ortasına

// Sürüklenebilir dikey ayraç: soldaki alanın enini değiştirir (işaret -1: sağdakinin)
void splitter(const char* id, float& w, float lo, float hi, int sign = 1);

// Kendi kaydırma çubuğumuz: satır numarasıyla çalışır, milyonlarca satırda da kesindir
bool scrollBar(const char* id, ImVec2 at, ImVec2 size, double& top, double total, double page);

// ---------------------------------------------------------------- tablo

struct Cell {
  std::string text;
  ImU32 color = 0;       // 0: varsayılan
  bool mono = false;
  Ico ico = Ico::None;
};
struct Column {
  const char* name;
  float w;               // > 0: ölçeksiz piksel; < 0: kalan yeri bu oranla paylaşır
  bool desc = false;     // başlığa ilk tıklamada büyükten küçüğe
};
// Sıralanabilen, sanal kaydırmalı tablo. Satırların sırası sahibindedir: sortChanged olunca o dizer.
class Grid {
 public:
  struct Event {
    int clicked = -1, doubled = -1, context = -1, hovered = -1;
  };
  Event draw(const char* id, ImVec2 size, const std::vector<Column>& cols, size_t n, const std::function<Cell(size_t, int)>& cell);
  int sel = -1;                 // seçili satır
  int sort = 0;                 // sıralanan sütun
  bool desc = false, sortChanged = false;
  void reveal(int row) { sel = row, show_ = row; }
  void reset() { sel = -1, show_ = 0; }

 private:
  int show_ = -1;
};

// ---------------------------------------------------------------- satır görünümü

// Renkli metin parçası
struct Span {
  uint32_t pos = 0, len = 0;
  ImU32 color = 0;
  int kind = 0;       // sahibinin anlamlandırdığı tür
  uint64_t ref = 0;   // gösterdiği adres ya da değer
  int var = -1;
  uint64_t at = 0;
};
struct Row {
  std::string text;
  std::vector<Span> spans;
  uint64_t va = 0;
  ImU32 back = 0;     // satırın arka planı (0: yok)
  std::vector<std::pair<uint32_t, uint32_t>> marks;  // zemini boyanan parçalar: başlangıç, boy
  ImU32 markColor = 0;
};

// Satırlardan oluşan, seçilebilen, sanal kaydırmalı kod görünümü
class LineView {
 public:
  struct Source {
    size_t count = 0;
    std::function<const Row&(size_t)> row;          // aynı karede birkaç kez sorulabilir
    float gutter = 0;                               // solda ayrılan yer (piksel)
    std::function<void(ImDrawList*, size_t, ImVec2, float)> paintGutter;  // satır, sol üst köşe, yükseklik
    std::function<void(ImDrawList*, ImVec2, ImVec2, double, float)> paintOver;  // bütün alan: köşeler, ilk satır, satır yüksekliği
  };
  struct Event {
    bool clicked = false, doubled = false, context = false, moved = false, enter = false;
    bool hovering = false;   // fare bir parçanın üstünde
    size_t line = 0;         // olayın satırı
    size_t byte = 0;         // satırdaki yeri
    const Span* span = nullptr;  // altındaki parça (yalnız bu karede geçerli)
    ImVec2 pos;              // ekrandaki yeri
  };
  Event draw(const char* id, ImVec2 size, const Source& s);

  void reveal(size_t line, bool center = true);  // görünür yap ve imleci götür
  void openAt(size_t line);  // satırı en üste, kaydırmadan
  void place(double top, size_t line) { top_ = top, goal_ = -1, cur_ = line, anchor_ = SIZE_MAX; }
  void reset() { top_ = 0, cur_ = 0, left_ = 0, anchor_ = SIZE_MAX, goal_ = -1, word_.clear(); }
  size_t cursor() const { return cur_; }
  double top() const { return top_; }
  void setTop(double t) { goal_ = -1, top_ = t; }
  double page() const { return page_; }
  bool focused() const { return focused_; }
  void focus() { wantFocus_ = true; }
  // Üstünde durulan ad: görünümde aynı olanlar işaretlenir
  std::string word_;
  bool hasSelection() const { return anchor_ != SIZE_MAX && (anchor_ != head_ || aByte_ != hByte_); }
  void selectAll(size_t count) { anchor_ = 0, aByte_ = 0, head_ = count ? count - 1 : 0, hByte_ = SIZE_MAX; }
  std::string selection(const Source& s) const;
  std::pair<size_t, size_t> range() const { return hasSelection() ? std::pair(std::min(anchor_, head_), std::max(anchor_, head_)) : std::pair(cur_, cur_); }

 private:
  double top_ = 0, goal_ = -1, page_ = 1;
  size_t cur_ = 0, anchor_ = SIZE_MAX, head_ = 0, aByte_ = 0, hByte_ = 0;
  float left_ = 0, widest_ = 0;
  bool drag_ = false, focused_ = false, wantFocus_ = false;
  size_t down_ = SIZE_MAX;
};

}  // namespace ui
