// Neşter - iki programı karşılaştırma: hangi fonksiyon hangisinin karşılığı, ne kadar değişmiş, satır satır fark
#pragma once
#include "nester/session.h"

namespace nester {

enum class MatchHow : u8 { None, Name, Code, Anchor, Calls, Order, Shape };
NESTER_API const char* matchHowName(MatchHow h);

struct FuncMatch {
  i32 a = -1, b = -1;  // Program::funcs indeksleri; -1: ötekinde karşılığı yok
  float same = 0;      // 0-1; 1: adresler dışında birebir aynı
  MatchHow how = MatchHow::None;
};

struct ProgramDiff {
  std::vector<FuncMatch> funcs;   // en çok değişenden aza, sonra tek tarafta olanlar
  std::vector<i32> toB, toA;      // fonksiyon -> karşılığı
  size_t equal = 0, changed = 0, onlyA = 0, onlyB = 0;
  std::vector<std::string> stringsA, stringsB;  // yalnız bir tarafta geçen metinler
  std::vector<std::string> importsA, importsB;  // yalnız bir tarafta kullanılan API'ler
};
// cancel true olursa boş döner
NESTER_API ProgramDiff compare(const Program& a, const Program& b, const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);

using DiffSpans = std::vector<std::pair<u32, u32>>;  // satırın parçaları: başlangıç, boy
// Yan yana gösterilecek satır: ikisi de varsa ve changed değilse aynı
struct DiffRow {
  i32 a = -1, b = -1;
  bool changed = false;
  DiffSpans da, db;  // changed: farklı olan parçalar
};

struct CodeDiff {
  std::vector<CodeLine> a, b;
  std::vector<DiffRow> rows;
  size_t changed = 0;  // aynı olmayan satır sayısı
};
// Karşılıklı iki fonksiyonun C kodu ya da Assembly'si. Adresi değişen adlar, etiketler ve yerel değişkenlerin numaraları
// hep aynı karşılığa denk geldikleri sürece fark sayılmaz.
NESTER_API CodeDiff diffCode(const ProgramDiff& d, const Session& a, const Session& b, i32 fa, i32 fb, bool assembly);

// Kodun adresten bağımsız özeti: aynı fonksiyon başka dosyada, başka adreste de aynı değeri verir. insns: komut sayısı
NESTER_API u64 functionHash(const Program& p, const Function& f, size_t* insns = nullptr);
// Komut komut: adresleri ve özetleri
NESTER_API void functionCode(const Program& p, const Function& f, std::vector<u64>& at, std::vector<u64>& code);

}  // namespace nester
