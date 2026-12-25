#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include "platform.h"

#include "imgui_internal.h"

namespace ui {

Palette C;
Fonts F;
float scale = 1, textSize = 17, codeSize = 16;

// ---------------------------------------------------------------- renkler

namespace {
constexpr ImU32 rgb(unsigned v, unsigned a = 255) { return IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, a); }
}  // namespace

ImU32 mix(ImU32 a, ImU32 b, float t) {
  ImU32 r = 0;
  for (int s = 0; s < 32; s += 8) {
    const float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
    r |= (ImU32)(x + (y - x) * t + 0.5f) << s;
  }
  return r;
}
ImU32 alpha(ImU32 c, float a) { return (c & ~IM_COL32_A_MASK) | ((ImU32)((float)(c >> 24) * a + 0.5f) << 24); }
ImVec4 vec(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

void theme(bool dark) {
  C.dark = dark;
  if (dark) {
    C.bg = rgb(0x1A1A1A), C.panel = rgb(0x212121), C.field = rgb(0x1A1A1A), C.key = rgb(0x262626), C.border = rgb(0x383838), C.hover = rgb(0x2A2A2A), C.select = rgb(0x383838);
    C.text = rgb(0xEBEBEB), C.dim = rgb(0xA6A6A6), C.off = rgb(0x6E6E6E);
    C.accent = rgb(0x4C9DF3), C.onAccent = rgb(0xFFFFFF), C.good = rgb(0x5DBB7B), C.note = rgb(0x6FA8DC), C.warn = rgb(0xE0A84E), C.bad = rgb(0xE5675E);
    C.keyword = rgb(0xC792EA), C.type = rgb(0x5CC5B0), C.number = rgb(0xD9A36A), C.string = rgb(0xA3C57D), C.comment = rgb(0x7D8590), C.remark = rgb(0x8FA876), C.func = rgb(0xE5C07B), C.global = rgb(0x7CC4E8), C.var = rgb(0xD6D6D6),
    C.label = rgb(0xD08BA5), C.member = rgb(0x9DBFE0), C.reg = rgb(0x9FC3E6), C.mnem = rgb(0x86B4F0), C.branch = rgb(0xE59A70), C.call = rgb(0xE5C07B), C.import = rgb(0xD694DB);
    C.lineCur = rgb(0xFFFFFF, 14), C.pick = rgb(0x4C9DF3, 80), C.same = rgb(0xE5C07B, 46), C.patched = rgb(0xE0A84E, 40);
  } else {
    C.bg = rgb(0xFAFAFA), C.panel = rgb(0xFFFFFF), C.field = rgb(0xFFFFFF), C.key = rgb(0xF0F0F0), C.border = rgb(0xDADADA), C.hover = rgb(0xEFEFEF), C.select = rgb(0xE3E3E3);
    C.text = rgb(0x1C1C1C), C.dim = rgb(0x5E5E5E), C.off = rgb(0x9C9C9C);
    C.accent = rgb(0x1F6FD0), C.onAccent = rgb(0xFFFFFF), C.good = rgb(0x2B8A4B), C.note = rgb(0x2F6FAE), C.warn = rgb(0xA86A00), C.bad = rgb(0xC23B32);
    C.keyword = rgb(0x8A3FBF), C.type = rgb(0x0E7C6B), C.number = rgb(0xA35A00), C.string = rgb(0x3F7A1C), C.comment = rgb(0x7A828C), C.remark = rgb(0x5C7A36), C.func = rgb(0x8A5A00), C.global = rgb(0x0B6E99), C.var = rgb(0x262626),
    C.label = rgb(0xA0386A), C.member = rgb(0x2B5F96), C.reg = rgb(0x2B5F96), C.mnem = rgb(0x1F5FBF), C.branch = rgb(0xB2521C), C.call = rgb(0x8A5A00), C.import = rgb(0x93359B);
    C.lineCur = rgb(0x000000, 12), C.pick = rgb(0x1F6FD0, 60), C.same = rgb(0xE0A000, 60), C.patched = rgb(0xE0A000, 50);
  }
}

// ---------------------------------------------------------------- yazı

void init() {
  ImFontAtlas* a = ImGui::GetIO().Fonts;
  wchar_t win[300]{};
  size_t n = 0;
  _wgetenv_s(&n, win, 300, L"WINDIR");
  const std::filesystem::path dir = std::filesystem::path(n ? win : L"C:\\Windows") / L"Fonts";
  auto add = [&](std::initializer_list<const char*> names, bool mono) -> ImFont* {
    for (const char* f : names) {
      std::error_code ec;
      if (!std::filesystem::exists(dir / f, ec)) continue;
      ImFontConfig c;
      c.PixelSnapH = mono;  // sabit genişlikli yazıda her harf tam piksele otursun
      if (ImFont* r = a->AddFontFromFileTTF((dir / f).string().c_str(), 0, &c)) return r;
    }
    return a->AddFontDefault();
  };
  F.text = add({"segoeui.ttf", "tahoma.ttf", "arial.ttf"}, false);
  F.bold = add({"seguisb.ttf", "segoeuib.ttf", "tahomabd.ttf"}, false);
  F.mono = add({"CascadiaMono.ttf", "consola.ttf", "cour.ttf"}, true);
}

void apply(float s) {
  scale = s;
  ImGuiStyle st;
  st.FontSizeBase = textSize, st.FontScaleDpi = s, st.FontScaleMain = 1;
  st.WindowPadding = {12, 12}, st.FramePadding = {10, 6}, st.ItemSpacing = {8, 6}, st.ItemInnerSpacing = {6, 4}, st.CellPadding = {8, 4};
  st.WindowRounding = 8, st.ChildRounding = 0, st.PopupRounding = 8, st.FrameRounding = 6, st.GrabRounding = 4, st.ScrollbarRounding = 6, st.TabRounding = 6;
  st.WindowBorderSize = 1, st.PopupBorderSize = 1, st.FrameBorderSize = 1, st.ChildBorderSize = 1;
  st.ScrollbarSize = 12, st.ScrollbarPadding = 3, st.GrabMinSize = 24, st.IndentSpacing = 16;
  st.SelectableRounding = 4, st.MenuItemRounding = 4, st.WindowTitleAlign = {0, 0.5f};
  st.HoverDelayNormal = 0.45f, st.HoverStationaryDelay = 0.12f;
  st.DisabledAlpha = 0.45f;
  auto set = [&](int i, ImU32 c) { st.Colors[i] = vec(c); };
  set(ImGuiCol_Text, C.text), set(ImGuiCol_TextDisabled, C.off), set(ImGuiCol_WindowBg, C.bg), set(ImGuiCol_ChildBg, 0), set(ImGuiCol_PopupBg, C.panel), set(ImGuiCol_Border, C.border), set(ImGuiCol_BorderShadow, 0);
  set(ImGuiCol_FrameBg, C.field), set(ImGuiCol_FrameBgHovered, C.field), set(ImGuiCol_FrameBgActive, C.field);
  set(ImGuiCol_TitleBg, C.panel), set(ImGuiCol_TitleBgActive, C.panel), set(ImGuiCol_TitleBgCollapsed, C.panel), set(ImGuiCol_MenuBarBg, C.panel);
  set(ImGuiCol_ScrollbarBg, 0), set(ImGuiCol_ScrollbarGrab, alpha(C.dim, 0.35f)), set(ImGuiCol_ScrollbarGrabHovered, alpha(C.dim, 0.55f)), set(ImGuiCol_ScrollbarGrabActive, alpha(C.dim, 0.75f));
  set(ImGuiCol_CheckMark, C.text), set(ImGuiCol_SliderGrab, C.dim), set(ImGuiCol_SliderGrabActive, C.text);
  set(ImGuiCol_Button, C.panel), set(ImGuiCol_ButtonHovered, C.hover), set(ImGuiCol_ButtonActive, C.select);
  set(ImGuiCol_Header, C.select), set(ImGuiCol_HeaderHovered, C.hover), set(ImGuiCol_HeaderActive, C.select);
  set(ImGuiCol_Separator, C.border), set(ImGuiCol_SeparatorHovered, C.dim), set(ImGuiCol_SeparatorActive, C.accent);
  set(ImGuiCol_ResizeGrip, 0), set(ImGuiCol_ResizeGripHovered, C.border), set(ImGuiCol_ResizeGripActive, C.dim);
  set(ImGuiCol_InputTextCursor, C.text), set(ImGuiCol_TextSelectedBg, C.pick), set(ImGuiCol_TextLink, C.accent);
  set(ImGuiCol_Tab, 0), set(ImGuiCol_TabHovered, C.hover), set(ImGuiCol_TabSelected, C.select), set(ImGuiCol_TabSelectedOverline, 0);
  set(ImGuiCol_TableHeaderBg, C.bg), set(ImGuiCol_TableBorderStrong, C.border), set(ImGuiCol_TableBorderLight, C.border), set(ImGuiCol_TableRowBg, 0), set(ImGuiCol_TableRowBgAlt, 0);
  set(ImGuiCol_NavCursor, C.accent), set(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, C.dark ? 120 : 70)), set(ImGuiCol_DragDropTarget, C.accent);
  st.ScaleAllSizes(s);
  ImGui::GetStyle() = st;
  if (C.dark) plat::setCaption(0x1A1A1A, 0xEBEBEB, 0x383838, true);
  else plat::setCaption(0xFAFAFA, 0x1C1C1C, 0xDADADA, false);
}

