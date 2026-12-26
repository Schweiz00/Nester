// Neşter - yapay zekâ bağlantısı: AI programlarının araçlarla konuştuğu biçim (Model Context Protocol) ve komut öbekleri.
// Taşıyıcıdan habersizdir: satırları çağıran verir, çağıran yollar (bkz. pipe.h, cli/mcp.cpp, gui/bridge.cpp)
#pragma once
#include <atomic>
#include <mutex>

#include "nester/common.h"

namespace nester {

class Session;

struct ToolAnswer {
  bool ok = true;
  std::string text;
};

// Süren bir istek. İsteyen vazgeçebilir; çalıştıran, nerede beklediğini söyleyebilir
class NESTER_API ToolCall {
 public:
  bool stopped() const { return stop_; }
  void cancel();
  // Vazgeçilince bir kez çağrılır; vazgeçilmişse hemen. Boş verilirse kaldırır ve süren çağrının bitmesini bekler
  void whenStopped(std::function<void()> f);
  void status(const std::string& s);  // "kullanıcının izni bekleniyor"
  std::string status() const;

 private:
  std::atomic<bool> stop_ = false;
  mutable std::mutex m_, call_;
  std::function<void()> then_;
  std::string text_;
};

// Alt alta yazılmış komutları sırayla çalıştırır, çıktılarını tek metinde toplar. Uzun çıktı kesilir, devamının nasıl alınacağı yazılır.
// one: bir komut; halt doğru olursa kalanlar çalıştırılmaz
using RunLine = std::function<bool(const std::string& line, std::string& out, bool& halt)>;
// session verilirse değişkenli, döngülü betik de olur (bkz. script.h)
NESTER_API ToolAnswer runLines(const std::string& text, const RunLine& one, const ToolCall& call, size_t most = 16000, const std::function<std::shared_ptr<Session>(std::string& err)>& session = {});
NESTER_API std::vector<std::string> commandLines(const std::string& text);  // boş satırlar ve # ile başlayanlar atlanır

NESTER_API const char* aiGuide();  // Neşter'in kendi sohbetindeki yapay zekâya bir kez verilen yönerge

class NESTER_API McpServer {
 public:
  using Runner = std::function<ToolAnswer(const std::string& commands, ToolCall& call)>;
  using Sender = std::function<void(const std::string& line)>;
  // limit: bir çağrı en çok bu kadar saniye bekletilir, süren işin çıktısı sonra "sonuc" ile alınır; 0: sınırsız
  // guide: yönerge de yollansın (Neşter'in kendi sohbeti onu zaten baştan verir)
  McpServer(Runner run, Sender send, int limit = 0, bool guide = true);
  ~McpServer();  // süren işleri keser ve bitmelerini bekler
  void line(std::string_view json);  // istemciden gelen bir satır; hep aynı iş parçacığından çağrılır
  std::function<void(const std::string& name)> onClient;  // istemci adını söyleyince

 private:
  struct Impl;
  std::unique_ptr<Impl> i_;
};

}  // namespace nester
