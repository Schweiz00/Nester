// Kural DLL'ini gerektiğinde yükler. DLL yoksa program onsuz çalışır.
#include "nester/rules.h"

#include <windows.h>

namespace nester {

RuleRun runRules(const Image& I, const std::atomic<bool>* cancel) {
  using Run = void (*)(const Image*, const std::atomic<bool>*, RuleRun*);
  static const Run run = [] {
    const HMODULE m = LoadLibraryExW((moduleDir() + L"\\nester_kural.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    return m ? (Run)GetProcAddress(m, "nesterRunRules") : nullptr;
  }();
  RuleRun r;
  if (I.kind != Image::Pe || I.live || I.file.size() < 0x100) return r.err = "Kurallar yalnız diskteki EXE ve DLL dosyalarında çalışır", r;
  if (!run) return r.err = "nester_kural.dll bulunamadı", r;
  run(&I, cancel, &r);
  return r;
}

std::string ruleTypeName(const std::string& t) {
  static const std::pair<const char*, const char*> k[] = {
      {"packer", "Paketleyici"}, {"protector", "Koruyucu"}, {"protection", "Koruma"}, {"cryptor", "Şifreleyici"}, {"obfuscator", "Karıştırıcı"}, {"compiler", "Derleyici"},
      {"linker", "Bağlayıcı"}, {"language", "Dil"}, {"library", "Kitaplık"}, {"installer", "Kurulum paketi"}, {"sfx", "Kendini açan arşiv"}, {"archive", "Arşiv"},
      {"tool", "Araç"}, {"sign tool", "İmza aracı"}, {"joiner", "Dosya birleştirici"}, {"game engine", "Oyun motoru"}, {"crack", "Kırma izi"}, {"debug data", "Hata ayıklama bilgisi"},
      {"operation system", "İşletim sistemi"}, {"format", "Biçim"}, {"marker", "İz"}, {"player", "Oynatıcı"}, {"emulator", "Öykünücü"}, {"cruncher", "Paketleyici"},
      {"malware", "Zararlı yazılım"}, {"licensing", "Lisanslama"}, {"self-displayer", "Kendini gösteren belge"}, {"other", "Öteki"}};
  for (auto& [a, b] : k)
    if (t == a) return b;
  return t;
}

bool ruleShown(const RuleHit& h) { return h.type != "operation system"; }

std::string rulesText(const RuleRun& r) {
  std::string s;
  for (auto& h : r.hits)
    if (ruleShown(h)) s += "  " + ruleTypeName(h.type) + (h.guess ? " (tahmin)" : "") + ": " + h.text() + "\n";
  if (r.cut) s += "  (süre doldu, liste eksik olabilir)\n";
  if (!r.err.empty()) s += "  (kurallar çalışmadı: " + r.err + ")\n";
  return s;
}

}  // namespace nester