namespace {
ImFont* font(Face f) { return f == Face::Mono ? F.mono : f == Face::Bold ? F.bold : F.text; }
float sizeOf(Face f, float size) { return (size > 0 ? size : f == Face::Mono ? codeSize : textSize) * scale; }
}  // namespace

Use::Use(Face f, float size) { ImGui::PushFont(font(f), size > 0 ? size : f == Face::Mono ? codeSize : textSize); }
void Use::done() {
  if (on_) ImGui::PopFont();
  on_ = false;
}
float width(std::string_view s, Face f, float size) { return s.empty() ? 0 : font(f)->CalcTextSizeA(sizeOf(f, size), FLT_MAX, 0, s.data(), s.data() + s.size()).x; }
void text(ImDrawList* d, ImVec2 at, ImU32 c, std::string_view s, Face f, float size) {
  if (!s.empty()) d->AddText(font(f), sizeOf(f, size), {std::floor(at.x), std::floor(at.y)}, c, s.data(), s.data() + s.size());
}
void textClip(ImDrawList* d, ImVec2 at, float w, ImU32 c, std::string_view s, Face f, float size) {
  if (s.empty() || w <= 0) return;
  // Çok uzun metinleri baştan ölçmeye gerek yok
  if (s.size() > 1200) {
    size_t n = 1200;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s = s.substr(0, n);
  }
  if (width(s, f, size) <= w) return text(d, at, c, s, f, size);
  const float dots = width("...", f, size);
  const char* rest = nullptr;
  const float used = font(f)->CalcTextSizeA(sizeOf(f, size), std::max(1.0f, w - dots), 0, s.data(), s.data() + s.size(), &rest).x;
  const size_t n = rest ? (size_t)(rest - s.data()) : 0;
  text(d, at, c, s.substr(0, n), f, size);
  text(d, {at.x + (n ? used : 0), at.y}, c, "...", f, size);
}
float lineOf(Face f, float size) { return sizeOf(f, size); }
size_t fitting(std::string_view s, float w, Face f, float size) {
  if (s.empty() || w <= 0) return 0;
  const char* rest = nullptr;
  font(f)->CalcTextSizeA(sizeOf(f, size), w, 0, s.data(), s.data() + s.size(), &rest);
  return rest ? (size_t)(rest - s.data()) : s.size();
}

float cellW() {
  static float w = 0, at = 0;
  const float z = codeSize * scale;
  if (at != z) {
    char buf[101];
    memset(buf, '0', 100), buf[100] = 0;
    w = F.mono->CalcTextSizeA(z, FLT_MAX, 0, buf, buf + 100).x / 100, at = z;
  }
  return w;
}

namespace {
int decode(std::string_view s, size_t i, unsigned& c) {
  const unsigned char a = (unsigned char)s[i];
  const int n = a < 0x80 ? 1 : a >= 0xF0 ? 4 : a >= 0xE0 ? 3 : a >= 0xC0 ? 2 : 1;
  if (i + (size_t)n > s.size()) return c = 0xFFFD, 1;
  c = n == 1 ? a : n == 2 ? a & 31u : n == 3 ? a & 15u : a & 7u;
  for (int k = 1; k < n; k++) c = (c << 6) | ((unsigned char)s[i + (size_t)k] & 63u);
  return n;
}
// Çince, Japonca, Korece harfler iki hücre kaplar
int wide(unsigned c) { return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0x1F300 && c <= 0x1FAFF) ? 2 : 1; }
}  // namespace

int cells(std::string_view s) {
  int n = 0;
  unsigned c = 0;
  for (size_t i = 0; i < s.size();) i += (size_t)decode(s, i, c), n += wide(c);
  return n;
}
size_t byteAt(std::string_view s, int cell) {
  int n = 0;
  unsigned c = 0;
  for (size_t i = 0; i < s.size();) {
    const int k = decode(s, i, c);
    n += wide(c);
    if (n > cell) return i;
    i += (size_t)k;
  }
  return s.size();
}
std::string_view wordAt(std::string_view s, size_t b, size_t& pos) {
  auto in = [&](size_t i) {
    const unsigned char c = (unsigned char)s[i];
    return std::isalnum(c) || c == '_' || c == '$' || c == '~' || c >= 0x80;
  };
  if (b >= s.size() || !in(b)) return {};
  size_t a = b, e = b;
  while (a && in(a - 1)) a--;
  while (e < s.size() && in(e)) e++;
  // "Sinif::metot" tek ad sayılır
  while (a >= 3 && s[a - 1] == ':' && s[a - 2] == ':' && in(a - 3)) {
    a -= 2;
    while (a && in(a - 1)) a--;
  }
  while (e + 2 < s.size() && s[e] == ':' && s[e + 1] == ':' && in(e + 2)) {
    e += 2;
    while (e < s.size() && in(e)) e++;
  }
  pos = a;
  return s.substr(a, e - a);
}

// ---------------------------------------------------------------- simgeler

