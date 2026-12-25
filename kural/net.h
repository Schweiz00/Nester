// .NET dosyasının üst verisi (ECMA-335, II.22-25): tipler, yöntemler, alanlar, metinler
#pragma once
#include "nester/pe.h"

namespace nester::kural {

struct Net {
  // Adlar görüntünün içini gösterir: her satırı aynı uzun ada bağlı bozuk dosya belleği doldurmasın. Net, Image'dan uzun yaşamaz.
  struct Type {
    std::string_view space, name;
    u32 firstField = 0, firstMethod = 0;
  };
  struct Method {
    std::string_view name;
    u32 rva = 0, owner = 0;  // owner: types içinde 1'den başlayan sıra, 0: yok
    u16 flags = 0;
    std::span<const u8> signature;
    bool body = false, handlers = false;
    i64 code = -1;           // dosyadaki yeri
    u32 size = 0;
  };
  bool ok = false;
  std::string version, module, assembly;
  std::vector<Type> types;       // [0] boş; sıra numarası 1'den başlar
  std::vector<Method> methods;   // [0] boş
  std::vector<std::string_view> fields;  // [0] boş
  std::unordered_set<std::string> strings, userStrings;
  i64 entry = -1;                // giriş yönteminin gövdesi, dosyadaki yeri
  i64 blobAt = -1;
  u32 blobSize = 0;

  bool type(std::string_view space, std::string_view name) const;
  bool field(std::string_view space, std::string_view type, std::string_view name) const;
  bool method(std::string_view space, std::string_view type, std::string_view name) const;
  bool calls(const Image& I, u32 caller, u32 callee) const;
  std::optional<std::string> userString(const Image& I, u32 token) const;

 private:
  friend Net readNet(const Image& I);
  i64 usAt_ = -1;
  u32 usSize_ = 0;
};
Net readNet(const Image& I);

}  // namespace nester::kural
