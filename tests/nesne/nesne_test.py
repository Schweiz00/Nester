# Nesne dosyası, kitaplık ve ham kod denemesi: aynı kaynaktan çıkan .obj, .lib ve .dll aynı C koduna dönmeli.
# Kullanım: python nesne_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, ctypes, difflib, json, os, pathlib, random, re, shutil, struct, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
burasi = pathlib.Path(__file__).resolve().parent
YAVAS = 0x4000

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def arac(w, ad, *arg):
    env = ortam(w); d = ws / str(w)
    r = subprocess.run([shutil.which(ad, path=next(v for k, v in env.items() if k.upper() == 'PATH')), '/nologo', *map(str, arg)], cwd=d, env=env, capture_output=True, creationflags=YAVAS)
    if r.returncode: sys.exit(f'{ad} {arg}: ' + r.stdout.decode('utf-8', 'replace')[-800:])

def hazirla(w):
    d = ws / str(w); d.mkdir(exist_ok=True); src = [burasi / 'hedef.cpp', burasi / 'dis.c']; son = d / 'gl.obj'
    if son.exists() and son.stat().st_mtime > max(s.stat().st_mtime for s in src): return d
    cl = ['/c', '/utf-8', '/O2', '/EHsc', '/MT', '/GS-']
    arac(w, 'cl', *cl, *src)
    arac(w, 'cl', *cl, '/bigobj', '/Fo:' + str(d / 'buyuk.obj'), src[0])
    arac(w, 'link', '/dll', '/out:hedef.dll', '/implib:ithal.lib', 'hedef.obj', 'dis.obj', '/opt:noicf')
    arac(w, 'lib', '/out:hedef.lib', 'hedef.obj', 'dis.obj')
    arac(w, 'cl', *cl, '/GL', '/Fo:' + str(son), src[1])
    return d

