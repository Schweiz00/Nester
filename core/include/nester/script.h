// Neşter - betik: oturum komutlarının arasına değişken, koşul, döngü ve işlev koyan küçük dil (yardım: scriptHelp)
#pragma once
#include "nester/session.h"

namespace nester {

struct ScriptHost {
  // Bir Neşter komutunu çalıştırır; halt doğru olursa betik orada biter
  std::function<bool(const std::string& line, std::string& out, bool& halt)> command;
  std::function<std::shared_ptr<Session>(std::string& err)> session;  // o anki oturum: yama yapılınca değişir; gerekince sorulur
  std::function<void(const std::string& text)> print;  // yaz'ın ve komutların çıktısı
  std::function<bool()> stopped;                       // boş olabilir
  std::function<bool(const std::wstring& path, bool write, std::string& err)> file;  // dosyaya dokunmadan önce sorulur; boşsa betik dosya açamaz
  std::vector<std::string> args;                       // betikte "degerler" listesi
  bool echo = false;                                   // komutların kendisi de "> komut" diye yazılır
};
struct ScriptResult {
  size_t commands = 0, bad = 0;  // çalışan ve olmayan komutlar
  std::optional<int> code;       // çıkış değeri
  int line = 0;                  // hatanın satırı
  std::string error;             // betiği durduran hata: "satır 4: ..."
  std::string last;              // olmayan son komutun hatası
};
NESTER_API ScriptResult runScript(const std::string& text, const ScriptHost& h);
NESTER_API bool isScript(const std::string& text);  // alt alta komutlardan fazlası: değişken, koşul, döngü ...
NESTER_API const char* scriptHelp();
NESTER_API const std::vector<std::pair<std::string, std::string>>& scriptExamples();  // ad, betik

}  // namespace nester
