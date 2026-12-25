// Neşter arayüzü - x64dbg eklentileri: kullanıcının eklediği ya da Neşter'le gelen dosyalar, açık olanlar program başlatılınca yüklenir
#include <algorithm>
#include <filesystem>

#include "app.h"
#include "debug.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

struct Plug {
  std::wstring path;
  bool x64 = true, shipped = false, there = true;
};

bool is64(const std::wstring& p) { return p.size() > 5 && _wcsicmp(p.c_str() + p.size() - 5, L".dp64") == 0; }
bool is32(const std::wstring& p) { return p.size() > 5 && _wcsicmp(p.c_str() + p.size() - 5, L".dp32") == 0; }

// Neşter'le gelenler: x64dbg'nin kendiliğinden yüklediği klasörde değil, yanında durur
std::vector<Plug> shipped() {
  static std::vector<Plug> v;
  static bool done = false;
  if (done) return v;
  done = true;
  for (const wchar_t* k : {L"x64", L"x32"}) {
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(moduleDir()) / L"x64dbg" / k / L"eklentiler", ec))
      if (const std::wstring p = e.path().wstring(); is64(p) || is32(p)) v.push_back({p, is64(p), true});
  }
  return v;
}

// Neşter'le gelenlerin ne işe yaradığı; use: günlükteki komut satırına ya da bir ifadeye yazılacak örnekler
struct About {
  const wchar_t* file;
  const char *name, *what, *use;
  bool on;  // kullanıcı kapatmadıkça açık
};
const About* aboutOf(const std::wstring& stem) {
  static const About all[] = {
      {L"rtti", "Sınıf adları (RTTI)", "Bir nesnenin adresinden C++ sınıfının adını ve üst sınıflarını bulur.", "rtti rcx", true},
      {L"LabelPEB", "PEB ve PE alan adları", "Süreç bilgisinin ve modül başlığının alanlarını ifadelerde adıyla kullandırır.", "PEB.BeingDebugged   PEB.ProcessHeap   kernel32:PE.AddressOfEntryPoint", true},
      {L"PEHeaderDumpUtilities", "PE başlığını yazdırma", "Bellekteki bir modülün başlıklarını, bölümlerini ve veri dizinlerini günlüğe döker.", "pedumpSections rip   pedumpPEHeader   pedumpDataDirectories", true},
      {L"StackContains", "Çağrı yığınında arama", "Durma koşulunda \"bu fonksiyondan mı gelindi\" diye sordurur.", "stack.contains(rsp, 140001234)", true},
      {L"TimeStampFormat", "Günlükte saat", "Günlüğe yazan durma noktalarının yazısına o anki saati ekletir.", "{timestamp@0}", true},
      {L"ScyllaHide", "Hata ayıklayıcıyı gizleme (ScyllaHide)", "Programa kanca DLL'i yerleştirip PEB bayraklarını, NtQueryInformationProcess, zaman ve pencere sorgularını temizler; anti-debug denetimleri hata ayıklayıcıyı görmez. Ayarlar yanındaki scylla_hide.ini dosyasında, menüsü Eklentiler sekmesinde.", "", true},
      {L"TitanHide", "Çekirdekten gizleme (TitanHide)", "Hata ayıklayıcıyı çekirdek düzeyinde gizler. TitanHide sürücüsü kurulu ve çalışır durumda olmalı; yoksa günlüğe uyarı yazar, başka bir şey yapmaz.", "", true},
      {L"regstep", "Her adımda yazmaçlar", "Adım adım giderken bütün yazmaçları günlüğe yazar. Günlüğü çabuk doldurur, gerekince aç.", "", false},
  };
  for (auto& a : all)
    if (_wcsicmp(stem.c_str(), a.file) == 0) return &a;
  return nullptr;
}
std::wstring stemOf(const std::wstring& p) { return std::filesystem::path(p).stem().wstring(); }

bool isOn(const Plug& p) {
  for (auto& [q, on] : cfg.plugins)
    if (_wcsicmp(q.c_str(), p.path.c_str()) == 0) return on;
  const About* a = p.shipped ? aboutOf(stemOf(p.path)) : nullptr;
  return a && a->on;
}
void setOn(const std::wstring& p, bool v) {
  for (auto& [q, on] : cfg.plugins)
    if (_wcsicmp(q.c_str(), p.c_str()) == 0) return void((on = v, saveSettings()));
  cfg.plugins.push_back({p, v}), saveSettings();
}

std::vector<Plug> all() {
  std::vector<Plug> v = shipped();
  for (auto& [p, on] : cfg.plugins)
    if (std::none_of(v.begin(), v.end(), [&](const Plug& x) { return _wcsicmp(x.path.c_str(), p.c_str()) == 0; })) {
      std::error_code ec;
      v.push_back({p, is64(p), false, std::filesystem::exists(p, ec)});
    }
  return v;
}

// Program çalışıyorsa hemen yükler
void loadNow(const Plug& p) {
  if (!debugAlive() || doc->img().x64 != p.x64) return;
  debugWork.post("", [d = doc, path = p.path] {
    std::string err;
    const bool ok = d->s->debugger().loadPlugin(path, err);
    later([ok, err] { ok ? toast("Eklenti yüklendi", Ico::Link) : toast("Eklenti yüklenemedi: " + err, Ico::Warning); });
  });
}

