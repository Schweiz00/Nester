// Neşter arayüzü - tip düzenleme: Tipler sayfası; değişkenin, fonksiyonun ve sayının sağ tık menüsündeki pencereler
#include "app.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

const UserTypes& types() {
  static UserTypes none64(true), none86(false);
  static std::shared_ptr<const UserTypes> keep;
  keep = doc->s->overrides()->types;
  return keep ? *keep : doc->img().x64 ? none64 : none86;
}

// Metnin altındaki durum satırı: hata kırmızı, değilse açıklama
void status(const std::string& err, const char* fine) {
  if (err.empty()) return dimText(fine, true);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  icon(d, Ico::Warning, {p.x + px(8), p.y + px(9)}, 15, C.bad);
  ImGui::SetCursorScreenPos({p.x + px(22), p.y});
  ImGui::PushStyleColor(ImGuiCol_Text, C.bad);
  ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(err.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

struct LocalDialog {
  u64 func = 0;
  Decompiled::VarInfo v;
  std::string name, type, err, asked = "\x01";
  bool typed = false;  // tipi kullanıcı mı vermişti
};
struct TextDialog {
  u64 va = 0;
  std::string text, was, err, asked = "\x01";
};

}  // namespace

void askLocal(u64 func, const Decompiled::VarInfo& v, bool onType) {
  auto s = std::make_shared<LocalDialog>();
  s->func = func, s->v = v, s->name = v.name, s->type = v.type;
  const auto o = doc->s->overrides();
  if (const auto* l = o->local(func, v.key)) s->typed = !l->type.text.empty(), s->type = s->typed ? l->type.text : v.type;
  openDialog("yerel", 520, [s, onType](bool opening) {
    title(s->v.param >= 0 ? "Parametre" : "Değişken");
    gap(2);
    caption("AD");
    if (opening && !onType) ImGui::SetKeyboardFocusHere();
    bool ok = input("##ad", "Boş bırakırsan özgün adına döner", s->name, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    gap(2);
    caption("TİP");
    if (opening && onType) ImGui::SetKeyboardFocusHere();
    ok |= input("##tip", "Hesap*, DWORD, char[16] ... boş: çözücü bulsun", s->type, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (s->asked != s->type) {
      s->asked = s->type, s->err.clear();
      UserTypes::Type t;
      if (!s->type.empty() && s->type != s->v.type) types().parseType(s->type, t, s->err, doc->s->knownClasses());
    }
    gap(4);
    status(s->err, s->v.param >= 0 ? "Parametrenin tipi yalnız bu fonksiyonda geçerli olur; çağıranlara da yansısın istersen fonksiyonun imzasını değiştir (Y)." : "Tip, değişkenin üzerinden okunan alanlara ve kopyalarına da yayılır.");
    gap(6);
    ok |= button("Kaydet", Look::Primary, Ico::None, 0, s->err.empty());
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok || !s->err.empty()) return;
    // Değişmeyen tip kullanıcı seçimi olarak yazılmaz: çözücü bulmayı sürdürsün
    const std::string t = s->typed || s->type != s->v.type ? s->type : "";
    const auto o2 = doc->s->overrides();
    const auto* l = o2->local(s->func, s->v.key);
    const std::string n = (l && !l->name.empty()) || s->name != s->v.name ? s->name : "";
    if (!doc->s->setLocal(s->func, s->v.key, n, t, s->err)) return;
    touched(), closeDialog();
  });
}

void askProto(u32 f) {
  auto s = std::make_shared<TextDialog>();
  s->va = doc->fn(f).va, s->text = s->was = doc->s->protoText(f);
  openDialog("imza", 820, [s](bool opening) {
    title("Fonksiyonun imzası");
    const int k = doc->p().functionIndex(s->va);
    dimText(std::format("{:X}   {}", s->va, k >= 0 ? funcTitle((u32)k) : "").c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##imza", "int ad(HWND pencere, const char* metin)", s->text, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue);
    if (s->asked != s->text) {
      s->asked = s->text, s->err.clear();
      ApiProto p;
      if (!s->text.empty()) types().parseProto(s->text, p, s->err, doc->s->knownClasses());
    }
    gap(4);
    status(s->err, "Parametre adları ve tipleri bu fonksiyonu çağıran her yere yansır. Boş bırakırsan çözücünün bulduğuna döner.");
    gap(6);
    ok |= button("Kaydet", Look::Primary, Ico::None, 0, s->err.empty());
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok || !s->err.empty()) return;
    if (s->text != s->was && !doc->s->setProto(s->va, s->text, s->err)) return;
    touched(), closeDialog();
  });
}

void askGlobalType(u64 va) {
  if (!doc->img().contains(va)) return;
  auto s = std::make_shared<TextDialog>();
  const auto o = doc->s->overrides();
  u64 base = va;
  if (const auto* t = o->globalAt(va, &base)) s->text = t->text;
  s->va = base, s->was = s->text;
  openDialog("genel", 560, [s](bool opening) {
    title("Genel değişkenin tipi");
    dimText(std::format("{:X}   {}", s->va, doc->p().label(s->va)).c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##genel", "Hesap[8], DWORD, const wchar_t* ...", s->text, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (s->asked != s->text) {
      s->asked = s->text, s->err.clear();
      UserTypes::Type t;
      if (!s->text.empty()) types().parseType(s->text, t, s->err, doc->s->knownClasses());
    }
    gap(4);
    status(s->err, "Bu adresi kullanan bütün fonksiyonlarda geçerli olur.");
    gap(6);
    ok |= button("Kaydet", Look::Primary, Ico::None, 0, s->err.empty());
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok || !s->err.empty()) return;
    if (s->text != s->was && !doc->s->setGlobalType(s->va, s->text, s->err)) return;
    touched(), closeDialog();
  });
}

// Çözücünün çıkardığı S1 gibi bir yapıyı kalıcı tipe çevirir. v verilirse o değişkenin tipi de yeni yapı olur.
void askStruct(const Decompiled& d, const std::string& name, u64 func, const Decompiled::VarInfo* v) {
  auto s = std::make_shared<TextDialog>();
  s->va = func;
  // Adı geçen öteki yapılar da gelir
  std::vector<std::string> need{name};
  auto textOf = [&](const std::string& n) -> const std::string* {
    for (auto& [k, t] : d.structs)
      if (k == n) return &t;
    return nullptr;
  };
  for (size_t i = 0; i < need.size(); i++)
    if (const std::string* t = textOf(need[i]))
      for (auto& [k, x] : d.structs)
        for (size_t p = t->find(k); p != t->npos; p = t->find(k, p + 1))
          if (!isalnum((u8)(*t)[p + k.size()]) && (*t)[p + k.size()] != '_' && (!p || (!isalnum((u8)(*t)[p - 1]) && (*t)[p - 1] != '_')) && std::find(need.begin(), need.end(), k) == need.end()) need.push_back(k);
  for (size_t i = need.size(); i-- > 0;)
    if (const std::string* t = textOf(need[i])) s->text += *t + "\n\n";
  std::shared_ptr<Decompiled::VarInfo> var = v ? std::make_shared<Decompiled::VarInfo>(*v) : nullptr;
  auto to = std::make_shared<std::string>("Yapi1");
  for (int i = 2; types().find(*to); i++) *to = std::format("Yapi{}", i);
  openDialog("yapi", 720, [s, name, var, to](bool opening) {
    title("Kalıcı tip yap");
    dimText("Alanların adlarını ve tiplerini düzenle. Bilinmeyen yerler dolgu olarak durur; uzaklıklar korunsun diye silme.", true);
    gap(4);
    caption("YAPININ ADI");
    if (opening) ImGui::SetKeyboardFocusHere();
    input("##ad", "Hesap", *to, px(300), Face::Mono, ImGuiInputTextFlags_AutoSelectAll);
    gap(4), caption("ALANLARI");
    editor("##metin", s->text, {-1, px(300)});
    gap(4);
    status(s->err, var ? ("Kaydedince " + var->name + " bu tipte olur.").c_str() : "Kaydedince Tipler sayfasında görünür.");
    gap(6);
    const bool ok = button("Kaydet", Look::Primary, Ico::None, 0, !to->empty());
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok) return;
    std::string t;  // S1 -> verilen ad, yalnız tam sözcükler
    for (size_t i = 0; i < s->text.size();) {
      size_t j = i;
      while (j < s->text.size() && (isalnum((u8)s->text[j]) || s->text[j] == '_' || (u8)s->text[j] >= 0x80)) j++;
      if (j == i) { t += s->text[i++]; continue; }
      const std::string w = s->text.substr(i, j - i);
      t += w == name ? *to : w;
      i = j;
    }
    if (!doc->s->addTypes(t, s->err)) return;
    if (var) {
      std::string e, ty = var->type;
      if (const size_t k = ty.find(name); k != ty.npos) ty.replace(k, name.size(), *to);
      const auto o = doc->s->overrides();
      const auto* l = o->local(s->va, var->key);
      doc->s->setLocal(s->va, var->key, l ? l->name : "", ty, e);
    }
    touched(), closeDialog(), toast(*to + " tipler arasına eklendi");
  });
}

