#include "remote.h"

#include <windows.h>

#include <filesystem>
#include <set>

namespace fs = std::filesystem;

namespace nester {
namespace {

std::vector<std::string> split(const std::string& s, char c) {
  std::vector<std::string> v;
  for (size_t i = 0;;) {
    const size_t k = s.find(c, i);
    v.push_back(s.substr(i, k == s.npos ? k : k - i));
    if (k == s.npos) return v;
    i = k + 1;
  }
}

// Aynı dosyanın özeti her bağlanışta yeniden hesaplanmasın
std::string knownHash(const std::wstring& p, u64& size) {
  static std::mutex m;
  static std::map<std::wstring, std::tuple<u64, u64, std::string>> known;
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d) || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
  size = (u64)d.nFileSizeHigh << 32 | d.nFileSizeLow;
  const u64 time = (u64)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
  {
    std::lock_guard l(m);
    if (auto it = known.find(p); it != known.end() && std::get<0>(it->second) == size && std::get<1>(it->second) == time) return std::get<2>(it->second);
  }
  const std::string h = fileHash(p);
  std::lock_guard l(m);
  known[p] = {size, time, h};
  return h;
}

// PE dosyasının içe aktardığı DLL'lerin adları; bozuk dosyada bulunabilenler
std::vector<std::string> importedDlls(const std::wstring& path) {
  std::vector<std::string> r;
  std::vector<u8> d;
  std::string err;
  if (!readFile(path, d, err)) return r;
  auto get = [&](size_t at, auto& v) { return at <= d.size() && sizeof v <= d.size() - at && (std::memcpy(&v, d.data() + at, sizeof v), true); };
  IMAGE_DOS_HEADER dos;
  u32 sig;
  IMAGE_FILE_HEADER h;
  if (!get(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || !get((size_t)dos.e_lfanew, sig) || sig != IMAGE_NT_SIGNATURE || !get((size_t)dos.e_lfanew + 4, h)) return r;
  const size_t opt = (size_t)dos.e_lfanew + 24, dirs = opt + (h.Machine == IMAGE_FILE_MACHINE_AMD64 ? 112 : 96), sect = opt + h.SizeOfOptionalHeader;
  auto offset = [&](u32 rva) -> size_t {
    for (u32 i = 0; i < h.NumberOfSections; i++) {
      IMAGE_SECTION_HEADER s;
      if (!get(sect + i * sizeof s, s)) break;
      if (rva >= s.VirtualAddress && rva - s.VirtualAddress < s.SizeOfRawData) return (size_t)s.PointerToRawData + rva - s.VirtualAddress;
    }
    return SIZE_MAX;
  };
  auto text = [&](u32 rva) {
    std::string t;
    for (size_t k = offset(rva); k < d.size() && d[k] && t.size() < 260; k++) t += (char)d[k];
    return t;
  };
  IMAGE_DATA_DIRECTORY dir;
  if (get(dirs + IMAGE_DIRECTORY_ENTRY_IMPORT * sizeof dir, dir) && dir.VirtualAddress)
    for (size_t k = offset(dir.VirtualAddress), n = 0; k != SIZE_MAX && n < 2000; k += sizeof(IMAGE_IMPORT_DESCRIPTOR), n++) {
      IMAGE_IMPORT_DESCRIPTOR x;
      if (!get(k, x) || !x.Name) break;
      r.push_back(text(x.Name));
    }
  if (get(dirs + IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT * sizeof dir, dir) && dir.VirtualAddress)
    for (size_t k = offset(dir.VirtualAddress), n = 0; k != SIZE_MAX && n < 2000; k += 32, n++) {
      u32 x[8];
      if (!get(k, x) || !x[1]) break;
      if (x[0] & 1) r.push_back(text(x[1]));
    }
  return r;
}
std::string utf8(const fs::path& p) { return toUtf8(p.wstring()); }
std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((u8)c);
  return s;
}

}  // namespace

DebugRemote parseRemote(std::string t) {
  DebugRemote r;
  auto word = [&] {
    const size_t a = t.find_first_not_of(" \t"), e = a == t.npos ? a : t.find_first_of(" \t", a);
    const std::string w = a == t.npos ? "" : t.substr(a, e == t.npos ? e : e - a);
    t = e == t.npos ? "" : t.substr(e);
    return w;
  };
  r.host = word(), r.key = word();
  const size_t a = t.find_first_not_of(" \t\""), b = t.find_last_not_of(" \t\"");
  if (a != t.npos) r.path = t.substr(a, b - a + 1);
  return r;
}

