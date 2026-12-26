// Neşter arayüzü - kullanıcının kendi kurduğu yapay zekâ programları: bulur, her ileti için başlatır, çıktısını olaylara çevirir.
// Oturum açma, hesap ve anahtarlar o programların kendi işidir; Neşter bunları görmez
#pragma once
#include <memory>
#include <mutex>

#include "nester/json.h"

namespace app {

using namespace nester;

struct AiProgram {
  enum Kind : u8 { Claude, Codex, Qwen, OpenCode } kind = Claude;
  std::string id, name;             // "claude", "Claude Code"
  std::wstring exe;
  std::vector<std::wstring> first;  // node ile çalışanlarda betik
  std::string login;                // terminalde giriş yaptıran komut
  int version = 0;                  // opencode'un ana sürümü: 1 ile 2'nin komutları farklı
};
std::vector<AiProgram> findAi();                 // bu bilgisayarda kurulu olanlar
bool openLogin(const AiProgram& p);              // giriş komutunu kendi penceresinde başlatır

struct AiEvent {
  enum Kind : u8 { Session, Text, TextEnd, Tool, Result, Usage, Note, Error } kind = Note;
  std::string id, text;              // Session: sohbet no, model; Tool: çağrı no, komutlar; Result: çağrı no, çıktı
  bool ok = true;
  u64 in = 0, out = 0, cached = 0;   // Usage
};

struct AiRequest {
  // Yalnız Message ileti yollar; ötekiler opencode'un kendi komutlarıdır, çıktının her satırı bir Text olur. Join: Neşter'i onun ayarına araç olarak ekler
  enum Kind : u8 { Message, Models, Version, Join } kind = Message;
  std::string prompt, session, model;  // session: sürdürülen sohbet; model: boşsa programın kendi seçtiği
  std::string effort;                  // ne kadar düşünsün; boşsa programın kendi seçtiği. Yalnız Claude Code ve Codex'te
  std::wstring folder;                 // boş çalışma klasörü
  u32 window = 0;                      // bağlanılacak pencerenin süreç numarası
};

// Çıktı satırlarını olaylara çevirir
class AiParser {
 public:
  AiParser(AiProgram::Kind k, bool plain) : kind_(k), plain_(plain) {}
  void line(std::string_view s, std::vector<AiEvent>& out);
  bool failed() const { return failed_; }

 private:
  void claude(const Json& j, std::vector<AiEvent>& out);  // Claude Code ve Qwen Code
  void codex(const Json& j, std::vector<AiEvent>& out);
  void openCode(const Json& j, std::vector<AiEvent>& out);
  void whole(const std::string& text, std::vector<AiEvent>& out);
  AiProgram::Kind kind_;
  bool plain_;                      // çıktı olay değil, düz satırlar
  std::string streamed_, session_;  // streamed_: parça parça gelen yazı; bütünü ayrıca gelince yinelenmez
  bool failed_ = false;
};

// Bir iletinin süreci
class AiRun {
 public:
  AiRun(const AiProgram& p, const AiRequest& r, std::function<void()> wake);
  ~AiRun();  // sürüyorsa kapatır
  std::vector<AiEvent> take();
  bool running() const;
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> i_;
};

}  // namespace app
