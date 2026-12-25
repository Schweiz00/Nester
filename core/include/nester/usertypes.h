// Neşter - kullanıcının tanımladığı tipler: C bildirimlerinden struct, union, enum, typedef, sabit
#pragma once
#include "nester/api.h"

namespace nester {

struct TypeDef {
  enum Kind : u8 { Struct, Union, Enum, Alias, Callback, Constant } kind = Struct;
  std::string name;  // tanımladığı (ilk) ad
  std::string text;  // kaynak metni
  u32 size = 0;
};
NESTER_API const char* typeKindName(TypeDef::Kind k);

// Değişmez bir kopya olarak paylaşılır: düzenleme yeni bir nesne üretir.
class NESTER_API UserTypes {
 public:
  explicit UserTypes(bool x64);
  ~UserTypes();
  UserTypes(const UserTypes& o);
  UserTypes& operator=(const UserTypes& o);

  // C bildirimlerini ekler; aynı adlısının yerine geçer. Hatada hiçbir şey değişmez, err "satır 3: ..." biçimindedir.
  bool add(std::string_view source, std::string& err, std::vector<std::string>* names = nullptr);
  bool remove(const std::string& name, std::string& err);  // başka bir tanım kullanıyorsa kaldırılmaz
  std::string source() const;                              // hepsinin metni, sırayla
  const std::vector<TypeDef>& list() const;
  const TypeDef* find(std::string_view name) const;
  bool empty() const { return list().empty(); }

  // "HWND", "const Hesap*", "char[16]". Kod ve ad ApiParam'daki gibidir.
  struct Type {
    std::string code, name;
    u32 count = 0;  // dizi: eleman sayısı
    u32 size = 0;   // toplam bayt
  };
  // opaque: alanları bilinmeyen ama adı geçerli sınıflar (RTTI'dan gelenler)
  using Opaque = std::function<bool(const std::string&)>;
  bool parseType(std::string_view text, Type& t, std::string& err, const Opaque& opaque = {}) const;
  // "int __stdcall ad(HWND h, char* s, ...)"; çağrı kuralı yazılmadıysa conv 0 olur
  bool parseProto(std::string_view text, ApiProto& p, std::string& err, const Opaque& opaque = {}) const;

  const ApiStruct* structure(std::string_view name) const;  // adı, işaretçi adı ("PHESAP") ya da başka adı
  const ApiProto* callback(std::string_view name) const;
  using Values = std::vector<std::pair<std::string, u64>>;
  const Values* enumeration(std::string_view name) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> im_;
};

// Kapsam boyunca, bu iş parçacığında findStruct / findCallback / constantName önce kullanıcının tiplerine (t),
// sonra dosyanın kendi tiplerine (d) bakar
class DebugInfo;
struct NESTER_API TypeScope {
  explicit TypeScope(const UserTypes* t, const DebugInfo* d = nullptr);
  ~TypeScope();
  TypeScope(const TypeScope&) = delete;

 private:
  const UserTypes* old_;
  const DebugInfo* oldD_;
};
NESTER_API const UserTypes* scopeTypes();
NESTER_API const DebugInfo* scopeDebug();
NESTER_API const UserTypes::Values* findEnum(std::string_view name);  // kapsamdaki tiplerden; yoksa nullptr

// Windows başlıklarındaki tip adının kodu: "DWORD" -> "u4", "LPCWSTR" -> "pw2", "WNDPROC" -> "pf"; yapılar ve bilinmeyenler boş
NESTER_API std::string apiTypeCode(const std::string& name);

}  // namespace nester