// Sağ tık menüsündeki "Sayıyı göster" bölümü. at: satırın komutu
void numberMenu(u64 at, u64 value, int size) {
  if (!ImGui::BeginMenu("Sayıyı göster")) return;
  const auto o = doc->s->overrides();
  const auto it = o->numbers.find({at, value});
  const std::string now = it == o->numbers.end() ? "" : it->second;
  auto item = [&](const char* name, const char* form) {
    const std::string t = numberText(value, size, form);
    if (!t.empty() && ImGui::MenuItem(name, t.size() > 40 ? (t.substr(0, 40) + "...").c_str() : t.c_str(), now == form)) doc->s->setNumber(at, value, form), touched();
  };
  item("Onaltılık", "h"), item("Onluk", "d"), item("Onluk, işaretsiz", "u"), item("İkilik", "b"), item("Sekizlik", "o"), item("Karakter", "c"), item("Bitlerinin tersi", "n");
  const TypeScope scope(o->types.get(), doc->s->program->debug.get());
  const auto names = constantsOf(value);
  if (!names.empty()) ImGui::Separator();
  for (size_t i = 0; i < names.size() && i < 24; i++)
    if (ImGui::MenuItem(names[i].c_str(), nullptr, now == "=" + names[i])) doc->s->setNumber(at, value, "=" + names[i]), touched();
  if (!now.empty()) {
    ImGui::Separator();
    if (ImGui::MenuItem("Özgün hâline döndür")) doc->s->setNumber(at, value, ""), touched();
  }
  ImGui::EndMenu();
}

