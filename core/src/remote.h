// Neşter - uzaktan hata ayıklama: öteki bilgisayardaki nester-uzak.exe ile konuşan yol (iletiler: uzak/uzak.cpp).
// Hata ayıklama parçası, incelenen dosya ve yanındaki DLL'leri eksikse kendisi yollar; oradaki yardımcının boruları buradan okunur.
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>

#include "channel.h"
#include "link.h"
#include "nester/debugger.h"

namespace nester {

class RemoteLink : public HelperLink {
 public:
  std::function<void(const std::string&)> progress;  // ne yapıldığı: "Dosyalar gönderiliyor: %40"
  std::atomic<bool>* cancel = nullptr;

  bool open(const DebugRemote& r, std::string& err);                              // bağlanır, karşıyı tanır
  bool prepare(bool x64, const std::wstring& bin, std::string& err);              // hata ayıklama parçasını yollar ve başlatır
  // Buradaki dosyanın oradaki yolu (gerekirse gönderilir)
  bool target(const std::wstring& path, std::wstring& there, std::string& err);   // yanındaki DLL'leriyle
  bool plugin(const std::wstring& path, bool x64, std::wstring& there, std::string& err);
  bool put(const std::wstring& path, const std::string& name, std::wstring& there, std::string& err);
  bool sameFile(const std::wstring& here, const std::string& path, bool x64, std::string& err);  // oradaki dosya buradakinin aynısı mı
  bool get(const std::string& name, const std::wstring& to, std::string& err);    // oradaki dosyayı getirir
  void erase(const std::string& name);
  bool processes(std::vector<DebugProcess>& v, std::string& err);

  const std::string& name() const { return name_; }  // öteki bilgisayarın adı
  std::string about() const;                         // "DESKTOP-1, Windows 11 (26300), 64 bit"
  std::wstring there(const std::string& name) const;  // gönderilen dosyanın oradaki tam yolu: "x64dbg/x64/a.dll"
  bool lost() const { return lost_; }                // yardımcı kapanmadan bağlantı koptu

  int read(char* b, int n) override;
  int write(const char* b, int n) override;
  void finish() override;
  bool ended(int ms) override;
  void kill() override;

 private:
  struct Local { std::wstring path; std::string name; };
  bool request(char type, const std::string& d, char want, std::string& reply, std::string& err);
  bool answer(char want, std::string& reply, std::string& err);
  bool done(const std::string& reply, std::string& err);
  bool send(const std::vector<Local>& files, const char* what, std::string& err);
  void take(char type, std::string& d);

  std::unique_ptr<Channel> c_;
  std::string name_, system_;
  std::wstring folder_, bin_;
  bool x64_ = true, admin_ = false;
  // Yardımcı başlayınca bağlantıyı yalnız read() okur, yanıtları bekleyene o verir
  std::atomic<bool> tunnel_ = false, lost_ = false;
  std::mutex asking_, m_;
  std::condition_variable cv_;
  std::atomic<bool> gone_ = false;
  bool have_ = false;
  char kind_ = 0;
  std::string reply_, in_;
  size_t at_ = 0;
  void* sink_ = nullptr;  // gelen dosya
};

}  // namespace nester
