// Bellekteki bir sayının yerini bulma: ilk taramada değeri verilir (ya da bilinmiyor denir), program değiştirdikçe yeniden taranıp daraltılır.
// Tür: '1' '2' '4' '8' tam sayı, 'f' float, 'd' double. Nasıl: '=' lo..hi arasında, '?' bilinmiyor, '!' değişti, '.' aynı, '>' arttı, '<' azaldı.
// Değerler ham bitleriyle taşınır.
#pragma once
#include <string>

#include "nester/common.h"

namespace tara {
using nester::u64;
bool start(char type, char how, u64 lo, u64 hi, std::string& out);  // out: "adet<TAB>1" (1: bellek sığmadı, kalanına bakılmadı)
bool again(char how, u64 lo, u64 hi, std::string& out);
void list(size_t from, size_t most, std::string& out);              // "adet<TAB>adres şimdiki son<TAB>..."; okunamayan '?'
void clear();
}  // namespace tara