// ---------------------------------------------------------------- sayfa

namespace {

struct TypePage {
  std::string filter, used = "\x01", name, text, err, saved;
  std::vector<int> rows;
  Grid g;
  u64 version = ~0ull;
  bool fresh = false;  // yeni tip yazılıyor
};
TypePage g_types;

const bool g_reg = [] {
  onDocChange([](bool same) {
    if (!same) g_types = {};
    g_types.version = ~0ull;
  });
  return true;
}();

void compose(const std::string& text) { g_types.fresh = true, g_types.name.clear(), g_types.text = text, g_types.saved.clear(), g_types.err.clear(), g_types.g.sel = -1; }

void save() {
  TypePage& P = g_types;
  std::vector<std::string> made;
  if (!doc->s->addTypes(P.text, P.err, &made)) return;
  touched();
  P.err.clear(), P.fresh = false, P.saved = P.text;
  if (!made.empty()) P.name = made.back();
  P.used = "\x01";
  toast(made.size() == 1 ? made[0] + " kaydedildi" : std::format("{} tip kaydedildi", made.size()));
}

void importHeader() {
  const std::wstring path = plat::pickFile(L"C başlığı ekle", {{L"C başlıkları", L"*.h;*.hpp;*.c;*.txt"}, {L"Bütün dosyalar", L"*.*"}});
  if (path.empty()) return;
  std::vector<u8> d;
  std::string err;
  if (!readFile(path, d, err)) return toast(err, Ico::Warning);
  std::string t((const char*)d.data(), d.size());
  if (t.starts_with("\xEF\xBB\xBF")) t.erase(0, 3);
  std::vector<std::string> made;
  if (!doc->s->addTypes(t, err, &made)) {
    compose(t), g_types.err = err;  // metin açılır ki hata yerinde düzeltilsin
    return;
  }
  touched(), g_types.used = "\x01";
  toast(std::format("{} tip eklendi", made.size()));
}

}  // namespace

