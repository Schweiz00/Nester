// Neşter arayüzü - biçimli uzun yazı: yapay zekânın yanıtı ve komut çıktıları. Ene göre kırılır; adresler ve adlar tıklanır
#pragma once
#include "app.h"

namespace app {

class Rich {
 public:
  void set(const std::string& text, bool plain = false);  // plain: biçimsiz, sabit genişlikli yazı
  const std::string& text() const { return text_; }
  float height(float w);  // yerleşimi hazırlar; en, yazı ve dosya değişmediyse önceki
  void draw(ImVec2 at);   // ekranda görünen satırları çizer; bir öğe olarak yer kaplar

 private:
  enum Style : u8 { Normal, Strong, Code, Head, Dim };
  struct Piece {
    float x, y;
    u32 at, len;
    Style style;
    u64 va;  // 0: bağlantı değil
  };
  struct Box {
    float y, h;
    bool line;  // yalnız altı çizili satır (tablo)
  };
  void build(float w);
  static ui::Face faceOf(Style s);
  static float sizeOf(Style s);

  std::string text_;
  bool plain_ = false, ready_ = false;
  float w_ = 0, h_ = 0, z_ = 0;
  const void* doc_ = nullptr;
  std::vector<Piece> pieces_;
  std::vector<Box> boxes_;
};

// Yazıdaki bir sözcüğün gösterdiği adres, yoksa 0; code: kod biçimindeyse API adları da sayılır
u64 placeOf(std::string_view word, bool code);

}  // namespace app