std::wstring RemoteLink::there(const std::string& name) const {
  std::wstring w = folder_ + L"\\" + toWide(name);
  std::replace(w.begin(), w.end(), L'/', L'\\');
  return w;
}
std::string RemoteLink::about() const { return name_ + ", " + system_ + (x64_ ? ", 64 bit" : ", 32 bit") + (admin_ ? ", yönetici" : ""); }

bool RemoteLink::open(const DebugRemote& r, std::string& err) {
  std::string host = r.host;
  int port = Channel::kPort;
  if (const size_t k = host.rfind(':'); k != host.npos && host.find(':') == k) port = atoi(host.c_str() + k + 1), host.resize(k);
  if (host.empty() || port <= 0 || port > 65535) return err = "adres anlaşılmadı: " + r.host + "  (örnek: 192.168.1.20)", false;
  if (r.key.empty()) return err = "nester-uzak.exe'nin gösterdiği şifre gerekli", false;
  if (progress) progress("Öteki bilgisayara bağlanıyor");
  c_ = Channel::connect(host, port, r.key, err);
  if (!c_) return false;
  std::string d;
  if (!request('?', "", '!', d, err)) return false;
  const auto f = split(d, '\t');
  if (f.size() < 6 || f[0] != "1") return err = "oradaki nester-uzak.exe'nin sürümü farklı: yenisini kopyala", false;
  name_ = f[1], system_ = f[2], x64_ = f[3] == "64", folder_ = toWide(f[4]), admin_ = f[5] == "1";
  return true;
}

// ---------------------------------------------------------------- istek ve yanıt

void RemoteLink::take(char type, std::string& d) {
  if (type == 'g') {
    DWORD k = 0;
    if (sink_ && !WriteFile((HANDLE)sink_, d.data(), (DWORD)d.size(), &k, nullptr)) CloseHandle((HANDLE)sink_), sink_ = nullptr;
    return;
  }
  {
    std::lock_guard l(m_);
    kind_ = type, reply_ = std::move(d), have_ = true;
  }
  cv_.notify_all();
}
bool RemoteLink::answer(char want, std::string& reply, std::string& err) {
  char type = 0;
  while (!tunnel_ && !have_) {
    std::string d;
    if (!c_->recv(type, d)) return lost_ = true, err = "öteki bilgisayarla bağlantı koptu", false;
    take(type, d);
  }
  std::unique_lock l(m_);
  cv_.wait(l, [&] { return have_ || gone_; });
  if (!have_) return err = "öteki bilgisayarla bağlantı koptu", false;
  have_ = false, reply = std::move(reply_);
  return kind_ == want || (err = "beklenmeyen yanıt geldi", false);
}
bool RemoteLink::request(char type, const std::string& d, char want, std::string& reply, std::string& err) {
  std::lock_guard one(asking_);
  { std::lock_guard l(m_); have_ = false; }
  if (!c_ || !c_->send(type, d)) return err = "öteki bilgisayarla bağlantı koptu", false;
  return answer(want, reply, err);
}
bool RemoteLink::done(const std::string& reply, std::string& err) { return reply == "1" || (err = reply.size() > 2 ? reply.substr(2) : "öteki bilgisayar yapamadı", false); }

