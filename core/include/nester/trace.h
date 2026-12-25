// Neşter - değişkenin izi: C kodunda bir değişkenin değeri nereden geliyor, nereyi etkiliyor
#pragma once
#include "nester/decompiler.h"

namespace nester {

// Satır başına uzaklık: 0 başlangıç satırı, 1 doğrudan ilgili, 2 onun üzerinden ..., -1 ilgisiz.
// var: CodeToken::var. line: değişkene bakılan satır. forward: etkilediği yerler; değilse değerinin geldiği yerler.
NESTER_API std::vector<int> traceVariable(const Decompiled& d, int var, size_t line, bool forward);

}  // namespace nester
