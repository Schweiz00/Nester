# Karışık (toplama + mantık) matematiği sadeleştirmeyi dener: karma_test.py <nester-cli.exe> <çalışma klasörü> [--sayi 120] [--tohum 1]
#  1) hedef.c'deki "t_" fonksiyonları yalın hâline inmeli, "n_" fonksiyonları (gerçek hesaplar) bozulmamalı
#  2) rastgele üretilip rastgele dolaştırılmış ifadeler: sonuç özgün kodla aynı olmalı (dogrulama/calistir.py) ve çoğu kısalmalı
import argparse, concurrent.futures as cf, json, os, pathlib, random, re, shutil, subprocess, sys
ap = argparse.ArgumentParser()
ap.add_argument('cli'); ap.add_argument('klasor'); ap.add_argument('--sayi', type=int, default=120); ap.add_argument('--tohum', type=int, default=1)
ap.add_argument('--cesit', default='64_O1,64_Od,32_O1,32_Od'); ap.add_argument('--goster', type=int, default=0)
a = ap.parse_args()
sys.stdout.reconfigure(encoding='utf-8')
burasi = pathlib.Path(__file__).resolve().parent
ws = pathlib.Path(a.klasor).resolve(); ws.mkdir(parents=True, exist_ok=True)
cli = str(pathlib.Path(a.cli).resolve())
VC = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip() + r'\VC\Auxiliary\Build'
os.environ['NESTER_KLASOR'] = str(ws / 'ayar')
denetim = hata = 0
def bak(iyi, ad, ek=''):
    global denetim, hata
    denetim += 1
    if not iyi: hata += 1; print(f'HATA {ad}: {str(ek)[:300]}')
def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        t = subprocess.run(f'"{VC}\\vcvars{w}.bat" >nul 2>nul & set', shell=True, capture_output=True).stdout.decode('utf-8', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in t.splitlines() if '=' in l)), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

# ---------------------------------------------------------------- belli ifadeler
BEKLENEN = {
    't_topla': 'a1 + a2', 't_topla2': 'a1 + a2', 't_cikar': 'a1 - a2', 't_cikar2': 'a1 - a2', 't_xor': 'a1 ^ a2', 't_xor2': 'a1 ^ a2', 't_xor3': 'a1 ^ a2|a2 ^ a1',
    't_ve': 'a1 & a2', 't_ve2': 'a1 & a2', 't_veya': 'a1 | a2', 't_degil': '~a1', 't_carp': 'a1 * a2', 't_sabit': '77', 't_uzun': 'a1 - a2',
    't_agir': 'a2 * 3 + (a1 | a2) * 7 - a1 + 5', 't_uc': 'a1 + a2 + a3', 't_dort': 'a1 + a2 + (a3 ^ a4)', 't_ic': 'a3 + (a1 ^ a2)',
    't_maske': 'a2 | (a1 & 0xFF00)|(a1 & 0xFF00) | a2', 't_maske2': 'a1 + 0x12345678', 't_xorsabit': 'a1 ^ 0x1337', 't_bayt': 'a1 + a2',
    't_oku': 'a1->field_0 + a1->field_4 == a2 + 7', 't_yanlis': 'a1 + 1', 't_carpim2': '(a1 + a2) * a3', 't_eksi': '-a1', 't_dongu': 'v1 = (a1[i] + v1) ^ 0x35',
}
KALAN = {  # gerçek hesaplar: bu parçalar yerinde durmalı
    'n_karma': ['0x85EBCA6B|-2048144789', '0xC2B2AE35|-1028477387', '>> 13', '>> 16'], 'n_say': ['0x55555555', '0x33333333', '0xF0F0F0F', '0x1010101'], 'n_hizala': ['- 1', '&'],
    'n_ortala': ['>> 1'], 'n_sifir': ['0x8080808080808080|0x80808080'], 'n_sec': ['&', 'a3'], 'n_cogu': ['&', 'a3'], 'n_mutlak': ['a1'],
}
def belli(w):
    env, d = ortam(w), ws / f'belli{w}'
    d.mkdir(exist_ok=True)
    cl = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
    r = subprocess.run([cl, '/nologo', '/O2', '/GS-', '/LD', '/MT', str(burasi / 'hedef.c'), '/Fe:hedef.dll', '/link', '/noentry', '/nodefaultlib', '/opt:noicf'], cwd=d, env=env, capture_output=True)
    if r.returncode: return [(False, f'{w} derleme', r.stdout.decode('utf-8', 'replace')[-300:])]
    adlar = list(BEKLENEN) + list(KALAN)
    r = subprocess.run([cli, str(d / 'hedef.dll'), 'betik', '-'], input='\n'.join('kod ' + x for x in adlar).encode(), capture_output=True, timeout=60)
    parca = re.split(r'^> kod (\w+)\r?\n', r.stdout.decode('utf-8', 'replace'), flags=re.M)
    kod = dict(zip(parca[1::2], parca[2::2]))
    son = []
    for ad, b in BEKLENEN.items():
        t = kod.get(ad, '')
        donus = re.findall(r'(?:return|(?=v1 = \())\s*(.+?);', t)
        son.append((any(x in donus for x in b.split('|') if '|' in b and ' | ' not in b) or b in donus or any(x in donus for x in re.split(r'(?<=\S)\|(?=\S)', b)), f'{w} {ad}', f'beklenen {b}, çıkan {donus or t}'))
    for ad, ps in KALAN.items():
        t = kod.get(ad, '')
        for p in ps: son.append((any(x in t for x in p.split('|')), f'{w} {ad}', f'{p} yok: {t}'))
    return son