sayac = 0
def betik(dosya, satirlar, *bit, notlar=None, sure=120):
    """[(komut, oldu mu, çıktı)], bütün çıktı, çıkış kodu"""
    global sayac
    if notlar is None:
        sayac += 1; notlar = ws / 'notlar' / f'{sayac}_{os.getpid()}'; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    r = subprocess.run([cli, *bit, str(dosya), 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, creationflags=YAVAS, env=dict(os.environ, NESTER_KLASOR=str(notlar)))
    t = (r.stdout + r.stderr).decode('utf-8', 'replace').replace('\r\n', '\n')
    p = re.split(r'^> (.*)$', t, flags=re.M)[1:]
    return [(p[i], not p[i + 1].lstrip('\n').startswith('HATA'), p[i + 1].strip('\n')) for i in range(0, len(p), 2)], t, r.returncode

hatalar, sayi = [], 0
def bekle(ad, kosul, ne=''):
    global sayi
    sayi += 1
    if not kosul: hatalar.append(f'{ad}: {str(ne)[:900]}')

def simgeler(d):
    """Nesne dosyasındaki fonksiyonlar: ad -> (dosyadaki yer, boy, yer değiştirme sayısı)"""
    n, sp, sn, ek = struct.unpack_from('<H4xIIH', d, 2); r = {}
    i = 0
    while i < sn:
        p = sp + 18 * i; h = d[p:p + 8]
        if h[:4] == b'\0\0\0\0': q = sp + 18 * sn + struct.unpack_from('<I', h, 4)[0]; ad = d[q:d.find(b'\0', q)]
        else: ad = h.rstrip(b'\0')
        v, s, t, c, a = struct.unpack_from('<IhHBB', d, p + 8)
        if 0 < s <= n and t == 0x20:
            boy, ptr = struct.unpack_from('<II', d, 20 + ek + 40 * (s - 1) + 16)
            r[ad.decode('latin1')] = (ptr + v, boy - v, struct.unpack_from('<H', d, 20 + ek + 40 * (s - 1) + 32)[0])
        i += 1 + a
    return r

ADLAR = 'gun oran secim dosyaYaz koru kopyala yap Nokta::uzaklik Nokta::toplam Nokta::tasi Nokta::olcekle Nokta::Nokta'.split()
ICERIK = {'gun': ['gunler', '"yok"'], 'oran': ['oranlar', '0.125'], 'secim': ['switch', '"bilinmeyen %d\\n"'], 'dosyaYaz': ['CreateFileA(', 'GENERIC_WRITE', 'CREATE_ALWAYS', 'strlen'], 'koru': ['sayac'],
          'kopyala': ['wchar_t* a1'], 'yap': ['disIslem(', 'Nokta*'], 'Nokta::uzaklik': ['Nokta* this'], 'Nokta::toplam': ['Nokta* '], 'Nokta::tasi': ['disIslem(', 'disKaynak'], 'Nokta::olcekle': ['double', 'float'], 'Nokta::Nokta': ['sayac']}

def sade(t):
    """Yapı bildirimleri ve adlar atılır, geriye kodun biçimi kalır"""
    t = re.sub(r'//.*', '', t); t = re.sub(r'(?ms)^struct .*?^\};\n?', '', t)
    return re.findall(r'"[^"]*"|\b\d[\w.]*|\b(?:if|else|while|for|do|return|switch|case|break|goto)\b|[A-Z]\w+\(|[^\s\w]', t)

def nesneler(w):
    d = hazirla(w); n = f'{w} bit'; kod = {}
    is_ = {'dll': 'hedef.dll', 'obj': 'hedef.obj', 'lib': 'hedef.lib', 'buyuk': 'buyuk.obj'}
    for tur, dosya in is_.items():
        r, t, c = betik(d / dosya, ['ozet'] + [f'kod {a}' for a in ADLAR])
        bekle(f'{n} {tur} açılış', c == 0 and len(r) == len(ADLAR) + 1, t[:600])
        kod[tur] = {a: x[2] for a, x in zip(ADLAR, r[1:]) if x[1]}
        bekle(f'{n} {tur} fonksiyonlar', len(kod[tur]) == len(ADLAR), [x[0] + ' ' + x[2][:80] for x in r[1:] if not x[1]])
        if tur != 'dll': bekle(f'{n} {tur} özeti', ('kitaplık' if tur == 'lib' else 'nesne dosyası') in r[0][2] and 'Visual Studio' in r[0][2], r[0][2][:500])
    for tur in ('obj', 'lib', 'buyuk'):
        for a in ADLAR:
            k = kod[tur].get(a, ''); eksik = [s for s in ICERIK[a] if s not in k]
            bekle(f'{n} {tur} {a}', not eksik, f'{eksik} yok\n{k}')
            if a == 'Nokta::Nokta': continue  # DLL'e derleyici bir kopya kurucu daha ekler, ad onu gösterir
            o = difflib.SequenceMatcher(None, sade(k), sade(kod['dll'].get(a, '')), False).ratio()
            bekle(f'{n} {tur} {a} DLL ile aynı', o > 0.8, f'{o:.2f}\n{k}\n---\n{kod["dll"].get(a, "")}')
    # DLL'deki adsız fonksiyonlar adını nesneden alır
    r, t, c = betik(d / 'hedef.dll', [f'aktar {d / "hedef.obj"}', 'fonksiyonlar 400', 'kod Nokta::tasi'])
    bekle(f'{n} aktar', r[0][1] and re.search(r'\d+ ', r[0][2]), r[0][2])
    r2, t2, _ = betik(d / 'hedef.obj', [f'karsilastir {d / "hedef.lib"}'])
    k = subprocess.run([cli, str(d / 'hedef.obj'), 'karsilastir', str(d / 'hedef.lib')], capture_output=True, creationflags=YAVAS, env=dict(os.environ, NESTER_KLASOR=str(ws / 'notlar'))).stdout.decode('utf-8', 'replace')
    bekle(f'{n} karşılaştırma', 'secim' in k or 'aynı' in k, k[-500:])
    # içinde makine kodu olmayanlar: açık bir ileti
    r, t, c = betik(d / 'gl.obj', ['ozet']); bekle(f'{n} /GL iletisi', '/GL' in t and c != 0, t)
    r, t, c = betik(d / 'ithal.lib', ['ozet']); bekle(f'{n} içe aktarma kitaplığı', c < 0x80000000 and re.search('içe aktar|DLL', t), t)
    arm = bytearray((d / 'hedef.obj').read_bytes()); arm[0:2] = b'\x64\xAA'; (d / 'arm.obj').write_bytes(arm)
    r, t, c = betik(d / 'arm.obj', ['ozet']); bekle(f'{n} ARM64 iletisi', 'işlemci türü' in t and c != 0, t)

def ham(w):
    d = hazirla(w); n = f'{w} bit ham'; o = (d / 'hedef.obj').read_bytes(); s = simgeler(o)
    ad = next(a for a in s if 'kopyala' in a); yer, boy, kayit = s[ad]; b = o[yer:yer + boy].rstrip(b'\xCC')
    bekle(f'{n} kaynak', boy > 20 and not kayit, (ad, boy, kayit))
    f = d / 'ham.bin'; f.write_bytes(b); at = 0x7FF612340000 if w == 64 else 0x6A0000
    dogru = lambda t: re.search(r'uint16_t\* a1|wchar_t\* a1', t) and re.search(r'for|while', t) and '= 0;' in t
    r, t, c = betik(f, ['fonksiyonlar 9', f'kod {at:X}', f'asm {at:X} 3'], f'-{w}@{at:X}')
    bekle(f'{n} @ADRES', len(r) == 3 and dogru(r[1][2]) and f'{at:X}' in r[2][2], t)
    r, t, c = betik(f, ['fonksiyonlar 9']); bekle(f'{n} kendisi anlar', f'x{"64" if w == 64 else "86"} |' in t, t)
    m = re.search(r'^([0-9A-F]+) ', r[0][2], re.M) if r else None
    yaz = {'bosluklu.txt': ' '.join(f'{x:02x}' for x in b), 'c.txt': ', '.join(f'0x{x:02X}' for x in b), 'kacis.txt': '"' + ''.join(f'\\x{x:02x}' for x in b) + '"', 'bitisik.txt': b.hex()}
    for y, m in yaz.items():
        (d / y).write_text(m); r, t, c = betik(d / y, [f'kod {at:X}'], f'-{w}@{at:X}'); bekle(f'{n} onaltılık yazı {y}', r and dogru(r[0][2]), t)
    # yanlış istekler
    for bit in ('-64@FFFFFFFFFFFFFF', '-32@FFFFFFFF'): r, t, c = betik(f, ['ozet'], bit); bekle(f'{n} {bit}', c != 0 and c < 0x80000000 and 'adres' in t.lower(), t)
    bos = d / 'bos.bin'; bos.write_bytes(b''); r, t, c = betik(bos, ['ozet'], f'-{w}'); bekle(f'{n} boş dosya', 0 < c < 0x80000000, t)
    # seçilen bit hatırlanır
    k = ws / 'notlar' / f'hatirla{w}'; shutil.rmtree(k, ignore_errors=True); k.mkdir(parents=True)
    betik(f, [f'ad {at:X} benimki', 'kaydet'], f'-{w}@{at:X}', notlar=k); r, t, c = betik(f, ['kod benimki'], notlar=k)
    bekle(f'{n} hatırlama', r and r[0][1] and dogru(r[0][2]), t)

def yama(w):
    """Nesnede bir sabit değiştirilir, yamalı nesne yeniden bağlanıp çalıştırılır"""
    d = hazirla(w); n = f'{w} bit yama'; k = ws / 'notlar' / f'yama{w}'; shutil.rmtree(k, ignore_errors=True); k.mkdir(parents=True)
    r, t, _ = betik(d / 'hedef.obj', ['asm oran 12', 'asm secim 60'], notlar=k)
    m = next((m for m in re.finditer(r'^([0-9A-F]+)  (or|xor)\s+(\w+), (.+)$', r[1][2], re.M) if m[3] != m[4]), None)
    bekle(f'{n} hedef komut', m, r[1][2])
    if not m: return
    cikti = d / 'yamali.obj'; cikti.unlink(missing_ok=True)
    r, t, _ = betik(d / 'hedef.obj', [f'yama {m[1]} and {m[3]}, {m[4]}', f'yama-yaz {cikti}'], notlar=k)
    bekle(f'{n} uygulandı', all(x[1] for x in r) and cikti.exists(), t)
    if not cikti.exists(): return
    arac(w, 'link', '/dll', f'/out:yamali.dll', '/implib:yamali.lib', 'yamali.obj', 'dis.obj', '/opt:noicf')
    if w == 64:
        a, b = ctypes.CDLL(str(d / 'hedef.dll')), ctypes.CDLL(str(d / 'yamali.dll'))
        tur = 5 if m[2] == 'or' else 6; dogru = (12 | 10) if m[2] == 'or' else 12 ^ 10
        bekle(f'{n} çalıştı', (a.secim(tur, 12, 10), b.secim(tur, 12, 10), a.secim(2, 6, 7), b.secim(2, 6, 7)) == (dogru, 12 & 10, 42, 42), (a.secim(tur, 12, 10), b.secim(tur, 12, 10)))

def mcp(w, dosya, komut, beklenen, *bit):
    d = hazirla(w); n = f'{w} bit bağlantı {dosya}'
    p = subprocess.Popen([cli, 'mcp', *bit, str(d / dosya)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=dict(os.environ, NESTER_KLASOR=str(ws / 'notlar')), creationflags=YAVAS)
    def sor(i, y, **k):
        p.stdin.write((json.dumps({'jsonrpc': '2.0', 'id': i, 'method': y, 'params': k}) + '\n').encode()); p.stdin.flush()
        while True:
            m = json.loads(p.stdout.readline())
            if m.get('id') == i: return m
    sor(1, 'initialize', protocolVersion='2025-06-18', capabilities={}, clientInfo={'name': 'deneme', 'version': '1'})
    p.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\n'); p.stdin.flush()
    t = json.dumps(sor(2, 'tools/call', name='nester', arguments={'komut': komut}), ensure_ascii=False)
    bekle(n, beklenen in t, t)
    p.stdin.close(); p.wait(20)

def bozuk(w):
    """Kesik ve karışmış dosyalar programı düşürmemeli"""
    d = hazirla(w); r = random.Random(w); is_ = []; k = d / 'bozuk'; k.mkdir(exist_ok=True)
    for ad in ('hedef.obj', 'hedef.lib', 'buyuk.obj', 'ithal.lib'):
        o = (d / ad).read_bytes()
        for i in range(12):
            b = bytearray(o)
            if i % 3 == 0: b = b[:r.randrange(1, len(b))]
            else:
                son = min(len(b), 900) if i % 3 == 1 else len(b)
                for _ in range(r.choice((1, 4, 40))): b[r.randrange(son)] = r.choice((0, 1, 0x7F, 0x80, 0xFF, r.randrange(256)))
            y = k / f'{i}_{ad}'; y.write_bytes(b); is_.append(y)
    def bir(y):
        t0 = time.time()
        try: r = subprocess.run([cli, f'-{w}', str(y), 'hepsi'], capture_output=True, timeout=60, creationflags=YAVAS, env=dict(os.environ, NESTER_KLASOR=str(ws / 'notlar')))
        except subprocess.TimeoutExpired: return y.name, 'takıldı', 60
        return y.name, r.returncode & 0xFFFFFFFF, time.time() - t0
    with cf.ThreadPoolExecutor(3) as ex: s = list(ex.map(bir, is_))
    kotu = [x for x in s if x[1] == 'takıldı' or x[1] >= 0x80000000]
    bekle(f'{w} bit bozuk dosyalar', not kotu, kotu)

t0 = time.time()
with cf.ThreadPoolExecutor(2) as ex: list(ex.map(hazirla, (64, 32)))
o = (ws / '64' / 'hedef.obj').read_bytes(); yer, boy, _ = next(v for k, v in simgeler(o).items() if 'kopyala' in k); (ws / '64' / 'kopyala.bin').write_bytes(o[yer:yer + boy])
for w in (64, 32): shutil.rmtree(ws / 'notlar', ignore_errors=True)
def kos(x):
    try: x[0](*x[1:])
    except Exception as e: hatalar.append(f'{x[0].__name__} {x[1]}: {type(e).__name__} {e}')
with cf.ThreadPoolExecutor(5) as ex: list(ex.map(kos, [(f, w) for f in (nesneler, ham, yama, bozuk) for w in (64, 32)] + [(mcp, w, 'hedef.lib', 'kod gun', 'gunler') for w in (64, 32)] + [(mcp, 64, 'kopyala.bin', 'fonksiyonlar 3', '500000', '-64@500000')]))
for h in hatalar: print('HATA', h, '\n')
print(f'nesne: {sayi} denetim, {len(hatalar)} hata  ({time.time() - t0:.0f} sn)')
sys.exit(bool(hatalar))
