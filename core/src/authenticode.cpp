// Dosyanın sayısal imzası: Windows'un kendi denetimi (ağa çıkmadan)
#include <windows.h>

#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include "nester/session.h"

namespace nester {

FileSignature checkSignature(const std::wstring& path) {
  FileSignature r;
  WINTRUST_FILE_INFO f{};
  f.cbStruct = sizeof f, f.pcwszFilePath = path.c_str();
  WINTRUST_DATA d{};
  d.cbStruct = sizeof d, d.dwUIChoice = WTD_UI_NONE, d.fdwRevocationChecks = WTD_REVOKE_NONE, d.dwUnionChoice = WTD_CHOICE_FILE, d.pFile = &f;
  d.dwStateAction = WTD_STATEACTION_VERIFY, d.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
  GUID g = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const LONG s = WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &g, &d);
  r.present = s != TRUST_E_NOSIGNATURE && s != TRUST_E_SUBJECT_FORM_UNKNOWN && s != TRUST_E_PROVIDER_UNKNOWN;
  r.valid = s == ERROR_SUCCESS;
  if (CRYPT_PROVIDER_DATA* p = WTHelperProvDataFromStateData(d.hWVTStateData))
    if (CRYPT_PROVIDER_SGNR* q = WTHelperGetProvSignerFromChain(p, 0, FALSE, 0); q && q->csCertChain && q->pasCertChain && q->pasCertChain[0].pCert) {
      wchar_t n[256] = L"";
      CertGetNameStringW(q->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, n, 256);
      r.signer = toUtf8(n);
    }
  d.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &g, &d);
  switch (s) {
    case ERROR_SUCCESS: r.detail = "İmza geçerli"; break;
    case (LONG)TRUST_E_NOSIGNATURE: r.detail = "İmza yok"; break;
    case (LONG)TRUST_E_BAD_DIGEST: r.detail = "Dosya imzalandıktan sonra değiştirilmiş"; break;
    case (LONG)CERT_E_EXPIRED: r.detail = "Sertifikanın süresi dolmuş"; break;
    case (LONG)CERT_E_UNTRUSTEDROOT: r.detail = "Sertifikayı veren kuruluş güvenilir değil"; break;
    case (LONG)CERT_E_CHAINING: r.detail = "Sertifika zinciri tamamlanamadı"; break;
    case (LONG)TRUST_E_EXPLICIT_DISTRUST: r.detail = "Sertifika açıkça güvenilmez sayılmış"; break;
    default: r.detail = r.present ? std::format("İmza doğrulanamadı ({:08X})", (u32)s) : "İmza yok"; break;
  }
  return r;
}

}  // namespace nester
