// İkinci motorun C çıktısını Neşter'in yazım düzenine getirir
#pragma once
#include "nester/decompiler.h"

namespace nester::motor {

// cookie: güvenlik çerezinin adresi (yoksa 0)
void polish(std::vector<CodeLine>& lines, u64 cookie);

}  // namespace nester::motor
