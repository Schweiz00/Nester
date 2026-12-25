// Neşter - JSON: yapay zekâ bağlantısının satırlarını okuyan ve yazan küçük değer türü
#pragma once
#include "nester/common.h"

namespace nester {

class NESTER_API Json {
 public:
  enum Kind : u8 { Null, Bool, Number, Text, Array, Object };
  using Field = std::pair<std::string, Json>;

  Json() = default;
  Json(bool b) : kind_(Bool), flag_(b) {}
  Json(int n) : Json((i64)n) {}
  Json(i64 n) : kind_(Number), text_(std::to_string(n)) {}
  Json(u64 n) : kind_(Number), text_(std::to_string(n)) {}
  Json(double n);
  Json(std::string s) : kind_(Text), text_(std::move(s)) {}
  Json(std::string_view s) : Json(std::string(s)) {}
  Json(const char* s) : Json(std::string(s)) {}
  static Json object(std::vector<Field> f = {});
  static Json array(std::vector<Json> v = {});

  // Sorunlu girdide false; iç içe en çok 64 kat. Yarım kalan UTF-16 çiftleri ve geçersiz baytlar U+FFFD olur
  static bool parse(std::string_view s, Json& out, std::string* err = nullptr);
  std::string dump() const;  // tek satır

  Kind kind() const { return kind_; }
  bool null() const { return kind_ == Null; }
  // Alan yoksa ya da bu bir nesne değilse boş değer; aynı ad iki kez geçiyorsa sonuncusu
  const Json& operator[](std::string_view key) const;
  bool has(std::string_view key) const;
  const std::vector<Json>& items() const { return items_; }
  const std::vector<Field>& fields() const { return fields_; }
  // Türü uymuyorsa verilen karşılık
  const std::string& str() const;
  double num(double otherwise = 0) const;
  bool flag(bool otherwise = false) const { return kind_ == Bool ? flag_ : otherwise; }

  Json& set(std::string key, Json v);  // boş değeri nesneye çevirir
  Json& add(Json v);                   // boş değeri diziye çevirir

 private:
  friend struct JsonReader;
  void write(std::string& s) const;
  Kind kind_ = Null;
  bool flag_ = false;
  std::string text_;  // Text: metin; Number: yazıldığı gibi (istemcinin numarası aynen geri yollanır)
  std::vector<Json> items_;
  std::vector<Field> fields_;
};

}  // namespace nester
