// nester-uzak.exe'ye uygunsuz istekler yollar: klasörün dışına yazdıramamalı, bilmediği istekte bağlantı kopmamalı
#include <cstdio>

#include "../../core/src/channel.h"
using namespace nester;

int main(int n, char** v) {
  if (n < 3) return 2;
  std::string err, d;
  char t = 0;
  auto c = Channel::connect("127.0.0.1", atoi(v[1]), v[2], err);
  if (!c) return printf("bağlanamadı: %s\n", err.c_str()), 1;
  int bad = 0;
  auto expect = [&](const char* what, char type, bool ok) {
    if (!ok || t != type) bad++, printf("HATA %s: %c %s\n", what, t ? t : '-', d.substr(0, 100).c_str());
  };
  const std::string hash = hashOf("abc", 3);
  for (const char* name : {"../kacak.txt", "a/../../kacak.txt", "C:/kacak.txt", "/kacak.txt", "a//b", "kacak.txt:akis", "a\\..\\..\\kacak.txt", "a/b.", "a/b ", "", "a/./b", "a*b"}) {
    c->send('F', std::string(name) + "\t3\t" + hash);
    expect(name, 'k', c->recv(t, d) && d[0] == '0');
    c->send('f', "abc");  // sahibi olmayan bayt: sessizce atılır
    c->send('G', name);
    expect(name, 'k', c->recv(t, d) && d[0] == '0');
    c->send('X', name);
    expect(name, 'k', c->recv(t, d) && d[0] == '0');
  }
  c->send('F', "deneme/iyi.txt\t3\t" + hash), c->send('f', "abc");
  expect("iyi dosya", 'k', c->recv(t, d) && d == "1");
  c->send('F', "deneme/bozuk.txt\t3\t" + hash), c->send('f', "abd");
  expect("bozuk dosya", 'k', c->recv(t, d) && d[0] == '0');
  c->send('G', "deneme/bozuk.txt");
  expect("bozuk dosya kalmamalı", 'k', c->recv(t, d) && d[0] == '0');
  c->send('G', "deneme/iyi.txt");
  expect("geri alma", 'g', c->recv(t, d) && d == "abc");
  expect("geri alma", 'k', c->recv(t, d) && d == "1");
  c->send('X', "deneme/iyi.txt");
  expect("silme", 'k', c->recv(t, d) && d == "1");
  c->send('D', "deneme/iyi.txt\t3\t" + hash + "\n\n../x\t1\t00\nbozuk satir");
  expect("eksikler", 'd', c->recv(t, d) && d == "0 2");
  c->send('I', "yok"), c->send('Z'), c->send('q', "?"), c->send('S', "128");
  expect("bilinmeyen bit", 'k', c->recv(t, d) && d[0] == '0');
  c->send('?');
  expect("hâlâ açık", '!', c->recv(t, d) && d.starts_with("1\t"));
  printf(bad ? "%d hata\n" : "kapı sağlam\n", bad);
  return bad != 0;
}