// Orada olmayanları ya da değişmişleri yollar
bool RemoteLink::send(const std::vector<Local>& files, const char* what, std::string& err) {
  std::vector<std::string> head;
  std::vector<u64> size(files.size());
  std::string list, reply;
  for (size_t i = 0; i < files.size(); i++) {
    const std::string h = knownHash(files[i].path, size[i]);
    if (h.empty()) return err = "okunamadı: " + toUtf8(files[i].path), false;
    head.push_back(files[i].name + "\t" + std::to_string(size[i]) + "\t" + h), list += head.back() + "\n";
  }
  if (!request('D', list, 'd', reply, err)) return false;
  u64 all = 0, sent = 0;
  std::vector<size_t> need;
  for (auto& w : split(reply, ' '))
    if (!w.empty())
      if (const size_t i = strtoul(w.c_str(), nullptr, 10); i < files.size()) need.push_back(i), all += size[i];
  std::vector<char> b(1 << 18);
  int last = -1;
  for (const size_t i : need) {
    const HANDLE f = CreateFileW(files[i].path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return err = "okunamadı: " + toUtf8(files[i].path), false;
    std::lock_guard one(asking_);
    { std::lock_guard l(m_); have_ = false; }
    bool ok = c_->send('F', head[i]);
    u64 left = size[i];
    for (DWORD k = 0; ok && left;) {
      if (cancel && *cancel) { CloseHandle(f), c_->shut(); return err = "vazgeçildi", false; }
      if (!ReadFile(f, b.data(), (DWORD)std::min<u64>(left, b.size()), &k, nullptr) || !k) { CloseHandle(f), c_->shut(); return err = "dosya okunurken değişti: " + toUtf8(files[i].path), false; }
      ok = c_->send('f', b.data(), k), left -= k, sent += k;
      if (const int now = (int)(sent * 100 / std::max<u64>(all, 1)); progress && now != last) progress(std::format("{}: %{}", what, last = now));
    }
    CloseHandle(f);
    if (!ok) return err = "öteki bilgisayarla bağlantı koptu", false;
    if (!answer('k', reply, err) || !done(reply, err)) return false;
  }
  return true;
}

// ---------------------------------------------------------------- dosyalar

bool RemoteLink::prepare(bool x64, const std::wstring& bin, std::string& err) {
  if (x64 && !x64_) return err = name_ + " bilgisayarının Windows'u 32 bit: 64 bit program orada çalışmaz", false;
  bin_ = bin;
  const std::string sub = x64 ? "x64dbg/x64/" : "x64dbg/x32/";
  const fs::path dir = fs::path(bin) / L"x64dbg" / (x64 ? L"x64" : L"x32");
  std::vector<Local> files;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    const std::string e = lower(utf8(it->path().extension()));
    if (e == ".pdb" || e == ".ilk" || e == ".lib" || e == ".exp") continue;
    std::string n = utf8(it->path().lexically_relative(dir));
    std::replace(n.begin(), n.end(), '\\', '/');
    files.push_back({it->path().wstring(), sub + n});
  }
  if (files.empty()) return err = "hata ayıklama parçası bulunamadı: " + utf8(dir), false;
  // 64 bit Windows'ta bellek denetimini 32 bit programlar için de 64 bit parça yapar
  if (const fs::path p = fs::path(bin) / L"x64dbg" / L"x64" / L"nester-suzgec64.exe"; !x64 && x64_ && fs::exists(p, ec)) files.push_back({p.wstring(), "x64dbg/x64/nester-suzgec64.exe"});
  // C++ çalışma kitaplığı orada kurulu olmayabilir: buradaki kopyası da gider
  wchar_t sys[MAX_PATH] = L"";
  if (x64) GetSystemDirectoryW(sys, MAX_PATH);
  else GetSystemWow64DirectoryW(sys, MAX_PATH);
  for (const wchar_t* n : {L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll"})
    if (const fs::path p = fs::path(sys) / n; !fs::exists(dir / n, ec) && fs::exists(p, ec)) files.push_back({p.wstring(), sub + utf8(n)});
  if (!send(files, "Hata ayıklama parçası gönderiliyor", err)) return false;
  if (progress) progress("Öteki bilgisayarda başlatılıyor");
  std::string reply;
  if (!request('S', x64 ? "64" : "32", 'k', reply, err) || !done(reply, err)) return false;
  return tunnel_ = true;
}

bool RemoteLink::target(const std::wstring& path, std::wstring& to, std::string& err) {
  const fs::path main(path), dir = main.parent_path();
  u64 size = 0;
  const std::string h = knownHash(path, size);
  if (h.empty()) return err = "okunamadı: " + toUtf8(path), false;
  std::vector<Local> files = {{path, utf8(main.filename())}};
  // Yanında duran DLL'lerden içe aktardıkları, onların içe aktardıkları da
  std::set<std::string> seen = {lower(utf8(main.filename()))};
  std::error_code ec;
  u64 total = size;
  for (size_t i = 0; i < files.size() && files.size() < 300; i++)
    for (auto& n : importedDlls(files[i].path)) {
      if (n.find_first_of("\\/:") != n.npos || !seen.insert(lower(n)).second) continue;
      const fs::path p = dir / toWide(n);
      if (!fs::is_regular_file(p, ec)) continue;
      if ((total += fs::file_size(p, ec)) > 2ull << 30) return err = "programın DLL'leri çok büyük: programı oraya sen kopyala, yolunu yaz", false;
      files.push_back({p.wstring(), utf8(p.filename())});
    }
  // Her dosyanın kendi klasörü vardır; yanındaki DLL'lerden biri kaldırılırsa eskisinin durduğu klasör kullanılmaz
  std::string all = h;
  for (auto& f : files) all += "\n" + f.name;
  const std::string at = "dosya/" + hashOf(all.data(), all.size()).substr(0, 16) + "/";
  for (auto& f : files) f.name = at + f.name;
  to = there(files[0].name);
  return send(files, "Program gönderiliyor", err);
}
bool RemoteLink::plugin(const std::wstring& path, bool x64, std::wstring& to, std::string& err) {
  const fs::path own = fs::path(bin_) / L"x64dbg" / (x64 ? L"x64" : L"x32");
  if (const fs::path r = fs::path(path).lexically_relative(own); !r.empty() && *r.begin() != L"..") return to = folder_ + (x64 ? L"\\x64dbg\\x64\\" : L"\\x64dbg\\x32\\") + r.wstring(), true;
  return put(path, std::string("eklenti/") + (x64 ? "x64/" : "x32/") + utf8(fs::path(path).filename()), to, err);
}
bool RemoteLink::put(const std::wstring& path, const std::string& name, std::wstring& to, std::string& err) {
  to = there(name);
  return send({{path, name}}, "Dosya gönderiliyor", err);
}
bool RemoteLink::sameFile(const std::wstring& here, const std::string& path, bool x64, std::string& err) {
  std::string h;
  u64 size = 0;
  if (!request('H', (x64 ? "64\t" : "32\t") + path, 'h', h, err)) return false;
  if (h.empty()) return err = "öteki bilgisayarda böyle bir dosya yok: " + path, false;
  return h == knownHash(here, size) || (err = "öteki bilgisayardaki dosya buradakiyle aynı değil: " + path + "  (yolu boş bırakırsan buradaki gönderilir)", false);
}
bool RemoteLink::get(const std::string& name, const std::wstring& to, std::string& err) {
  const std::wstring part = to + L".gelen";
  std::lock_guard one(asking_);
  { std::lock_guard l(m_); have_ = false; }
  sink_ = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (sink_ == INVALID_HANDLE_VALUE) return sink_ = nullptr, err = "yazılamadı: " + toUtf8(part), false;
  std::string reply;
  bool ok = c_->send('G', name) && answer('k', reply, err) && done(reply, err);
  if (HANDLE f = std::exchange(sink_, nullptr)) CloseHandle(f);
  else if (ok) ok = false, err = "yazılamadı: " + toUtf8(part);
  if (ok && !MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) ok = false, err = "yazılamadı: " + toUtf8(to);
  if (!ok) removeFile(part);
  return ok;
}
void RemoteLink::erase(const std::string& name) {
  std::string reply, err;
  request('X', name, 'k', reply, err);
}
bool RemoteLink::processes(std::vector<DebugProcess>& v, std::string& err) {
  std::string d;
  if (!request('P', "", 'p', d, err)) return false;
  for (auto& l : split(d, '\n'))
    if (const auto f = split(l, '\t'); f.size() > 3) v.push_back({(u32)strtoul(f[0].c_str(), nullptr, 10), f[1] == "1", f[2], f[3]});
  return true;
}

// ---------------------------------------------------------------- yardımcının boruları

int RemoteLink::read(char* b, int n) {
  while (at_ >= in_.size()) {
    char type = 0;
    std::string d;
    const bool on = c_->recv(type, d);
    if (on && type == 'O') { in_ = std::move(d), at_ = 0; continue; }
    if (on && type != 'E') { take(type, d); continue; }
    {
      std::lock_guard l(m_);
      lost_ = !on, gone_ = true;
    }
    cv_.notify_all();
    return 0;
  }
  const int k = (int)std::min<size_t>((size_t)n, in_.size() - at_);
  std::memcpy(b, in_.data() + at_, (size_t)k), at_ += (size_t)k;
  return k;
}
int RemoteLink::write(const char* b, int n) {
  n = (int)std::min<size_t>((size_t)n, 1 << 17);
  return c_ && !gone_ && c_->send('I', b, (size_t)n) ? n : 0;
}
void RemoteLink::finish() {
  if (c_) c_->send('Z');
}
bool RemoteLink::ended(int ms) {
  std::unique_lock l(m_);
  return cv_.wait_for(l, std::chrono::milliseconds(ms), [&] { return gone_.load(); });
}
void RemoteLink::kill() {
  if (c_) c_->shut();
}

}  // namespace nester
