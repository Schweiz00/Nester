// Neşter - yardımcı programla (nester-ayikla) konuşma: bu bilgisayarda borularla, öteki bilgisayarda şifreli bağlantının içinden.
// HelperProcess'i nester-uzak.exe de kullanır: orada yardımcıyı o başlatır.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nester {

struct HelperLink {
  virtual ~HelperLink() = default;
  virtual int read(char* b, int n) = 0;          // gelen bayt sayısı; 0: kapandı
  virtual int write(const char* b, int n) = 0;   // yazılan; 0: kapandı
  virtual void finish() = 0;                     // başka istek yok: yardımcı kendini kapatır
  virtual bool ended(int ms) = 0;                // kapandı mı; en çok ms bekler
  virtual void kill() = 0;                       // hemen kapatır; bekleyen read ve write uyanır
  virtual uint32_t crashed() { return 0; }       // yardımcı çöktüyse hata kodu
  virtual void allowForeground() {}              // yardımcının açacağı pencere (eklenti ayarları) öne gelebilsin
};

class HelperProcess : public HelperLink {
 public:
  ~HelperProcess() override;
  // exe: yardımcı; dir: x64dbg'nin ayar ve kayıt klasörü
  bool start(const std::wstring& exe, const std::wstring& dir, std::string& err, const wchar_t* role = nullptr);
  int read(char* b, int n) override;
  int write(const char* b, int n) override;
  void finish() override;
  bool ended(int ms) override;
  void kill() override;
  uint32_t crashed() override;
  void allowForeground() override;

 private:
  void *process_ = nullptr, *in_ = nullptr, *out_ = nullptr;
};

struct ProcessInfo {
  uint32_t pid = 0;
  bool x64 = false;
  std::wstring name, title;  // title: görünen penceresinin başlığı
};
std::vector<ProcessInfo> processList();  // ada göre sıralı

}  // namespace nester
