// Neşter'in çekirdeğinden hata ayıklayıcıya gereken parçalar: komut çözücü, assembler, GCC/Rust ad çözücüsü.
// Dosyalar buradan katılıyor ki nesne dosyalarının yolunda klasör adındaki Türkçe harf geçmesin (bağlayıcı açamıyor).
#include "../core/src/common.cpp"
#include "../core/src/x86_decode.cpp"
#include "../core/src/assemble.cpp"
#include "../core/src/itanium.cpp"

namespace nester {
const Section* Image::sectionAt(u64) const { return nullptr; }
std::string shortStd(const std::string& s) { return s; }
}  // namespace nester
