// Çalışan programla ilgili komutların ortak işlevleri
#pragma once
#include "nester/debugger.h"
#include "nester/session.h"

namespace nester {

// Çalışan adresin okunur hâli: "140001234 topla+0x14", "7FFB... kernel32.Sleep"
std::string liveName(const Session& s, Debugger& d, u64 at);
// Dönüş değerinin nerede ve ne türden olduğu (RunValue::type; g: Go metni)
char returnOf(const Signature& g, bool x64);
// "cagir": fonksiyonu istenen değerlerle çağırır. stopped: çağrı bitmedi, fonksiyonun içinde durdu
bool callCommand(Session& s, std::string a, std::string& out, bool& stopped);

}  // namespace nester
