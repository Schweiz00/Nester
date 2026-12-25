#include "nester/resource.h"

namespace nester {
namespace {

// Aynı kaynağın dilleri arasından: Türkçe, dilsiz, ilk bulunan
int pickResource(const Image& I, std::string_view type, const std::string& name) {
  int best = -1, rank = 0;
  for (size_t i = 0; i < I.resources.size(); i++) {
    const Resource& r = I.resources[i];
    if (r.type != type || r.name != name) continue;
    const int k = (r.lang & 0x3FF) == 0x1F ? 3 : !r.lang ? 2 : 1;
    if (k > rank) rank = k, best = (int)i;
  }
  return best;
}
std::string utf16(const u8* p, size_t n) {
  std::wstring w(n, 0);
  std::memcpy(w.data(), p, n * 2);
  return toUtf8(w);
}

struct Rule {
  const char* api;   // A / W eki olmadan
  i8 name, type;     // argüman sırası; type < 0: sabit tür
  const char* fixed;
};
const Rule kRules[] = {
    {"LoadString", 1, -1, "STRING"}, {"LoadIcon", 1, -1, "GROUP_ICON"}, {"LoadCursor", 1, -1, "GROUP_CURSOR"}, {"LoadBitmap", 1, -1, "BITMAP"}, {"LoadMenu", 1, -1, "MENU"},
    {"LoadAccelerators", 1, -1, "ACCELERATOR"}, {"DialogBoxParam", 1, -1, "DIALOG"}, {"CreateDialogParam", 1, -1, "DIALOG"}, {"FindResource", 1, 2, nullptr}, {"FindResourceEx", 2, 1, nullptr},
    {"LoadImage", 1, 2, "?"}, {"LoadIconMetric", 1, -1, "GROUP_ICON"}, {"LoadIconWithScaleDown", 1, -1, "GROUP_ICON"},
};
const char* const kTypes[] = {"", "CURSOR", "BITMAP", "ICON", "MENU", "DIALOG", "STRING", "FONTDIR", "FONT", "ACCELERATOR", "RCDATA", "MESSAGETABLE", "GROUP_CURSOR", "", "GROUP_ICON", "", "VERSION", "", "", "", "", "ANICURSOR", "ANIICON", "HTML", "MANIFEST"};

}  // namespace

std::string resourceString(const Image& I, u32 id) {
  const int k = pickResource(I, "STRING", std::to_string(id / 16 + 1));
  if (k < 0) return "";
  u64 at = I.base + I.resources[(size_t)k].rva;
  const u64 end = at + I.resources[(size_t)k].size;
  for (u32 i = 0; i < 16; i++) {
    u16 n = 0;
    if (at + 2 > end || !I.read(at, n) || at + 2 + n * 2ull > end) return "";
    if (i == id % 16) {
      const u8* p = I.at(at + 2, n * 2ull);
      return p ? utf16(p, n) : "";
    }
    at += 2 + n * 2ull;
  }
  return "";
}

std::string dialogTitle(const Image& I, const std::string& name) {
  const int k = pickResource(I, "DIALOG", name);
  if (k < 0) return "";
  u64 at = I.base + I.resources[(size_t)k].rva;
  const u64 end = at + I.resources[(size_t)k].size;
  u16 a = 0, b = 0;
  if (!I.read(at, a) || !I.read(at + 2, b)) return "";
  at += a == 1 && b == 0xFFFF ? 26 : 18;  // DLGTEMPLATEEX : DLGTEMPLATE
  // Menü ve pencere sınıfı: 0, FFFF + sıra ya da metin
  for (int i = 0; i < 2; i++) {
    u16 c = 0;
    if (!I.read(at, c)) return "";
    at += 2;
    if (c == 0xFFFF) at += 2;
    else
      while (c && at < end && I.read(at, c)) at += 2;
  }
  size_t n = 0;
  for (u16 c = 1; at + n * 2 < end && n < 512 && I.read(at + n * 2, c) && c; n++) {}
  const u8* p = I.at(at, n * 2 + 1);
  return p ? utf16(p, n) : "";
}

std::vector<ResourceUse> findResourceUses(const Program& P, const FunctionMap& m) {
  std::vector<ResourceUse> r;
  const Image& I = *P.img;
  if (I.resources.empty()) return r;
  auto value = [&](const CallUse::Arg& a) -> std::string {  // sıra numarası ya da ad
    if (!a.known) return "";
    if (a.value < 0x10000) return std::to_string(a.value);
    const StringItem* s = P.stringAt(a.value);
    return !s ? "" : s->text.size() > 1 && s->text[0] == '#' ? s->text.substr(1) : s->text;
  };
  for (u32 f = 0; f < m.info.size(); f++)
    for (auto& c : m.info[f].calls) {
      std::string n = c.name;
      if (n.size() > 2 && (n.back() == 'A' || n.back() == 'W') && islower((u8)n[n.size() - 2])) n.pop_back();
      for (const Rule& k : kRules) {
        if (n != k.api || c.args.size() <= (size_t)std::max(k.name, k.type)) continue;
        ResourceUse u;
        u.at = c.at, u.func = f, u.api = c.name, u.name = value(c.args[(size_t)k.name]);
        if (u.name.empty() || u.name == "0") break;
        if (k.type >= 0) {
          const CallUse::Arg& t = c.args[(size_t)k.type];
          if (!t.known) break;
          if (k.fixed) u.type = t.value == 0 ? "BITMAP" : t.value == 1 ? "GROUP_ICON" : t.value == 2 ? "GROUP_CURSOR" : "";
          else if (t.value < std::size(kTypes)) u.type = kTypes[t.value];
          else u.type = value(t);
        } else {
          u.type = k.fixed;
        }
        if (u.type.empty()) break;
        if (u.type == "STRING") {
          const u32 id = (u32)strtoul(u.name.c_str(), nullptr, 10);
          u.text = resourceString(I, id), u.index = pickResource(I, "STRING", std::to_string(id / 16 + 1));
          if (u.text.empty()) u.index = -1;
        } else {
          std::string up = u.name;
          for (char& q : up) q = (char)toupper((u8)q);
          u.index = pickResource(I, u.type, u.name);
          if (u.index < 0) u.index = pickResource(I, u.type, up);
          if (u.index >= 0) u.name = I.resources[(size_t)u.index].name;
          if (u.type == "DIALOG") u.text = dialogTitle(I, u.name);
        }
        // Dosyada olmayanlar Windows'un kendi simge ve imleçleridir
        if (u.index >= 0) r.push_back(std::move(u));
        break;
      }
    }
  std::sort(r.begin(), r.end(), [](const ResourceUse& a, const ResourceUse& b) { return a.at < b.at; });
  return r;
}

}  // namespace nester