namespace {
// 24x24'lük ızgarada küçük bir çizim dili:
//   M x y  başla    L x y  çizgi    C x1 y1 x2 y2 x y  eğri    Z  kapat    O x y r  daire    A x y r a b  yay (derece)
//   R x y w h r  köşeleri yuvarlak dikdörtgen    D x y r  dolu nokta    F  buraya kadarki yolu doldur
const char* path(Ico i) {
  switch (i) {
    case Ico::Home: return "M 4 10.6 L 12 4 L 20 10.6 L 20 20 L 4 20 Z M 9.5 20 L 9.5 14 L 14.5 14 L 14.5 20";
    case Ico::Panel: return "R 3.5 4 17 16 2.2 M 9.5 4 L 9.5 20";
    case Ico::Down: return "M 7 9.7 L 12 14.7 L 17 9.7";
    case Ico::Up: return "M 7 14.3 L 12 9.3 L 17 14.3";
    case Ico::Right: return "M 9.7 7 L 14.7 12 L 9.7 17";
    case Ico::Left: return "M 14.3 7 L 9.3 12 L 14.3 17";
    case Ico::Bug: return "R 8 8 8 11.5 4 M 12 9 L 12 19 M 9 8 C 9 4.6 15 4.6 15 8 M 8 11.3 L 4.5 9.6 M 8 14 L 4 14 M 8 16.6 L 5 18.8 M 16 11.3 L 19.5 9.6 M 16 14 L 20 14 M 16 16.6 L 19 18.8 M 9.7 5.7 L 8.2 3.8 M 14.3 5.7 L 15.8 3.8";
    case Ico::Doc: return "M 6 3.5 L 14 3.5 L 19 8.5 L 19 20.5 L 6 20.5 Z M 14 3.5 L 14 8.5 L 19 8.5 M 9 12.5 L 16 12.5 M 9 16 L 14 16";
    case Ico::Code: return "M 8 7.5 L 3.5 12 L 8 16.5 M 16 7.5 L 20.5 12 L 16 16.5 M 13.5 5.5 L 10.5 18.5";
    case Ico::Braces: return "M 9.5 4.5 C 6.8 4.5 7.3 7 7.3 9 C 7.3 10.6 6.7 11.6 5.2 12 C 6.7 12.4 7.3 13.4 7.3 15 C 7.3 17 6.8 19.5 9.5 19.5 M 14.5 4.5 C 17.2 4.5 16.7 7 16.7 9 C 16.7 10.6 17.3 11.6 18.8 12 C 17.3 12.4 16.7 13.4 16.7 15 C 16.7 17 17.2 19.5 14.5 19.5";
    case Ico::Graph: return "R 9 3.5 6 5 1.2 R 3.5 15.5 6 5 1.2 R 14.5 15.5 6 5 1.2 M 12 8.5 L 12 12 M 6.5 15.5 L 6.5 12 L 17.5 12 L 17.5 15.5";
    case Ico::Pencil: return "M 4 20 L 5 16 L 16 5 C 16.9 4.1 18.1 4.1 19 5 C 19.9 5.9 19.9 7.1 19 8 L 8 19 Z M 14.2 6.8 L 17.2 9.8";
    case Ico::Binary: return "R 5 4 5 6.8 2.5 M 14.3 5.3 L 16.3 4 L 16.3 10.8 M 6 14.5 L 8 13.2 L 8 20 R 13.5 13.2 5 6.8 2.5";
    case Ico::Text: return "M 5 7.5 L 5 5 L 19 5 L 19 7.5 M 12 5 L 12 19 M 9 19 L 15 19";
    case Ico::Plug: return "M 9 3.5 L 9 8 M 15 3.5 L 15 8 M 6 8 L 18 8 L 18 11 C 18 14.6 15.5 16.5 12 16.5 C 8.5 16.5 6 14.6 6 11 Z M 12 16.5 L 12 20.5";
    case Ico::Cube: return "M 12 3 L 20 7.3 L 20 16.7 L 12 21 L 4 16.7 L 4 7.3 Z M 4 7.3 L 12 11.7 L 20 7.3 M 12 11.7 L 12 21";
    case Ico::Shield: return "M 12 3 L 19.5 6 L 19.5 11.5 C 19.5 16 16.5 19.3 12 21 C 7.5 19.3 4.5 16 4.5 11.5 L 4.5 6 Z M 12 8 L 12 12.6 D 12 15.8 0.6";
    case Ico::Compare: return "O 6 6 2.3 O 18 18 2.3 M 6 8.3 L 6 16.5 C 6 17.8 6.7 18.5 8 18.5 L 11.5 18.5 M 18 15.7 L 18 7.5 C 18 6.2 17.3 5.5 16 5.5 L 12.5 5.5 M 9 16 L 11.5 18.5 L 9 21 M 15 3 L 12.5 5.5 L 15 8";
    case Ico::Layers: return "M 12 3.5 L 20.5 8 L 12 12.5 L 3.5 8 Z M 3.5 12 L 12 16.5 L 20.5 12 M 3.5 16 L 12 20.5 L 20.5 16";
    case Ico::Search: return "O 11 11 6.5 M 15.8 15.8 L 20.5 20.5";
    case Ico::Folder: return "M 3.5 19 L 3.5 5.5 L 9 5.5 L 11 8 L 20.5 8 L 20.5 19 Z";
    case Ico::Save: return "M 4 4 L 16.5 4 L 20 7.5 L 20 20 L 4 20 Z M 8 4 L 8 9 L 15 9 L 15 4 M 7.5 20 L 7.5 13 L 16.5 13 L 16.5 20";
    case Ico::Close: return "M 6.5 6.5 L 17.5 17.5 M 17.5 6.5 L 6.5 17.5";
    case Ico::Plus: return "M 12 5 L 12 19 M 5 12 L 19 12";
    case Ico::Check: return "M 5 12.5 L 10 17.5 L 19.5 7";
    case Ico::Copy: return "R 8.5 8.5 12 12 2 M 15.5 8.5 L 15.5 5.5 C 15.5 4.2 14.8 3.5 13.5 3.5 L 5.5 3.5 C 4.2 3.5 3.5 4.2 3.5 5.5 L 3.5 13.5 C 3.5 14.8 4.2 15.5 5.5 15.5 L 8.5 15.5";
    case Ico::Play: return "M 7.5 4.5 L 19 12 L 7.5 19.5 Z";
    case Ico::Pause: return "M 8.5 5 L 8.5 19 M 15.5 5 L 15.5 19";
    case Ico::Stop: return "R 6 6 12 12 1.8";
    case Ico::StepOver: return "O 12 18 1.8 M 4.5 13 C 5.5 8.3 8.7 6 12 6 C 15.5 6 18.3 8.2 19.2 12 M 20.6 7.3 L 19.3 12.2 L 14.6 10.8";
    case Ico::StepInto: return "M 12 3.5 L 12 14 M 7.5 9.8 L 12 14.3 L 16.5 9.8 O 12 19 1.8";
    case Ico::StepOut: return "M 12 14.5 L 12 3.8 M 7.5 8.2 L 12 3.7 L 16.5 8.2 O 12 19 1.8";
    case Ico::Back: return "M 20 12 L 4.5 12 M 11 5.5 L 4.5 12 L 11 18.5";
    case Ico::Forward: return "M 4 12 L 19.5 12 M 13 5.5 L 19.5 12 L 13 18.5";
    case Ico::Filter: return "M 4 5 L 20 5 L 14 12.5 L 14 19 L 10 17 L 10 12.5 Z";
    case Ico::Clock: return "O 12 12 8.5 M 12 7 L 12 12 L 15.5 14";
    case Ico::Export: return "M 12 4 L 12 15 M 7.5 10.8 L 12 15.3 L 16.5 10.8 M 4.5 15.5 L 4.5 20 L 19.5 20 L 19.5 15.5";
    case Ico::Refresh: return "A 12 12 7.5 -50 -320 M 17 2.8 L 17 6.6 L 13 6.9";
    case Ico::Trash: return "M 4.5 6.5 L 19.5 6.5 M 9 6.5 L 9 4 L 15 4 L 15 6.5 M 6.5 6.5 L 7.5 20 L 16.5 20 L 17.5 6.5 M 10.2 10 L 10.2 16.5 M 13.8 10 L 13.8 16.5";
    case Ico::Lock: return "R 5 11 14 9.5 2 M 8 11 L 8 8 C 8 2.8 16 2.8 16 8 L 16 11";
    case Ico::Globe: return "O 12 12 8.5 M 3.5 12 L 20.5 12 M 12 3.5 C 7.6 8.5 7.6 15.5 12 20.5 C 16.4 15.5 16.4 8.5 12 3.5";
    case Ico::Func: return "M 16.8 5 C 13.5 4 12.6 6.8 12 10 L 10.6 16.6 C 10 19.5 8.6 20.2 6.6 19.4 M 8.6 10.5 L 15.6 10.5";
    case Ico::Split: return "R 3.5 4.5 17 15 2 M 12 4.5 L 12 19.5";
    case Ico::Chip: return "R 6.5 6.5 11 11 1.5 R 10 10 4 4 0.5 M 9.5 3.5 L 9.5 6.5 M 14.5 3.5 L 14.5 6.5 M 9.5 17.5 L 9.5 20.5 M 14.5 17.5 L 14.5 20.5 M 3.5 9.5 L 6.5 9.5 M 3.5 14.5 L 6.5 14.5 M 17.5 9.5 L 20.5 9.5 M 17.5 14.5 L 20.5 14.5";
    case Ico::Spark: return "M 12 3.5 C 12.6 8.6 15.4 11.4 20.5 12 C 15.4 12.6 12.6 15.4 12 20.5 C 11.4 15.4 8.6 12.6 3.5 12 C 8.6 11.4 11.4 8.6 12 3.5 Z";
    case Ico::Dot: return "D 12 12 3.5";
    case Ico::Link: return "M 10 14 C 8.3 12.3 8.3 9.8 10 8.1 L 13 5.1 C 14.7 3.4 17.2 3.4 18.9 5.1 C 20.6 6.8 20.6 9.3 18.9 11 L 17.3 12.6 M 14 10 C 15.7 11.7 15.7 14.2 14 15.9 L 11 18.9 C 9.3 20.6 6.8 20.6 5.1 18.9 C 3.4 17.2 3.4 14.7 5.1 13 L 6.7 11.4";
    case Ico::Eye: return "M 3 12 C 7 5.5 17 5.5 21 12 C 17 18.5 7 18.5 3 12 Z O 12 12 2.8";
    case Ico::Undo: return "M 8.5 5 L 4.5 9 L 8.5 13 M 4.5 9 L 14 9 C 21.5 9 21.5 19 14 19 L 9.5 19";
    case Ico::Redo: return "M 15.5 5 L 19.5 9 L 15.5 13 M 19.5 9 L 10 9 C 2.5 9 2.5 19 10 19 L 14.5 19";
    case Ico::Flag: return "M 6 21 L 6 4 L 18.5 4 L 15.5 8.5 L 18.5 13 L 6 13";
    case Ico::Memory: return "R 3.5 7 17 9 1.5 M 7.5 10 L 7.5 13 M 12 10 L 12 13 M 16.5 10 L 16.5 13 M 6 16 L 6 18.5 M 10 16 L 10 18.5 M 14 16 L 14 18.5 M 18 16 L 18 18.5";
    case Ico::Warning: return "M 12 4 L 21 19.5 L 3 19.5 Z M 12 10 L 12 14.3 D 12 16.9 0.6";
    case Ico::Info: return "O 12 12 8.5 M 12 11 L 12 16.3 D 12 8 0.6";
    case Ico::More: return "D 6 12 1 D 12 12 1 D 18 12 1";
    case Ico::Target: return "O 12 12 7.5 D 12 12 1.6 M 12 2.5 L 12 6.5 M 12 17.5 L 12 21.5 M 2.5 12 L 6.5 12 M 17.5 12 L 21.5 12";
    case Ico::Send: return "M 4 11.5 L 20 4 L 13.5 20 L 11 13 Z M 11 13 L 20 4";
    default: return "";
  }
}
}  // namespace

