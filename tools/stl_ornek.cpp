// İmza üretimi için: sık kullanılan STL şablonlarını derletir. Şablonlar kitaplıkta hazır durmaz, her programa
// yeniden derlenir; bu dosyanın nesneleri (.obj) imza_uret'e verilince std::string, std::vector ... da adıyla tanınır.
#include <algorithm>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

template class std::basic_string<char>;
template class std::basic_string<wchar_t>;
template class std::vector<char>;
template class std::vector<unsigned char>;
template class std::vector<wchar_t>;
template class std::vector<int>;
template class std::vector<unsigned long>;
template class std::vector<unsigned long long>;
template class std::vector<void*>;
template class std::vector<double>;
template class std::vector<std::string>;
template class std::vector<std::wstring>;
template class std::basic_stringstream<char>;
template class std::basic_ostringstream<char>;
template class std::basic_istringstream<char>;
template class std::basic_stringstream<wchar_t>;
template class std::basic_ostringstream<wchar_t>;
template class std::basic_ifstream<char>;
template class std::basic_ofstream<char>;
template class std::basic_fstream<char>;
template class std::map<std::string, std::string>;
template class std::map<std::string, int>;
template class std::map<int, std::string>;
template class std::map<int, int>;
template class std::set<std::string>;
template class std::set<int>;
template class std::unordered_map<std::string, std::string>;
template class std::unordered_map<std::string, int>;
template class std::unordered_map<int, int>;
template class std::unordered_map<int, std::string>;
template class std::unordered_set<std::string>;
template class std::unordered_set<int>;
template class std::list<std::string>;
template class std::list<int>;
template class std::deque<std::string>;
template class std::deque<int>;
template class std::function<void()>;
template class std::shared_ptr<int>;
template class std::shared_ptr<std::string>;
template class std::unique_ptr<int>;
template class std::unique_ptr<char[]>;
template class std::unique_ptr<std::string>;

using S = std::string;
using W = std::wstring;

// Üye olmayan şablonlar: operatörler, algoritmalar, akış yazımı
void metin(S& a, S& b, W& c, W& d, const char* p, const wchar_t* w) {
  S t = a + b + p + 'x' + S(p) + (p + a);
  W u = c + d + w + L'x' + W(w) + (w + c);
  if (a == b || a == p || a < b || a != b || c == d || c == w || c < d) t += p, u += w;
  t.append(a).append(p, 3).append(5, 'a').insert(0, p).insert(2, a).erase(1, 2);
  u.append(c).append(w, 3).append(5, L'a').insert(0, w).insert(2, c).erase(1, 2);
  t.replace(1, 2, p), t.replace(1, 2, a), t.resize(40), t.reserve(100), t.assign(p), t.assign(a, 1, 2), t.push_back('c'), t.pop_back(), t.shrink_to_fit();
  u.replace(1, 2, w), u.resize(40), u.reserve(100), u.assign(w), u.push_back(L'c');
  a = t.substr(1, 5) + std::to_string(t.find(p)) + std::to_string((int)t.rfind('x')) + std::to_string(1.5) + std::to_string(5u) + std::to_string(5ull);
  c = u.substr(1, 5) + std::to_wstring((int)u.find(w)) + std::to_wstring(u.rfind(L'x'));
  a += S(c.begin(), c.end() - (c.size() > 3 ? 1 : 0));
  b = S(a.rbegin(), a.rend());
  std::swap(a, b);
  b[0] = (char)(std::stoi(a) + (int)std::stoul(b) + (int)std::stod(a) + (int)std::stoll(b));
  std::transform(a.begin(), a.end(), a.begin(), ::tolower);
  std::transform(a.begin(), a.end(), a.begin(), ::toupper);
}
void akis(S& a, W& b, std::istream& in, std::ostream& out, std::vector<S>& v) {
  std::cout << a << " " << 5 << 'c' << 1.5 << 7u << 8ll << true << (void*)&a << std::endl;
  std::cerr << a << "\n";
  std::wcout << b << L" " << 5 << std::endl;
  std::cin >> a;
  int n;
  double d;
  in >> n >> d >> a;
  out << std::hex << n << std::dec << d << std::flush;
  while (std::getline(in, a)) v.push_back(a);
  while (std::getline(in, a, ',')) v.emplace_back(a.c_str());
  std::stringstream s;
  s << a << n << "x";
  s >> n;
  a = s.str();
  std::ifstream f(a, std::ios::binary);
  if (f.is_open()) a.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  f.seekg(0, std::ios::end), n = (int)f.tellg(), f.read(&a[0], n), f.close();
  std::ofstream o(a);
  o << a << n, o.write(a.data(), n), o.close();
}
void kaplar(std::vector<S>& v, std::vector<int>& i, std::vector<unsigned char>& b, std::map<S, S>& m, std::unordered_map<S, int>& h, std::map<int, int>& k, std::set<S>& s, S& a) {
  std::sort(v.begin(), v.end()), std::sort(i.begin(), i.end()), std::sort(i.begin(), i.end(), std::greater<int>());
  std::reverse(b.begin(), b.end()), std::reverse(v.begin(), v.end());
  i.push_back((int)i.size()), i.emplace_back(3), i.insert(i.begin(), 5), i.erase(i.begin()), i.resize(50), i.insert(i.end(), i.begin(), i.end());
  b.push_back(1), b.insert(b.end(), a.begin(), a.end()), b.resize(100, 5), b.assign(a.begin(), a.end());
  v.push_back(a), v.push_back(S("x")), v.erase(v.begin()), v.insert(v.begin(), a), v.resize(9);
  m[a] = "x", m["y"] = a, m.insert({a, a}), m.emplace(a, a), m.erase(a);
  h[a] = 5, h["y"]++, h.insert({a, 5}), h.emplace(a, 6), h.erase(a);
  k[5] = 6, k.erase(3), s.insert(a), s.erase(a);
  for (auto& [x, y] : m) a += x + y;
  for (auto& [x, y] : h) a += x, y++;
  if (m.count(a) && h.count(a) && s.count(a) && std::find(v.begin(), v.end(), a) != v.end() && std::find(i.begin(), i.end(), 4) != i.end()) a.clear();
  std::vector<S> v2(v), v3(std::move(v));
  std::map<S, S> m2(m);
  v = v2, m = m2, v.swap(v3);
}
void isler(std::mutex& m, std::function<void()> f, std::shared_ptr<S> p) {
  std::lock_guard<std::mutex> g(m);
  std::thread t([f, p] { f(); });
  t.join();
  auto q = std::make_shared<S>("x");
  auto r = std::make_unique<S>("y");
  auto w = std::make_unique<unsigned char[]>(p->size());
  std::weak_ptr<S> z = q;
  if (auto y = z.lock()) *p = *y + *r;
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (w[0]) throw std::runtime_error("x" + *p);
  if (w[1]) throw std::invalid_argument(*p);
  if (w[2]) throw std::out_of_range("z");
}
