// Neşter arayüzü - akış ve çağrı grafiği
#include <algorithm>
#include <cmath>

#include "app.h"
#include "nester/graph.h"
#include "platform.h"

using namespace ui;

namespace app {

void drawGraphBody(ImVec2 z);

namespace {

struct Scene {
  Graph g;
  // Akış grafiği: her blok satır satır
  struct Line {
    u64 va;
    std::string text;
    std::vector<AsmToken> tokens;
  };
  std::vector<std::vector<Line>> blocks;
  std::vector<int> depth;   // döngü derinliği
  CallGraph calls;
  bool tooBig = false;
};

struct Key {
  int kind = -1, func = -1, up = 2, down = 3;
  bool library = false, dark = true;
  u64 version = 0;
  float size = 0;
  bool operator==(const Key&) const = default;
};

int g_kind = 0;  // 0: akış, 1: çağrı
int g_up = 2, g_down = 3;
bool g_library = false;
std::shared_ptr<const Scene> g_scene;
Key g_have, g_want;
ImVec2 g_pan{0, 0};
float g_zoom = 1, g_zoomTo = 1;
ImVec2 g_zoomAt;
bool g_fit = true;
u64 g_seen = ~0ull;
double g_since = 0;

// Grafik, bir karakteri 7x15 kabul eden ölçüsüz birimlerle yerleştirilir; çizerken büyütülür
constexpr float kW = 7.0f, kH = 15.0f, kPad = 8.0f;

std::shared_ptr<Scene> makeFlow(const std::shared_ptr<Doc>& d, int f) {
  auto s = std::make_shared<Scene>();
  const Function& fn = d->fn((u32)f);
  if (fn.blocks.size() > 2500) return s->tooBig = true, s;
  s->depth = flowInfo(fn).loopDepth;
  for (auto& b : fn.blocks) {
    std::vector<Scene::Line> v;
    size_t w = 0;
    x86::Insn in;
    for (u64 a = b.start; a < b.end && d->p().decode(a, in); a = in.next()) {
      Scene::Line l;
      l.va = a, l.text = formatTokens(d->p(), in, l.tokens);
      if (l.text.size() > 90) {  // uzun metinler kutuyu şişirmesin
        size_t q = 88;
        while (q && ((u8)l.text[q] & 0xC0) == 0x80) q--;
        l.text = l.text.substr(0, q) + "...";
        std::erase_if(l.tokens, [&](const AsmToken& t) { return t.pos >= q; });
        for (auto& t : l.tokens) t.len = std::min<u32>(t.len, (u32)l.text.size() - t.pos);
      }
      w = std::max(w, (size_t)cells(l.text));
      v.push_back(std::move(l));
    }
    GNode n;
    n.w = std::max<float>(96, (float)w * kW + kPad * 2), n.h = (float)v.size() * kH + kPad * 2 + kH;
    s->g.nodes.push_back(n);
    s->blocks.push_back(std::move(v));
  }
  for (size_t i = 0; i < fn.blocks.size(); i++) {
    const Block& b = fn.blocks[i];
    x86::Insn in, last;
    for (u64 a = b.start; a < b.end && d->p().decode(a, in); a = in.next()) last = in;
    const bool cond = last.flow == x86::Flow::CondJump && b.succ.size() == 2;
    for (size_t k = 0; k < b.succ.size(); k++) {
      GEdge e;
      e.from = (int)i, e.to = (int)b.succ[k], e.kind = cond ? (k ? 2 : 1) : b.succ.size() > 2 ? 3 : 0;
      s->g.edges.push_back(e);
    }
  }
  LayoutOptions o;
  o.gapX = 30, o.gapY = 26;
  layoutGraph(s->g, o);
  return s;
}

std::shared_ptr<Scene> makeCalls(const std::shared_ptr<Doc>& d, const Key& k) {
  auto s = std::make_shared<Scene>();
  CallGraphOptions o;
  o.up = k.up, o.down = k.down, o.library = k.library, o.maxNodes = 160;
  // Ölçüm arka planda yapılır; yazı tipine dokunmadan yaklaşık en yeter
  o.width = [](const std::string& t) { return (float)cells(t) * 7.4f; };
  o.lineH = 17;
  s->calls = callGraph(d->p(), *d->s->map, (u32)k.func, o);
  s->g = s->calls.g;
  return s;
}

void fitView(const Scene& s, ImVec2 z) {
  const float gw = s.g.width + 40, gh = s.g.height + 40;
  if (gw <= 0 || gh <= 0) return;
  const float all = std::min(z.x / scale / gw, z.y / scale / gh);
  // Bütünü okunaksız küçülüyorsa başından göster
  g_zoom = g_zoomTo = std::clamp(all, g_kind ? 0.8f : 0.9f, 1.05f);
  const float k = g_zoom * scale;
  if (all >= g_zoom * 0.999f || s.g.nodes.empty()) {
    g_pan = {(z.x - s.g.width * k) / 2, (z.y - s.g.height * k) / 2};
  } else {
    const GNode& n = s.g.nodes[0];
    g_pan = g_kind ? ImVec2(z.x * 0.4f - (n.x + n.w / 2) * k, z.y / 2 - (n.y + n.h / 2) * k) : ImVec2(z.x / 2 - (n.x + n.w / 2) * k, px(24) - n.y * k);
    if (!g_kind && s.g.width * k < z.x) g_pan.x = (z.x - s.g.width * k) / 2;
  }
}

ImU32 edgeColor(int kind, bool back) {
  if (g_kind) {
    const ImU32 c[] = {C.accent, C.dim, C.keyword, C.number, C.good, C.off, C.off, C.bad};
    return c[std::clamp(kind, 0, 7)];
  }
  (void)back;
  return kind == 1 ? C.good : kind == 2 ? C.bad : kind == 3 ? C.keyword : C.note;
}

}  // namespace

void drawGraphBody(ImVec2 z) {
  const int f = curFunc();
  if (f < 0) return emptyState(Ico::Graph, "Burada fonksiyon yok", "Soldaki listeden bir fonksiyon seç.");
  Key k;
  k.kind = g_kind, k.func = f, k.up = g_up, k.down = g_down, k.library = g_library, k.version = doc->s->version(), k.dark = cfg.dark;
  if (!(k == g_have) && !(k == g_want)) {
    g_want = k, g_since = ImGui::GetTime();
    slowWork.post("grafik", [k, d = doc] {
      std::shared_ptr<Scene> s = k.kind ? makeCalls(d, k) : makeFlow(d, k.func);
      later([k, s, d] {
        if (d != doc || !(k == g_want)) return;
        g_fit = g_have.func != k.func || g_have.kind != k.kind || g_have.up != k.up || g_have.down != k.down || g_have.library != k.library || !g_scene;
        g_scene = s, g_have = k, g_want = {};
      });
    });
  }

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::BeginChild("tuval", z, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const ImVec2 p = ImGui::GetWindowPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("alan", {std::max(1.0f, z.x), std::max(1.0f, z.y)}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
  const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();

  const bool stale = g_scene && (g_have.func != f || g_have.kind != g_kind);
  if (!g_scene || (stale && ImGui::GetTime() - g_since > 0.2)) {
    spinner(d, {p.x + z.x / 2, p.y + z.y / 2}, px(13), C.dim);
  } else if (g_scene->tooBig) {
    ImGui::SetCursorScreenPos(p);
    emptyState(Ico::Graph, "Bu fonksiyon grafiğe sığmayacak kadar büyük", std::format("{} blok var. C kodu ya da Assembly görünümünü kullan.", doc->fn((u32)f).blocks.size()).c_str());
  } else if (!stale) {
    const Scene& s = *g_scene;
    if (g_fit) fitView(s, z), g_fit = false, g_seen = jump;
    // Akış grafiğinde gidilen adresin bloğunu ortala
    if (g_seen != jump) {
      g_seen = jump;
      const int b = g_kind ? -1 : doc->fn((u32)f).blockAt(here.va);
      if (b > 0 && (size_t)b < s.g.nodes.size()) {
        const GNode& n = s.g.nodes[(size_t)b];
        const float q = g_zoom * scale;
        const ImVec2 a{g_pan.x + n.x * q, g_pan.y + n.y * q};
        if (a.x < 0 || a.y < 0 || a.x + n.w * q > z.x || a.y + std::min(n.h * q, z.y * 0.5f) > z.y) g_pan = {z.x / 2 - (n.x + n.w / 2) * q, z.y * 0.25f - n.y * q};
      }
    }
    // Sürükle ve yakınlaştır
    if (act && (ImGui::IsMouseDragging(0, px(3)) || ImGui::IsMouseDragging(2, 0))) g_pan = g_pan + io.MouseDelta, ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (hov && io.MouseWheel != 0) {
      if (io.KeyShift) g_pan.x += io.MouseWheel * px(60);
      else g_zoomTo = std::clamp(g_zoomTo * std::pow(1.16f, io.MouseWheel), 0.08f, 3.0f), g_zoomAt = io.MousePos - p;
    }
    if (std::abs(g_zoomTo - g_zoom) > 0.001f) {
      const float old = g_zoom;
      g_zoom += (g_zoomTo - g_zoom) * std::min(1.0f, io.DeltaTime * 20);
      if (std::abs(g_zoomTo - g_zoom) < 0.002f) g_zoom = g_zoomTo;
      g_pan = g_zoomAt - (g_zoomAt - g_pan) * (g_zoom / old);
      plat::animate(2);
    }
    const float q = g_zoom * scale;
    auto T = [&](float x, float y) { return ImVec2(p.x + g_pan.x + x * q, p.y + g_pan.y + y * q); };
    d->PushClipRect(p, p + z, true);

    int over = -1;
    for (size_t i = 0; i < s.g.nodes.size() && hov; i++) {
      const GNode& n = s.g.nodes[i];
      const ImVec2 a = T(n.x, n.y), b = T(n.x + n.w, n.y + n.h);
      if (io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y) over = (int)i;
    }
    const int cur = g_kind ? 0 : std::max(0, doc->fn((u32)f).blockAt(here.va));
    const int focus = over >= 0 ? over : g_kind ? -1 : cur;

    // Çizgiler: üstünde durulan kutununkiler öne çıkar
    for (int pass = 0; pass < 2; pass++)
      for (auto& e : s.g.edges) {
        const bool hot = focus >= 0 && (e.from == focus || e.to == focus);
        if (hot != (pass == 1) || e.pts.size() < 2) continue;
        const ImU32 c = alpha(edgeColor(e.kind, e.back), hot || focus < 0 ? 0.95f : 0.45f);
        const float t = std::max(1.0f, (hot ? 2.0f : 1.25f) * std::min(1.0f, g_zoom + 0.2f) * scale);
        std::vector<ImVec2> v;
        for (auto& w : e.pts) v.push_back(T(w[0], w[1]));
        d->AddPolyline(v.data(), (int)v.size(), c, t);
        const ImVec2 a = v[v.size() - 2], b = v.back();
        const float r = std::clamp(5.0f * q, px(3), px(7));
        ImVec2 dir{b.x - a.x, b.y - a.y};
        const float len = std::max(0.001f, std::sqrt(dir.x * dir.x + dir.y * dir.y));
        dir = dir * (1 / len);
        d->AddTriangleFilled(b, {b.x - dir.x * r * 1.5f - dir.y * r * 0.8f, b.y - dir.y * r * 1.5f + dir.x * r * 0.8f}, {b.x - dir.x * r * 1.5f + dir.y * r * 0.8f, b.y - dir.y * r * 1.5f - dir.x * r * 0.8f}, c);
      }

    // Kutular
    const float fs = (g_kind ? 14.0f : 12.6f) * g_zoom;
    static u64 word = 0;
    for (size_t i = 0; i < s.g.nodes.size(); i++) {
      const GNode& n = s.g.nodes[i];
      const ImVec2 a = T(n.x, n.y), b = T(n.x + n.w, n.y + n.h);
      if (b.x < p.x || b.y < p.y || a.x > p.x + z.x || a.y > p.y + z.y) continue;
      const bool isCur = (int)i == cur;
      const float r = std::min(px(6), 6 * q);
      if (g_kind) {
        const auto& c = s.calls.nodes[i];
        const bool api = c.func < 0;
        const ImU32 edge = !i ? C.accent : api ? alpha(C.import, 0.55f) : C.border;
        d->AddRectFilled(a, b, api ? mix(C.panel, C.import, 0.07f) : (int)i == over ? C.hover : C.panel, r);
        d->AddRect(a, b, edge, r, std::max(1.0f, (i ? 1.0f : 1.8f) * scale));
        if (fs * scale > 4) {
          const ImU32 tc = api ? C.import : kindColor(doc->info((u32)c.func).kind, doc->fn((u32)c.func).library);
          textClip(d, {a.x + 10 * q, a.y + 7 * q}, (n.w - 18) * q, tc, c.title + (c.more ? " ..." : ""), Face::Bold, fs);
          if (!c.note.empty()) textClip(d, {a.x + 10 * q, a.y + 25 * q}, (n.w - 18) * q, C.dim, c.note, Face::Text, fs * 0.93f);
        }
        continue;
      }
      const auto& L = s.blocks[i];
      const int deep = i < s.depth.size() ? s.depth[i] : 0;
      d->AddRectFilled(a, b, C.panel, r);
      // Başlık şeridi: blok adresi; döngü içindekiler renkli
      const float hh = kH * q;
      d->AddRectFilled(a, {b.x, a.y + hh}, deep ? mix(C.panel, C.label, std::min(0.14f + 0.08f * (float)deep, 0.4f)) : C.key, r, ImDrawFlags_RoundTop);
      d->AddRect(a, b, isCur ? C.accent : (int)i == over ? C.dim : C.border, r, std::max(1.0f, (isCur ? 1.8f : 1.0f) * scale));
      if (fs * scale < 3.5f) continue;  // çok uzaktan yalnız kutular
      if (!L.empty()) ui::text(d, {a.x + kPad * q, a.y + (hh - fs * scale) / 2}, C.off, std::format("{:X}{}", L[0].va, deep ? "   döngü" : ""), Face::Mono, fs * 0.9f);
      for (size_t k2 = 0; k2 < L.size(); k2++) {
        const float y = a.y + (kPad + kH * (float)(k2 + 1)) * q;
        if (y + kH * q < p.y || y > p.y + z.y) continue;
        const auto& l = L[k2];
        if (l.va == here.va) d->AddRectFilled({a.x + 1, y}, {b.x - 1, y + kH * q}, alpha(C.accent, 0.16f));
        const float x = a.x + kPad * q;
        size_t at = 0;
        float cx = x;
        // Sabit genişlik: harf eni yakınlaştırmayla birlikte ölçülür
        static float unit = 0, unitFor = 0;
        if (unitFor != fs * scale) unitFor = fs * scale, unit = F.mono->CalcTextSizeA(unitFor, FLT_MAX, 0, "0000000000").x / 10;
        const float step = std::min(unit, kW * q);
        auto put = [&](size_t s0, size_t s1, ImU32 c, u64 ref) {
          if (s1 <= s0) return;
          const std::string_view v = std::string_view(l.text).substr(s0, s1 - s0);
          const float w = (float)cells(v) * step;
          if (ref && ref == word) d->AddRectFilled({cx - 1, y}, {cx + w + 1, y + kH * q}, C.same, px(2));
          ui::text(d, {cx, y + (kH * q - fs * scale) / 2}, c, v, Face::Mono, fs);
          if (ref && hov && io.MousePos.x >= cx && io.MousePos.x < cx + w && io.MousePos.y >= y && io.MousePos.y < y + kH * q) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(0)) word = ref;
            if (ImGui::IsMouseDoubleClicked(0)) later([ref] { go(ref, doc->p().functionIndex(ref) >= 0 || doc->p().functionContaining(ref) >= 0 ? Page::Graph : Page::Asm); });
            else if (!act && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) refTip(ref);
          }
          cx += w;
        };
        for (auto& t : l.tokens) {
          if (t.pos < at) continue;
          put(at, t.pos, C.text, 0);
          const bool link = t.ref && t.kind != AsmToken::Number;
          put(t.pos, (size_t)t.pos + t.len, asmColor(t.kind), link ? t.ref : 0);
          at = (size_t)t.pos + t.len;
        }
        put(at, l.text.size(), C.text, 0);
        if (hov && ImGui::IsMouseReleased(0) && io.MouseDragMaxDistanceSqr[0] < px(3) * px(3) && io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= y && io.MousePos.y < y + kH * q) setCursor(l.va);
      }
    }
    d->PopClipRect();
    if (g_kind && over >= 0) {
      const auto& c = s.calls.nodes[(size_t)over];
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      const bool click = ImGui::IsMouseReleased(0) && io.MouseDragMaxDistanceSqr[0] < px(3) * px(3);
      if (c.func >= 0) {
        if (ImGui::IsMouseDoubleClicked(0)) later([va = doc->fn((u32)c.func).va] { go(va, Page::Code); });
        else if (click && over) later([va = doc->fn((u32)c.func).va] { go(va, Page::Graph); });
        else if (!act && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) funcTip((u32)c.func);
      } else if (click) {
        for (auto& im : doc->img().imports)
          if (im.name == c.api) { later([va = im.iat] { askXrefs(va); }); break; }
      } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        for (auto& im : doc->img().imports)
          if (im.name == c.api) { refTip(im.iat); break; }
      }
    }
  }