void icon(ImDrawList* d, Ico i, ImVec2 c, float size, ImU32 col, float thick) {
  if (i == Ico::None) return;
  const float k = size * scale / 24;
  const ImVec2 o{std::floor(c.x - 12 * k) + 0.5f, std::floor(c.y - 12 * k) + 0.5f};
  const float t = std::max(1.0f, thick * k * 0.95f);
  auto P = [&](float x, float y) { return ImVec2(o.x + x * k, o.y + y * k); };
  if (i == Ico::Gear) {  // sekiz dişli çark
    d->PathClear();
    for (int n = 0; n < 8; n++) {
      const float a = (float)n * IM_PI / 4;
      const struct { float da, r; } q[] = {{-0.27f, 6.6f}, {-0.17f, 9.2f}, {0.17f, 9.2f}, {0.27f, 6.6f}};
      for (auto& v : q) d->PathLineTo(P(12 + std::cos(a + v.da) * v.r, 12 + std::sin(a + v.da) * v.r));
    }
    d->PathStroke(col, t, ImDrawFlags_Closed);
    d->AddCircle(P(12, 12), 2.8f * k, col, 0, t);
    return;
  }
  const char* s = path(i);
  auto num = [&] {
    char* e = nullptr;
    const float v = strtof(s, &e);
    s = e;
    return v;
  };
  auto flush = [&](bool closed) {
    if (d->_Path.Size > 1) d->PathStroke(col, t, closed ? ImDrawFlags_Closed : 0);
    d->PathClear();
  };
  d->PathClear();
  while (*s) {
    const char op = *s++;
    if (op == ' ') continue;
    switch (op) {
      case 'M': { flush(false); const float x = num(), y = num(); d->PathLineTo(P(x, y)); break; }
      case 'L': { const float x = num(), y = num(); d->PathLineTo(P(x, y)); break; }
      case 'C': { const float a = num(), b = num(), e = num(), f = num(), x = num(), y = num(); d->PathBezierCubicCurveTo(P(a, b), P(e, f), P(x, y)); break; }
      case 'Z': flush(true); break;
      case 'F': d->PathFillConvex(col); break;
      case 'O': { flush(false); const float x = num(), y = num(), r = num(); d->AddCircle(P(x, y), r * k, col, 0, t); break; }
      case 'D': { flush(false); const float x = num(), y = num(), r = num(); d->AddCircleFilled(P(x, y), std::max(r * k, 1.0f) + 0.3f, col); break; }
      case 'A': { flush(false); const float x = num(), y = num(), r = num(), a = num(), b = num(); d->PathArcTo(P(x, y), r * k, a * IM_PI / 180, b * IM_PI / 180, 24); break; }
      case 'R': { flush(false); const float x = num(), y = num(), w = num(), h = num(), r = num(); d->AddRect(P(x, y), P(x + w, y + h), col, r * k, t); break; }
      default: return;
    }
  }
  flush(false);
}

// ---------------------------------------------------------------- parçalar

namespace {
bool press(const char* id, ImVec2 size, bool enabled = true) {
  ImGui::BeginDisabled(!enabled);
  const bool r = ImGui::InvisibleButton(id, {std::max(1.0f, size.x), std::max(1.0f, size.y)});
  ImGui::EndDisabled();
  if (enabled && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return r && enabled;
}
}  // namespace

float navGap = 8;
bool navItem(const char* id, Ico i, const char* label, bool sel, bool enabled, const char* badge, float indent) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x, h = px(28);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(navGap)});
  const bool r = press(id, {w, h}, enabled);
  ImGui::PopStyleVar();
  const bool hov = enabled && ImGui::IsItemHovered();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (sel || hov) d->AddRectFilled(p, {p.x + w, p.y + h}, sel ? C.select : C.hover, px(9));
  const ImU32 c = !enabled ? C.off : sel ? C.text : C.dim;
  float x = p.x + px(8 + indent);
  icon(d, i, {x + px(9), p.y + h / 2}, 18, c);
  x += px(27);
  float room = p.x + w - x - px(8);
  if (badge && *badge) {
    const float bw = width(badge, Face::Text, 13);
    text(d, {p.x + w - bw - px(10), p.y + (h - lineOf(Face::Text, 13)) / 2}, sel ? C.dim : C.off, badge, Face::Text, 13);
    room -= bw + px(8);
  }
  textClip(d, {x, p.y + (h - lineOf(Face::Text, 15.5f)) / 2}, room, c, label, sel ? Face::Bold : Face::Text, 15.5f);
  return r;
}

bool navGroup(const char* id, const char* label, bool& open) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float tw = width(label, Face::Text, 15), h = px(24);
  const bool r = press(id, {tw + px(34), h});
  if (r) open = !open;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImU32 c = ImGui::IsItemHovered() ? C.text : C.dim;
  text(d, {p.x + px(8), p.y + (h - lineOf(Face::Text, 15)) / 2}, c, label, Face::Text, 15);
  icon(d, open ? Ico::Down : Ico::Right, {p.x + px(8) + tw + px(13), p.y + h / 2 + px(1)}, 15, c);
  return r;
}

bool iconButton(const char* id, Ico i, const char* t, bool enabled, bool on, float size) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float z = px(size);
  const bool r = press(id, {z, z}, enabled);
  const bool hov = enabled && ImGui::IsItemHovered();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (on || hov) d->AddRectFilled(p, {p.x + z, p.y + z}, on ? C.select : C.hover, px(6));
  icon(d, i, {p.x + z / 2, p.y + z / 2}, std::min(18.0f, size - 8), !enabled ? C.off : on || hov ? C.text : C.dim);
  if (t) tip(t);
  return r;
}

bool button(const char* label, Look l, Ico i, float w, bool enabled) {
  const char* end = ImGui::FindRenderedTextEnd(label);
  const std::string_view s(label, (size_t)(end - label));
  const Face f = l == Look::Primary ? Face::Bold : Face::Text;
  const float tw = width(s, f, 15.5f), h = px(32), iw = i == Ico::None ? 0 : px(s.empty() ? 16 : 24);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  if (w <= 0) w = tw + iw + px(24);
  const bool r = press(label, {w, h}, enabled);
  const bool hov = enabled && ImGui::IsItemHovered(), act = enabled && ImGui::IsItemActive();
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImU32 back = 0, edge = 0, c = C.text;
  switch (l) {
    case Look::Plain: back = act ? C.select : hov ? C.hover : 0; break;
    case Look::Outline: back = act ? C.select : hov ? C.hover : C.panel, edge = C.border; break;
    case Look::Primary: back = act ? mix(C.accent, C.bg, 0.2f) : hov ? mix(C.accent, C.text, 0.12f) : C.accent, c = C.onAccent; break;
    case Look::Danger: back = act ? C.select : hov ? alpha(C.bad, 0.18f) : C.panel, edge = C.border, c = C.bad; break;
  }
  if (!enabled) c = C.off, back = l == Look::Plain ? 0 : C.panel, edge = l == Look::Plain ? 0 : C.border;
  if (back) d->AddRectFilled(p, {p.x + w, p.y + h}, back, px(6));
  if (edge) d->AddRect(p, {p.x + w, p.y + h}, edge, px(6), px(1));
  float x = p.x + (w - tw - iw) / 2;
  const bool menu = i == Ico::Down;  // açılan menünün oku sağda durur
  if (menu) icon(d, i, {x + tw + px(15), p.y + h / 2 + px(1)}, 15, enabled ? mix(c, back ? back : C.bg, 0.35f) : c);
  else if (i != Ico::None) icon(d, i, {x + px(8), p.y + h / 2}, 17, c), x += iw;
  textClip(d, {x, p.y + (h - lineOf(f, 15.5f)) / 2}, menu ? tw + px(2) : p.x + w - x - px(4), c, s, f, 15.5f);
  return r;
}

