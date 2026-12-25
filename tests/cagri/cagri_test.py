# "cagir" testi: hedef.cpp ve kitap.c iki bitte derlenir; fonksiyonları nester-cli ile GERÇEKTEN çağrılır.
# Her türden değer, yarıda kesilen, hiç dönmeyen, beklemede kalan çağrılar; ardından programın bundan etkilenmediği.
# Kullanım: python cagri_test.py <nester-cli.exe> <çalışma klasörü> [64/ | 32/ | deneme adının parçası]
import concurrent.futures as cf, json, os, pathlib, re, shutil, subprocess, sys
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
sec = sys.argv[3] if len(sys.argv) > 3 else ''
burasi = pathlib.Path(__file__).resolve().parent

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def derle(w, ad, cikti, derleyici=(), baglayici=()):
    d = ws / str(w); d.mkdir(exist_ok=True); env = ortam(w); out = d / cikti; src = burasi / ad
    if out.exists() and out.stat().st_mtime > src.stat().st_mtime: return out
    cl = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
    r = subprocess.run([cl, '/nologo', '/utf-8', '/O2', '/Zi', '/MT', '/EHsc', '/std:c++17' if ad.endswith('cpp') else '/std:c11', str(src), '/Fe:' + str(out), '/Fo:' + str(d / (cikti + '.obj')), '/Fd:' + str(d / (cikti + '.vc.pdb')),
                        *derleyici, '/link', '/DEBUG', '/OPT:REF', '/OPT:NOICF', '/INCREMENTAL:NO', *baglayici], cwd=d, env=env, capture_output=True)
    if r.returncode: sys.exit(f'{ad} derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-1500:])
    return out

def betik(exe, ad, satirlar, sure=90, **ek):
    notlar = ws / 'notlar' / f'{pathlib.Path(exe).parent.name}_{ad}'; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    r = subprocess.run([cli, str(exe), 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, env=dict(os.environ, NESTER_KLASOR=str(notlar), **ek))
    t = r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')
    (ws / 'notlar' / f'{pathlib.Path(exe).parent.name}_{ad}.txt').write_text(t, encoding='utf-8')
    p = re.split(r'^> (.*)$', t, flags=re.M)[1:]
    return [(p[i], not p[i + 1].lstrip('\n').startswith('HATA'), p[i + 1].strip('\n')) for i in range(0, len(p), 2)]

class Is:
    """Komutlar sırayla: (komut, çıktısında aranacaklar...) ya da yalnız komut. '!' ile başlayan komutun hata vermesi beklenir"""
    def __init__(self, exe, ad, *komut, **k):
        self.hatalar, liste = [], [(x,) if isinstance(x, str) else x for x in komut]
        self.r = betik(exe, ad, [x[0].lstrip('!') for x in liste], **k)
        if len(self.r) < len(liste): self.hatalar.append(f'{len(liste)} komuttan {len(self.r)} tanesi çalıştı')
        for x, (c, ok, t) in zip(liste, self.r):
            if ok == x[0].startswith('!'): self.hatalar.append(f'"{c}" {"hata vermedi" if ok else "olmadı"}: {t[:300]}')
            for b in x[1:]:
                yok = b.startswith('~')
                if bool(re.search(b[1:] if yok else b, t)) == yok: self.hatalar.append(f'"{c}" içinde /{b[1:] if yok else b}/ {"olmamalı" if yok else "yok"}:\n' + '\n'.join('      ' + l for l in t.splitlines()[:14]))
    def metin(self, i): return self.r[i][2] if i < len(self.r) else ''

def son(E):  # program sonuna dek sürer ve çağrılardan etkilenmemiş çıktısını verir
    return [('devam 15', r'çıkış kodu 3'), ('calisma', re.escape(E['cikti']).replace('\\\n', r'\s*'))]

# ---- denemeler
def degerler(w, E):
    return Is(E['hedef'], 'degerler',
        ('cagir topla(3, 4)', r'^topla\(.*\) = 7\n', 'main.in başında duruyor'), ('cagir topla 30 -4', r'= 26\b', '~başında duruyor'), ('cagir topla(0x10, -20)', r'= -4\b'),
        ('cagir carp(1.5, 2.5, 3)', r'= 6\.75\n?$'), ('cagir carp(2, 3, 0x10)', r'= 22\n?$'), ('cagir yarim(5)', r'= 2\.5\n?$'), ('cagir kat4({00 00 80 3F 00 00 00 40 00 00 40 40 00 00 20 41}, {00 00 00 40 00 00 00 40 00 00 00 3F 00 00 80 BF})', r'= \(2, 4, 1\.5, -10\)'),
        ('cagir kat4({1, 2, 3, 10}, {2, 2, 0.5, -1})', r'= \(2, 4, 1\.5, -10\)'), ('imza kat4 __m128 kat4(__m128 v, __m128 k)',), ('cagir kat4({1, 2, 3, 10}, {2, 2, 0.5, -1})', r'= \(2, 4, 1\.5, -10\)'), ('imza kat4',),
        ('cagir uzun(5000000000, 3)', r'= 15000000000 \(0x37E11D600\)'), ('cagir uzun(-5000000000, 3)', r'= -15000000000'),
        ('cagir on_deger(1, 2, 3, 4, 5, 6, 7, 8, 9, 10)', r'= 385\b'), ('cagir on_deger 10 9 8 7 6 5 4 3 2 1', r'= 220\b'), ('cagir karisik(1, 2.5, 3, 4.5, 5, 6.5)', r'= 97\n?$'),
        ('cagir std_fark(10, 3, 2)', r'= 5\n?$'), ('cagir hizli(1, 2, 3)', r'= 123\b'),
        ('cagir uzunluk("merhaba")', r'= 7\n?$'), ('cagir uzunluk("a\\"b, (c\\n")', r'= 8\n?$'), (r'cagir uzunluk("C:\temp\n.txt")', r'= 13\b'), ('cagir uzunluk({41 42 00})', r'= 2\n?$'), ('cagir uzunluk(g_ad)', r'= 3\n?$'),
        ('cagir genis("selam")', r'= 5\n?$'), ('cagir genis(L"iki kelime")', r'= 10\b'), ('cagir topla(g_sayi, 1)', r'g_sayi \(41\).* = 42\b'), ("cagir topla('A', true)", r'= 66\b'),
        *([('cagir yerlesim()', r'= 8\n?$')] if w == 64 else []), ('bitir', 'bitti|çalışmıyor'))
def yerler(w, E):
    return Is(E['hedef'], 'yerler',
        ('cagir doldur([32], 5, \'a\')', r'= 5\n', r'-> "abcde"'), ('cagir sirala({5, 3, 9, 1}, 4)', r'-> \{1, 3, 5, 9\}'), ('cagir sirala(g_dizi, 5)', '~->'), ('bellek g_dizi 20', '01 00 00 00 03 00 00 00 05'),
        ('cagir coz({2A 27 22 00}, 0x4B)', r'= &data_\w+ -> "ali"'), ('cagir artir(&5)', r'= 6\n', r'-> 6\b'), ('cagir artir(g_sayi)', r'= 42\b'), ('cagir metin_boyu(std::string("abc"))', r'= 397\b'), ('cagir metin_boyu(std::string("yirmi harften uzun bir metin"))', r'= 2921\b'),
        ('cagir Hesap::ekle({3, 4}, 5)', r'= 39\b'), ('cagir yazdir("%d-%s-%.2f", 7, "bes", 2.5)', r'= 10\b'), ('bellek g_ad 16', '7-bes-2.50'),
        ('cagir topla(1..4, 10)', r'= 11\b.*\n.*= 12\b.*\n.*= 13\b.*\n.*= 14\b'), ('cagir topla(1..2, 1..3)', r'(?s)(\n?topla.*){6}'), ("cagir doldur([16], 1..3, 'k')", r'-> "k"\n.*-> "kl"\n.*-> "klm"'), ('cagir coz({2A 27 22 00}, 0x4B..0x4C)', r'"ali"\n'),
        ('bitir', 'bitti|çalışmıyor'))
def yanlis(w, E):
    return Is(E['hedef'], 'yanlis',
        ('!cagir', 'fonksiyon gerekli'), ('!cagir topla(1)', r'2 değer gerekli: int topla\('), ('!cagir yokboyle(1)', 'bulunamadı'), ('!cagir main+1(1)', 'bulunamadı|başlamıyor'), ('durum', 'çalışmıyor'), ('!cagir-birak', 'çalışmıyor|süren bir çağrı yok'),
        ('!cagir topla(1, olmayan_ad)', 'anlaşılmadı: olmayan_ad'), ('!cagir topla(1..5000, 1)', 'en çok 1000'), ('!cagir topla(1.5, 2)', 'tam sayı'), ('!cagir uzunluk({4})', 'iki haneli'), ('!cagir-birak', 'süren bir çağrı yok'), ('cagir topla(1, 1)', r'= 2\b'), *son(E))
def kesilen(w, E):
    return Is(E['hedef'], 'kesilen',
        ('cagir oku_adres(null)', r'yarıda kesildi, C0000005 bellek hatası: 0 adresi okunamadı  \[[0-9A-F]+ oku_adres'), ('cagir bol(5, 0)', 'C0000094 tam sayı sıfıra bölündü'), ('cagir bol(-2147483648, -1)', 'C0000095'), ('cagir firlat(9)', r'E06D7363 C\+\+ istisnası.*\[[0-9A-F]+ firlat\+0x[0-9A-F]+\]'),
        ('cagir firlat(2)', r'= 2\b'), ('cagir yakala(9)', r'= 420\b'), ('cagir bol(9..10, 0..1)', r'(?s)C0000094.*= 9\b.*C0000094.*= 10\b'), ('cagir hizli_son(9)', r'C0000409 program kendini durdurdu'), ('cagir hizli_son(1)', r'= 1\b'), ('cagir derin(50)', r'= 50\b'),
        ('cagir derin(200000)', 'C00000FD yığın taştı'), ('cagir topla(1, 2)', r'= 3\b'), *son(E))
def donmeyen(w, E):
    return Is(E['hedef'], 'donmeyen',
        ('cagir 2sn sonsuz(1)', '2 saniyede dönmedi', r'vazgeçildi; o sırada [0-9A-F]+ sonsuz'), ('cagir topla(5, 6)', r'= 11\b'), ('cagir 2sn uyu(4000)', 'vazgeçildi', 'bekliyordu'), ('cagir topla(7, 8)', r'= 15\b'), ('cagir uyu(300)', r'= 300\b'), *son(E))
def isarette(E): return ['kes ' + E['isaret'], ('baslat', 'giriş noktası'), ('devam', 'durma noktası.*koru')]
def bekleyen(w, E):   # yanıtı öteki iş parçacığı verecek: bir süre sonra o da bırakılır
    return Is(E['hedef'], 'bekleyen', *isarette(E), ('cagir bekle_is(8)', r'= 8\b'), ('cagir hata_koy(5)', r'= 5\b', 'GetLastError: 5 ERROR_ACCESS_DENIED'), ('cagir topla(1, 2)', '~GetLastError'), ('cagir yeni bekle_is(9)', r'= 9\b', '~GetLastError'), *son(E))
def is_biten(w, E):
    d = Is(E['hedef'], 'is_biten', ('cagir yeni is_bitir(1)', 'geri dönmedi, iş parçacığını kapattı'), ('cagir topla(1, 2)', r'= 3\b'), *son(E))
    e = Is(E['hedef'], 'is_biten2', *isarette(E), ('cagir is_bitir(1)', 'iş parçacığını kapattı'), ('cagir topla(4, 5)', r'= 9\b'), ('bitir', 'bitti|çalışmıyor')); d.hatalar += e.hatalar
    return d
def yazmaclar(w, E):   # bütün yazmaçlar doluyken durulur, çağrılardan sonra program hepsini aynı bulur
    d = Is(E['hedef'], 'yazmaclar', *isarette(E), 'yazmac', ('cagir topla(1, 2)', r'= 3\b'), ('cagir karisik(1, 2.5, 3, 4.5, 5, 6.5)', r'= 97\n?$'), ('cagir oku_adres(null)', 'C0000005'), ('cagir firlat(9)', 'E06D7363'),
        ('cagir 2sn sonsuz(1)', 'vazgeçildi'), ('cagir yeni topla(4, 5)', r'= 9\b'), ('cagir hata_koy(77)', 'GetLastError: 77'), 'yazmac', ('kesler', r'\b1 kez'), *son(E))
    once, sonra = ([l.split()[:2] for l in d.metin(i).splitlines() if l and not l.startswith('eflags')] for i in (3, 11))  # yanındaki açıklamalar değişebilir
    if not once or once != sonra: d.hatalar.append(f'yazmaçlar değişti:\n{once}\n---\n{sonra}')
    return d
def adim(w, E):   # çağrıdan sonra adımlar ve aynı yerdeki durma noktası bozulmaz
    d = Is(E['hedef'], 'adim', 'kes topla', 'baslat', ('devam', 'durma noktası.*topla'), ('cagir hizli(1, 1, 1)', r'= 111\b'), ('gec 1', r'Durdu: adım, [0-9A-F]+ topla\+0x'), ('cagir hizli(2, 2, 2)', r'= 222\b'), ('gec 1', r'Durdu: adım, [0-9A-F]+ topla\+0x'),
        ('cagir topla(20, 22)', 'fonksiyonun içinde durdu', 'durma noktası.*topla'), ('devam', r'^topla\(.*\) = 42\b', 'çağrı bitti'), ('kes-sil topla'), ('cagir icten(2)', r'= 12\b', 'içinde çağrılanlar', r'topla\(2, 1\) = 3', r'topla\(2, 2\) = 4'), ('cagir icten(2)', r'topla\(2, 2\) = 4'), *son(E))
    return d
def giris(w, E):
    return Is(E['hedef'], 'giris', ('cagir gir topla(20, 22)', 'ilk komutunda duruyor', r'topla'), ('!cagir topla(1, 1)', 'önceki çağrı daha bitmedi'), ('gec 1', r'topla\+0x'), ('cagir-birak', 'vazgeçildi'), ('durum', 'main'), ('cagir gir topla(20, 22)', 'ilk komutunda'), ('cik', r'= 42\b|köprü|Durdu'), ('durum',), ('bitir',))
def isler(w, E):   # çağrı sürerken öteki iş parçacıkları bekler
    d = Is(E['hedef'], 'isler', ('baslat sayan', 'giriş'), 'kes ' + E['isaret'], ('devam', 'koru'), 'bellek g_tik 4', ('cagir topla(1, 2)', r'= 3\b'), ('cagir on_deger(1, 2, 3, 4, 5, 6, 7, 8, 9, 10)', r'= 385\b'), 'bellek g_tik 4',
        'cagir kimlik(1)', 'cagir yeni kimlik(1)', 'isler', *son(E))
    if d.metin(3) != d.metin(6): d.hatalar.append(f'öteki iş parçacığı çağrı sürerken yürüdü: {d.metin(3)} / {d.metin(6)}')
    bu = re.search(r'=> (\d+)', d.metin(9))
    a, b = (re.search(r'= (\d+)', d.metin(i)) for i in (7, 8))
    if not (bu and a and b and a[1] == bu[1] and b[1] != bu[1]): d.hatalar.append(f'iş parçacıkları: {bu and bu[1]} {a and a[1]} {b and b[1]}')
    return d
def girdi(w, E):   # program klavyeden bekliyor: duraklatılınca ana iş parçacığı Windows'un içindedir
    return Is(E['hedef'], 'girdi', ('baslat girdi', 'giriş'), ('devam 2', 'çalışıyor'), ('!cagir topla(1, 2)', 'önce dur'), ('dur', 'Durdu'), ('cagir topla(3, 4)', r'= 7\b'), ('cagir oku_adres(null)', 'C0000005'), ('cagir doldur([32], 5, \'a\')', 'abcde'), ('devam 1', 'çalışıyor'), 'girdi abc', ('bekle 15', r'çıkış kodu 3'), ('calisma', 'okundu 4', 'son 5-on'))
def api(w, E):
    return Is(E['hedef'], 'api', ('cagir GetCurrentProcessId()', r'= \d+'), ('cagir lstrlenW("uzunluk")', r'= 7\b'), ('cagir kernel32.GetModuleFileNameW(null, [520], 260)', r'-> L".*hedef\.exe"'), ('cagir GetFileAttributesA("Z:\\yok\\boyle")', 'INVALID_FILE_ATTRIBUTES|-1|0xFFFFFFFF', 'GetLastError: 3 ERROR_PATH_NOT_FOUND'),
        ('!cagir lstrlenW()', '1 değer gerekli'), ('bitir',))
def dll(w, E):
    d = Is(E['kitap'], 'dll', ('cagir gizli_topla(2, 3)', r'= 1017\b', 'DLL yüklendi ve duruyor'), ('cagir gizli_ayar(5)', r'= 1005\b'), ('cagir gizli_topla(2, 3)', r'= 1022\b'), ('cagir disa(1)', r'= 20\d\d\b', 'gizli_topla'), ('bitir',))
    if 'NESTER_UZAK' in os.environ: return d  # ortam değişkeni öteki bilgisayara gitmez
    e = Is(E['kitap'], 'dll2', ('!cagir gizli_topla(2, 3)', 'DLL yüklenemedi'), ('durum', 'bitti|çalışmıyor'), KITAP_OLMAZ='1'); d.hatalar += e.hatalar
    return d
def cet(w, E):   # gölge yığın açık derlenmiş program
    return Is(E['cet'], 'cet', ('cagir topla(3, 4)', r'= 7\b'), ('cagir icten(2)', r'= 12\b'), ('cagir oku_adres(null)', 'C0000005'), ('cagir firlat(9)', 'E06D7363'), *son(E))

denemeler = [degerler, yerler, yanlis, kesilen, donmeyen, bekleyen, is_biten, yazmaclar, adim, giris, isler, girdi, api, dll, cet]
def hazirla(w):
    E = {'hedef': derle(w, 'hedef.cpp', 'hedef.exe'), 'kitap': derle(w, 'kitap.c', 'kitap.dll', ['/LD']), 'cet': derle(w, 'hedef.cpp', 'cet.exe', (), ['/CETCOMPAT'] if w == 64 else [])}
    r = subprocess.run([str(E['hedef'])], capture_output=True, timeout=30); E['cikti'] = r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n').strip()
    if r.returncode != 3 or 'bozuk 0 hata 1234' not in E['cikti']: sys.exit(f'{w} bit: deneme programı kendi başına doğru çalışmıyor: {r.returncode} {E["cikti"]}')
    t = betik(E['hedef'], 'ara', ['kullanim g_isaret'])[0][2]
    E['isaret'] = re.search(r'([0-9A-F]{6,16})\s', t)[1]
    return E
with cf.ThreadPoolExecutor(2) as h: hazir = dict(zip((64, 32), h.map(hazirla, (64, 32))))
isler_ = [(w, f) for f in denemeler for w in (64, 32) if not sec or sec in f'{w}/{f.__name__}']
def kos(x):
    w, f = x
    try: return w, f.__name__, f(w, hazir[w]).hatalar
    except subprocess.TimeoutExpired: return w, f.__name__, ['takıldı']
kotu = 0
with cf.ThreadPoolExecutor(5) as h:
    for w, ad, hatalar in h.map(kos, isler_):
        kotu += bool(hatalar)
        print(f'{"HATA" if hatalar else "tamam"}  {w}/{ad}')
        for x in hatalar: print('    ' + x)
print(f'\n{len(isler_) - kotu} deneme iyi, {kotu} kötü')
sys.exit(kotu != 0)
