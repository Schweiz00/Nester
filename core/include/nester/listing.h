// Neşter - bütün görüntünün satır satır dökümü: kod, metinler, işaretçiler, ham veri. Arayüzdeki komut görünümü de
// dosyaya yazılan döküm de bunu kullanır.
#pragma once
#include "nester/program.h"

namespace nester {

struct AsmToken {
  enum Kind : u8 { Text, Mnemonic, Branch, CallOp, Register, Number, Func, Label, Data, String, Import, Comment, Note, Directive };
  u32 pos = 0, len = 0;
  Kind kind = Text;
  u64 ref = 0;  // Func, Label, Data, String, Import: gösterdiği adres; Number: değer
};

struct ListLine {
  enum Kind : u8 { Blank, Section, Title, Info, Name, Code, Data };
  Kind kind = Blank;
  u64 va = 0;
  u32 size = 0;        // satırın kapladığı bayt
  i32 func = -1;       // Program::funcs
  std::string text;    // adres ve baytlar hariç
  std::vector<AsmToken> tokens;
};

// Komutu renklendirme bilgisiyle yazar; yanındaki yorumları da ekler
NESTER_API std::string formatTokens(const Program& p, const x86::Insn& in, std::vector<AsmToken>& out, bool remarks = true);

class NESTER_API Listing {
 public:
  explicit Listing(const Program& p);

  size_t size() const { return total_; }
  // Adresin bulunduğu satır. Fonksiyon başında, başlık satırları değil komutun kendisi; exact değilse başlığın ilk satırı
  size_t lineOf(u64 va, bool exact = true) const;
  ListLine line(size_t i) const;
  // Satırın adresi (metin üretmeden)
  u64 addressOf(size_t i) const;

  struct Chunk {
    enum Kind : u8 { SectionHead, Code, Align, Text, Imp, Pointers, Bytes, Zeros, Value };
    u64 va = 0;
    u32 line = 0;     // ilk satır
    u32 bytes = 0;
    i32 func = -1;
    u16 block = 0;    // Code: fonksiyonun bloğu
    u8 head = 0;      // öndeki başlık satırı sayısı
    Kind kind = Code;
    bool entry = false;  // Code: fonksiyonun ilk bloğu
  };
  const std::vector<Chunk>& chunks() const { return chunks_; }

 private:
  void code(u64 a, u64 b);
  void data(u64 a, u64 b);
  void push(Chunk c, u32 lines);
  const std::vector<u64>& insns(size_t chunk) const;
  void head(const Chunk& c, u32 k, ListLine& r) const;

  const Program& P;
  std::vector<Chunk> chunks_;
  size_t total_ = 0;
  struct Site {
    u64 start, end;
    u32 func, block;
  };
  std::vector<Site> sites_;
  std::vector<u64> marks_;  // veri başlangıçları: başvurulan adresler ve adı olanlar
  mutable size_t cached_ = SIZE_MAX;
  mutable std::vector<u64> insns_;
  mutable std::mutex lock_;
};

}  // namespace nester