bool segmented(const char* id, int& at, std::initializer_list<const char*> items) {
  bool changed = false;
  ImGui::PushID(id);
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const float h = px(30);
  float total = px(4);
  for (const char* s : items) total += width(s, Face::Text, 15) + px(22);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p0, {p0.x + total, p0.y + h}, C.key, px(7));
  float x = p0.x + px(2);
  int n = 0;
  for (const char* s : items) {
    const float w = width(s, Face::Text, 15) + px(22);
    ImGui::SetCursorScreenPos({x, p0.y + px(2)});
    ImGui::PushID(n);
    if (press("s", {w, h - px(4)}) && at != n) at = n, changed = true;
    ImGui::PopID();
    const bool on = at == n, hov = ImGui::IsItemHovered();
    if (on) d->AddRectFilled({x, p0.y + px(2)}, {x + w, p0.y + h - px(2)}, C.select, px(5));
    text(d, {x + px(11), p0.y + (h - lineOf(Face::Text, 15)) / 2}, on || hov ? C.text : C.dim, s, Face::Text, 15);
    x += w, n++;
  }
  ImGui::SetCursorScreenPos(p0);
  ImGui::Dummy({total, h});
  ImGui::PopID();
  return changed;
}

bool toggle(const char* label, bool& v, const char* t) {
  const char* end = ImGui::FindRenderedTextEnd(label);
  const std::string_view s(label, (size_t)(end - label));
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float b = px(17), h = px(26), w = b + px(9) + width(s, Face::Text, 15.5f);
  const bool r = press(label, {w, h});
  if (r) v = !v;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float y = p.y + (h - b) / 2;
  const bool hov = ImGui::IsItemHovered();
  d->AddRectFilled({p.x, y}, {p.x + b, y + b}, v ? C.accent : C.key, px(4));
  if (!v) d->AddRect({p.x, y}, {p.x + b, y + b}, hov ? C.dim : mix(C.border, C.dim, 0.4f), px(4), px(1));
  else icon(d, Ico::Check, {p.x + b / 2, y + b / 2}, 14, C.onAccent, 2.4f);
  text(d, {p.x + b + px(9), p.y + (h - lineOf(Face::Text, 15.5f)) / 2}, hov || v ? C.text : C.dim, s, Face::Text, 15.5f);
  if (t) tip(t);
  return r;
}

void keyCap(const char* k) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = width(k, Face::Mono, 12.5f) + px(10), h = px(20);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, C.key, px(4));
  d->AddRect(p, {p.x + w, p.y + h}, C.border, px(4), px(1));
  text(d, {p.x + px(5), p.y + (h - lineOf(Face::Mono, 12.5f)) / 2}, C.text, k, Face::Mono, 12.5f);
  ImGui::Dummy({w, h});
}
void hint(const char* key, const char* what) {
  keyCap(key);
  ImGui::SameLine(0, px(5));
  const ImVec2 p = ImGui::GetCursorScreenPos();
  text(ImGui::GetWindowDrawList(), {p.x, p.y + (px(20) - lineOf(Face::Text, 14)) / 2}, C.dim, what, Face::Text, 14);
  ImGui::Dummy({width(what, Face::Text, 14), px(20)});
}

void chip(const char* s, ImU32 c, const char* t) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = width(s, Face::Text, 13.5f) + px(14), h = px(21);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, alpha(c, 0.16f), h / 2);
  text(d, {p.x + px(7), p.y + (h - lineOf(Face::Text, 13.5f)) / 2}, c, s, Face::Text, 13.5f);
  ImGui::Dummy({w, h});
  if (t) tip(t);
}
bool chipButton(const char* s, ImU32 c, const char* t) {
  const char* end = ImGui::FindRenderedTextEnd(s);
  const std::string_view v(s, (size_t)(end - s));
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = width(v, Face::Text, 13.5f) + px(14), h = px(21);
  const bool r = press(s, {w, h});
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, alpha(c, ImGui::IsItemHovered() ? 0.32f : 0.16f), h / 2);
  text(d, {p.x + px(7), p.y + (h - lineOf(Face::Text, 13.5f)) / 2}, c, v, Face::Text, 13.5f);
  if (t) tip(t);
  return r;
}

void caption(const char* s) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  text(ImGui::GetWindowDrawList(), p, C.dim, s, Face::Bold, 13);
  ImGui::Dummy({width(s, Face::Bold, 13), lineOf(Face::Bold, 13) + px(2)});
}
void title(const char* s) {
  Use u(Face::Bold, 18);
  ImGui::TextUnformatted(s);
}
void dimText(const char* s, bool wrap) {
  ImGui::PushStyleColor(ImGuiCol_Text, C.dim);
  if (wrap) ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(s);
  if (wrap) ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}
void tip(const char* s) {
  if (!s || !*s || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) return;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(7)});
  if (ImGui::BeginTooltip()) {
    Use u(Face::Text, 15);
    ImGui::PushTextWrapPos(px(420));
    ImGui::TextUnformatted(s);
    ImGui::PopTextWrapPos();
    u.done();
    ImGui::EndTooltip();
  }
  ImGui::PopStyleVar();
}

// Sağ tık menüleri: hepsi aynı aralık ve yazı tipiyle
bool beginMenu(const char* id) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(7), px(7)});
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(18), px(10)});
  const bool r = ImGui::BeginPopup(id);
  if (r) ImGui::PushFont(F.text, 15);
  else ImGui::PopStyleVar(2);
  return r;
}
void endMenu() {
  ImGui::PopFont();
  ImGui::EndPopup();
  ImGui::PopStyleVar(2);
}
std::string shown(std::string_view s) {
  std::string r;
  for (char c : s) {
    if (c == '\n') r += "\\n";
    else if (c == '\r') r += "\\r";
    else if (c == '\t') r += "\\t";
    else if ((unsigned char)c < 0x20 || c == 0x7F) r += std::format("\\x{:02X}", (unsigned char)c);
    else r += c;
  }
  return r;
}
void line() {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y}, {p.x + ImGui::GetContentRegionAvail().x, p.y + std::max(1.0f, px(1))}, C.border);
  ImGui::Dummy({1, std::max(1.0f, px(1))});
}
void gap(float h) { ImGui::Dummy({1, px(h)}); }

namespace {
int growText(ImGuiInputTextCallbackData* d) {
  if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    auto* s = (std::string*)d->UserData;
    s->resize((size_t)d->BufTextLen);
    d->Buf = s->data();
  }
  return 0;
}
}  // namespace

