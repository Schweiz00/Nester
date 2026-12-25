# Elle düzeltme denemesi: kod/veri, fonksiyon başı ve sonu, geri dönmeyen fonksiyonlar.
# Kullanım: python duzeltme_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, json, os, pathlib, random, re, shutil, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
burasi = pathlib.Path(__file__).resolve().parent

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def derle(w):
    d = ws / str(w); d.mkdir(exist_ok=True); env = ortam(w); out = d / 'duz.exe'; src = burasi / 'hedef.c'
    if not (out.exists() and out.stat().st_mtime > src.stat().st_mtime):
        cl = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
        r = subprocess.run([cl, '/nologo', '/utf-8', '/O2', '/GS-', '/MT', str(src), '/Fe:' + str(out), '/Fo:' + str(d / 'duz.obj'), '/Fm:' + str(d / 'duz.map'), '/link', '/INCREMENTAL:NO', '/OPT:REF', '/OPT:NOICF', '/INCLUDE:' + ('_' if w == 32 else '') + 'tablo'], cwd=d, env=env, capture_output=True)
        if r.returncode: sys.exit('hedef.c derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-800:])
    ad = {}
    for l in (d / 'duz.map').read_text(errors='replace').splitlines():
        m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8,16})\s', l)
        if m: ad.setdefault(m[1].lstrip('_'), int(m[2], 16))
    return str(out), ad

