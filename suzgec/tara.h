// Neşter - bir süreci PE-sieve'in tarayıcılarından geçirir
#pragma once
#include <functional>

#include "bellek.h"

namespace nester::sieve {

struct Request {
  DWORD pid = 0;
  bool ending = false, dump = false;
  std::vector<Own> own;
  std::vector<Area> hidden;
  std::vector<uint64_t> started;  // hata ayıklayıcının gördüğü iş parçacıklarının başladığı adresler
};
// Bulguları (U, Y), en sonda da "S durum modül-sayısı süre-ms bilgi" satırını verir. folder: dökümlerin klasörü
void scan(const Request& r, const std::wstring& folder, const std::function<void(const std::string&)>& write);

}  // namespace nester::sieve