# ---------------------------------------------------------------- rastgele ifadeler
R = random.Random(a.tohum)
UN = ('~', 'neg')
def yaz(e, son='u'):  # son: sabitlerin türü; 64 bitte ~1 de 64 bitlik olmalı
    if isinstance(e, int): return (hex(e) if e >= 10 else str(e)) + son
    if isinstance(e, str): return e
    if len(e) == 2: return ('~' if e[0] == '~' else f'(0{son} - ') + yaz(e[1], son) + ('' if e[0] == '~' else ')')
    return f'({yaz(e[1], son)} {e[0]} {yaz(e[2], son)})'
def say(e): return 0 if not isinstance(e, tuple) else 1 + sum(say(x) for x in e[1:])
def yalin(ad, d):
    if d == 0: return R.choice(ad) if R.random() < .82 else R.choice([1, 2, 3, 7, 0x55, 0x1337, R.getrandbits(16), R.getrandbits(31)])
    op = R.choice(['+', '+', '-', '^', '^', '&', '|', '*'])
    x, y = yalin(ad, d - 1), yalin(ad, R.randrange(d))
    return ('~', x) if R.random() < .08 else (op, x, y)
def karistir(e, kalan):  # ifadeyi eşdeğer ama dolaşık hâline çevirir
    if not isinstance(e, tuple): return e
    e = (e[0],) + tuple(karistir(x, kalan) for x in e[1:])
    if len(e) == 2: return R.choice([e, ('-', ('neg', e[1]), 1)]) if e[0] == '~' else R.choice([e, ('+', ('~', e[1]), 1)])
    op, x, y = e
    if say(x) + say(y) > kalan: return e
    ve, ya, ox, dx, dy = ('&', x, y), ('|', x, y), ('^', x, y), ('~', x), ('~', y)
    iki = lambda z: ('*', 2, z)
    yol = {
        '+': [('+', ox, iki(ve)), ('+', ya, ve), ('-', iki(ya), ox), ('-', ('-', x, dy), 1), ('+', ('+', ('^', x, dy), iki(ya)), 1)],
        '-': [('+', ('+', x, dy), 1), ('-', ox, iki(('&', dx, y))), ('-', ('&', x, dy), ('&', dx, y)), ('-', iki(('&', x, dy)), ox)],
        '^': [('-', ya, ve), ('-', ('+', x, y), iki(ve)), ('|', ('&', dx, y), ('&', x, dy)), ('&', ya, ('~', ve))],
        '&': [('-', ('+', x, y), ya), ('-', ('|', dx, y), dx), ('-', x, ('&', x, dy)), ('~', ('|', dx, dy))],
        '|': [('+', ('&', x, dy), y), ('-', ('+', x, y), ve), ('+', ox, ve), ('~', ('&', dx, dy))],
        '*': [('+', ('*', ve, ya), ('*', ('&', x, dy), ('&', dx, y)))],
    }[op]
    return R.choice(yol)
def sifir(ad):  # her zaman 0 olan bir toplam, rastgele çarpanla
    x, y, k = R.choice(ad), R.choice(ad), R.choice([1, 2, 3, 5, 0x11])
    return ('*', k, ('-', ('-', ('+', ('^', x, y), ('*', 2, ('&', x, y))), x), y))