sayac = 0
def betik(exe, satirlar, notlar=None, sure=120):
    """[(komut, oldu mu, çıktı)], süre"""
    global sayac
    if notlar is None:
        sayac += 1; notlar = ws / 'notlar' / f'{pathlib.Path(exe).parent.name}_{sayac}'; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    t0 = time.time()
    r = subprocess.run([cli, exe, 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, env=dict(os.environ, NESTER_KLASOR=str(notlar)))
    t = r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')
    p = re.split(r'^> (.*)$', t, flags=re.M)[1:]
    return [(p[i], not p[i + 1].lstrip('\n').startswith('HATA'), p[i + 1].strip('\n')) for i in range(0, len(p), 2)], time.time() - t0, r.returncode

hatalar = []
def bekle(ad, kosul, ne=''):
    if not kosul: hatalar.append(f'{ad}: {str(ne)[:700]}')

def komutlar(t): return [(int(m[1], 16), m[2]) for m in re.finditer(r'^([0-9A-F]{6,16})  (\S.*)$', t, re.M)]

def dene(w):
    exe, A = derle(w); h = lambda a: f'{a:X}'; n = f'{w} bit'
    for k in ('uzun', 'topla', 'bitir', 'belki', 'once', 'sonra', 'tablo', 'main'): bekle(f'{n} harita', k in A, sorted(A)[:20])
    # haritadaki adları ver ki denemeler okunabilsin; bunlar düzeltmeden bağımsız
    ad = [f'ad {h(A[k])} {k}' for k in ('uzun', 'topla', 'bitir', 'belki', 'once', 'sonra', 'bak')]
    r, _, _ = betik(exe, ad + ['asm uzun 90', 'kod uzun', 'kod once', 'kod sonra', f'kod {h(A["tuzak"])}', 'kod main'])
    asm, kod, once, sonra = r[-6][2], r[-5][2], r[-4][2], r[-3][2]
    bekle(f'{n} tuzaktan sonra', '__ud2()' in r[-2][2] and 'tuzaktan sonra' in r[-2][2] and 'once(' in r[-1][2], r[-2][2] + r[-1][2])
    son = next((a for a, t in komutlar(asm) if t.startswith('ret')), 0)
    govde = [(a, t) for a, t in komutlar(asm) if A['uzun'] <= a <= son or (a > A['uzun'] and not t.startswith(('int3', 'nop')))]
    orta = next((a for a, t in govde if 'cok geldi' in t), 0)
    bekle(f'{n} uzun', orta and 'cok geldi' in kod and 'az geldi' in kod, asm + kod)
    bekle(f'{n} once', 'belkiden sonra' in once, once)
    bekle(f'{n} sonra', 'bitirden sonra' in sonra and 'bitti' in sonra, sonra)

    # 1: ortadan bölme, geri birleştirme, geri / ileri alma
    s = ad + [f'fonksiyon {h(orta)}', 'duzeltmeler', 'kod uzun', f'kod {h(orta)}', f'fonksiyon-degil {h(orta)}', 'kod uzun', 'geri', 'geri', 'duzeltmeler', 'kod uzun', 'ileri', 'kod uzun', f'duzeltme-sil {h(orta)}', 'kod uzun', 'duzeltmeler']
    r, _, _ = betik(exe, s); r = r[len(ad):]
    for c, ok, t in r: bekle(f'{n} bölme "{c}"', ok, t)
    o = [t for _, _, t in r]
    bekle(f'{n} bölme listesi', h(orta) in o[1] and 'fonksiyon başlar' in o[1], o[1])
    bekle(f'{n} bölünen', 'cok geldi' not in o[2] and 'az geldi' in o[2], o[2])
    bekle(f'{n} yeni parça', 'cok geldi' in o[3], o[3])
    bekle(f'{n} birleşen', o[5] == kod, o[5] + '\n--\n' + kod)
    bekle(f'{n} geri', o[8].strip() == 'düzeltme yok' and o[9] == kod, o[8] + o[9])
    bekle(f'{n} ileri', o[11] == o[2], o[11])
    bekle(f'{n} silme', o[13] == kod and o[14].strip() == 'düzeltme yok', o[13] + o[14])

    # 2: son adresi
    k = [a for a, t in govde]; kes = next(a for a in k if a > A['uzun'] + 12)
    r, _, _ = betik(exe, ad + [f'fonksiyon {h(A["uzun"])} {h(kes)}', 'duzeltmeler', 'incele uzun', 'kod uzun', f'fonksiyon {h(A["uzun"])} {h(A["uzun"])}', f'fonksiyon {h(A["uzun"])}', 'kod uzun'])
    r = r[len(ad):]; o = [t for _, _, t in r]
    bekle(f'{n} son', r[0][1] and f'{h(kes)}' in o[1] and 'geldi' not in o[3], o[1] + o[3])
    bekle(f'{n} sıfır boy', not r[4][1], r[4])
    bekle(f'{n} son kalktı', o[6] == kod, o[6])

    # 3: geri dönmeyenler
    r, _, _ = betik(exe, ad + ['donmez belki', 'kod once', 'doner bitir', 'kod sonra', 'duzeltmeler', 'duzeltme-sil hepsi', 'kod once', 'kod sonra', 'duzeltmeler', 'geri', 'kod once', 'doner ExitProcess', 'kod bitir', 'donmez puts', 'kod sonra'])
    r = r[len(ad):]; o = [t for _, _, t in r]
    for c, ok, t in r: bekle(f'{n} dönüş "{c}"', ok, t)
    bekle(f'{n} dönmez', 'belkiden sonra' not in o[1] and 'belki(' in o[1], o[1])
    bekle(f'{n} döner', o[3].count('return') >= 1 and 'bitirden sonra' in o[3] and o[3] != sonra, o[3])
    bekle(f'{n} dönüş listesi', 'geri dönmez' in o[4] and 'geri döner' in o[4], o[4])
    bekle(f'{n} dönüş silme', o[6] == once and o[7] == sonra and o[8].strip() == 'düzeltme yok', o[6] + o[7])
    bekle(f'{n} dönüş geri', o[10] == o[1], o[10])
    bekle(f'{n} API dönmez', 'return' not in o[14], o[14])

    # 4: kod bölümündeki veri
    T = A['tablo']
    r, _, _ = betik(exe, ad + [f'asm {h(T)} 6', f'fonksiyon {h(T)}', f'kod {h(T)}', f'veri {h(T)} 80', f'asm {h(T)} 6', f'kod {h(T)}', 'metinler gizli', f'kullanim {h(T)}', 'duzeltmeler', f'fonksiyon {h(T + 58)}', 'duzeltmeler', f'veri {h(T)} ..{h(T + 80)}', 'duzeltmeler', f'veri {h(T)} 0', 'veri 0 5'])
    r = r[len(ad):]; o = [t for _, _, t in r]
    for i in (1, 2, 3, 4, 6, 7, 8, 9, 10, 11, 12): bekle(f'{n} veri "{r[i][0]}"', r[i][1], r[i][2])
    bekle(f'{n} veri fonksiyon değil', not r[5][1], r[5])
    bekle(f'{n} verideki metin', 'koddaki gizli metin' in o[6], o[6])
    bekle(f'{n} veri okunuyor', 'push' not in o[4] and '55 8B EC' in o[4] and '"kodd' in o[4], o[4])
    bekle(f'{n} veri listesi', '80 bayt' in o[8] and o[8].count('\n') == 0, o[8])
    bekle(f'{n} verinin içine fonksiyon', 'fonksiyon başlar' in o[10], o[10])
    bekle(f'{n} veri yeniden', '80 bayt' in o[12] and 'fonksiyon' not in o[12], o[12])
    bekle(f'{n} boş veri', not r[13][1] and not r[14][1], r[13:])

    # 5: saklama
    d = ws / 'notlar' / f'{w}_kalici'; shutil.rmtree(d, ignore_errors=True); d.mkdir(parents=True)
    betik(exe, ad + [f'fonksiyon {h(orta)}', f'veri {h(T)} 80', 'donmez belki', 'kaydet'], d)
    r, _, _ = betik(exe, ['duzeltmeler', 'kod once', 'kod uzun', 'duzeltme-sil hepsi', 'kaydet'], d)
    bekle(f'{n} saklanan', r[0][2].count('\n') == 2 and 'belkiden sonra' not in r[1][2] and 'cok geldi' not in r[2][2], r)
    r, _, _ = betik(exe, ['duzeltmeler', 'kod uzun'], d)
    bekle(f'{n} silinip saklanan', r[0][2].strip() == 'düzeltme yok' and r[1][2] == kod, r)

    # 6: art arda gelen düzeltmeler tek incelemede: 40 düzeltme, bir düzeltmenin iki katından kısa sürer
    k = [a for a, t in govde][3:]
    _, bir, _ = betik(exe, [f'fonksiyon {h(k[0])}', 'kod uzun'])
    _, cok, _ = betik(exe, [f'fonksiyon {h(k[i % len(k)])}' if i % 2 else f'fonksiyon-degil {h(k[i % len(k)])}' for i in range(40)] + ['kod uzun'])
    bekle(f'{n} toplu düzeltme', cok < bir * 2 + 1.5, f'bir {bir:.1f} sn, kırk {cok:.1f} sn')

    # 7: rastgele düzeltmeler hiçbir şeyi çökertmez
    def rast(tohum):
        z = random.Random(tohum); bas, uz = A['uzun'] - 0x40, 0x9000
        def yer(): return z.choice([z.choice(k), T + z.randrange(80), bas + z.randrange(uz), A[z.choice(('uzun', 'topla', 'bitir', 'belki', 'once', 'sonra', 'main'))], z.randrange(1 << 33)])
        s = []
        for _ in range(8):
            for _ in range(z.randrange(1, 9)):
                a = yer(); c = z.randrange(7)
                s.append([f'fonksiyon {h(a)}', f'fonksiyon {h(a)} {h(a + z.randrange(-5, 200))}', f'fonksiyon-degil {h(a)}', f'veri {h(a)} {z.randrange(0, 5000)}', f'donmez {h(a)}', f'doner {h(a)}', f'duzeltme-sil {h(a)}'][c])
            s += z.sample(['geri', 'ileri', 'ozet', 'kod main', 'kod uzun', 'kod once', 'incele main', f'asm {h(yer())} 30', 'metinler', 'fonksiyonlar 50', 'geri', 'bulgular', 'kod sonra'], 4)
        r, sn, kodu = betik(exe, s, sure=300)
        bekle(f'{n} rastgele {tohum}', kodu in (0, 1) and len(r) == len(s), f'çıkış {kodu:#x}, {len(r)}/{len(s)} komut, son: {r[-1][0] if r else ""}')
    with cf.ThreadPoolExecutor(3) as h2: list(h2.map(rast, range(w, w + 4)))

t0 = time.time()
with cf.ThreadPoolExecutor(2) as p: list(p.map(dene, (64, 32)))
for x in hatalar: print('HATA', x)
print(f'sonuç: {"iyi" if not hatalar else str(len(hatalar)) + " hata"}  ({time.time() - t0:.0f} sn)')
sys.exit(1 if hatalar else 0)