bool input(const char* id, const char* hint, std::string& s, float w, Face f, int flags) {
  Use u(f, f == Face::Mono ? 15.0f : 15.5f);
  ImGui::SetNextItemWidth(w);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(10), (px(32) - ImGui::GetFontSize()) / 2});
  const bool r = ImGui::InputTextWithHint(id, hint, s.data(), s.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, growText, &s);
  ImGui::PopStyleVar();
  if (ImGui::IsItemActive()) {
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(a, b, alpha(C.accent, 0.8f), px(6), px(1));
  }
  return r;
}
bool message(const char* id, const char* hint, std::string& s, ImVec2 size, bool focus) {
  Use u(Face::Text, 15.5f);
  if (focus) ImGui::SetKeyboardFocusHere();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(10), px(9)});
  const bool r = ImGui::InputTextMultiline(id, s.data(), s.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CtrlEnterForNewLine | ImGuiInputTextFlags_EnterReturnsTrue, growText, &s);
  ImGui::PopStyleVar();
  if (s.empty() && hint) text(ImGui::GetWindowDrawList(), {p.x + px(10), p.y + px(9)}, C.off, hint, Face::Text, 15.5f);
  return r;
}
float messageHeight(const std::string& s, float w) {
  const std::string_view v = s.empty() ? std::string_view(" ") : std::string_view(s);
  const float z = sizeOf(Face::Text, 15.5f);
  const float h = F.text->CalcTextSizeA(z, FLT_MAX, std::max(1.0f, w - px(20)), v.data(), v.data() + v.size()).y;
  return h + (v.back() == '\n' ? z : 0) + px(18);
}
bool editor(const char* id, std::string& s, ImVec2 size) {
  Use u(Face::Mono, 15);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(10), px(8)});
  const bool r = ImGui::InputTextMultiline(id, s.data(), s.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput, growText, &s);
  ImGui::PopStyleVar();
  if (ImGui::IsItemActive()) ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), alpha(C.accent, 0.8f), px(6), px(1));
  return r;
}
bool search(const char* id, const char* hint, std::string& s, float w, bool focus) {
  Use u(Face::Text, 15);
  if (focus) ImGui::SetKeyboardFocusHere();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::SetNextItemWidth(w);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(31), (px(30) - ImGui::GetFontSize()) / 2});
  bool r = ImGui::InputTextWithHint(id, hint, s.data(), s.capacity() + 1, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EscapeClearsAll, growText, &s);
  ImGui::PopStyleVar();
  const bool act = ImGui::IsItemActive();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 b = ImGui::GetItemRectMax();
  if (act) d->AddRect(p, b, alpha(C.accent, 0.8f), px(6), px(1));
  icon(d, Ico::Search, {p.x + px(16), (p.y + b.y) / 2}, 16, act ? C.text : C.off);
  if (!s.empty()) {
    // Temizleme düğmesi yazı alanının üstünde durur
    const ImVec2 keep = ImGui::GetCursorScreenPos(), c{b.x - px(15), (p.y + b.y) / 2};
    const bool hov = ImGui::IsMouseHoveringRect({c.x - px(9), c.y - px(9)}, {c.x + px(9), c.y + px(9)}) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    icon(d, Ico::Close, c, 14, hov ? C.text : C.off);
    if (hov) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      if (ImGui::IsMouseClicked(0)) s.clear(), r = true, ImGui::ClearActiveID();
    }
    ImGui::SetCursorScreenPos(keep);
  }
  return r;
}

bool beginCard(const char* id, ImVec2 size, float pad, int flags) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, C.panel);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(10));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(pad), px(pad)});
  const bool r = ImGui::BeginChild(id, size, flags | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  return r;
}
void endCard() { ImGui::EndChild(); }

void bar(ImVec2 z, float v, ImU32 c) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, p + z, C.key, z.y / 2);
  if (v > 0) d->AddRectFilled(p, {p.x + std::max(z.y, z.x * std::min(v, 1.0f)), p.y + z.y}, c, z.y / 2);
  ImGui::Dummy(z);
}
void spinner(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
  const float t = (float)ImGui::GetTime() * 5;
  d->PathClear();
  d->PathArcTo(c, r, t, t + 4.4f, 24);
  d->PathStroke(col, std::max(1.5f, px(2)));
  plat::every(33);
}

void field(const char* name, const std::string& v, float nameW, bool mono, ImU32 c) {
  const float full = ImGui::GetContentRegionAvail().x, h = px(24);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushID(name);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(2)});
  const bool r = ImGui::InvisibleButton("f", {std::max(1.0f, full), h});
  ImGui::PopStyleVar();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (ImGui::IsItemHovered()) d->AddRectFilled({p.x - px(4), p.y}, {p.x + full, p.y + h}, C.hover, px(4));
  text(d, {p.x, p.y + (h - lineOf(Face::Text, 15)) / 2}, C.dim, name, Face::Text, 15);
  const Face f = mono ? Face::Mono : Face::Text;
  const float z = mono ? 14.0f : 15.0f;
  textClip(d, {p.x + px(nameW), p.y + (h - lineOf(f, z)) / 2}, full - px(nameW) - px(4), c ? c : C.text, v, f, z);
  if (r) plat::copyText(v);
  tip((v + "\n(kopyalamak için tıkla)").c_str());
  ImGui::PopID();
}

void emptyState(Ico i, const char* head, const char* body) {
  const ImVec2 a = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float cx = p.x + a.x / 2, cy = p.y + a.y / 2 - px(40);
  icon(d, i, {cx, cy}, 44, C.off, 1.2f);
  text(d, {cx - width(head, Face::Bold, 18) / 2, cy + px(38)}, C.text, head, Face::Bold, 18);
  if (body && *body) {
    ImGui::SetCursorScreenPos({cx - std::min(a.x / 2 - px(8), px(260)), cy + px(66)});
    const float w = std::min(a.x - px(16), px(520));
    // Ortalanmış, kaydırmalı metin
    const char* s = body;
    const char* end = s + strlen(s);
    float y = cy + px(66);
    while (s < end) {
      const char* q = F.text->CalcWordWrapPosition(sizeOf(Face::Text, 15.5f), s, end, w);
      if (q == s) q++;
      const std::string_view v(s, (size_t)(q - s));
      text(d, {cx - width(v, Face::Text, 15.5f) / 2, y}, C.dim, v, Face::Text, 15.5f);
      y += lineOf(Face::Text, 15.5f) * 1.25f;
      s = q;
      while (s < end && (*s == ' ' || *s == '\n')) s++;
    }
    ImGui::Dummy({1, y - cy - px(66)});
  }
}

void splitter(const char* id, float& w, float lo, float hi, int sign) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float h = ImGui::GetContentRegionAvail().y, z = px(7);
  ImGui::InvisibleButton(id, {z, std::max(1.0f, h)});
  const bool act = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
  if (act || hov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  if (act) w += ImGui::GetIO().MouseDelta.x / scale * (float)sign;
  w = std::clamp(w, lo, std::max(lo, hi));
  ImGui::GetWindowDrawList()->AddRectFilled({p.x + std::floor(z / 2), p.y}, {p.x + std::floor(z / 2) + std::max(1.0f, px(act || hov ? 2 : 1)), p.y + h}, act || hov ? C.accent : C.border);
}

bool scrollBar(const char* id, ImVec2 at, ImVec2 z, double& top, double total, double page) {
  if (total <= page) return false;
  const ImVec2 keep = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(at);
  ImGui::InvisibleButton(id, z);
  const double span = total - page;
  const float grab = std::clamp((float)(page / total) * z.y, px(28), z.y), room = z.y - grab;
  static float hold = 0;
  bool changed = false;
  const float my = ImGui::GetIO().MousePos.y - at.y;
  float y = (float)(top / span) * room;
  if (ImGui::IsItemActivated()) hold = my >= y && my <= y + grab ? my - y : grab / 2;
  if (ImGui::IsItemActive() && room > 0) {
    top = std::clamp((double)(my - hold) / (double)room, 0.0, 1.0) * span, changed = true;
    y = (float)(top / span) * room;
  }
  const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  const float in = px(hot ? 2.0f : 3.0f);
  ImGui::GetWindowDrawList()->AddRectFilled({at.x + in, at.y + y + px(1)}, {at.x + z.x - in, at.y + y + grab - px(1)}, alpha(C.dim, ImGui::IsItemActive() ? 0.75f : hot ? 0.55f : 0.35f), px(5));
  ImGui::SetCursorScreenPos(keep);
  return changed;
}

// ---------------------------------------------------------------- tablo

