// Neşter arayüzü - yama: komutu ya da baytları değiştirme, yama listesi, yamalı kopya
#include <algorithm>
#include <filesystem>

#include "app.h"
#include "nester/asm.h"
#include "platform.h"

using namespace ui;

namespace app {

// ---------------------------------------------------------------- analizi yenileme

namespace {

struct Rebuild {
  std::thread th;
  std::atomic<bool> cancel = false, done = false;
  std::atomic<float> at = 0;
  Patches list;
  Fixes fixes;
  std::string err;
  std::shared_ptr<Doc> from, doc;
  ~Rebuild() {
    cancel = true;
    if (th.joinable()) th.join();
  }
};
std::unique_ptr<Rebuild> g_job;
std::string g_failed;  // son yama neden uygulanamadı

void startRebuild() {
  g_failed.clear();
  g_job = std::make_unique<Rebuild>();
  Rebuild* j = g_job.get();
  j->from = doc, j->list = doc->s->patches(), j->fixes = doc->s->fixes();
  j->th = std::thread([j, original = doc->s->original] {
    try {
      auto say = [j](float at, const std::string&) {
        if (at - j->at > 0.02f) j->at = at, plat::wake();
      };
      if (std::shared_ptr<Session> s = Session::open(original, j->list, j->fixes, j->err, say, &j->cancel)) {
        auto d = std::make_shared<Doc>();
        d->path = j->from->path, d->name = j->from->name;
        d->lst = std::make_shared<Listing>(*s->program);
        d->s = std::move(s);
        if (!j->cancel) j->doc = std::move(d);
      }
    } catch (const std::exception& e) {
      j->err = std::string("Beklenmeyen hata: ") + e.what();
    }
    j->done = true;
    plat::wake();
  });
}

}  // namespace

bool patching(float& at) {
  if (!g_job || g_job->from != doc) return false;
  at = g_job->at;
  return true;
}

std::string takePatchError() { return std::exchange(g_failed, {}); }

void pumpPatches() {
  if (g_job) {
    // Dosya kapandı ya da liste yine değişti: bu iş boşa gitti
    if (g_job->from != doc || g_job->list != doc->s->patches() || g_job->fixes != doc->s->fixes()) g_job->cancel = true;
    if (!g_job->done) return;
    const std::unique_ptr<Rebuild> j = std::move(g_job);
    if (j->th.joinable()) j->th.join();
    if (j->cancel) return;
    if (!j->doc) {
      doc->s->rejectPatches();
      g_failed = j->err.empty() ? "Yama uygulanamadı" : j->err;
      return toast(g_failed, Ico::Warning);
    }
    j->doc->s->adopt(*doc->s);
    codeWork.clear(), slowWork.clear();
    doc = j->doc;
    docChanged(true);
    plat::animate(3);
    return;
  }
  if (doc && doc->s->stale()) startRebuild();
}

bool isPatched(u64 va, size_t n) {
  if (!doc) return false;
  const u64 rva = va - doc->img().base;
  for (auto& p : doc->s->patches())
    if (p.rva < rva + n && rva < p.end()) return true;
  return false;
}

// ---------------------------------------------------------------- pencereler

namespace {

std::string bytesText(std::span<const u8> b, size_t most = 16) {
  std::string s;
  for (size_t i = 0; i < b.size() && i < most; i++) s += std::format("{}{:02X}", i ? " " : "", b[i]);
  return b.size() > most ? s + " ..." : s;
}
std::string codeText(const Program& p, std::span<const u8> b, u64 va, size_t most = 6) {
  std::string s;
  x86::Insn in;
  size_t n = 0;
  for (size_t i = 0; i < b.size(); i += in.len) {
    if (n++ == most) return s + "; ...";
    if (!x86::decode(b.data() + i, b.size() - i, va + i, p.img->x64, in)) in.len = 1, s += (i ? "; " : "") + std::format("db 0x{:02X}", b[i]);
    else s += (i ? "; " : "") + x86::format(in, p.formatOptions());
  }
  return s;
}

void apply(const PatchPlan& r, const char* say) {
  std::string err;
  if (!r.ok()) return toast(r.err.empty() ? "Yapılamadı" : r.err, Ico::Warning);
  if (!doc->s->patch(r.va, r.bytes, err)) return toast(err, Ico::Warning);
  touched();
  toast(say, Ico::Pencil);
}

// Öncesi / sonrası satırı: baytlar ve anlamı
void beforeAfter(const char* name, const std::string& bytes, const std::string& text, ImU32 c) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float w = ImGui::GetContentRegionAvail().x, h = px(24), y = p.y + (h - lineOf(Face::Mono, 14)) / 2;
  ui::text(d, {p.x, p.y + (h - lineOf(Face::Text, 14)) / 2}, C.off, name, Face::Text, 14);
  textClip(d, {p.x + px(58), y}, px(196), C.dim, bytes, Face::Mono, 14);
  textClip(d, {p.x + px(264), y}, w - px(264), c, text, Face::Mono, 14);
  ImGui::Dummy({w, h});
}
void note(const std::string& s, ImU32 c, Ico i) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  icon(ImGui::GetWindowDrawList(), i, {p.x + px(8), p.y + px(10)}, 15, c);
  ImGui::SetCursorScreenPos({p.x + px(24), p.y});
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
  ImGui::PushStyleColor(ImGuiCol_Text, c);
  ImGui::TextUnformatted(s.c_str());
  ImGui::PopStyleColor();
  ImGui::PopTextWrapPos();
}