  // Sol üstte seçenekler
  ImGui::SetCursorScreenPos({p.x + px(12), p.y + px(12)});
  int kind = g_kind;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(6), px(6)});
  if (segmented("tur", kind, {"Akış", "Çağrılar"})) g_kind = kind, g_fit = true;
  if (g_kind) {
    ImGui::SameLine(0, px(12));
    ImGui::PushID("yukari");
    const ImVec2 q = ImGui::GetCursorScreenPos();
    auto step = [&](const char* name, int& v, int lo, int hi) {
      ImGui::PushID(name);
      const ImVec2 a = ImGui::GetCursorScreenPos();
      ui::text(d, {a.x, a.y + (px(30) - lineOf(Face::Text, 15)) / 2}, C.dim, std::format("{} {}", name, v), Face::Text, 15);
      ImGui::Dummy({ui::width(std::format("{} {}", name, v), Face::Text, 15) + px(4), px(30)});
      ImGui::SameLine(0, 0);
      if (iconButton("az", Ico::Left, "Bir basamak az", v > lo, false, 28)) v--;
      ImGui::SameLine(0, 0);
      if (iconButton("cok", Ico::Right, "Bir basamak çok", v < hi, false, 28)) v++;
      ImGui::SameLine(0, px(10));
      ImGui::PopID();
    };
    (void)q;
    step("Çağıran", g_up, 0, 6), step("Çağrılan", g_down, 0, 8);
    toggle("Kitaplık", g_library, "Derleyici ve kitaplık fonksiyonlarını da göster");
    ImGui::PopID();
  }
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos({p.x + z.x - px(120), p.y + px(12)});
  if (iconButton("sigdir", Ico::Target, "Sığdır (F)", true, false, 30) || (hov && !io.WantTextInput && !popupOpen() && ImGui::IsKeyPressed(ImGuiKey_F, false) && !io.KeyCtrl)) g_fit = true;
  ImGui::SameLine(0, px(4));
  ui::text(d, {ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + (px(30) - lineOf(Face::Text, 14)) / 2}, C.off, std::format("%{:.0f}", g_zoom * 100), Face::Text, 14);
  ImGui::EndChild();
}

namespace {
const bool g_reg = [] {
  onDocChange([](bool same) {
    if (same) return void((g_have.func = curFunc(), g_have.version = ~0ull, g_want = {}));  // eskisi ekranda kalır, yenisi hazır olunca geçer
    g_scene.reset(), g_have = {}, g_want = {}, g_fit = true, g_seen = ~0ull;
  });
  return true;
}();
}  // namespace

}  // namespace app