Grid::Event Grid::draw(const char* id, ImVec2 size, const std::vector<Column>& cols, size_t n, const std::function<Cell(size_t, int)>& cell) {
  Event ev;
  sortChanged = false;
  const float rh = px(27);
  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {px(8), 0});
  const bool open = ImGui::BeginTable(id, (int)cols.size(), ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_Sortable | ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoBordersInBody, size);
  if (!open) return ImGui::PopStyleVar(), ev;
  for (size_t c = 0; c < cols.size(); c++)
    ImGui::TableSetupColumn(cols[c].name, (cols[c].w > 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch) | (cols[c].desc ? ImGuiTableColumnFlags_PreferSortDescending : 0) | ((int)c == sort ? ImGuiTableColumnFlags_DefaultSort : 0), cols[c].w > 0 ? px(cols[c].w) : -cols[c].w);
  ImGui::TableSetupScrollFreeze(0, 1);
  if (ImGuiTableSortSpecs* s = ImGui::TableGetSortSpecs(); s && s->SpecsDirty) {
    if (s->SpecsCount) sort = s->Specs[0].ColumnIndex, desc = s->Specs[0].SortDirection == ImGuiSortDirection_Descending;
    s->SpecsDirty = false, sortChanged = true;
  }
  {
    Use u(Face::Text, 14);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {px(8), px(6)});
    ImGui::PushStyleColor(ImGuiCol_Text, C.dim);
    ImGui::TableHeadersRow();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
  }
  const bool focus = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput;
  if (sel >= (int)n) sel = (int)n - 1;
  if (focus && n) {
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    int to = sel;
    const int page = std::max(1, (int)(ImGui::GetWindowHeight() / rh) - 2);
    if (!ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt) {
      if (key(ImGuiKey_DownArrow)) to++;
      if (key(ImGuiKey_UpArrow)) to--;
      if (key(ImGuiKey_PageDown)) to += page;
      if (key(ImGuiKey_PageUp)) to -= page;
      if (key(ImGuiKey_Home)) to = 0;
      if (key(ImGuiKey_End)) to = (int)n - 1;
      if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && sel >= 0) ev.doubled = sel;
    }
    to = std::clamp(to, sel < 0 ? -1 : 0, (int)n - 1);
    if (to != sel) sel = to, show_ = to, ev.clicked = to;
  }
  if (show_ >= 0) {
    const float y = (float)show_ * rh, top = ImGui::GetScrollY(), h = ImGui::GetWindowHeight() - px(28);
    if (y < top) ImGui::SetScrollY(y);
    else if (y + rh > top + h) ImGui::SetScrollY(y + rh - h);
    show_ = -1;
  }
  ImGuiListClipper k;
  k.Begin((int)n, rh);
  while (k.Step())
    for (int i = k.DisplayStart; i < k.DisplayEnd; i++) {
      ImGui::TableNextRow(0, rh);
      ImGui::PushID(i);
      for (int c = 0; c < (int)cols.size(); c++) {
        if (!ImGui::TableSetColumnIndex(c) && c) continue;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        if (!c) {
          ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
          const bool r = ImGui::Selectable("##r", sel == i, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap, {0, rh});
          ImGui::PopStyleVar();
          if (r) sel = i, (ImGui::IsMouseDoubleClicked(0) ? ev.doubled : ev.clicked) = i;
          if (ImGui::IsItemHovered()) ev.hovered = i;
          if (ImGui::IsItemClicked(1)) sel = i, ev.context = i;
        }
        const Cell v = cell((size_t)i, c);
        ImDrawList* d = ImGui::GetWindowDrawList();
        float x = p.x;
        if (v.ico != Ico::None) icon(d, v.ico, {x + px(8), p.y + rh / 2}, 16, v.color ? v.color : C.dim), x += px(22), w -= px(22);
        const Face f = v.mono ? Face::Mono : Face::Text;
        const float z = v.mono ? 14.0f : 15.0f;
        const bool plain = std::none_of(v.text.begin(), v.text.end(), [](char q) { return (unsigned char)q < 0x20 || q == 0x7F; });
        textClip(d, {x, p.y + (rh - lineOf(f, z)) / 2}, w, v.color ? v.color : C.text, plain ? v.text : shown(v.text), f, z);
      }
      ImGui::PopID();
    }
  ImGui::EndTable();
  ImGui::PopStyleVar();
  return ev;
}

// ---------------------------------------------------------------- satır görünümü

void LineView::reveal(size_t line, bool center) {
  cur_ = line, anchor_ = SIZE_MAX;
  const double at = (double)line;
  if (at < top_ + 1 || at > top_ + page_ - 3) goal_ = center ? std::max(0.0, std::floor(at - page_ * 0.35)) : at < top_ + 1 ? std::max(0.0, at - 1) : std::max(0.0, std::ceil(at - page_ + 3));
  plat::animate(3);
}

void LineView::openAt(size_t line) {
  cur_ = line, anchor_ = SIZE_MAX, goal_ = -1, top_ = line > 1 ? (double)line - 1 : 0, left_ = 0;
  plat::animate(2);
}

std::string LineView::selection(const Source& s) const {
  if (!hasSelection()) return {};
  size_t a = anchor_, b = head_, ab = aByte_, bb = hByte_;
  if (a > b || (a == b && ab > bb)) std::swap(a, b), std::swap(ab, bb);
  std::string r;
  for (size_t i = a; i <= b && i < s.count; i++) {
    const std::string& t = s.row(i).text;
    const size_t x = i == a ? std::min(ab, t.size()) : 0, y = i == b ? std::min(bb, t.size()) : t.size();
    r += t.substr(x, y > x ? y - x : 0);
    if (i != b) r += "\r\n";
  }
  return r;
}

