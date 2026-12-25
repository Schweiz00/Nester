// Neşter - koruyucu ve paketleyici tanıma
#pragma once
#include "nester/pe.h"

namespace nester {

// Koruyucunun kendi kodunu ve verisini koyduğu bölümler [baş, son)
NESTER_API std::vector<std::pair<u64, u64>> protectorZones(const Image& img);

// Dosyanın nasıl paketlendiği. Yalnız tanır.
struct PackerId {
  enum Kind : u8 {
    Packer,      // sıkıştırıcı: UPX, ASPack ...
    Protector,   // koruyucu: VMProtect, Themida ...
    Installer,   // kurulum paketi ya da betik saran program: NSIS, Inno Setup, PyInstaller ...
    Obfuscator,  // .NET karıştırıcısı: ConfuserEx ...
  };
  Kind kind = Packer;
  std::string name;
  int confidence = 0;            // 0-100
  std::vector<std::string> why;  // neye bakılarak anlaşıldığı
  std::vector<u64> at;           // kanıt: adresler
};
// Güvene göre çoktan aza
NESTER_API std::vector<PackerId> identifyPackers(const Image& img);
NESTER_API const char* packerKindName(PackerId::Kind k);

}  // namespace nester
