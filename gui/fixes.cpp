// Neşter arayüzü - analizi elle düzeltme: fonksiyonun başı ve sonu, veri denen yerler, geri dönmeyen fonksiyonlar
#include "app.h"
#include "platform.h"

using namespace ui;

namespace app {
namespace {

u32 rvaOf(u64 va) { return (u32)(va - doc->img().base); }
Fix now(u64 va) {
  const auto& all = doc->s->fixes();
  const auto it = all.find(rvaOf(va));
  return it == all.end() ? Fix{} : it->second;
}
// va'yı içeren, veri denmiş yerin başı; yoksa 0
u64 dataFrom(u64 va) {
  const auto& all = doc->s->fixes();
  auto it = all.upper_bound(rvaOf(va));
  while (it != all.begin()) {
    --it;
    if (it->second.place == Fix::Data) return rvaOf(va) < it->first + it->second.size ? doc->img().base + it->first : 0;
  }
  return 0;
}
void put(u64 va, const Fix& f, const std::string& said) {
  std::string err;
  if (!doc->s->setFix(va, f, err)) return toast(err, Ico::Warning);
  touched(), toast(said + ". Ctrl+Z geri alır.", Ico::Check);
}

struct Row_ {
  u64 va;
  std::string where, what;
};
struct List {
  Grid grid;
  std::vector<Row_> rows;
  Fixes used;
  const Doc* of = nullptr;
} L;
const bool g_reg = [] {
  onDocChange([](bool same) {
    if (!same) L = {};
    L.of = nullptr;
  });
  return true;
}();

}  // namespace

void fixStart(u64 va) {
  Fix f = now(va);
  if (doc->p().functionIndex(va) >= 0 && f.place != Fix::Data) return toast("Burada zaten bir fonksiyon başlıyor", Ico::Info);
  f.place = Fix::Func, f.size = 0;
  put(va, f, "Burada artık bir fonksiyon başlıyor");
}
void fixInner(u64 va) {
  if (doc->p().functionIndex(va) < 0) return toast("Burada bir fonksiyon başlamıyor", Ico::Info);
  put(va, {Fix::Inner, -1, 0}, "Burada artık fonksiyon başlamıyor");
}
void fixData(u64 va, u64 end) {
  const Program& p = doc->p();
  if (!doc->img().isCode(va)) return toast("Burası zaten kod bölümünde değil", Ico::Info);
  if (end <= va) {  // tek satır: bloğun sonuna dek
    const int f = p.functionContaining(va);
    if (f < 0) return toast("Burası zaten veri sayılıyor; bir aralık seçersen o aralık veri olur", Ico::Info);
    const Function& fn = p.funcs[(size_t)f];
    const int b = fn.blockAt(va);
    end = b >= 0 ? fn.blocks[(size_t)b].end : va + 1;
  }
  put(va, {Fix::Data, -1, (u32)(end - va)}, std::format("{} bayt artık veri", end - va));
}

void fixMenu(u64 va, u64 end, u64 ref) {
  const Program& p = doc->p();
  const int api = ref ? p.importIndex(ref) : -1, f = p.functionContaining(va);
  if (api < 0 && !doc->img().isCode(va)) return;
  if (!ImGui::BeginMenu("Düzelt")) return;
  const u64 data = dataFrom(va);
  x86::Insn in;
  if (!inC() && doc->img().isCode(va) && p.decode(va, in)) {
    const bool head = p.functionIndex(va) >= 0;
    if (!head && ImGui::MenuItem("Burada fonksiyon başlar", "P")) fixStart(va);
    if (head && ImGui::MenuItem("Burada fonksiyon başlamaz", "U")) fixInner(va);
    if (f >= 0) {
      const u64 start = p.funcs[(size_t)f].va, to = std::max(end, in.next());
      if (to > start && ImGui::MenuItem("Fonksiyon bu komutla biter")) {
        Fix x = now(start);
        x.place = Fix::Func, x.size = (u32)(to - start);
        put(start, x, "Fonksiyonun sonu değişti");
      }
    }
    if (!data && ImGui::MenuItem(end > in.next() ? "Seçilen yer veridir" : "Burası veridir", "D", false, f >= 0 || end > va)) fixData(va, end);
  }
  if (f >= 0) {
    const Function& fn = p.funcs[(size_t)f];
    if (ImGui::MenuItem("Fonksiyon geri dönmez", nullptr, fn.noreturn)) {
      Fix x = now(fn.va);
      x.returns = fn.noreturn;
      put(fn.va, x, fn.noreturn ? "Fonksiyon artık geri dönüyor" : "Fonksiyon artık geri dönmüyor");
    }
  }
  if (api >= 0) {
    const bool stops = p.importStops(api);
    if (ImGui::MenuItem((p.label(ref) + " geri dönmez").c_str(), nullptr, stops)) put(ref, {Fix::None, (i8)stops, 0}, p.label(ref) + (stops ? " artık geri dönüyor" : " artık geri dönmüyor"));
  }
  const u64 owner = f >= 0 ? p.funcs[(size_t)f].va : 0, mine = !now(va).empty() ? va : data ? data : owner && !now(owner).empty() ? owner : 0;
  if (mine) {
    ImGui::Separator();
    if (ImGui::MenuItem(("Düzeltmeyi kaldır: " + fixText(now(mine), mine)).c_str())) put(mine, {}, "Düzeltme kaldırıldı");
  }
  ImGui::EndMenu();
}

void drawFixes(ImVec2 size) {
  if (L.of != doc.get() || L.used != doc->s->fixes()) {
    L.used = doc->s->fixes(), L.of = doc.get(), L.rows.clear();
    for (auto& [rva, f] : L.used) {
      const u64 va = doc->img().base + rva;
      const int in = doc->p().functionContaining(va);
      L.rows.push_back({va, in >= 0 && doc->fn((u32)in).va != va ? funcTitle((u32)in) : doc->p().label(va), fixText(f, va)});
    }
  }
  const auto e = L.grid.draw("duzeltme", size, {{"Adres", 128}, {"Yeri", -0.35f}, {"Düzeltme", -0.65f}}, L.rows.size(), [&](size_t i, int c) -> Cell {
    const Row_& r = L.rows[i];
    return c == 0 ? Cell{hex(r.va), C.dim, true} : c == 1 ? Cell{r.where, C.func, true} : Cell{r.what, C.text, false};
  });
  const auto visit = [](u64 va) { go(va, doc->img().isCode(va) ? Page::Asm : Page::Hex); };
  if (e.context >= 0) ImGui::OpenPopup("duzeltmesag");
  if (e.doubled >= 0) visit(L.rows[(size_t)e.doubled].va);
  if (L.grid.sel >= 0 && L.grid.sel < (int)L.rows.size() && beginMenu("duzeltmesag")) {
    const u64 va = L.rows[(size_t)L.grid.sel].va;
    if (ImGui::MenuItem("Oraya git")) visit(va);
    if (ImGui::MenuItem("Bu düzeltmeyi kaldır")) put(va, {}, "Düzeltme kaldırıldı");
    endMenu();
  }
}

}  // namespace app