LineView::Event LineView::draw(const char* id, ImVec2 size, const Source& s) {
  Event ev;
  ImGui::PushID(id);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::BeginChild("v", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  const float fh = codeSize * scale, lh = std::floor(fh * 1.32f), cw = cellW(), sb = px(13);
  page_ = std::max(1.0, (double)(z.y / lh));
  const double maxTop = std::max(0.0, (double)s.count - page_ + 2);
  if (wantFocus_) ImGui::SetWindowFocus(), wantFocus_ = false;
  if (s.count) cur_ = std::min(cur_, s.count - 1);

  // Fare alanı: kaydırma çubuğu dışında her yer
  ImGui::SetCursorScreenPos(p);
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("alan", {std::max(1.0f, z.x - sb), std::max(1.0f, z.y)}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const bool hov = ImGui::IsItemHovered();
  focused_ = ImGui::IsWindowFocused();

  // Kaydırma
  if (hov && io.MouseWheel != 0 && !io.KeyCtrl) {
    if (io.KeyShift) left_ -= io.MouseWheel * cw * 8;
    else goal_ = std::clamp((goal_ >= 0 ? goal_ : top_) - (double)io.MouseWheel * 3, 0.0, maxTop);
  }
  if (hov && io.MouseWheelH != 0) left_ += io.MouseWheelH * cw * 8;
  if (goal_ >= 0) {  // yumuşak kaydırma; uzak atlamalarda doğrudan
    goal_ = std::min(goal_, maxTop);
    const double diff = goal_ - top_;
    if (std::abs(diff) > page_ * 3) top_ = goal_ - (diff > 0 ? 1 : -1) * std::min(page_ * 0.4, std::abs(diff));
    const double step = (goal_ - top_) * std::min(1.0, (double)io.DeltaTime * 22);
    top_ += step;
    if (std::abs(goal_ - top_) < 0.02) top_ = goal_, goal_ = -1;
    else plat::animate(2);
  }
  top_ = std::clamp(top_, 0.0, maxTop);

  const float x0 = p.x + s.gutter + px(6);
  auto hit = [&](ImVec2 m, size_t& line, size_t& byte) {
    const double y = top_ + (double)((m.y - p.y) / lh);
    line = s.count ? (size_t)std::clamp(y, 0.0, (double)(s.count - 1)) : 0;
    byte = s.count ? byteAt(s.row(line).text, (int)std::floor((m.x - x0 + left_) / cw)) : 0;
  };

  // Tıklama, seçim
  size_t ml = 0, mb = 0;
  if (s.count) hit(io.MousePos, ml, mb);
  const bool past = s.count && (double)((io.MousePos.y - p.y) / lh) + top_ >= (double)s.count;
  if (s.count && hov && ImGui::IsMouseClicked(0)) {
    ImGui::SetWindowFocus(), focused_ = true;
    if (io.KeyShift) {
      if (anchor_ == SIZE_MAX) anchor_ = cur_, aByte_ = 0;
      head_ = ml, hByte_ = mb;
    } else {
      anchor_ = head_ = ml, aByte_ = hByte_ = mb;
    }
    drag_ = true, cur_ = ml, down_ = ml;
    ev.moved = true;
  }
  if (drag_) {
    if (!ImGui::IsMouseDown(0)) {
      drag_ = false;
      if (!hasSelection()) {
        anchor_ = SIZE_MAX;
        if (hov && !past) ev.clicked = true, ev.line = ml, ev.byte = mb;
      }
    } else {
      head_ = ml, hByte_ = mb;
      if (hasSelection()) {
        cur_ = ml;
        // Kenara sürüklenince kaydır
        const float over = io.MousePos.y < p.y ? io.MousePos.y - p.y : io.MousePos.y > p.y + z.y ? io.MousePos.y - p.y - z.y : 0;
        if (over != 0) goal_ = -1, top_ = std::clamp(top_ + (double)over * (double)io.DeltaTime * 0.6, 0.0, maxTop), plat::animate(2);
      }
    }
  }
  if (s.count && hov && ImGui::IsMouseDoubleClicked(0) && !past) ev.doubled = true, ev.line = ml, ev.byte = mb, anchor_ = SIZE_MAX, drag_ = false;
  if (s.count && hov && ImGui::IsMouseReleased(1) && !past) {
    const auto [a, b] = range();
    if (ml < a || ml > b || !hasSelection()) cur_ = ml, anchor_ = SIZE_MAX, ev.moved = true;
    ev.context = true, ev.line = ml, ev.byte = mb;
  }
  if (ev.clicked || ev.context) {
    size_t wp = 0;
    word_ = std::string(wordAt(s.row(ev.line).text, ev.byte, wp));
  }

  // Klavye
  if (focused_ && s.count && !io.WantTextInput) {
    auto key = [&](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    long long go = -1;
    const size_t last = s.count - 1, pg = (size_t)std::max(1.0, page_ - 2);
    if (!io.KeyCtrl && !io.KeyAlt) {
      if (key(ImGuiKey_DownArrow)) go = (long long)std::min(last, cur_ + 1);
      if (key(ImGuiKey_UpArrow)) go = (long long)(cur_ ? cur_ - 1 : 0);
      if (key(ImGuiKey_PageDown)) go = (long long)std::min(last, cur_ + pg), goal_ = std::min(maxTop, (goal_ >= 0 ? goal_ : top_) + (double)pg);
      if (key(ImGuiKey_PageUp)) go = (long long)(cur_ > pg ? cur_ - pg : 0), goal_ = std::max(0.0, (goal_ >= 0 ? goal_ : top_) - (double)pg);
      if (key(ImGuiKey_LeftArrow)) left_ -= cw * 4;
      if (key(ImGuiKey_RightArrow)) left_ += cw * 4;
      if (key(ImGuiKey_Home)) left_ = 0;
      if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) ev.enter = true, ev.line = cur_;
    }
    if (io.KeyCtrl && key(ImGuiKey_Home)) go = 0;
    if (io.KeyCtrl && key(ImGuiKey_End)) go = (long long)last;
    if (go >= 0 && (size_t)go != cur_) {
      if (io.KeyShift) {
        if (anchor_ == SIZE_MAX) anchor_ = cur_, aByte_ = 0;
        head_ = (size_t)go, hByte_ = SIZE_MAX;
      } else {
        anchor_ = SIZE_MAX;
      }
      cur_ = (size_t)go, ev.moved = true;
      const double at = (double)cur_, base = goal_ >= 0 ? goal_ : top_;
      if (at < base) goal_ = at;
      else if (at > base + page_ - 2) goal_ = std::min(maxTop, at - page_ + 2);
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) selectAll(s.count);
    if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_Insert, false))) {
      const std::string t = hasSelection() ? selection(s) : s.row(cur_).text;
      plat::copyText(t);
    }
  }

  // Çizim
  d->PushClipRect({p.x, p.y}, {p.x + z.x - sb, p.y + z.y}, true);
  size_t sa = SIZE_MAX, sz = 0, sab = 0, szb = 0;
  if (hasSelection()) {
    sa = anchor_, sz = head_, sab = aByte_, szb = hByte_;
    if (sa > sz || (sa == sz && sab > szb)) std::swap(sa, sz), std::swap(sab, szb);
  }
  widest_ = 0;
  const size_t first = (size_t)top_, count = std::min(s.count, first + (size_t)page_ + 2);
  const float edge = p.x + s.gutter;
  for (size_t i = first; i < count; i++) {
    const float y = std::floor(p.y + (float)((double)i - top_) * lh), ty = std::floor(y + (lh - fh) / 2);
    const Row& r = s.row(i);
    if (r.back) d->AddRectFilled({p.x, y}, {p.x + z.x, y + lh}, r.back);
    if (i == cur_) d->AddRectFilled({p.x, y}, {p.x + z.x, y + lh}, C.lineCur);
    if (s.gutter > 0 && s.paintGutter) s.paintGutter(d, i, {p.x, y}, lh);
    d->PushClipRect({edge, p.y}, {p.x + z.x - sb, p.y + z.y}, true);
    const float x = x0 - left_;
    widest_ = std::max(widest_, (float)cells(r.text) * cw);
    if (sa != SIZE_MAX && i >= sa && i <= sz) {
      const size_t a = i == sa ? std::min(sab, r.text.size()) : 0, b = i == sz ? std::min(szb, r.text.size()) : r.text.size();
      const float ax = x + (float)cells(std::string_view(r.text).substr(0, a)) * cw, bx = x + (float)cells(std::string_view(r.text).substr(0, b)) * cw + (i != sz ? cw * 0.6f : 0);
      if (bx > ax) d->AddRectFilled({ax, y}, {bx, y + lh}, C.pick);
    } else if (!word_.empty()) {
      for (size_t q = r.text.find(word_); q != std::string::npos; q = r.text.find(word_, q + word_.size())) {
        size_t wp = 0;
        const std::string_view w = wordAt(r.text, q, wp);
        if (wp != q || w != word_) continue;
        const float ax = x + (float)cells(std::string_view(r.text).substr(0, q)) * cw;
        d->AddRectFilled({ax - px(1), y + px(1)}, {ax + (float)cells(word_) * cw + px(1), y + lh - px(1)}, C.same, px(3));
      }
    }
    for (auto& [q, n] : r.marks) {
      if (q >= r.text.size()) continue;
      const float ax = x + (float)cells(std::string_view(r.text).substr(0, q)) * cw;
      d->AddRectFilled({ax, y + px(1)}, {ax + (float)cells(std::string_view(r.text).substr(q, n)) * cw, y + lh - px(1)}, r.markColor, px(3));
    }
    // Parçalar sırayla; aralarındaki yazı varsayılan renkte
    size_t at = 0;
    int cell = 0;
    auto put = [&](size_t a, size_t b, ImU32 c) {
      if (b <= a) return;
      const std::string_view v = std::string_view(r.text).substr(a, b - a);
      const float tx = x + (float)cell * cw;
      const int n = cells(v);
      if (tx < p.x + z.x && tx + (float)n * cw > edge) d->AddText(F.mono, fh, {tx, ty}, c, v.data(), v.data() + v.size());
      cell += n;
    };
    for (auto& t : r.spans) {
      if (t.pos < at || t.pos > r.text.size()) continue;
      put(at, t.pos, C.text);
      const size_t e = std::min<size_t>(r.text.size(), (size_t)t.pos + t.len);
      put(t.pos, e, t.color);
      at = e;
    }
    put(at, r.text.size(), C.text);
    d->PopClipRect();
  }
  if (s.paintOver) s.paintOver(d, p, {p.x + z.x - sb, p.y + z.y}, top_, lh);
  d->PopClipRect();
  left_ = std::clamp(left_, 0.0f, std::max(0.0f, widest_ + cw * 4 - (z.x - s.gutter - sb)));

  // Üstünde durulan parça
  if (s.count && !past && hov && !drag_) {
    const Row& r = s.row(ml);
    const float mx = io.MousePos.x - x0 + left_;
    if (io.MousePos.x >= edge && mx >= 0 && mx < (float)cells(r.text) * cw) {
      for (auto& t : r.spans)
        if (mb >= t.pos && mb < t.pos + t.len) {
          ev.span = &t, ev.hovering = true;
          ev.line = ml, ev.byte = mb;
          break;
        }
    }
    if (!ev.span) ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
  }
  if ((ev.clicked || ev.doubled || ev.context) && !ev.span) {
    for (auto& t : s.row(ev.line).spans)
      if (ev.byte >= t.pos && ev.byte < t.pos + t.len) ev.span = &t;
  }
  if (ev.enter) {  // satırdaki ilk gidilebilir parça
    for (auto& t : s.row(ev.line).spans)
      if (t.ref && !ev.span) ev.span = &t;
  }
  ev.pos = {x0, p.y + (float)((double)(ev.line + 1) - top_) * lh};
  if (scrollBar("kaydir", {p.x + z.x - sb, p.y}, {sb, z.y}, top_, (double)s.count + 2, page_)) goal_ = -1;
  ImGui::SetCursorScreenPos(p), ImGui::Dummy({1, 1});  // ImGui imlecin bir öğeyle bitmesini ister
  ImGui::EndChild();
  ImGui::PopID();
  return ev;
}

}  // namespace ui
