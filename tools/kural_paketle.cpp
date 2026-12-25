// Detect It Easy kural klasörünü tek dosyada toplar: kural_paketle <klasör> <çıktı>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

int wmain(int n, wchar_t** a) {
  if (n != 3) return 2;
  namespace fs = std::filesystem;
  std::map<std::string, std::string> files;
  for (auto& e : fs::recursive_directory_iterator(a[1])) {
    if (!e.is_regular_file()) continue;
    std::ifstream f(e.path(), std::ios::binary);
    std::string t((std::istreambuf_iterator<char>(f)), {});
    if (!f && !f.eof()) return 1;
    if (t.starts_with("\xEF\xBB\xBF")) t.erase(0, 3);
    const auto name = fs::relative(e.path(), a[1]).generic_u8string();
    files[std::string(name.begin(), name.end())] = std::move(t);
  }
  std::ofstream o(a[2], std::ios::binary);
  for (auto& [name, text] : files) {
    const std::uint32_t h[2] = {(std::uint32_t)name.size(), (std::uint32_t)text.size()};
    o.write((const char*)h, sizeof h) << name << text;
  }
  return o.flush() && !files.empty() ? 0 : 1;
}