struct AsmDialog {
  u64 va = 0;
  std::string text, asked = "\x01";
  PatchPlan plan;
};
struct ByteDialog {
  u64 va = 0;
  size_t n = 0;
  std::string text, err;
  std::vector<u8> bytes;
  bool parsed = false;
};

// "48 8B 05", "488B05", "metin", L"metin"
bool parseBytes(const std::string& s, std::vector<u8>& out, std::string& err) {
  out.clear(), err.clear();
  int half = -1;
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    const bool wide = (c == 'L' || c == 'l') && i + 1 < s.size() && s[i + 1] == '"';
    if (c == '"' || wide) {
      const size_t a = i + (wide ? 2 : 1), b = s.find('"', a);
      if (b == s.npos) return err = "Tırnak kapanmamış", false;
      if (half >= 0) return err = "Yarım bayt var", false;
      const std::string t = s.substr(a, b - a);
      if (wide) {
        for (wchar_t w : toWide(t)) out.push_back((u8)w), out.push_back((u8)(w >> 8));
      } else {
        out.insert(out.end(), t.begin(), t.end());
      }
      i = b;
      continue;
    }
    if (c == ' ' || c == ',' || c == '\t') {
      if (half >= 0) out.push_back((u8)half), half = -1;
      continue;
    }
    const int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
    if (v < 0) return err = "Onaltılı bayt (48 8B 05) ya da tırnak içinde metin yaz", false;
    if (half < 0) half = v;
    else out.push_back((u8)(half << 4 | v)), half = -1;
  }
  if (half >= 0) out.push_back((u8)half);
  if (out.empty()) return err = "Bir şey yazılmamış", false;
  return true;
}

// Yamanın içinde bulunduğu komutun başı
u64 insnStart(const Program& p, u64 va) {
  const int f = p.functionContaining(va);
  if (f < 0) return va;
  const int b = p.funcs[(size_t)f].blockAt(va);
  if (b < 0) return va;
  x86::Insn in;
  for (u64 a = p.funcs[(size_t)f].blocks[(size_t)b].start; a <= va && p.decode(a, in); a = in.next())
    if (va < in.next()) return a;
  return va;
}

}  // namespace

