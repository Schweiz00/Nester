// Neşter - öteki bilgisayarla konuşulan şifreli yol (uzaktan hata ayıklama).
// Çekirdek ve nester-uzak.exe aynı dosyayı kullanır; yalnız Windows'un kendi kitaplıklarına dayanır: Winsock ve CNG.
//
// El sıkışma: iki taraf birer geçici P-256 anahtarı ve rastgele sayı yollar. Ortak anahtar, bunların ortak sırrından ve
// şifreden (PBKDF2) türetilir; iki taraf da şifreyi bildiğini kanıtlar. Dinleyen biri şifreyi deneyerek bulamaz.
// Sonrası AES-256-GCM: [boy 4][şifreli: tür 1, içerik][etiket 16], her yönün kendi anahtarı ve sayacı vardır.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace nester {

class Channel {
 public:
  static constexpr int kPort = 40470;
  static constexpr size_t kMost = 1 << 20;  // bir iletinin en çok baytı

  // Bağlanır ve şifreyi kanıtlar; olmazsa boş döner, nedeni err'dedir
  static std::unique_ptr<Channel> connect(const std::string& host, int port, const std::string& key, std::string& err, int ms = 6000);
  // Kabul edilmiş bağlantının öteki ucu. Şifre yanlışsa boş döner; socket her durumda buraya geçer
  static std::unique_ptr<Channel> accept(uintptr_t socket, const std::string& key, std::string& err);
  ~Channel();
  Channel(const Channel&) = delete;

  bool send(char type, const void* data, size_t n);  // birkaç iş parçacığından çağrılabilir
  bool send(char type, const std::string& s = {}) { return send(type, s.data(), s.size()); }
  bool recv(char& type, std::string& data);          // tek iş parçacığından; bağlantı kapanınca false
  void shut();                                       // bekleyen send ve recv uyanır
  std::string peer() const;                          // karşı tarafın adresi

 private:
  Channel() = default;
  bool raw(bool out, void* p, size_t n);
  bool shake(bool server, const std::string& key, std::string& err);
  struct Way {
    void* key = nullptr;
    uint64_t count = 0;
  };
  bool crypt(Way& w, bool seal, uint8_t* p, size_t n, uint32_t size, uint8_t* tag);
  uintptr_t s_ = ~(uintptr_t)0;
  Way out_, in_;
  std::vector<uint8_t> buf_, got_;
  std::mutex m_;
};

std::string randomKey();                              // "K7F3M-92QDX": yazması kolay, tahmin edilemez
std::string fileHash(const std::wstring& path);       // dosyanın SHA-256'sı, onaltılık; okunamazsa boş
std::string hashOf(const void* p, size_t n);

}  // namespace nester