void askAdd() {
  const std::wstring p = plat::pickFile(L"x64dbg eklentisi seç", {{L"x64dbg eklentileri (.dp64, .dp32)", L"*.dp64;*.dp32"}});
  if (p.empty()) return;
  if (!is64(p) && !is32(p)) return toast("Bu bir x64dbg eklentisi değil (.dp64 ya da .dp32 olmalı)", Ico::Warning);
  // Eklenti bu bilgisayarda çalışan koddur: açmadan önce bir kez sorulur
  openDialog("eklentiekle", 520, [p](bool) {
    title("Bu eklenti eklensin mi?");
    dimText(toUtf8(p).c_str(), true);
    gap(4);
    dimText("Eklenti, bu bilgisayarda senin yetkilerinle çalışan bir programdır. Yalnız güvendiğin yerden aldıklarını ekle.", true);
    gap(8);
    if (button("Ekle ve aç", Look::Primary, Ico::Plus)) setOn(p, true), loadNow({p, is64(p)}), closeDialog(), toast("Eklenti eklendi", Ico::Link);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
  });
}

}  // namespace

std::vector<std::wstring> pluginsToLoad(bool x64) {
  std::vector<std::wstring> v;
  for (auto& p : all())
    if (p.there && p.x64 == x64 && isOn(p)) v.push_back(p.path);
  return v;
}

void drawPlugins() {
  // Neşter'le gelenlerin 64 ve 32 biti tek kartta durur
  std::vector<std::vector<Plug>> v;
  for (auto& p : all()) {
    auto it = std::find_if(v.begin(), v.end(), [&](const auto& g) { return p.shipped && g[0].shipped && _wcsicmp(stemOf(g[0].path).c_str(), stemOf(p.path).c_str()) == 0; });
    if (it == v.end()) v.push_back({p});
    else it->push_back(p);
  }
  auto rank = [](const std::vector<Plug>& g) { const About* a = g[0].shipped ? aboutOf(stemOf(g[0].path)) : nullptr; return !g[0].shipped ? 0 : a ? 1 + (int)(a - aboutOf(L"rtti")) : 99; };
  std::stable_sort(v.begin(), v.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
  pageHead("Eklentiler", v.empty() ? "" : std::format("{} eklenti", v.size()), [] {
    if (button("Eklenti ekle...", Look::Primary, Ico::Plus)) later([] { askAdd(); });
  });
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("eklentiler", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  ImGui::BeginChild("kol", {std::min(ImGui::GetContentRegionAvail().x, px(900)), 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  dimText("x64dbg için yazılmış eklentiler Neşter'de de çalışır: dosyasını (.dp64 ya da .dp32) ekle, düğmesini aç. Açık olanlar program başlatılırken yüklenir. Komutları hata ayıklayıcı sayfasının Günlük sekmesine, menüleri Eklentiler sekmesine gelir. x64dbg'nin kendi penceresine çizim yapan eklentilerin o kısmı görünmez.", true);
  gap(8);
  if (v.empty()) {
    beginCard("yok", {0, 0}, 20, ImGuiChildFlags_AutoResizeY);
    title("Henüz eklenti yok");
    dimText("Eklenti ekle düğmesiyle bilgisayarındaki bir eklenti dosyasını seç.");
    endCard();
  }
  int i = 0;
  std::wstring gone;
  for (auto& g : v) {
    const Plug& p = g[0];
    const About* a = p.shipped ? aboutOf(stemOf(p.path)) : nullptr;
    ImGui::PushID(i++);
    beginCard("e", {0, 0}, 14, ImGuiChildFlags_AutoResizeY);
    const float w = ImGui::GetContentRegionAvail().x;
    bool on = isOn(p);
    const ImVec2 q = ImGui::GetCursorScreenPos();
    if (toggle(a ? a->name : toUtf8(stemOf(p.path)).c_str(), on)) {
      for (auto& x : g) {
        setOn(x.path, on);
        if (on) loadNow(x);
      }
      if (!on && debugAlive()) toast("Program yeniden başlatılınca kapanır", Ico::Info);
    }
    const ImVec2 next = ImGui::GetCursorScreenPos();
    if (p.shipped) {
      ImGui::SetCursorScreenPos({q.x + w - px(100), q.y});
      chip("Neşter'le geldi", C.accent, toUtf8(stemOf(p.path)).c_str());
    } else {
      ImGui::SetCursorScreenPos({q.x + w - px(100), q.y});
      chip(p.x64 ? "64 bit" : "32 bit", C.dim, p.x64 ? "64 bit programlarda yüklenir" : "32 bit programlarda yüklenir");
      if (ImGui::SameLine(0, px(6)); iconButton("sil", Ico::Trash, "Listeden çıkar (dosya silinmez)", true, false, 24)) gone = p.path;
    }
    ImGui::SetCursorScreenPos(next);
    if (a) {
      dimText(a->what, true);
      if (*a->use) {
        const ImVec2 t = ImGui::GetCursorScreenPos();
        textClip(ImGui::GetWindowDrawList(), t, w, C.func, a->use, Face::Mono, 14);
        ImGui::Dummy({w, px(20)});
      }
    } else {
      const std::string path = toUtf8(p.path);
      const ImVec2 t = ImGui::GetCursorScreenPos();
      textClip(ImGui::GetWindowDrawList(), t, w, p.there ? C.off : C.bad, p.there ? path : "Dosya yerinde yok: " + path, Face::Text, 14);
      ImGui::Dummy({w, px(20)});
    }
    endCard();
    gap(2);
    ImGui::PopID();
  }
  if (!gone.empty()) std::erase_if(cfg.plugins, [&](auto& x) { return x.first == gone; }), saveSettings();
  ImGui::EndChild();
  ImGui::EndChild();
}

}  // namespace app