void askAsm(u64 va) {
  if (!doc || !doc->img().isCode(va)) return toast("Burada komut yok; baytları Hex sayfasından değiştirebilirsin", Ico::Warning);
  auto s = std::make_shared<AsmDialog>();
  s->va = va, s->text = editableText(doc->p(), va);
  openDialog("komut", 760, [s](bool opening) {
    const Program& p = doc->p();
    if (s->asked != s->text) s->asked = s->text, s->plan = planCode(p, s->va, s->text);
    const PatchPlan& r = s->plan;
    title("Komutu değiştir");
    const int f = p.functionContaining(s->va);
    dimText(std::format("{:X}{}", s->va, f >= 0 ? "   " + funcTitle((u32)f) : "").c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##komut", "mov eax, 1", s->text, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    gap(6);
    x86::Insn in;
    const size_t old = std::max<size_t>(r.bytes.size(), p.decode(s->va, in) ? in.len : 1);
    if (const u8* b = doc->img().at(s->va, old)) beforeAfter("Şimdi", bytesText({b, old}, 8), codeText(p, {b, old}, s->va, 4), C.dim);
    if (r.ok()) beforeAfter("Yeni", bytesText(r.bytes, 8), codeText(p, r.bytes, s->va, 4), C.text);
    gap(2);
    if (!r.err.empty()) note(r.err, C.bad, Ico::Warning);
    for (auto& t : r.notes) note(t, t.starts_with("Dikkat") ? C.warn : C.dim, t.starts_with("Dikkat") ? Ico::Warning : Ico::Info);
    gap(6);
    ok |= button("Uygula", Look::Primary, Ico::None, 0, r.ok());
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    ImGui::SameLine(0, px(18));
    dimText("Birden çok komutu ; ile ayır. Fonksiyon ve API adları yazılabilir.");
    if (ok && r.ok()) apply(r, "Komut değişti"), closeDialog();
  });
}

void askBytes(u64 va, size_t n) {
  if (!doc || !doc->img().contains(va, n)) return;
  auto s = std::make_shared<ByteDialog>();
  s->va = va, s->n = std::min<size_t>(n, 4096);
  s->text = bytesText({doc->img().at(va, s->n), s->n}, s->n);
  openDialog("bayt", 700, [s](bool opening) {
    title("Baytları değiştir");
    const Section* q = doc->img().sectionAt(s->va);
    dimText(std::format("{:X}{}   {} bayt seçili", s->va, q ? "   " + q->name : "", s->n).c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##bayt", "48 8B 05 ya da \"metin\"", s->text, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    std::string err;
    const bool good = parseBytes(s->text, s->bytes, err);
    gap(6);
    if (good && s->bytes.size() != s->n)
      note(s->bytes.size() > s->n ? std::format("{} bayt yazılacak: seçimden sonraki {} baytın da üstüne gelir", s->bytes.size(), s->bytes.size() - s->n) : std::format("{} bayt yazılacak, seçimin kalanı olduğu gibi kalır", s->bytes.size()), s->bytes.size() > s->n ? C.warn : C.dim, s->bytes.size() > s->n ? Ico::Warning : Ico::Info);
    if (!good) note(err, C.bad, Ico::Warning);
    gap(6);
    ok |= button("Uygula", Look::Primary, Ico::None, 0, good);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (ok && good) {
      PatchPlan r;
      r.va = s->va, r.bytes = s->bytes;
      apply(r, "Baytlar değişti");
      closeDialog();
    }
  });
}

void patchMenu(u64 va, u64 end) {
  const Program& p = doc->p();
  if (!doc->img().isCode(va)) return;
  const int f = p.functionContaining(va);
  x86::Insn in;
  const bool code = !inC() && p.decode(va, in);
  if (!code && f < 0) return;
  if (!ImGui::BeginMenu("Yama")) return;
  if (code) {
    const bool many = end > in.next();
    if (ImGui::MenuItem("Komutu değiştir...", "E")) askAsm(va);
    if (ImGui::MenuItem(many ? "Seçili komutları boş yap (nop)" : "Boş komut yap (nop)")) apply(planNop(p, va, many ? end : in.next()), "Komut boşaltıldı");
    if (!many && (in.mn == x86::I_jcc || in.mn == x86::I_setcc || in.mn == x86::I_cmovcc) && ImGui::MenuItem("Koşulu ters çevir")) apply(planInvert(p, va), "Koşul ters çevrildi");
    if (!many && in.flow == x86::Flow::CondJump) {
      if (ImGui::MenuItem("Her zaman atlasın")) apply(planBranch(p, va, true), "Artık her zaman atlıyor");
      if (ImGui::MenuItem("Hiç atlamasın")) apply(planBranch(p, va, false), "Artık hiç atlamıyor");
    }
    const u64 hi = many ? end : in.next();
    if (isPatched(va, (size_t)(hi - va)) && ImGui::MenuItem("Özgün hâline döndür")) {
      Patches v = doc->s->patches();
      revertPatch(*doc->s->original, v, va, (size_t)(hi - va));
      doc->s->setPatches(std::move(v)), touched();
    }
  }
  if (f >= 0) {
    const Function& fn = p.funcs[(size_t)f];
    if (code) ImGui::Separator();
    if (ImGui::MenuItem("Fonksiyon hemen 0 döndürsün")) apply(planReturn(p, fn, 0), "Fonksiyon artık 0 döndürüyor");
    if (ImGui::MenuItem("Fonksiyon hemen 1 döndürsün")) apply(planReturn(p, fn, 1), "Fonksiyon artık 1 döndürüyor");
    if (ImGui::MenuItem("Fonksiyon hiçbir şey yapmasın")) apply(planReturn(p, fn, std::nullopt), "Fonksiyon artık boş");
  }
  ImGui::EndMenu();
}

// ---------------------------------------------------------------- sayfa

namespace {

struct Row_ {
  u64 va;
  int func;
  std::string where, was, now;
  size_t n;
  bool code;
};
struct PatchPage {
  Grid grid;
  std::vector<Row_> rows;
  Patches used;
  const Doc* of = nullptr;

  void build() {
    const Program& p = doc->p();
    const Image &I = doc->img(), &O = *doc->s->original;
    used = doc->s->patches(), of = doc.get();
    rows.clear();
    for (auto& q : used) {
      Row_ r;
      r.va = I.base + q.rva, r.n = q.after.size(), r.code = I.isCode(r.va), r.func = p.functionContaining(r.va);
      const Section* s = I.sectionAt(r.va);
      r.where = r.func >= 0 ? funcTitle((u32)r.func) : s ? s->name : "başlık";
      if (r.code) {
        // Yalnız uzaklığı değişen komut da baştan sona gösterilir
        const u64 a = insnStart(p, r.va);
        const size_t n = (size_t)(I.base + q.end() - a);
        std::vector<u8> now(n);
        for (size_t i = 0; i < n; i++) {
          const u8* b = O.at(a + i);
          now[i] = a + i >= r.va ? q.after[(size_t)(a + i - r.va)] : b ? *b : 0;
        }
        x86::Insn in;
        size_t m = 0;  // özgün komutların sınırına kadar
        while (m < n && O.at(a + m)) m += x86::decode(O.at(a + m), O.available(a + m), a + m, O.x64, in) ? in.len : 1;
        if (const u8* b = O.at(a, m)) r.was = codeText(p, {b, m}, a);
        // Yeni komutun kalanı değişmeyen baytlarda olabilir
        size_t k = 0;
        while (k < now.size()) {
          std::vector<u8> t(now.begin() + (ptrdiff_t)k, now.end());
          for (u64 x = a + now.size(); t.size() < 15 && I.at(x); x++) t.push_back(*I.at(x));
          k += x86::decode(t.data(), t.size(), a + k, O.x64, in) ? in.len : 1;
        }
        for (u64 x = a + now.size(); now.size() < k && I.at(x); x++) now.push_back(*I.at(x));
        r.now = codeText(p, now, a);
        r.va = a;
      } else {
        auto text = [](const std::vector<u8>& b) {
          const bool plain = b.size() > 1 && std::all_of(b.begin(), b.end(), [](u8 c) { return c >= 0x20 && c < 0x7F; });
          return plain ? "\"" + std::string(b.begin(), b.end()) + "\"" : bytesText(b);
        };
        r.was = text(q.before), r.now = text(q.after);
      }
      rows.push_back(std::move(r));
    }
  }
};
PatchPage g_page;

void saveCopy() {
  const Image& O = *doc->s->original;
  const std::filesystem::path src = doc->path;
  const std::wstring name = src.empty() ? toWide(O.name) : src.filename().wstring();
  const size_t dot = name.rfind(L'.');
  const std::wstring to = plat::pickSave(L"Yamalı kopyayı kaydet", name.substr(0, dot) + L"_yamali" + (dot == name.npos ? L"" : name.substr(dot)), {{L"Program", dot == name.npos ? L"*.*" : L"*" + name.substr(dot)}});
  if (to.empty()) return;
  std::error_code ec;
  if (!src.empty() && std::filesystem::equivalent(src, to, ec)) return toast("Özgün dosyanın üstüne yazılmaz; başka bir ad seç", Ico::Warning);
  const auto f = patchedFile(O, doc->s->patches());
  if (!writeFile(to, {(const char*)f.data(), f.size()})) return toast("Dosya yazılamadı", Ico::Warning);
  toast(O.hasSignature ? "Yamalı kopya kaydedildi. Sayısal imzası artık geçersiz." : "Yamalı kopya kaydedildi", Ico::Save);
}
void saveList() {
  const std::wstring to = plat::pickSave(L"Yama listesini kaydet", toWide(doc->name) + L".1337", {{L"x64dbg yama listesi", L"*.1337"}});
  if (to.empty()) return;
  toast(writeFile(to, patchesToText(*doc->s->original, doc->s->patches())) ? "Liste kaydedildi" : "Dosya yazılamadı", Ico::Save);
}
void loadList() {
  const std::wstring from = plat::pickFile(L"Yama listesi aç", {{L"x64dbg yama listesi", L"*.1337;*.txt"}, {L"Bütün dosyalar", L"*.*"}});
  if (from.empty()) return;
  std::vector<u8> b;
  std::string err;
  Patches v = doc->s->patches();
  if (!readFile(from, b, err) || !patchesFromText(*doc->s->original, {(const char*)b.data(), b.size()}, v, err)) return toast(err, Ico::Warning);
  doc->s->setPatches(std::move(v)), touched();
  toast("Yamalar yüklendi", Ico::Folder);
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    if (!same) g_page = {};
    g_page.of = nullptr;
  });
  return true;
}();

}  // namespace

