// Kuralların sorduğu PE bilgileri. Image'daki işlenmiş hâl yerine dosyadaki ham kayıtlar gerekiyor:
// sıra numaraları, adsız kaynaklar ve içe aktarma özeti özgün programdakiyle aynı çıkmalı.
#pragma once
#include "net.h"

namespace nester::kural {

struct Pe {
  struct Sec {
    std::string name;
    u32 rva = 0, vsize = 0, off = 0, size = 0, flags = 0;
  };
  struct Lib {
    std::string name;
    std::vector<std::string> functions;  // sıra numarasıyla alınanlar "12"
    u32 hash = 0;
  };
  struct Res {
    u32 type = 0, id = 0;
    std::string typeName, idName;
    i64 off = -1;
    u32 size = 0;
  };
  explicit Pe(const Image& I);

  const Image& I;
  std::span<const u8> d;
  size_t nt = 0, opt = 0;
  std::vector<Sec> sections;
  std::vector<Lib> libs;
  std::vector<Res> resources;
  std::vector<std::string> exports;           // sıraya göre; adsız olan boş
  std::vector<std::array<u32, 3>> debug;      // tür, dosyadaki yer, boy
  u32 hash32 = 0;
  u64 hash64 = 0;
  i64 ep = -1;                                // giriş noktasının dosyadaki yeri
  std::string fixedVersion;                   // "3.3"

  u64 num(i64 at, int n, bool big = false) const;
  i64 toOffset(u64 rva) const;
  i64 toRva(i64 offset) const;
  int sectionOf(u32 rva) const;               // yoksa -1
  std::string text(i64 at, i64 most) const;   // Latin-1 -> UTF-8, sıfırda biter
};
std::string latin(std::string_view s);

}  // namespace nester::kural