void drawTypes() {
  TypePage& P = g_types;
  const UserTypes& T = types();
  const auto& v = T.list();
  if (P.used != P.filter || P.version != doc->s->version()) {
    P.used = P.filter, P.version = doc->s->version(), P.rows.clear();
    auto lower = [](std::string s) {
      for (char& c : s) c = (char)tolower((u8)c);
      return s;
    };
    const std::string q = lower(P.filter);
    for (size_t i = 0; i < v.size(); i++)
      if (q.empty() || lower(v[i].name + " " + v[i].text).find(q) != std::string::npos) P.rows.push_back((int)i);
    P.g.sel = -1;
    for (size_t i = 0; i < P.rows.size(); i++)
      if (!P.fresh && v[(size_t)P.rows[i]].name == P.name) P.g.sel = (int)i;
    P.g.sortChanged = true;
  }
  pageHead("Tipler", v.empty() ? "" : std::format("{} tanım", v.size()), [&] {
    if (!v.empty()) search("##tip", "Tip ara", P.filter, px(260)), ImGui::SameLine(0, px(10));
    if (button("Yeni tip", v.empty() && !P.fresh ? Look::Primary : Look::Outline, Ico::Plus)) compose("struct Yeni {\n  int alan;\n};");
    ImGui::SameLine(0, px(8));
    if (button("Başlık dosyası ekle...", Look::Outline, Ico::Folder)) importHeader();
  });
  if (v.empty() && !P.fresh)
    return emptyState(Ico::Layers, "Henüz tip tanımlamadın",
                      "C bildirimi yazarak ya da .h dosyası ekleyerek kendi yapılarını tanıt. Sonra C kodunda bir değişkene sağ tıklayıp tipini ver; alan adları kendiliğinden yazılır. Kodda çıkan S1 gibi yapıları da oradan kalıcı tipe çevirebilirsin.");
  const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  const float lw = std::floor(z.x * 0.4f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(8), px(4)});
  ImGui::BeginChild("sol", {lw, z.y}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  const Grid::Event e = P.g.draw("tipler", ImGui::GetContentRegionAvail(), {{"Ad", -5}, {"Tür", 130}, {"Boy", 60, true}}, P.rows.size(), [&](size_t i, int c) -> Cell {
    const TypeDef& d = v[(size_t)P.rows[i]];
    if (c == 0) return {d.name, d.kind == TypeDef::Constant ? C.number : C.type, true};
    if (c == 1) return {typeKindName(d.kind), C.dim};
    return {d.size ? std::to_string(d.size) : "", C.dim};
  });
  if (P.g.sortChanged) {
    std::stable_sort(P.rows.begin(), P.rows.end(), [&](int a, int b) {
      const TypeDef &x = v[(size_t)(P.g.desc ? b : a)], &y = v[(size_t)(P.g.desc ? a : b)];
      return P.g.sort == 1 ? std::tie(x.kind, x.name) < std::tie(y.kind, y.name) : P.g.sort == 2 ? std::tie(x.size, x.name) < std::tie(y.size, y.name) : x.name < y.name;
    });
    for (size_t i = 0; i < P.rows.size(); i++)
      if (v[(size_t)P.rows[i]].name == P.name) P.g.sel = (int)i;
    P.g.sortChanged = false;
  }
  if (P.g.sel >= 0 && P.g.sel < (int)P.rows.size() && (e.clicked >= 0 || v[(size_t)P.rows[(size_t)P.g.sel]].name != P.name)) {
    const TypeDef& d = v[(size_t)P.rows[(size_t)P.g.sel]];
    P.fresh = false, P.name = d.name, P.text = P.saved = d.text, P.err.clear();
  }
  ImGui::EndChild();
  ImGui::GetWindowDrawList()->AddRectFilled({p.x + lw, p.y}, {p.x + lw + 1, p.y + z.y}, C.border);
  ImGui::SetCursorScreenPos({p.x + lw + 1, p.y});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(16), px(14)});
  ImGui::BeginChild("sag", {z.x - lw - 1, z.y}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  if (P.name.empty() && !P.fresh) {
    dimText("Düzenlemek için soldan bir tip seç.", true);
    ImGui::EndChild();
    return;
  }
  title(P.fresh ? "Yeni tip" : P.name.c_str());
  gap(4);
  const float room = ImGui::GetContentRegionAvail().y;
  editor("##tanim", P.text, {-1, std::clamp(room * 0.45f, px(140), px(420))});
  gap(4);
  status(P.err, "struct, union, enum, typedef, #define ve #pragma pack yazılabilir. Aynı adlı tanım yenisiyle değişir.");
  gap(6);
  const bool changed = P.fresh || P.text != P.saved;
  if (button("Kaydet", Look::Primary, Ico::Save, 0, changed) || (changed && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter, false))) save();
  ImGui::SameLine();
  if (P.fresh) {
    if (button("Vazgeç", Look::Plain)) P.fresh = false;
  } else if (button("Sil", Look::Plain, Ico::Trash)) {
    if (doc->s->removeType(P.name, P.err)) touched(), toast(P.name + " silindi", Ico::Trash), P.name.clear();
  }
  // Yerleşim
  if (const ApiStruct* s = P.fresh ? nullptr : T.structure(P.name)) {
    const int w = doc->img().x64 ? 0 : 1;
    gap(8), caption(std::format("YERLEŞİM  {} BAYT", s->size[w]).c_str());
    i32 end = 0;
    for (auto& q : s->f) {
      const ImVec2 a = ImGui::GetCursorScreenPos();
      const float full = ImGui::GetContentRegionAvail().x;
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (q.off[w] > end) {
        ui::text(d, {a.x + px(60), a.y + px(2)}, C.off, std::format("{} bayt boşluk", q.off[w] - end), Face::Text, 13.5f);
        ImGui::Dummy({full, px(19)});
      }
      const ImVec2 b = ImGui::GetCursorScreenPos();
      ui::text(d, {b.x, b.y + px(2)}, C.off, std::format("+{:X}", q.off[w]), Face::Mono, 14);
      textClip(d, {b.x + px(60), b.y + px(2)}, full * 0.45f, C.type, q.type + (q.array ? "[]" : ""), Face::Mono, 14);
      textClip(d, {b.x + px(66) + full * 0.45f, b.y + px(2)}, full * 0.55f - px(130), C.text, q.name, Face::Mono, 14);
      ui::text(d, {b.x + full - px(50), b.y + px(2)}, C.off, std::to_string(q.size[w]), Face::Mono, 14);
      ImGui::Dummy({full, px(20)});
      end = std::max(end, q.off[w] + (i32)q.size[w]);
    }
  } else if (const auto* en = P.fresh ? nullptr : T.enumeration(P.name)) {
    gap(8), caption("DEĞERLER");
    for (auto& [n, x] : *en) {
      const ImVec2 b = ImGui::GetCursorScreenPos();
      const float full = ImGui::GetContentRegionAvail().x;
      textClip(ImGui::GetWindowDrawList(), {b.x, b.y + px(2)}, full * 0.6f, C.text, n, Face::Mono, 14);
      ui::text(ImGui::GetWindowDrawList(), {b.x + full * 0.62f, b.y + px(2)}, C.number, x > 9 ? std::format("{}  0x{:X}", x, x) : std::to_string(x), Face::Mono, 14);
      ImGui::Dummy({full, px(20)});
    }
  }
  ImGui::EndChild();
}

}  // namespace app