void drawPatches() {
  PatchPage& P = g_page;
  if (P.of != doc.get() || P.used != doc->s->patches()) P.build();
  const bool fixes = !doc->s->fixes().empty();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(22), px(18)});
  ImGui::BeginChild("yamalar", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar();
  {
    Use u(Face::Bold, 24);
    ImGui::TextUnformatted("Yamalar");
  }
  dimText("Özgün dosyaya dokunulmaz. Değişiklikler burada durur, istediğinde yamalı bir kopya kaydedersin.");
  gap(8);
  const bool any = !P.rows.empty();
  if (button("Yamalı kopyayı kaydet...", Look::Primary, Ico::Save, 0, any)) later([] { saveCopy(); });
  ImGui::SameLine();
  if (button("Yamasız hâliyle karşılaştır", Look::Outline, Ico::Compare, 0, any)) later([] { compareOriginal(); });
  ImGui::SameLine();
  if (button("Listeyi kaydet...", Look::Outline, Ico::Export, 0, any)) later([] { saveList(); });
  ImGui::SameLine();
  if (button("Liste yükle...", Look::Outline, Ico::Folder)) later([] { loadList(); });
  ImGui::SameLine();
  if (button("Hepsini geri al", Look::Plain, Ico::Undo, 0, any)) doc->s->setPatches({}), touched(), toast("Bütün yamalar kaldırıldı. Ctrl+Z geri getirir.", Ico::Undo);
  gap(8);
  if (fixes) {
    if (any) {
      const float h = ImGui::GetContentRegionAvail().y;
      ImGui::BeginChild("ust", {0, h * 0.55f}, 0, ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar);
    }
  }
  auto below = [&] {
    if (!fixes) return;
    if (any) ImGui::EndChild(), gap(10);
    {
      Use u(Face::Bold, 17);
      ImGui::TextUnformatted("Elle düzeltmeler");
    }
    dimText("Analize söylediklerin: nerede fonksiyon başlar ve biter, neresi veridir, hangi fonksiyon geri dönmez.");
    gap(6);
    drawFixes(ImGui::GetContentRegionAvail());
  };
  if (!any && fixes) return below(), ImGui::EndChild();
  if (!any) {
    emptyState(Ico::Pencil, "Henüz yama yok", "Assembly sayfasında bir komuta sağ tıklayıp Yama menüsünü aç ya da E tuşuna bas. Baytları Hex sayfasından da değiştirebilirsin. Aynı menüdeki Düzelt bölümü ise analizi düzeltir: fonksiyonun başı ve sonu, veri olan yerler.");
    ImGui::EndChild();
    return;
  }
  const auto e = P.grid.draw("yama", ImGui::GetContentRegionAvail(), {{"Adres", 128}, {"Yeri", -0.22f}, {"Özgün", -0.36f}, {"Yeni", -0.36f}, {"Bayt", 60}}, P.rows.size(), [&](size_t i, int c) -> Cell {
    const Row_& r = P.rows[i];
    switch (c) {
      case 0: return {hex(r.va), C.dim, true};
      case 1: return {r.where, r.func >= 0 ? C.func : C.dim, true};
      case 2: return {r.was, C.dim, true};
      case 3: return {r.now, C.text, true};
      default: return {std::to_string(r.n), C.off, false};
    }
  });
  if (e.context >= 0) ImGui::OpenPopup("yamasag");
  if (e.doubled >= 0) go(P.rows[(size_t)e.doubled].va, P.rows[(size_t)e.doubled].code ? Page::Asm : Page::Hex);
  if (P.grid.sel >= 0 && P.grid.sel < (int)P.rows.size() && beginMenu("yamasag")) {
    const size_t k = (size_t)P.grid.sel;
    if (ImGui::MenuItem("Oraya git")) go(P.rows[k].va, P.rows[k].code ? Page::Asm : Page::Hex);
    if (P.rows[k].code && ImGui::MenuItem("Komutu değiştir...")) askAsm(P.rows[k].va);
    if (ImGui::MenuItem("Bu yamayı geri al")) {
      Patches v = doc->s->patches();
      if (k < v.size()) v.erase(v.begin() + (ptrdiff_t)k);
      doc->s->setPatches(std::move(v)), touched();
    }
    endMenu();
  }
  below();
  ImGui::EndChild();
}

}  // namespace app
