#include "channel.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mstcpip.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace nester {
namespace {

using Bytes = std::vector<uint8_t>;
constexpr char kMagic[] = "NESTER-UZAK 1\n";
constexpr size_t kMagicLen = sizeof kMagic - 1, kPoint = 64, kNonce = 16, kHello = kMagicLen + kPoint + kNonce;

bool fine(NTSTATUS s) { return s >= 0; }
struct Alg {
  BCRYPT_ALG_HANDLE h = nullptr;
  Alg(const wchar_t* id, ULONG flags = 0) { BCryptOpenAlgorithmProvider(&h, id, nullptr, flags); }
  ~Alg() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
};
BCRYPT_ALG_HANDLE shaAlg() { static const Alg a(BCRYPT_SHA256_ALGORITHM); return a.h; }
BCRYPT_ALG_HANDLE macAlg() { static const Alg a(BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG); return a.h; }
BCRYPT_ALG_HANDLE aesAlg() {
  static const Alg a(BCRYPT_AES_ALGORITHM);
  static const bool on = fine(BCryptSetProperty(a.h, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, 0));
  return on ? a.h : nullptr;
}

Bytes randomBytes(size_t n) {
  Bytes b(n);
  BCryptGenRandom(nullptr, b.data(), (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  return b;
}
Bytes mac(const Bytes& key, const char* label, const Bytes& more = {}) {
  Bytes r(32);
  BCRYPT_HASH_HANDLE h = nullptr;
  if (fine(BCryptCreateHash(macAlg(), &h, nullptr, 0, (PUCHAR)key.data(), (ULONG)key.size(), 0))) {
    BCryptHashData(h, (PUCHAR)label, (ULONG)strlen(label), 0);
    if (!more.empty()) BCryptHashData(h, (PUCHAR)more.data(), (ULONG)more.size(), 0);
    BCryptFinishHash(h, r.data(), 32, 0);
    BCryptDestroyHash(h);
  }
  return r;
}
bool same(const uint8_t* a, const uint8_t* b, size_t n) {  // süresi içeriğe bağlı değil
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return !d;
}
std::string hexOf(const uint8_t* p, size_t n) {
  static const char d[] = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) s += d[p[i] >> 4], s += d[p[i] & 15];
  return s;
}
// Şifre yazılırken araya konan çizgi, boşluk ve küçük harf önemsizdir
std::string plainKey(const std::string& k) {
  std::string r;
  for (char c : k)
    if (c != '-' && c != ' ') r += c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
  return r;
}

// Geçici anahtar çifti
struct Pair {
  Alg alg{BCRYPT_ECDH_P256_ALGORITHM};
  BCRYPT_KEY_HANDLE key = nullptr;
  Bytes point;  // X, Y
  Pair() {
    if (!fine(BCryptGenerateKeyPair(alg.h, &key, 256, 0)) || !fine(BCryptFinalizeKeyPair(key, 0))) return;
    Bytes b(sizeof(BCRYPT_ECCKEY_BLOB) + kPoint);
    ULONG n = 0;
    if (fine(BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, b.data(), (ULONG)b.size(), &n, 0)) && n == b.size()) point.assign(b.begin() + sizeof(BCRYPT_ECCKEY_BLOB), b.end());
  }
  ~Pair() { if (key) BCryptDestroyKey(key); }
  Bytes with(const uint8_t* other) {  // karşının noktasıyla ortak sırrın özeti
    Bytes b(sizeof(BCRYPT_ECCKEY_BLOB) + kPoint), r(32);
    *(BCRYPT_ECCKEY_BLOB*)b.data() = {BCRYPT_ECDH_PUBLIC_P256_MAGIC, 32};
    memcpy(b.data() + sizeof(BCRYPT_ECCKEY_BLOB), other, kPoint);
    BCRYPT_KEY_HANDLE pub = nullptr;
    BCRYPT_SECRET_HANDLE z = nullptr;
    wchar_t sha[] = BCRYPT_SHA256_ALGORITHM;
    BCryptBuffer p{sizeof sha, KDF_HASH_ALGORITHM, sha};
    BCryptBufferDesc d{BCRYPTBUFFER_VERSION, 1, &p};
    ULONG n = 0;
    const bool ok = fine(BCryptImportKeyPair(alg.h, nullptr, BCRYPT_ECCPUBLIC_BLOB, &pub, b.data(), (ULONG)b.size(), 0)) && fine(BCryptSecretAgreement(key, pub, &z, 0)) &&
                    fine(BCryptDeriveKey(z, BCRYPT_KDF_HASH, &d, r.data(), 32, &n, 0)) && n == 32;
    if (z) BCryptDestroySecret(z);
    if (pub) BCryptDestroyKey(pub);
    return ok ? r : Bytes();
  }
};

void netStart() {
  static const int on = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d); }();
  (void)on;
}
void tune(SOCKET s) {
  const BOOL one = TRUE;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
  // Karşı bilgisayar kapanır ya da kablo çıkarsa 15 saniyede anlaşılsın
  tcp_keepalive k{1, 8000, 1500};
  DWORD n = 0;
  WSAIoctl(s, SIO_KEEPALIVE_VALS, &k, sizeof k, nullptr, 0, &n, nullptr, nullptr);
}
void patience(SOCKET s, DWORD ms) {
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof ms);
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ms, sizeof ms);
}

}  // namespace

