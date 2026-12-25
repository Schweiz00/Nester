#include "nester/fixes.h"

namespace nester {

std::string fixText(const Fix& f, u64 va) {
  std::string s;
  switch (f.place) {
    case Fix::Func: s = "burada fonksiyon başlar" + (f.size ? std::format(", {:X} adresinde biter", va + f.size) : std::string()); break;
    case Fix::Inner: s = "burada fonksiyon başlamaz"; break;
    case Fix::Data: s = std::format("veri, {} bayt", f.size); break;
    case Fix::None: break;
  }
  if (f.returns >= 0) s += std::string(s.empty() ? "" : "; ") + (f.returns ? "geri döner" : "geri dönmez");
  return s;
}

// "d RVA YER BOY DÖNÜŞ"; yer: f fonksiyon, i iç kod, v veri, - yok. Dönüş: 1, 0 ya da -
std::string fixLines(const Fixes& v) {
  std::string s;
  for (auto& [rva, f] : v) s += std::format("d {:X} {} {:X} {}\n", rva, "-fiv"[f.place], f.size, f.returns < 0 ? "-" : f.returns ? "1" : "0");
  return s;
}

Fixes fixesFrom(std::string_view s) {
  Fixes r;
  for (size_t i = s.find('\n'); i != s.npos && ++i < s.size();) {
    const size_t j = s.find('\n', i);
    const std::string ln(s.substr(i, j == s.npos ? s.npos : j - i));
    i = j;
    unsigned rva = 0, size = 0;
    char place = 0, back = 0;
    if (!ln.starts_with("d ") || sscanf_s(ln.c_str(), "d %X %c %X %c", &rva, &place, 1u, &size, &back, 1u) != 4) continue;
    static const char kinds[] = "-fiv";
    const char* k = place ? strchr(kinds, place) : nullptr;
    if (!k) continue;
    Fix f{(Fix::Place)(k - kinds), (i8)(back == '1' ? 1 : back == '0' ? 0 : -1), size};
    if (!f.empty() && (f.place != Fix::Data || size)) r[rva] = f;
  }
  return r;
}

}  // namespace nester
