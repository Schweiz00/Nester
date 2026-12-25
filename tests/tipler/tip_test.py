# Tip düzenlemenin testi: 1) C ayrıştırıcının bulduğu boy ve uzaklıklar MSVC'ninkiyle aynı mı (x64 ve x86);
# 2) verilen imza, tip, ad ve sayı biçimleri C çıktısına doğru yansıyor, geri alınabiliyor mu; 3) hatalı bildirimler.
# Kullanım: tip_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, json, pathlib, re, shutil, subprocess, sys
sys.stdout.reconfigure(encoding='utf-8')
cli, ws = str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2]).resolve()
ws.mkdir(parents=True, exist_ok=True)
burasi = pathlib.Path(__file__).resolve().parent
VC = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip() + r'\VC\Auxiliary\Build'

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        t = subprocess.run(f'"{VC}\\vcvars{w}.bat" >nul 2>nul & set', shell=True, capture_output=True).stdout.decode('utf-8', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in t.splitlines() if '=' in l)), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))
def cl(w, *a):
    env = ortam(w)
    r = subprocess.run([shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH')), '/nologo', '/utf-8', *a], cwd=ws, env=env, capture_output=True)
    if r.returncode: sys.exit(r.stdout.decode('utf-8', 'replace')[-2000:])
def betik(exe, satirlar):
    r = subprocess.run([cli, str(exe), 'betik', '-'], input='\n'.join(satirlar).encode(), capture_output=True, timeout=60)
    return r.returncode, r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')

kaynak = (burasi / 'yapilar.h').read_text(encoding='utf-8')
adlar = re.findall(r'^(?:struct|union) (\w+) \{', kaynak, re.M) + ['Dugum', 'Liste']
hata, say = [], 0
def bekle(kosul, ad):
    global say
    say += 1
    if not kosul: hata.append(ad)

def yerlesim(w):
    """MSVC'nin ve bizim boy / uzaklık tablomuz"""
    alanlar = {}
    c = ['#include <windows.h>', '#include <stdio.h>', '#include <stddef.h>', '#include "yapilar.h"', 'int main() {']
    shutil.copyfile(burasi / 'yapilar.h', ws / 'yapilar.h')
    exe = ws / f'bos{w}.exe'
    (ws / f'bos{w}.c').write_text('int main(void) { return 0; }')
    cl(w, f'bos{w}.c', '/Od', f'/Fe:{exe.name}', f'/Fo:bos{w}.obj')
    (ws / 'tipler.txt').write_text(kaynak, encoding='utf-8')
    kod, o = betik(exe, [f'tip-dosya {ws / "tipler.txt"}'] + [f'alanlar {a}' for a in adlar])
    if 'HATA' in o: return w, o, None
    for p in re.split(r'^> alanlar ', o, flags=re.M)[1:]:
        s = p.splitlines()
        alanlar[s[0].strip()] = (int(s[1].split()[-1]), [l.split(' ', 3) for l in s[2:] if l.startswith('+')])
    for a in adlar:
        tip = f'{"union" if a == "Birlesim" else "struct"} {a}' if a != 'Liste' else a
        c.append(f'  printf("{a} %zu", sizeof({tip}));')
        for off, boy, ad, _ in alanlar[a][1]:
            if a.startswith('Bitler') and ad != 'g': continue
            c.append(f'  printf(" {ad}:%zu:%zu", offsetof({tip}, {ad}), sizeof((({tip}*)0)->{ad}));')
        c.append('  puts("");')
    c.append('  return 0; }')
    (ws / f'yer{w}.cpp').write_text('\n'.join(c), encoding='utf-8')
    cl(w, f'yer{w}.cpp', '/Od', '/std:c++20', '/Zc:preprocessor', f'/Fe:yer{w}.exe', f'/Fo:yer{w}.obj')
    return w, alanlar, subprocess.run([str(ws / f'yer{w}.exe')], capture_output=True, text=True).stdout

with cf.ThreadPoolExecutor(2) as h:
    for w, biz, msvc in h.map(yerlesim, ['64', '32']):
        if msvc is None:
            print(f'x{w}: bildirimler çözülemedi\n', biz[:1500]); hata.append(f'x{w} bildirimler'); continue
        for l in msvc.splitlines():
            p = l.split()
            boy, f = biz[p[0]]
            bekle(boy == int(p[1]), f'x{w} {p[0]}: boy {boy}, MSVC {p[1]}')
            bizim = {x[2]: (int(x[0], 16), int(x[1])) for x in f}
            for q in p[2:]:
                ad, off, z = q.split(':')
                bekle(bizim[ad] == (int(off), int(z)), f'x{w} {p[0]}.{ad}: {bizim[ad]}, MSVC ({off}, {z})')

# ---- düzenlemeler
(ws / 'ornek.c').write_text(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int tur; int durum; char ad[16]; double bakiye; void* sonraki; } Hesap;
__declspec(noinline) int isle(Hesap* h, int islem, double tutar) {
  switch (islem) {
    case 1: h->bakiye += tutar; h->durum = 2; break;
    case 2: if (h->bakiye < tutar) return 5; h->bakiye -= tutar; h->durum = 1; break;
    case 4: h->durum = 4; memset(h->ad, 0, 16); break;
    default: return 87;
  }
  return h->tur == 3 ? 0 : 65;
}
__declspec(noinline) double topla(Hesap* h) { double t = 0; while (h) { t += h->bakiye; h = h->sonraki; } return t; }
Hesap genel[3];
int main(int c, char** v) {
  genel[1].bakiye = c * 10.0; genel[1].sonraki = &genel[2]; genel[1].tur = 3;
  int r = isle(&genel[1], c, 4.0);
  printf("%d %f\n", r, topla(&genel[1]));
  return isle(&genel[2], 2, 1.0);
}
''', encoding='utf-8')

def duzen(w):
    exe = ws / f'ornek{w}.exe'
    cl(w, 'ornek.c', '/O2', '/GS-', f'/Fe:{exe.name}', f'/Fo:ornek{w}.obj', '/link', f'/MAP:ornek{w}.map')
    m = {}
    for l in (ws / f'ornek{w}.map').read_text(errors='replace').splitlines():
        if q := re.match(r'\s*[0-9a-f]{4}:[0-9a-f]+\s+(\S+)\s+([0-9a-f]+)\s', l): m[q[1].lstrip('_')] = q[2].upper()
    isle, topla, genel = m['isle'], m['topla'], m['genel']
    tip = 'enum Durum { ACIK = 1, KAPALI = 2, SILINDI = 4 }; enum Islem { YATIR = 1, CEK, SIL = 4 }; struct Hesap { int tur; Durum durum; char ad[16]; double bakiye; Hesap* sonraki; };'
    s = [f'tip {tip}', f'imza {isle} int isle(Hesap* h, Islem islem, double tutar)', f'imza {topla} double topla(const Hesap* bas)', f'genel {genel} Hesap[3]', f'ad {isle} isle', f'ad {topla} topla',
         f'kod {isle}', f'kod {topla}', 'kod main', f'degiskenler {topla}']
    kod, o = betik(exe, s)
    b = dict((p.split('\n', 1)[0], p.split('\n', 1)[1]) for p in re.split(r'^> ', o, flags=re.M)[1:])
    A, B, M = b[f'kod {isle}'], b[f'kod {topla}'], b['kod main']
    n = f'x{w} '
    bekle(kod == 0, n + 'komutlar: ' + o[:300])
    bekle(re.search(r'int (__cdecl )?isle\(Hesap\* h, Islem islem, double tutar\)', A), n + 'imza satırı')
    bekle('h->bakiye' in A and 'h->durum' in A and 'h->ad' in A, n + 'alan adları')
    bekle('h->durum = KAPALI' in A and 'h->durum = ACIK' in A, n + 'enum ataması')
    bekle('case YATIR' in A or 'islem == YATIR' in A or 'YATIR' in A, n + 'enum switch')
    bekle('->sonraki' in B and '->bakiye' in B, n + 'topla alanları')
    bekle(re.search(r'\[1\]\.bakiye|\[1\]\.tur', M), n + 'genel dizi: ' + M[:600])
    bekle('isle(' in M and re.search(r'isle\([^;]*CEK', M), n + 'çağrıda enum')
    # Yerel ad ve tip, sayı biçimi, geri alma
    d = re.findall(r'^(\S+)  (.+?)  \[(\S+)\]( .*)?$', b[f'degiskenler {topla}'], re.M)
    yerel = next((x for x in d if 'parametre' not in x[3] and 'double' in x[1]), None)
    satir = [f'yerel {topla} {yerel[0]} toplam'] if yerel else []
    s2 = s[:6] + satir + [f'yerel {topla} bas hesap', f'kod {topla}', f'sayi {isle} 87 h', 'geri', f'yerel-tip {topla} hesap {"int64_t" if w == "64" else "int"}', 'geri', f'kod {topla}', 'tip-sil Hesap', 'geri', 'geri', 'geri'] + (['geri'] if satir else []) + [f'imza {isle}', f'kod {isle}', 'tip-sil Islem']
    kod, o = betik(exe, s2)
    k = [p for p in re.split(r'^> ', o, flags=re.M)[1:]]
    t = [p.split('\n', 1)[1] for p in k if p.startswith(f'kod {topla}')]
    bekle(t and re.search(r'\bhesap->bakiye', t[0]) and (not satir or 'toplam' in t[0]), n + 'yerel adlar: ' + (t[0] if t else o[:500]))
    bekle(len(t) > 1 and t[0] == t[1], n + 'geri alma')
    son = [p.split('\n', 1)[1] for p in k if p.startswith(f'kod {isle}')]
    bekle(son and 'Islem' not in son[0], n + 'imza kaldırma')
    # Tablo: bozuk bildirimler anlaşılır hatayla reddedilir, durum değişmez
    for bozuk, soz in [('struct A { int x }', '";"'), ('struct A { Yok b; };', 'Yok'), ('struct A { int a[; };', 'ifade'), ('struct A { struct B b; };', 'B'), ('int x;', 'değişken'), ('struct A { int a; int a; };', 'iki kez'), ('enum E { A = };', 'ifade'),
                       ('struct A {', 'kapanmıyor'), ('typedef struct { int a; }', 'sonda'), ('struct A { int a[99999999]; int b[99999999]; };', 'büyük'), ('/* yorum', 'yok'), ('struct A { int a : 40; };', 'sığmıyor'), ('tip', 'tip')]:
        acik = bozuk.count('{') > bozuk.count('}')  # kapanmayan bildirim betiğin sonuna dek sürer
        kod, o = betik(exe, ['tip ' + bozuk] + ([] if acik else ['tipler']))
        bekle(kod == 1 and 'HATA' in o and soz in o.split('> tipler')[0] and (acik or not o.split('> tipler')[1].strip()), n + f'bozuk {bozuk!r}: ' + o[-300:].replace('\n', ' | '))
    kod, o = betik(exe, [f'imza {isle} int isle(', f'imza {isle} 5', f'genel {genel} Yok', f'yerel {isle} yok ad', f'yerel {isle} a1 1x', 'boyle-komut-yok'])
    bekle(o.count('HATA') == 6, n + 'hatalı komutlar: ' + o)

# ---- xmm'de duran tipler: __m128 bildirilince değer xmm yazmacında (x64'te __vectorcall değilse adresiyle) gelir, xmm0'da döner
(ws / 'vektor.cpp').write_text(r'''
#include <intrin.h>
#define DIS extern "C" __declspec(dllexport) __declspec(noinline)
struct Matris { __m128 satir[4]; float olcek; };
DIS __m128 topla4(__m128 a, __m128 b) { return _mm_add_ps(a, b); }
DIS __m128 __vectorcall olcekle(const Matris* m, __m128 v, float k) { return _mm_mul_ps(_mm_add_ps(v, m->satir[1]), _mm_set1_ps(k * m->olcek)); }
DIS void yaz(const Matris* m, __m128* cikti) { cikti[1] = _mm_sub_ps(m->satir[0], m->satir[2]); }
struct Isik { int tur; __m128 yer; __declspec(noinline) __declspec(dllexport) __m128 nerede(float k); };
__m128 Isik::nerede(float k) { return _mm_mul_ps(yer, _mm_set1_ps(k)); }
float g[8];
int main(int c, char**) {
  Matris m = {}; m.olcek = (float)c; m.satir[1] = _mm_set1_ps(2); __m128 q[2]; Isik i = {c, m.satir[1]};
  _mm_storeu_ps(g, topla4(olcekle(&m, _mm_set1_ps(1), 3), i.nerede(2))); yaz(&m, q); _mm_storeu_ps(g + 4, q[1]);
  return (int)g[2] + (int)g[5];
}
''', encoding='utf-8')

def vektor(w):
    exe = ws / f'vektor{w}.exe'
    cl(w, 'vektor.cpp', '/O2', '/GS-', f'/Fe:{exe.name}', f'/Fo:vektor{w}.obj')
    s = ['tip struct Matris { __m128 satir[4]; float olcek; };', 'tip struct Isik { int tur; __m128 yer; };', 'imza topla4 __m128 topla4(__m128 a, const __m128 b)', 'imza olcekle __m128 __vectorcall olcekle(const Matris* m, __m128 v, float k)',
         'imza yaz void yaz(const Matris* m, __m128* cikti)', 'kod topla4', 'kod olcekle', 'kod yaz', 'kod Isik::nerede', 'kod main']
    kod, o = betik(exe, s)
    n = f'x{w} vektör '
    bekle(kod == 0, n + 'komutlar: ' + o[:600])
    b = dict((p.split('\n', 1)[0], p.split('\n', 1)[1]) for p in re.split(r'^> ', o, flags=re.M)[1:])
    T, O, Y, I, M = (b.get(x, '') for x in ('kod topla4', 'kod olcekle', 'kod yaz', 'kod Isik::nerede', 'kod main'))
    deger = '__m128\\* a, __m128\\* b' if w == '64' else r'__m128 a[^,]*, __m128 b[^,]*'
    bekle(re.search(rf'__m128 (__cdecl )?topla4\({deger}\)', T) and re.search(r'return _mm_add_ps\(', T) and 'sonuc' not in T, n + 'topla4: ' + T)
    bekle(re.search(r'__m128 olcekle\S*\(Matris\* m[^,]*, __m128 v[^,]*, float k[^,]*\)', O) and 'm->satir + 1' in O and 'm->olcek' in O and 'k' in O.split('{', 1)[-1], n + 'olcekle: ' + O)
    bekle(re.search(r'yaz\(Matris\* m, __m128\* cikti\)', Y) and 'm->satir + 2' in Y and 'cikti + 1' in Y, n + 'yaz: ' + Y)
    bekle(re.search(r'__m128\* (__thiscall )?Isik::nerede\(Isik\* this, __m128\* sonuc, float \w+\)', I) and '_mm_mul_ps' in I and 'this->yer' in I and 'return sonuc;' in I, n + 'yöntem: ' + I)
    bekle('topla4(' in M and 'olcekle' in M and 'belirsiz' not in M, n + 'çağıran: ' + M)

GOSTERGE = r'''
#include <windows.h>
#define DISARI extern "C" __declspec(dllexport) __declspec(noinline)
struct Olay { int tur, sira; GUID kim; int son; };
static const GUID kisayol = {0x00021401, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}}, taban = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
DISARI int uc(int* p) { return p[0] + p[2] * 3; }
DISARI void yaz(float* p, double* q, short* s) { p[1] = 2.0f; p[3] = p[0]; q[2] = q[1] * 2; s[4] = 5; }
DISARI int karis(unsigned char* b) { return b[0] + b[5] + *(int*)(b + 8); }
DISARI int zincir(int** pp) { return pp[1][2]; }
DISARI void sinif(GUID* c) { *c = kisayol; }
DISARI void olay(Olay* o) { o->tur = 3; o->kim = taban; o->son = 5; }
DISARI void aktar(GUID* a, const GUID* b) { *a = *b; }
int main(int argc, char** argv) {
  int a[4] = {argc, 2, 3, 4}, *pp[2] = {a, a};
  float f[4] = {(float)argc}; double d[3] = {1, 2}; short s[5] = {}; unsigned char b[12] = {1, 2, 3}; GUID g, h; Olay o = {};
  yaz(f, d, s), sinif(&g), olay(&o), aktar(&h, &g);
  return uc(a) + (int)f[1] + (int)d[2] + s[4] + karis(b) + zincir(pp) + (int)h.Data1 + (int)o.kim.Data4[0] + o.son;
}
'''
def gosterge(w):
    """Elle verilen gösterge tipine kesin uyulur; GUID sabitleri adıyla yazılır"""
    (ws / 'gosterge.cpp').write_text(GOSTERGE, encoding='utf-8')
    exe = ws / f'gosterge{w}.exe'
    cl(w, 'gosterge.cpp', '/O2', '/GS-', f'/Fe:{exe.name}', f'/Fo:gosterge{w}.obj')
    kod, o = betik(exe, ['imza uc int uc(int* p)', 'imza yaz void yaz(float* p, double* q, short* s)', 'imza karis int karis(unsigned char* b)', 'imza zincir int zincir(int** pp)',
                         'imza aktar void aktar(GUID* a, const GUID* b)'] + ['kod ' + x for x in ('uc', 'yaz', 'karis', 'zincir', 'sinif', 'olay', 'aktar')])
    n = f'x{w} gösterge '
    bekle(kod == 0, n + 'komutlar: ' + o[:600])
    b = dict((p.split('\n', 1)[0], p.split('\n', 1)[1]) for p in re.split(r'^> ', o, flags=re.M)[1:])
    for ad, bas, ic in [('uc', 'int uc(int* p)', ['p[2] * 3', '*p']), ('yaz', 'void yaz(float* p, double* q, int16_t* s)', ['p[1] = 2.0f;', 'p[3] = *p;', 'q[1]', 'q[2] = ', 's[4] = 5;']),
                        ('karis', 'int karis(uint8_t* b)', ['b[5]', '(b + 8)', '*b']), ('zincir', 'int zincir(int** pp)', ['pp[1][2]']),
                        ('sinif', 'sinif(GUID* ', [' = CLSID_ShellLink;']), ('olay', 'olay(', ['->field_0 = 3;', '->field_8 = IID_IUnknown;', '->field_18 = 5;']), ('aktar', 'void aktar(GUID* a, GUID* b)', ['*a = *b;'])]:
        t = b.get('kod ' + ad, '')
        bekle(bas in t and all(x in t for x in ic) and '(char*)' not in t and '_mm_' not in t, n + ad + ': ' + t)

for w in ('64', '32'): duzen(w), vektor(w), gosterge(w)
print(f'{say} denetim, {len(hata)} hata')
for h in hata[:40]: print('  ', h)
sys.exit(bool(hata))