std::string randomKey() {
  static const char d[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";  // karışan harfler yok
  const Bytes b = randomBytes(10);
  std::string s;
  for (size_t i = 0; i < 10; i++) s += d[b[i] & 31], s += i == 4 ? "-" : "";
  return s;
}
std::string hashOf(const void* p, size_t n) {
  uint8_t r[32]{};
  BCRYPT_HASH_HANDLE h = nullptr;
  if (!fine(BCryptCreateHash(shaAlg(), &h, nullptr, 0, nullptr, 0, 0))) return {};
  for (size_t i = 0; i < n; i += 1u << 30) BCryptHashData(h, (PUCHAR)p + i, (ULONG)std::min<size_t>(n - i, 1u << 30), 0);
  BCryptFinishHash(h, r, 32, 0), BCryptDestroyHash(h);
  return hexOf(r, 32);
}
std::string fileHash(const std::wstring& path) {
  const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (f == INVALID_HANDLE_VALUE) return {};
  BCRYPT_HASH_HANDLE h = nullptr;
  uint8_t r[32]{};
  Bytes b(1 << 18);
  DWORD k = 0;
  BOOL ok = fine(BCryptCreateHash(shaAlg(), &h, nullptr, 0, nullptr, 0, 0));
  while (ok && (ok = ReadFile(f, b.data(), (DWORD)b.size(), &k, nullptr)) != FALSE && k) BCryptHashData(h, b.data(), k, 0);
  CloseHandle(f);
  if (h) BCryptFinishHash(h, r, 32, 0), BCryptDestroyHash(h);
  return ok ? hexOf(r, 32) : std::string();
}

// ---------------------------------------------------------------- bağlantı

Channel::~Channel() {
  if (s_ != INVALID_SOCKET) closesocket((SOCKET)s_);
  for (Way* w : {&out_, &in_})
    if (w->key) BCryptDestroyKey((BCRYPT_KEY_HANDLE)w->key);
}
void Channel::shut() {
  if (s_ != INVALID_SOCKET) shutdown((SOCKET)s_, SD_BOTH);
}
std::string Channel::peer() const {
  sockaddr_storage a{};
  int n = sizeof a;
  char t[NI_MAXHOST] = "";
  if (getpeername((SOCKET)s_, (sockaddr*)&a, &n) || getnameinfo((sockaddr*)&a, n, t, sizeof t, nullptr, 0, NI_NUMERICHOST)) return "?";
  return t;
}
bool Channel::raw(bool out, void* p, size_t n) {
  for (size_t i = 0; i < n;) {
    const int most = (int)std::min<size_t>(n - i, 1 << 20), k = out ? ::send((SOCKET)s_, (char*)p + i, most, 0) : ::recv((SOCKET)s_, (char*)p + i, most, 0);
    if (k <= 0) return false;
    i += (size_t)k;
  }
  return true;
}

bool Channel::crypt(Way& w, bool seal, uint8_t* p, size_t n, uint32_t size, uint8_t* tag) {
  uint8_t nonce[12]{};
  memcpy(nonce + 4, &w.count, 8), w.count++;
  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO a;
  BCRYPT_INIT_AUTH_MODE_INFO(a);
  a.pbNonce = nonce, a.cbNonce = sizeof nonce, a.pbTag = tag, a.cbTag = 16, a.pbAuthData = (PUCHAR)&size, a.cbAuthData = sizeof size;
  ULONG done = 0;
  return fine(seal ? BCryptEncrypt((BCRYPT_KEY_HANDLE)w.key, p, (ULONG)n, &a, nullptr, 0, p, (ULONG)n, &done, 0) : BCryptDecrypt((BCRYPT_KEY_HANDLE)w.key, p, (ULONG)n, &a, nullptr, 0, p, (ULONG)n, &done, 0)) && done == n;
}
bool Channel::send(char type, const void* data, size_t n) {
  if (n > kMost) return false;
  std::lock_guard l(m_);
  const uint32_t size = (uint32_t)n + 1;
  buf_.resize(4 + size + 16);
  memcpy(buf_.data(), &size, 4), buf_[4] = (uint8_t)type;
  if (n) memcpy(buf_.data() + 5, data, n);
  return crypt(out_, true, buf_.data() + 4, size, size, buf_.data() + 4 + size) && raw(true, buf_.data(), buf_.size());
}
bool Channel::recv(char& type, std::string& data) {
  uint32_t size = 0;
  if (!raw(false, &size, 4) || !size || size > kMost + 1) return false;
  got_.resize(size + 16);
  if (!raw(false, got_.data(), got_.size()) || !crypt(in_, false, got_.data(), size, size, got_.data() + size)) return false;
  type = (char)got_[0], data.assign((const char*)got_.data() + 1, size - 1);
  return true;
}

bool Channel::shake(bool server, const std::string& key, std::string& err) {
  const SOCKET s = (SOCKET)s_;
  tune(s), patience(s, 10000);
  Pair mine;
  if (mine.point.empty() || !aesAlg()) return err = "Windows'un şifreleme kitaplığı çalışmadı", false;
  Bytes hello(kMagic, kMagic + kMagicLen), other(kHello);
  hello.insert(hello.end(), mine.point.begin(), mine.point.end());
  for (uint8_t b : randomBytes(kNonce)) hello.push_back(b);
  if (!server && !raw(true, hello.data(), hello.size())) return err = "bağlantı kesildi", false;
  if (!raw(false, other.data(), kMagicLen)) return err = server ? "Neşter olmayan bir bağlantı" : "", false;  // hiç yanıt gelmedi: iletiyi connect yazar
  if (memcmp(other.data(), kMagic, kMagicLen)) return err = server ? "Neşter olmayan bir bağlantı" : "orada nester-uzak.exe değil başka bir program dinliyor (ya da sürümü farklı)", false;
  if (!raw(false, other.data() + kMagicLen, kHello - kMagicLen)) return err = "bağlantı kesildi", false;
  if (server && !raw(true, hello.data(), hello.size())) return err = "bağlantı kesildi", false;
  const Bytes secret = mine.with(other.data() + kMagicLen);
  if (secret.empty()) return err = "bozuk anahtar geldi", false;
  Bytes script = server ? other : hello;  // iki taraf da aynı sırayla karar: istemcininki, sunucununki
  const Bytes& second = server ? hello : other;
  script.insert(script.end(), second.begin(), second.end());
  const std::string k = plainKey(key);
  Bytes stretched(32);
  if (!fine(BCryptDeriveKeyPBKDF2(macAlg(), (PUCHAR)k.data(), (ULONG)k.size(), script.data(), (ULONG)script.size(), 120000, stretched.data(), 32, 0))) return err = "anahtar türetilemedi", false;
  Bytes both = secret;
  both.insert(both.end(), stretched.begin(), stretched.end());
  const Bytes master = mac(both, "nester-uzak", script), client = mac(master, "istemci"), answer = mac(master, "sunucu");
  uint8_t proof[33]{};
  if (server) {
    if (!raw(false, proof, 32)) return err = "bağlantı kesildi", false;
    const bool ok = same(proof, client.data(), 32);
    if (!ok) Sleep(1000);  // sırayla denemek işe yaramasın
    proof[0] = ok;
    if (ok) memcpy(proof + 1, answer.data(), 32);
    else memset(proof + 1, 0, 32);
    if (!raw(true, proof, 33)) return err = "bağlantı kesildi", false;
    if (!ok) return err = "şifre yanlış", false;
  } else {
    if (!raw(true, (void*)client.data(), 32) || !raw(false, proof, 33)) return err = "bağlantı kesildi", false;
    if (!proof[0]) return err = "şifre yanlış", false;
    if (!same(proof + 1, answer.data(), 32)) return err = "karşıdaki program şifreyi bilmiyor", false;
  }
  for (auto [w, up] : {std::pair(&out_, !server), std::pair(&in_, server)}) {
    const Bytes q = mac(master, up ? "giden" : "gelen");
    BCRYPT_KEY_HANDLE h = nullptr;
    if (!fine(BCryptGenerateSymmetricKey(aesAlg(), &h, nullptr, 0, (PUCHAR)q.data(), 32, 0))) return err = "anahtar kurulamadı", false;
    w->key = h;
  }
  patience(s, 0);
  return true;
}

std::unique_ptr<Channel> Channel::connect(const std::string& host, int port, const std::string& key, std::string& err, int ms) {
  netStart();
  addrinfo hint{}, *list = nullptr;
  hint.ai_family = AF_UNSPEC, hint.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hint, &list)) return err = "böyle bir bilgisayar bulunamadı: " + host, nullptr;
  SOCKET s = INVALID_SOCKET;
  for (addrinfo* a = list; a && s == INVALID_SOCKET; a = a->ai_next) {
    s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (s == INVALID_SOCKET) continue;
    u_long on = 1, off = 0;
    ioctlsocket(s, FIONBIO, &on);
    bool ok = !::connect(s, a->ai_addr, (int)a->ai_addrlen);
    if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
      fd_set w, e;
      w.fd_count = e.fd_count = 1, w.fd_array[0] = e.fd_array[0] = s;
      timeval t{ms / 1000, ms % 1000 * 1000};
      ok = select(0, nullptr, &w, &e, &t) > 0 && FD_ISSET(s, &w);
    }
    ioctlsocket(s, FIONBIO, &off);
    if (!ok) closesocket(s), s = INVALID_SOCKET;
  }
  freeaddrinfo(list);
  if (s == INVALID_SOCKET) return err = host + ":" + std::to_string(port) + " adresine bağlanılamadı. Öteki bilgisayarda nester-uzak.exe açık mı, güvenlik duvarı izin veriyor mu?", nullptr;
  std::unique_ptr<Channel> c(new Channel);
  c->s_ = s;
  if (c->shake(false, key, err)) return c;
  if (err.empty()) err = host + ":" + std::to_string(port) + " adresine bağlanılamadı: karşı taraf yanıt vermeden kapandı. Öteki bilgisayarda nester-uzak.exe açık mı?";
  return nullptr;
}
std::unique_ptr<Channel> Channel::accept(uintptr_t socket, const std::string& key, std::string& err) {
  std::unique_ptr<Channel> c(new Channel);
  c->s_ = socket;
  return c->shake(true, key, err) ? std::move(c) : nullptr;
}

}  // namespace nester
