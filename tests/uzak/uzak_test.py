# Uzaktan hata ayıklama testi: nester-uzak.exe bu bilgisayarda (127.0.0.1) açılır, nester-cli ona bağlanıp programı orada çalıştırır.
# Şifre, dosya gönderme, yeniden göndermeme, oradaki yol, bağlanma, iz kaydı, betik, kopan bağlantı, bozuk ve kötü niyetli istekler.
# Kullanım: python uzak_test.py <nester-cli.exe> <çalışma klasörü> [64 | 32 | deneme adının parçası]
import concurrent.futures as cf, json, os, pathlib, random, re, shutil, socket, subprocess, sys, threading, time
sys.stdout.reconfigure(encoding='utf-8')
cli = pathlib.Path(sys.argv[1]).resolve(); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
sec = sys.argv[3] if len(sys.argv) > 3 else ''
burasi = pathlib.Path(__file__).resolve().parent
sunucu = cli.parent / 'nester-uzak.exe'
SIFRE = 'deneme sifresi'  # yazılırken boşluk, çizgi ve küçük harf önemsiz
hatalar = []; basla = time.time()

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def cl(w, d, cikti, *ne, link=()):
    d.mkdir(parents=True, exist_ok=True); out = d / cikti; env = ortam(w)
    if out.exists() and out.stat().st_mtime > max(p.stat().st_mtime for p in burasi.iterdir()): return out
    c = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
    r = subprocess.run([c, '/nologo', '/utf-8', '/O2', '/Zi', '/MT', '/EHsc', '/std:c++20', '/D_CRT_SECURE_NO_WARNINGS', *map(str, ne), '/Fe:' + str(out), '/Fd:' + str(d / (cikti + '.vc.pdb')), *(['/LD'] if cikti.endswith('.dll') else []), '/link', '/DEBUG', '/OPT:REF', '/INCREMENTAL:NO', *map(str, link)], cwd=d, env=env, capture_output=True)
    if r.returncode: sys.exit(f'{cikti} derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-800:])
    return out

def programlar(w):
    d = ws / str(w)
    cl(w, d, 'dip.dll', burasi / 'dip.c'); cl(w, d, 'yan.dll', burasi / 'yan.c', link=[d / 'dip.lib'])
    return cl(w, d, 'ana.exe', burasi / 'ana.c', link=[d / 'yan.lib'])

def bos_kapi():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p

class Sunucu:
    def __init__(self, ad, bos=True):
        self.klasor = ws / 'oteki' / ad
        if bos: shutil.rmtree(self.klasor, ignore_errors=True)
        self.kapi = bos_kapi(); self.cikti = ws / f'sunucu_{ad}.txt'
        self.p = subprocess.Popen([str(sunucu), '--adres', '127.0.0.1', '--kapi', str(self.kapi), '--sifre', SIFRE, '--klasor', str(self.klasor)], stdout=open(self.cikti, 'wb'), stdin=subprocess.DEVNULL)
        for _ in range(100):
            if b'bekleniyor' in self.cikti.read_bytes(): break
            time.sleep(0.05)
    def yer(self, sifre='DENEME-SIFRESI'): return f'127.0.0.1:{self.kapi} {sifre}'
    def yazdi(self): return self.cikti.read_text(encoding='utf-8', errors='replace')
    def __enter__(self): return self
    def __exit__(self, *a): self.p.kill(); self.p.wait()

def betik(ad, exe, satirlar, sure=90, **ek):
    notlar = ws / 'notlar' / ad; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    env = {k: v for k, v in os.environ.items() if k != 'NESTER_UZAK'}
    r = subprocess.run([str(cli), str(exe), 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, env=dict(env, NESTER_KLASOR=str(notlar), **ek))
    p = re.split(r'^> (.*)$', r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n'), flags=re.M)[1:]
    return [(p[i], p[i + 1].strip('\n')) for i in range(0, len(p), 2)]

class Is:
    def __init__(self, ad, exe, satirlar, **k): self.ad, self.r = ad, betik(ad, exe, satirlar, **k)
    def bak(self, komut, *bekle, yok=()):
        t = next((t for c, t in self.r if c.startswith(komut)), None)
        for b in bekle:
            if t is None or not re.search(b, t): hatalar.append(f'{self.ad}: "{komut}" içinde /{b}/ yok:\n      ' + (t or 'yanıt yok')[:600].replace('\n', '\n      '))
        for y in yok:
            if t and re.search(y, t): hatalar.append(f'{self.ad}: "{komut}" içinde /{y}/ olmamalı:\n      ' + t[:600].replace('\n', '\n      '))
        return t or ''
def olsun(ad, kosul, ne):
    if not kosul: hatalar.append(f'{ad}: {ne}')
def zamanlar(d): return {p.relative_to(d).as_posix(): p.stat().st_mtime_ns for p in d.rglob('*') if p.is_file() and 'ayar' not in p.parts}
def calisan(exe):
    o = subprocess.run(['tasklist', '/fo', 'csv', '/nh', '/fi', f'imagename eq {exe}'], capture_output=True).stdout.decode('oem', 'replace')
    return o.count(f'"{exe}"')

# ---------------------------------------------------------------- denemeler

def d_gonder(w):  # ilk kez: her şey gider; ikinci kez: hiçbir şey; değişen DLL: yalnız o
    exe = programlar(w)
    with Sunucu(f'gonder{w}') as s:
        r = Is(f'gonder{w}', exe, [f'uzak {s.yer("yanlis-sifre")}', f'uzak {s.yer()}', 'calistir 20', 'degerler topla', 'uzak'])
        r.bak('uzak 127.0.0.1:' + str(s.kapi) + ' yanlis', 'şifre yanlış'); r.bak('uzak ' + s.yer(), r'Bağlanıldı: \S+, Windows')
        r.bak('calistir', 'Çıkış kodu: 7', 'yan 18', r'topla 43'); r.bak('degerler topla', r'\b29\b|41')
        ilk = zamanlar(s.klasor); adlar = {pathlib.PurePosixPath(k).name for k in ilk if k.startswith('dosya/')}
        olsun(f'gonder{w}', adlar == {'ana.exe', 'yan.dll', 'dip.dll'}, f'gidenler: {adlar}')
        olsun(f'gonder{w}', not any('.gelen' in k or k.endswith('.pdb') for k in ilk), 'yarım ya da gereksiz dosya kaldı')
        r = Is(f'gonder{w}', exe, [f'uzak {s.yer()}', 'calistir 20']); r.bak('calistir', 'yan 18')
        olsun(f'gonder{w}', zamanlar(s.klasor) == ilk, 'ikinci çalıştırmada dosyalar yeniden gönderildi')
        yeni = ws / str(w) / 'yeni'; yeni.mkdir(exist_ok=True)
        for f in ('ana.exe', 'yan.dll'): shutil.copy2(ws / str(w) / f, yeni / f)
        cl(w, yeni, 'dip.dll', '/DEK=101', burasi / 'dip.c')
        r = Is(f'gonder{w}', yeni / 'ana.exe', [f'uzak {s.yer()}', 'calistir 20']); r.bak('calistir', 'yan 118')
        son = zamanlar(s.klasor)
        olsun(f'gonder{w}', {pathlib.PurePosixPath(k).name for k in son if son[k] != ilk.get(k)} == {'dip.dll'}, 'yalnız değişen DLL gitmeliydi')

def d_yol(w):  # dosya orada zaten var, adı başka
    exe = programlar(w); d = ws / str(w) / 'orada'; d.mkdir(exist_ok=True)
    shutil.copy2(exe, d / 'başka ad.exe'); [shutil.copy2(ws / str(w) / f, d / f) for f in ('yan.dll', 'dip.dll')]
    with Sunucu(f'yol{w}') as s:
        r = Is(f'yol{w}', exe, [f'uzak {s.yer()} {d}\\başka ad.exe', 'calistir 20', 'degerler topla', 'moduller', f'uzak {s.yer()} {d}\\yan.dll', 'calistir 20', f'uzak {s.yer()} {d}\\yok.exe', 'baslat'])
        r.bak('calistir', 'yan 18', 'Çıkış kodu: 7'); r.bak('degerler topla', '41')
        olsun(f'yol{w}', not (s.klasor / 'dosya').exists(), 'yol verilmişken dosya gönderildi')
        olsun(f'yol{w}', any('aynı değil' in t for c, t in r.r[5:6]), 'başka dosya kabul edildi: ' + r.r[5][1][:200])
        r.bak('baslat', 'böyle bir dosya yok')

def d_adim(w):  # durma noktası, bellek, iz kaydı, betik, DLL
    exe = programlar(w); dbg = ws / f'b{w}.txt'; dbg.write_text('log "betik burada"\nret\n', encoding='utf-8')
    with Sunucu(f'adim{w}') as s:
        r = Is(f'adim{w}', exe, [f'uzak {s.yer()}', 'kes topla', 'baslat', f'betik-calistir {dbg}', 'devam', 'yigin', 'kes-sil topla', 'git-kadar main', 'cagir topla(5, 7)', 'kayit-al 300', 'kayit 0 5', 'bitir'])
        r.bak('baslat', 'Durdu: programın giriş noktası'); r.bak('betik-calistir', 'betik burada'); r.bak('devam', r'Durdu: durma noktası.*topla'); r.bak('yigin', 'topla', 'main')
        r.bak('cagir', r'= 17 \(0x11\)'); r.bak('kayit-al', r'\d+ komut', 'topla|main'); r.bak('kayit 0', r'^ +0 +[0-9A-F]+'); r.bak('bitir', 'bitti')
        olsun(f'adim{w}', not list((s.klasor / 'iz').iterdir()), 'iz kaydı orada kaldı')
        r = Is(f'adim{w}', ws / str(w) / 'yan.dll', [f'uzak {s.yer()}', 'cagir yan(10)', 'moduller', 'bitir'])
        r.bak('moduller', r'(?i)dip\.dll', r'(?i)yan\.dll'); r.bak('cagir', r'= 36 \(0x24\)')

def d_baglan(w):  # orada çalışan programa adıyla bağlanma
    exe = programlar(w); ad = f'ana{w}bekler.exe'; d = ws / str(w); shutil.copy2(exe, d / ad)
    p = subprocess.Popen([str(d / ad), 'bekle'], stdout=subprocess.DEVNULL)
    try:
        with Sunucu(f'baglan{w}') as s:
            r = Is(f'baglan{w}', d / ad, [f'uzak {s.yer()}', f'surecler ana{w}', f'baglan ana{w}bekler', 'dur', 'moduller', 'birak'])
            r.bak('surecler', rf'{p.pid} +{w} +{ad}'); r.bak('dur', 'Durdu'); r.bak('moduller', ad, 'yan.dll')
        time.sleep(0.5); olsun(f'baglan{w}', p.poll() is None, 'bırakılan program kapandı')
    finally: p.kill()

def d_kopma(w):  # program çalışırken öteki bilgisayar gider; orada program da kapanır
    exe = programlar(w); ad = f'ana{w}kopar.exe'; d = ws / str(w); shutil.copy2(exe, d / ad)
    with Sunucu(f'kopma{w}') as s:
        def kes():
            for _ in range(200):
                if calisan(ad): break
                time.sleep(0.1)
            time.sleep(1.5); s.p.kill()
        t = threading.Thread(target=kes); t.start(); t0 = time.time()
        r = Is(f'kopma{w}', d / ad, [f'uzak {s.yer()}', 'baslat bekle', 'devam 40', 'durum', 'baslat']); t.join()
        r.bak('devam', 'bağlantı koptu'); olsun(f'kopma{w}', time.time() - t0 < 35, 'kopma geç anlaşıldı')
        olsun(f'kopma{w}', 'bağlanılamadı' in r.r[-1][1], 'koptuktan sonra: ' + r.r[-1][1][:200])
        for _ in range(50):
            if not calisan(ad): break
            time.sleep(0.1)
        olsun(f'kopma{w}', not calisan(ad), 'bağlantı kopunca program orada açık kaldı')

def d_kapi(w):  # bozuk ve kötü niyetli bağlantılar
    if w == 32: return
    k = cl(64, ws / '64', 'kapi.exe', burasi / 'kapi.cpp', burasi.parents[1] / 'core/src/channel.cpp')
    with Sunucu('kapi') as s:
        rnd = random.Random(5)
        for veri in (b'', b'GET / HTTP/1.1\r\n\r\n', bytes(rnd.randrange(256) for _ in range(5000)), b'NESTER-UZAK 1\n', b'NESTER-UZAK 1\n' + bytes(80), b'NESTER-UZAK 1\n' + bytes(rnd.randrange(256) for _ in range(200))):
            c = socket.create_connection(('127.0.0.1', s.kapi), 5); c.settimeout(3)
            try: c.sendall(veri); c.shutdown(socket.SHUT_WR); c.recv(500)
            except OSError: pass
            c.close()
        r = subprocess.run([str(k), str(s.kapi), SIFRE], capture_output=True, timeout=60).stdout.decode('utf-8', 'replace')
        olsun('kapi', 'kapı sağlam' in r, r[-1500:] + s.yazdi()[-500:])
        olsun('kapi', s.p.poll() is None, 'sunucu kapandı'); olsun('kapi', not list((ws / 'oteki').glob('kacak*')) and not list(ws.glob('kacak*')), 'klasörün dışına yazıldı')

def d_yanlis(w):  # uygun olmayan durumlar
    if w == 32: return
    exe = programlar(64)
    with Sunucu('yanlis') as s:
        r = Is('yanlis', exe, [f'uzak 127.0.0.1:{bos_kapi()} {SIFRE.replace(" ", "")}', 'uzak', 'uzak 127.0.0.1', f'uzak {s.yer()}', 'uzak kapat', 'calistir 10', 'uzak'])
        olsun('yanlis', 'bağlanılamadı' in r.r[0][1], r.r[0][1][:200]); olsun('yanlis', 'bu bilgisayarda' in r.r[1][1], r.r[1][1][:200]); r.bak('uzak 127.0.0.1', 'bağlanılamadı')
        olsun('yanlis', 'şifre' in r.r[2][1], r.r[2][1][:200]); r.bak('calistir', 'yan 18'); olsun('yanlis', not (s.klasor / 'dosya').exists(), 'uzak kapalıyken oraya gitti')

isler = [(f.__name__[2:], w, f) for f in (d_gonder, d_yol, d_adim, d_baglan, d_kopma, d_kapi, d_yanlis) for w in (64, 32)]
isler = [x for x in isler if sec in x[0] + str(x[1])]
for w in (64, 32): programlar(w)
with cf.ThreadPoolExecutor(4) as h:
    sonuc = [(ad, w, h.submit(f, w)) for ad, w, f in isler]
    for ad, w, x in sonuc:
        try: x.result()
        except Exception as e: hatalar.append(f'{ad}{w}: {type(e).__name__}: {e}')
for h in hatalar: print('HATA', h)
print(f'{len(isler)} deneme, {len(hatalar)} hatalı, {time.time() - basla:.0f} sn'); sys.exit(bool(hatalar))
