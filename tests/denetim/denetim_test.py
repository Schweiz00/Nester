# Bellek denetimi testi. Zararsız örnekler yalnız kendi belleklerinde iş yapar: dosyasız kod ve DLL açar, kanca koyar, bir modülün üstüne yazar.
# Neşter bunları süreç numarasıyla, hata ayıklarken, program kapanırken ve öteki bilgisayarda bulmalı; temiz programda hiçbir şey söylememeli,
# denetlediği programın işini bozmamalı.
# Kullanım: python denetim_test.py <nester-cli.exe> <çalışma klasörü> [64 | 32 | deneme adının parçası]
import concurrent.futures as cf, json, os, pathlib, re, shutil, socket, struct, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = pathlib.Path(sys.argv[1]).resolve(); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
sec = sys.argv[3] if len(sys.argv) > 3 else ''
burasi = pathlib.Path(__file__).resolve().parent
suzgec = {64: cli.parent / 'x64dbg/x64/nester-suzgec64.exe', 32: cli.parent / 'x64dbg/x32/nester-suzgec32.exe'}
hatalar = []; basla = time.time()
KUSKU = r'\[!'  # şüpheli bulgunun satır başı

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))
def cl(w, cikti, kaynak, *ne):
    d = ws / str(w); d.mkdir(exist_ok=True); out = d / cikti; env = ortam(w)
    if out.exists() and out.stat().st_mtime > (burasi / kaynak).stat().st_mtime: return
    c = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
    r = subprocess.run([c, '/nologo', '/utf-8', '/O2', '/MT', '/GS-', *ne, str(burasi / kaynak), '/Fe:' + str(out), '/Fo:' + str(d / (cikti + '.obj')), '/link', '/INCREMENTAL:NO'], cwd=d, env=env, capture_output=True)
    if r.returncode: sys.exit(f'{cikti} derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-800:])
def derle(w):
    cl(w, 'kitap.dll', 'kitap.c', '/LD'); cl(w, 'kopya.dll', 'kitap.c', '/DKOPYA', '/LD'); cl(w, 'ornek.exe', 'ornek.cpp', '/EHsc', '/std:c++20', '/D_CRT_SECURE_NO_WARNINGS')

def nester(ad, exe, satirlar, sure=100):
    notlar = ws / 'notlar' / ad; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    env = {k: v for k, v in os.environ.items() if k != 'NESTER_UZAK'}
    r = subprocess.run([str(cli), str(exe), 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, env=dict(env, NESTER_KLASOR=str(notlar)))
    p = re.split(r'^> (.*)$', r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n'), flags=re.M)[1:]
    return [(p[i], p[i + 1].strip('\n')) for i in range(0, len(p), 2)]
def olsun(ad, kosul, ne):
    if not kosul: hatalar.append(f'{ad}: {ne}')
def bak(ad, t, *bekle, yok=()):
    for b in bekle: olsun(ad, re.search(b, t), f'/{b}/ yok:\n      ' + t[:900].replace('\n', '\n      '))
    for y in yok: olsun(ad, not re.search(y, t), f'/{y}/ olmamalı:\n      ' + t[:900].replace('\n', '\n      '))
def dokumler(t): return [pathlib.Path(x) for x in re.findall(r'döküm: (.+)', t)]
def pe(b):  # (kaç bit, DLL mi, bölüm sayısı) ya da None
    if b[:2] != b'MZ': return None
    e = struct.unpack_from('<I', b, 60)[0]
    if b[e:e + 4] != b'PE\0\0': return None
    m, n = struct.unpack_from('<HH', b, e + 4)
    return {0x8664: 64, 0x14C: 32}.get(m), bool(struct.unpack_from('<H', b, e + 22)[0] & 0x2000), n
def kod_basi(exe):  # dosyadaki kod bölümünün ilk 8 KB'ı
    b = exe.read_bytes(); e = struct.unpack_from('<I', b, 60)[0]; o = struct.unpack_from('<H', b, e + 20)[0]; ro = struct.unpack_from('<I', b, e + 24 + o + 20)[0]
    return b[ro:ro + 8192]

# ---------------------------------------------------------------- her örnekte ne bulunmalı

def bulgu(ad, w, ne, t, at, kapandi=False):
    exe = ws / str(w) / 'ornek.exe'
    if ne == 'temiz': return bak(ad, t, 'şüpheli kod bulunmadı', yok=(KUSKU, 'döküm:', 'kancalanmış', 'değişmiş'))
    if ne == 'kod': bak(ad, t, rf'\[!\].*Dosyası olmayan çalıştırılabilir kod  {at:X}')
    if ne in ('gizli', 'silik'): bak(ad, t, rf'\[!!\] Dosyası olmayan {w} bit DLL  {at:X}')
    if ne == 'silik': bak(ad, t, 'Başlığı silinmiş')
    if ne == 'kanca': bak(ad, t, 'ornek.exe işlevleri kancalanmış', r'hesapla -> ornek\.exe!baska', 'kernel32.dll işlevleri kancalanmış', r'Beep -> ornek\.exe!baska')
    if ne == 'iat': bak(ad, t, 'ornek.exe içe aktarmaları yönlendirilmiş', r'GetTickCount.* -> ornek\.exe')
    if ne == 'yerine': bak(ad, t, rf'\[!!\] kitap\.dll yerinde başka kod var  {at:X}')
    if ne == 'acilmis': bak(ad, t, r'\[!\].*ornek\.exe kodunu bellekte açmış')
    if ne == 'parca': bak(ad, t, *([rf'\[!!\] Dosyası olmayan kod iş parçacığı olarak çalıştırılmış  {at:X}'] if kapandi else [r'\[!!\] Dosyası olmayan kodu çalıştıran iş parçacığı', rf'Dosyası olmayan çalıştırılabilir (kod|bellek)  {at:X}']))
    if ne == 'bozuk': bak(ad, t, 'Dosyası olmayan', yok=('çöktü', 'tamamlanamadı', 'uzun sürdü'))
    if ne in ('kanca', 'iat'): return
    d = dokumler(t); olsun(ad, d and all(x.is_file() for x in d), f'döküm yok: {d}')
    if not d or not d[0].is_file(): return
    b = d[0].read_bytes()
    if ne in ('kod', 'parca'): olsun(ad, not pe(b), 'kabuk kodu dökümü PE olmamalı')
    if ne == 'kod': olsun(ad, b[:8192] == kod_basi(exe), 'döküm bellekteki kodla aynı değil')
    if ne in ('gizli', 'silik', 'yerine'):
        olsun(ad, (pe(b) or (0, 0))[:2] == (w, True), f'döküm {w} bit DLL değil: {pe(b)}'); olsun(ad, b'yerine_gecen' in b, 'dökümde kopyanın işlevi yok')
    if ne == 'acilmis': olsun(ad, pe(b) and pe(b)[0] == w and kod_basi(exe)[:64] in b[len(b) // 3:], f'açılan kod dökümde yok: {pe(b)}')

class Ornek:  # işini yapıp bekleyen örnek
    def __init__(self, w, ne, ad='ornek.exe'):
        self.p = subprocess.Popen([str(ws / str(w) / ad), ne, 'bekle'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        for l in self.p.stdout:
            if l.startswith(b'hazir'): self.at = int(l.split()[1], 16); break
    def bitir(self): self.p.stdin.close(); return self.p.wait(20)
    def __enter__(self): return self
    def __exit__(self, *a): self.p.poll() is None and self.p.kill()

ADLAR = 'temiz kod gizli silik kanca iat yerine acilmis parca bozuk'.split()

def d_surec(w):  # çalışan programa süreç numarasıyla
    exe = ws / str(w) / 'ornek.exe'
    def bir(ne):
        with Ornek(w, ne) as o:
            r = nester(f'surec{w}{ne}', exe, [f'bellek-denetle {o.p.pid}'])
            bulgu(f'surec{w} {ne}', w, ne, r[0][1], o.at); olsun(f'surec{w} {ne}', o.bitir() == 7, 'denetlenen programın işi bozuldu')
    with cf.ThreadPoolExecutor(4) as h: list(h.map(bir, ADLAR))

def d_kapanis(w):  # kendiliğinden, program kapanırken
    exe = ws / str(w) / 'ornek.exe'
    def bir(ne):
        t = nester(f'kapanis{w}{ne}', exe, [f'calistir 30 {ne}', 'calisma'])
        ad = f'kapanis{w} {ne}'; olsun(ad, len(t) == 2, 'yanıt yok'); m = re.search(r'^hazir ([0-9A-F]+)', t[0][1], re.M)
        bak(ad, t[0][1], 'Çıkış kodu: 7', 'Bellek denetimi: '); bulgu(ad, w, ne, t[0][1], int(m[1], 16) if m else 0, True); olsun(ad, t[0][1].count('Bellek denetimi: ') == 1, 'iki kez denetlendi')
    with cf.ThreadPoolExecutor(3) as h: list(h.map(bir, [a for a in ADLAR if a != 'bozuk']))

def d_sure(w):  # süresi dolunca Neşter'in kapattığı program ve ayrı çalışan çocuğu
    exe = ws / str(w) / 'ornek.exe'
    t = nester(f'sure{w}', exe, ['calistir 3 gizli bekle', 'calistir 20 cocuk'])
    bak(f'sure{w}', t[0][1], 'saniye doldu', rf'\[!!\] Dosyası olmayan {w} bit DLL'); olsun(f'sure{w}', all(x.is_file() for x in dokumler(t[0][1])), 'döküm yok')
    no = re.search(r'^cocuk (\d+)', t[1][1], re.M); olsun(f'sure{w}', no, 'çocuk başlamadı')
    if no: bak(f'sure{w} çocuk', t[1][1], rf'(?m)^{no[1]} ornek\.exe  {w} bit[^\n]*\n  \[!!\] Dosyası olmayan {w} bit DLL'); subprocess.run(['taskkill', '/f', '/pid', no[1]], capture_output=True)

def d_dururken(w):  # hata ayıklarken: kendi durma noktalarımız ve ayırdığımız bellek bulgu sayılmaz
    exe = ws / str(w) / 'ornek.exe'
    t = nester(f'durur{w}', exe, ['kes hesapla', 'baslat gizli', 'devam', 'bellek-denetle', 'kes-sil hesapla', 'devam', 'bitir'])
    bak(f'dururken{w}', t[2][1], 'Durdu: durma noktası'); bak(f'dururken{w}', t[3][1], rf'\[!!\] Dosyası olmayan {w} bit DLL', yok=('hesapla', 'değişmiş', 'kancalanmış')); bak(f'dururken{w}', t[5][1], 'çıkış kodu 7')
    t = nester(f'durur{w}b', exe, ['kes hesapla', 'baslat temiz', 'devam', 'cagir hesapla(3, 4)', 'bellek-denetle', 'bitir'])
    bak(f'dururken{w} çağrı', t[3][1], r'= \d+'); bulgu(f'dururken{w} çağrı', w, 'temiz', t[4][1], 0)

def d_ad(w):  # adıyla; yanlış istekler
    ad = f'ornek{w}ad.exe'; shutil.copy2(ws / str(w) / 'ornek.exe', ws / str(w) / ad)
    with Ornek(w, 'silik', ad) as o:
        t = nester(f'ad{w}', ws / str(w) / ad, [f'bellek-denetle ornek{w}ad', 'bellek-denetle', 'bellek-denetle boyle-bir-sey-yok', 'bellek-denetle 0', 'bellek-denetle 4294967292'])
        bulgu(f'ad{w}', w, 'silik', t[0][1], o.at)
        for i, m in ((1, 'program çalışmıyor'), (2, 'böyle bir program çalışmıyor'), (3, 'gerekli'), (4, 'kapanmış')): bak(f'ad{w}', t[i][1], m)
        with Ornek(w, 'temiz', ad): bak(f'ad{w}', nester(f'ad{w}2', ws / str(w) / ad, [f'bellek-denetle {ad}'])[0][1], 'birkaç tane çalışıyor', str(o.p.pid))

def d_parca(w):  # denetimi yapan ayrı program doğrudan: vazgeçme ve bozuk istekler
    d = ws / f'parca{w}'; d.mkdir(exist_ok=True)
    def ac(): return subprocess.Popen([str(suzgec[w]), str(d)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    p = ac(); p.stdin.write(b'T\t0\t\nB\n'); p.stdin.flush(); ilk = [p.stdout.readline() for _ in range(3)]
    olsun(f'parca{w}', ilk[0].startswith(b'I\t0\t'), f'ilk satır: {ilk[0]}')
    t0 = time.time(); p.stdin.close(); p.stdout.read(); p.wait(20); olsun(f'parca{w}', time.time() - t0 < 5, f'vazgeçilince {time.time() - t0:.1f} sn sürdü')
    time.sleep(0.3)
    kalan = subprocess.run(['powershell', '-NoProfile', '-Command', f'@(Get-CimInstance Win32_Process -Filter "ParentProcessId={p.pid} AND Name LIKE \'nester-suzgec%\'").Count'], capture_output=True, text=True).stdout.strip()
    olsun(f'parca{w}', kalan == '0', f'işçiler açık kaldı: {kalan}')
    for g in (b'', b'B\n', b'T\n\t\t\nN\nG\t\nB\n', b'T\tzzzz\tq\nB\n', b'\xff\xfe\0\0' * 500 + b'\nB\n', b'T\t' + b'F' * 300000 + b'\td\nB\n', b'N\t' * 100000 + b'\nT\tFFFFFFF0\tsdk\nB\n'):
        p = ac()
        try: p.stdin.write(g); p.stdin.flush()
        except OSError: pass
        if g and b'T' not in g or not g: p.stdin.close()
        try: o = p.stdout.read() if p.stdin.closed else b''.join(iter(p.stdout.readline, b'')); k = p.wait(20)
        except subprocess.TimeoutExpired: p.kill(); k = 'bitmedi'
        olsun(f'parca{w}', k in (0, 1, 3), f'istek {g[:30]}: çıkış {k}, {o[-200:]}')

def d_uzak(w):  # program öteki bilgisayarda: döküm buraya gelir, orada kalmaz
    ad = f'uzak{w}'; oteki = ws / 'oteki' / ad; shutil.rmtree(oteki, ignore_errors=True)
    s = socket.socket(); s.bind(('127.0.0.1', 0)); kapi = s.getsockname()[1]; s.close(); cikti = ws / f'sunucu{w}.txt'
    p = subprocess.Popen([str(cli.parent / 'nester-uzak.exe'), '--adres', '127.0.0.1', '--kapi', str(kapi), '--sifre', 'deneme sifresi', '--klasor', str(oteki)], stdout=open(cikti, 'wb'), stdin=subprocess.DEVNULL)
    try:
        for _ in range(100):
            if b'bekleniyor' in cikti.read_bytes(): break
            time.sleep(0.05)
        t = nester(ad, ws / str(w) / 'ornek.exe', [f'uzak 127.0.0.1:{kapi} DENEME-SIFRESI', 'calistir 30 kod', 'kes hesapla', 'baslat kod', 'devam', 'bellek-denetle', 'bitir'])
        for i in (1, 5):
            bak(ad, t[i][1], 'Dosyası olmayan çalıştırılabilir kod'); d = dokumler(t[i][1])
            olsun(ad, d and all(x.is_file() and (ws / 'notlar' / ad) in x.parents for x in d), f'döküm buraya gelmedi: {d}')
        olsun(ad, not [x for x in oteki.rglob('*') if x.is_file() and 'dökümler' in x.parts], 'döküm orada kaldı')
    finally: p.kill(); p.wait()

isler = [(f.__name__[2:], w, f) for f in (d_kapanis, d_surec, d_sure, d_uzak, d_dururken, d_ad, d_parca) for w in (64, 32)]
isler = [x for x in isler if sec in x[0] + str(x[1])]
with cf.ThreadPoolExecutor(2) as h: list(h.map(derle, (64, 32)))
with cf.ThreadPoolExecutor(4) as h:
    def olc(f, w): t = time.time(); f(w); return time.time() - t
    sonuc = [(ad, w, h.submit(olc, f, w)) for ad, w, f in isler]
    for ad, w, x in sonuc:
        try: print(f'{ad}{w}: {x.result():.0f} sn')
        except Exception as e: hatalar.append(f'{ad}{w}: {type(e).__name__}: {e}')
for h in hatalar: print('HATA', h)
print(f'{len(isler)} deneme, {len(hatalar)} hatalı, {time.time() - basla:.0f} sn'); sys.exit(bool(hatalar))
