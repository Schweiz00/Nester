// Neşter - dosyanın kendi hata ayıklama bilgisi (Go'nun tip kayıtları, PDB, DWARF): tipler ve bildirimler.
// Kullanıcının tiplerinden sonra, Windows başlıklarından önce bakılır.
#pragma once
#include "nester/usertypes.h"

namespace nester {

class NESTER_API DebugInfo {
 public:
  virtual ~DebugInfo() = default;
  virtual const ApiStruct* structure(std::string_view name) const = 0;
  virtual const ApiProto* callback(std::string_view) const { return nullptr; }
  virtual const UserTypes::Values* enumeration(std::string_view) const { return nullptr; }
};

}  // namespace nester