def uret(n):
    s, liste = [re.match(r'(?s).*?(?=\n// -{10})', (burasi.parent / 'dogrulama/islevler.cpp').read_text(encoding='utf-8'))[0]], []
    for i in range(n):
        tur = R.choice(['u32', 'u32', 'u32', 'u64', 'u16', 'u8'])
        harf = {'u32': 'u', 'u64': 'L', 'u16': 'h', 'u8': 'c'}[tur]
        ad = ['x', 'y', 'z'][:R.choice([1, 2, 2, 3])]
        oz = yalin(ad, R.choice([1, 1, 2, 2]))
        d = karistir(karistir(oz, 9), 4) if R.random() < .5 else karistir(oz, 9)
        if R.random() < .3: d = ('+', d, sifir(ad))
        if say(d) < 3 or say(d) > 90: d = karistir(karistir(('+', 'x', R.choice(ad)), 9), 9); oz = ('+', 'x', 'x')
        metin = yaz(d, 'ull' if tur == 'u64' else 'u')
        s.append(f'D("{harf * len(ad)}") {tur} rast{i}({", ".join(f"{tur} {x}" for x in ad)}) {{ return ({tur}){metin}; }}  // {yaz(oz)}')
        liste.append((f'rast{i}', say(oz), yaz(oz), say(d)))
    return '\n'.join(s) + '\n', liste

def olc(cesit, liste):  # çıkan C'deki işlem sayısı yalın hâlininkini çok aşmamalı
    c = ws / 'rast' / cesit / 'c'
    adres = {l.split(' ')[4]: l.split(' ')[0] for l in (c / 'liste.txt').read_text(encoding='utf-8').splitlines()}
    iyi, kotu, oz_top, once_top, son_top = 0, [], 0, 0, 0
    for ad, n, oz, once in liste:
        t = (c / f'fn_{adres[ad]}.c').read_text(encoding='utf-8')
        govde = t[t.rindex(') {'):] if ') {' in t else t
        k = len(re.findall(r'(?<=[\w)] )[-+*&|^](?= )|<<|>>|~', govde)) + len(re.findall(r'(?<![\w)] )-(?=[\w(])', govde))
        once_top += once; oz_top += n; son_top += k
        if k <= n + 2: iyi += 1
        else: kotu.append((k, n, ad, oz, ' '.join(govde[3:].split())[:230]))
    return iyi, kotu, oz_top, once_top, son_top

kay, liste = uret(a.sayi)
(ws / 'rast').mkdir(exist_ok=True)
f = ws / 'rast' / 'rast.cpp'
if not f.exists() or f.read_text(encoding='utf-8') != kay: f.write_text(kay, encoding='utf-8')
for w in ('64', '32'): ortam(w); (ws / 'rast' / f'ortam{w}.json').write_bytes((ws / f'ortam{w}.json').read_bytes())
with cf.ThreadPoolExecutor(3) as ex:
    b = [ex.submit(belli, w) for w in ('64', '32')]
    r = ex.submit(subprocess.run, [sys.executable, '-X', 'utf8', str(burasi.parent / 'dogrulama/calistir.py'), cli, str(ws / 'rast'), '--kaynak', str(f), '--cesit', a.cesit, '--tur', '1500'], capture_output=True)
    for x in b:
        for s in x.result(): bak(*s)
    c = r.result().stdout.decode('utf-8', 'replace')
for l in c.splitlines():
    if m := re.match(r'== (\w+): (\d+)/(\d+) aynı, (\d+) dosya', l): bak(m[2] == m[3] and int(m[3]) >= a.sayi, f'{m[1]} sonuçlar', l); print(l)
    elif not l.startswith('sorun yok'): print(l[:300])
bak('sorun yok' in c, 'rastgele ifadeler', c[-300:])
for cesit in a.cesit.split(','):
    try: iyi, kotu, oz, once, son = olc(cesit, liste)
    except (OSError, KeyError, ValueError) as e: bak(False, f'{cesit} ölçüm', e); continue
    print(f'{cesit}: {iyi}/{len(liste)} ifade yalınına indi; işlem sayısı: yalını {oz}, dolaşığı {once}, çıkan {son}')
    bak(iyi >= len(liste) * .85, f'{cesit} kısalma', f'{iyi}/{len(liste)}')
    for k in sorted(kotu, reverse=True)[:a.goster]: print('  ', *k)
print(f'karma: {denetim} denetim, {hata} hata')
sys.exit(hata != 0)
