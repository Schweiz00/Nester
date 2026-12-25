// Neşter - iki program arasında satır satır konuşma: açık pencere ile onu yapay zekâya bağlayan nester-cli arasında
#pragma once
#include "nester/common.h"

namespace nester {

// Adlandırılmış borunun bir ucu. Okuyan bir, yazan birkaç iş parçacığı olabilir; close() bekleyenleri uyandırır
class NESTER_API LinePipe {
 public:
  explicit LinePipe(void* handle);  // FILE_FLAG_OVERLAPPED ile açılmış; kapatmak buna düşer
  ~LinePipe();
  bool write(std::string line);              // satır sonunu kendi koyar; karşı taraf 15 sn okumazsa false
  bool read(std::string& line, int ms = -1);  // kapandıysa ya da süre dolduysa false
  void close();

 private:
  struct Impl;
  std::unique_ptr<Impl> i_;
};

// Pencerenin borusu: \\.\pipe\nester-asistan-<süreç no>
NESTER_API std::wstring bridgeName(u32 pid);
// Süreç, bu programın yanındaki NAME dosyasından mı çalışıyor
NESTER_API bool isOurs(u32 pid, const wchar_t* name);

}  // namespace nester
