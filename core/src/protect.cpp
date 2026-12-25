// Paketleyici, koruyucu ve kurulum paketi tanıma: bölüm adları, giriş noktasındaki baytlar, dosyadaki izler.
#include "nester/protect.h"

namespace nester {

std::vector<std::pair<u64, u64>> protectorZones(const Image& I) {
  std::vector<std::pair<u64, u64>> z;
  for (auto& s : I.sections) {
    const std::string& n = s.name;
    const bool vmp = n.rfind(".vmp", 0) == 0;
    const bool themida = n.find("themida") != n.npos || n.find("winlice") != n.npos;
    if ((vmp || themida) && s.exec()) z.push_back({I.base + s.rva, I.base + s.rva + s.vsize});
  }
  return z;
}

const char* packerKindName(PackerId::Kind k) {
  static const char* const n[] = {"paketleyici", "koruyucu", "kurulum paketi", ".NET karıştırıcı"};
  return n[(size_t)k];
}

namespace {

struct Entry {
  const char* name;
  PackerId::Kind kind;
  bool x64;
  const char* bytes;  // giriş noktasındaki baytlar; ?? her şey
};
const Entry kEntries[] = {
    {"UPX", PackerId::Packer, false, "60 BE ?? ?? ?? ?? 8D BE"},
    {"UPX", PackerId::Packer, true, "53 56 57 55 48 8D 35 ?? ?? ?? ?? 48 8D BE"},
    {"ASPack", PackerId::Packer, false, "60 E8 03 00 00 00 E9 EB 04 5D 45 55 C3 E8 01"},
    {"PECompact", PackerId::Packer, false, "B8 ?? ?? ?? ?? 50 64 FF 35 00 00 00 00 64 89 25 00 00 00 00 33 C0 89 08 50 45 43"},
    {"MPRESS", PackerId::Packer, false, "60 E8 00 00 00 00 58 05 ?? ?? 00 00 8B 30 03 F0"},
    {"MPRESS", PackerId::Packer, true, "57 56 53 51 52 41 50 48 8D 05 ?? ?? ?? ?? 48 8B 30 48 03 F0"},
    {"FSG", PackerId::Packer, false, "87 25 ?? ?? ?? ?? 61 94 55 A4 B6 80 FF 13"},
    {"Petite", PackerId::Packer, false, "B8 ?? ?? ?? ?? 66 9C 60 50"},
    {"NsPack", PackerId::Packer, false, "9C 60 E8 00 00 00 00 5D"},
    {"MEW", PackerId::Packer, false, "E9 ?? ?? ?? FF 0C ?? ?? ?? 00 00 00 00"},
    {"ASProtect", PackerId::Protector, false, "68 01 ?? ?? ?? E8 01 00 00 00 C3 C3"},
    {"Themida / WinLicense", PackerId::Protector, false, "B8 ?? ?? ?? ?? 60 0B C0 74"},
    {"Armadillo", PackerId::Protector, false, "55 8B EC 6A FF 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 58"},
};

struct SectionName {
  const char* prefix;
  const char* name;
  PackerId::Kind kind;
};
const SectionName kSections[] = {
    {"UPX", "UPX", PackerId::Packer}, {".aspack", "ASPack", PackerId::Packer}, {".adata", "ASPack / ASProtect", PackerId::Packer}, {".MPRESS", "MPRESS", PackerId::Packer},
    {"PEC2", "PECompact", PackerId::Packer}, {"pec1", "PECompact", PackerId::Packer}, {"PECompact", "PECompact", PackerId::Packer}, {".petite", "Petite", PackerId::Packer},
    {".nsp", "NsPack", PackerId::Packer}, {"nsp", "NsPack", PackerId::Packer}, {"MEW", "MEW", PackerId::Packer}, {"kkrunchy", "kkrunchy", PackerId::Packer}, {".y0da", "Yoda's Crypter", PackerId::Packer},
    {".vmp", "VMProtect", PackerId::Protector}, {".themida", "Themida / WinLicense", PackerId::Protector}, {".winlice", "Themida / WinLicense", PackerId::Protector}, {".enigma", "Enigma Protector", PackerId::Protector},
    {".aspr", "ASProtect", PackerId::Protector}, {".obsidium", "Obsidium", PackerId::Protector}, {".arma", "Armadillo", PackerId::Protector}, {".svkp", "SVK Protector", PackerId::Protector}, {".yP", "Yoda's Protector", PackerId::Protector},
    {".wixburn", "WiX (Burn)", PackerId::Installer}, {".ndata", "NSIS", PackerId::Installer}, {"_winzip_", "WinZip SFX", PackerId::Installer},
};

struct Trace {
  const char* text;
  const char* name;
  PackerId::Kind kind;
  bool wide;      // UTF-16 olarak aranır
  bool managed;   // yalnız .NET
  int confidence;
};
const Trace kTraces[] = {
    {"Nullsoft.NSIS.exehead", "NSIS", PackerId::Installer, false, false, 95},
    {"NullsoftInst", "NSIS", PackerId::Installer, false, false, 90},
    {"Inno Setup Setup Data", "Inno Setup", PackerId::Installer, false, false, 95},
    {"JR.Inno.Setup", "Inno Setup", PackerId::Installer, false, false, 90},
    {"InstallShield", "InstallShield", PackerId::Installer, true, false, 60},
    {"7-Zip.7zipInstall", "7-Zip SFX", PackerId::Installer, false, false, 90},
    {"7zS.sfx", "7-Zip SFX", PackerId::Installer, true, false, 80},
    {"WinRAR.SFX", "WinRAR SFX", PackerId::Installer, false, false, 90},
    {"WINRAR.SFX", "WinRAR SFX", PackerId::Installer, false, false, 90},
    {"AU3!EA0", "AutoIt betiği", PackerId::Installer, false, false, 90},
    {"MEI\014\013\012\013\016", "PyInstaller (Python)", PackerId::Installer, false, false, 95},
    {"PyInstaller archive", "PyInstaller (Python)", PackerId::Installer, false, false, 60},
    {"Nuitka", "Nuitka (Python)", PackerId::Installer, false, false, 50},
    {"PKG_EXECPATH", "pkg (Node.js)", PackerId::Installer, false, false, 60},
    {"ConfusedByAttribute", "ConfuserEx", PackerId::Obfuscator, false, true, 90},
    {"SmartAssembly.Attributes", "SmartAssembly", PackerId::Obfuscator, false, true, 90},
    {"DotfuscatorAttribute", "Dotfuscator", PackerId::Obfuscator, false, true, 85},
    {"NETReactor", ".NET Reactor", PackerId::Obfuscator, false, true, 60},
    {"BabelObfuscatorAttribute", "Babel Obfuscator", PackerId::Obfuscator, false, true, 90},
};

bool matches(const Image& I, u64 va, const char* pat) {
  for (const char* c = pat; *c; va++) {
    while (*c == ' ') c++;
    if (!*c) break;
    if (*c == '?') {
      while (*c == '?') c++;
      if (!I.contains(va)) return false;
      continue;
    }
    const u8* p = I.at(va);
    char* e = nullptr;
    if (!p || *p != (u8)strtoul(c, &e, 16)) return false;
    c = e;
  }
  return true;
}

}  // namespace

std::vector<PackerId> identifyPackers(const Image& I) {
  std::vector<PackerId> r;
  auto add = [&](const std::string& name, PackerId::Kind k, int conf, std::string why, u64 at = 0) {
    auto it = std::find_if(r.begin(), r.end(), [&](const PackerId& q) { return q.name == name; });
    if (it == r.end()) r.push_back({k, name, 0, {}, {}}), it = r.end() - 1;
    // Ayrı kanıtlar güveni artırır
    it->confidence = std::min(99, std::max(it->confidence, conf) + (it->why.empty() ? 0 : 8));
    if (std::find(it->why.begin(), it->why.end(), why) == it->why.end()) it->why.push_back(std::move(why));
    if (at && std::find(it->at.begin(), it->at.end(), at) == it->at.end()) it->at.push_back(at);
  };
  // Bölüm adları. Adı değiştirmek kolaydır; tek başına kesin sayılmaz.
  for (auto& s : I.sections)
    for (auto& k : kSections)
      if (s.name.starts_with(k.prefix)) {
        add(k.name, k.kind, 80, "“" + s.name + "” bölümü", I.base + s.rva);
        break;
      }
  for (auto& e : kEntries)
    if (I.entryRva && e.x64 == I.x64 && matches(I, I.entry(), e.bytes)) add(e.name, e.kind, 85, "giriş noktasındaki komutlar", I.entry());
  // UPX, bölüm adları değiştirilse de başlığına imzasını bırakır
  if (!I.sections.empty()) {
    const std::string_view head((const char*)I.mem.data(), std::min<size_t>(I.mem.size(), 0x1000));
    if (const size_t k = head.find("UPX!"); k != head.npos) add("UPX", PackerId::Packer, 90, "başlıktaki “UPX!” imzası", I.base + k);
  }
  // Dosyada geçen izler: kurulum paketleri büyük olur, yalnız başı ve sonu yeterli
  {
    const std::string_view all((const char*)I.file.data(), I.file.size());
    const size_t lim = 16u << 20;
    for (auto& t : kTraces) {
      if (t.managed != I.managed && t.managed) continue;
      std::string n = t.text;
      if (t.wide) {
        std::string w;
        for (char c : n) w += c, w += '\0';
        n = std::move(w);
      }
      size_t k = all.substr(0, lim).find(n);
      if (k == all.npos && all.size() > lim) {
        const size_t q = all.size() - std::min(all.size() - lim, lim);
        k = all.substr(q).find(n);
        if (k != all.npos) k += q;
      }
      if (k != all.npos) add(t.name, t.kind, t.confidence, std::string("dosyadaki “") + (t.text[0] == 'M' && t.text[1] == 'E' ? "MEI" : t.text) + "” izi");
    }
  }
  // Adı değiştirilmiş koruyucu: asıl bölümler dosyada boş, giriş noktası sonradan eklenen bölümde
  if (const Section* e = I.entryRva ? I.sectionAt(I.entry()) : nullptr; e && !I.managed) {
    size_t hollow = 0;
    for (auto& s : I.sections) hollow += &s < e && !s.rawSize && s.vsize > 0x1000 && s.name != ".bss" && s.name != ".textbss";
    const u8* p = I.at(I.entry(), 10);
    const bool pushCall = p && p[0] == 0x68 && p[5] == 0xE8;  // push sayı ; call
    const bool pushJmp = p && p[0] == 0x68 && p[5] == 0xE9;
    // Aynı adın 0, 1, 2 ekli bölümleri: ".abc0", ".abc1"
    bool numbered = false;
    for (auto& a : I.sections)
      for (auto& b : I.sections)
        if (&a < &b && a.name.size() > 2 && a.name.size() == b.name.size() && a.name.back() == '0' && b.name.back() == '1' && !a.name.compare(0, a.name.size() - 1, b.name, 0, b.name.size() - 1)) numbered = true;
    if (e != &I.sections[0] && (pushCall || pushJmp) && (hollow >= 2 || numbered) && e->entropy > 6.5)
      add("VMProtect", PackerId::Protector, hollow >= 2 && numbered ? 80 : 60, pushCall ? "sonradan eklenen bölümde “push, call” ile başlıyor" : "sonradan eklenen bölümde “push, jmp” ile başlıyor", I.entry());
    // Themida / WinLicense: adları boşluk olan bölümler, her DLL'den tek fonksiyon
    size_t blank = 0;
    for (auto& s : I.sections) blank += !s.name.empty() && s.name.find_first_not_of(" .") == s.name.npos;
    std::map<std::string, size_t> per;
    for (auto& m : I.imports)
      if (!m.delay) per[m.dll]++;
    const bool single = !per.empty() && std::all_of(per.begin(), per.end(), [](auto& q) { return q.second == 1; });
    const bool boot = std::any_of(I.sections.begin(), I.sections.end(), [](const Section& s) { return s.name == ".boot"; });
    if ((blank >= 2 || boot) && single && e != &I.sections[0]) add("Themida / WinLicense", PackerId::Protector, blank >= 2 && boot ? 85 : 65, "adsız bölümler ve her DLL'den tek içe aktarma", I.entry());
  }
  std::stable_sort(r.begin(), r.end(), [](const PackerId& a, const PackerId& b) { return a.confidence > b.confidence; });
  return r;
}

}  // namespace nester
