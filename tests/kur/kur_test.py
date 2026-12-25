# Kurulum programı: paketleme, kurma, güncelleme, açıkken kurma, kaldırma, bozuk dosya.
# Kullanım: python -X utf8 tests/kur/kur_test.py <nester-kur.exe> <çalışma klasörü>
# Kısayol ve kaldırma listesi yazılmaz (--kisayolsuz): bu bilgisayardaki kurulu Neşter'e dokunmaz.
import os, pathlib, shutil, subprocess, sys, time

kur, w = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]).resolve()
shutil.rmtree(w, ignore_errors=True); w.mkdir(parents=True)
ping = pathlib.Path(os.environ['SystemRoot'], 'System32', 'PING.EXE').read_bytes()  # zararsız bir süre çalışan program
kotu = say = 0

def bak(ad, ok, neden=''):
    global kotu, say
    say += 1; kotu += not ok
    if not ok: print(f'HATA {ad}: {neden}')
def calis(*a, bekle=60):
    r = subprocess.run([str(x) for x in a], capture_output=True, timeout=bekle)
    return r.returncode, r.stderr.decode('utf-8', 'replace').strip()
def agac(k): return {p.relative_to(k).as_posix(): p.read_bytes() for p in k.rglob('*') if p.is_file()}
def paket(ad, dosyalar):
    k = w / ad
    for n, d in dosyalar.items(): (k / n).parent.mkdir(parents=True, exist_ok=True); (k / n).write_bytes(d)
    c, e = calis(kur, '--paketle', k, w / (ad + '.exe')); bak(ad + ' paketi', c == 0, e)
    return w / (ad + '.exe')
def kurulum(p, k, *ek): return calis(p, '--sessiz', '--kisayolsuz', '--klasor', k, *ek)
def kaldir(k, bekle=15):  # kaldir.exe işi geçici kopyasına bırakır: bitmesi beklenir
    c, e = calis(k / 'kaldir.exe', '--sessiz'); son = time.time() + bekle
    while (k / 'kurulum.txt').exists() and time.time() < son: time.sleep(0.1)
    time.sleep(0.3); return c, e

bir = {'Nester.exe': ping, 'nester-cli.exe': ping, 'data/a.txt': b'eski', 'data/alt/gider.txt': b'x' * 100000, 'data/Türkçe ş.txt': 'ığüşöç'.encode(), 'bos.txt': b''}
iki = {'Nester.exe': ping, 'nester-cli.exe': ping + b'\0', 'data/a.txt': b'yeni', 'data/Türkçe ş.txt': 'ığüşöç'.encode(), 'bos.txt': b'', 'yeni/b.bin': os.urandom(300000)}
p1, p2 = paket('bir', bir), paket('iki', iki)
ek = {'kaldir.exe': kur.read_bytes()}
def beklenen(d): return {**d, **ek, 'kurulum.txt': ''.join(sorted(x + '\n' for x in [*d, 'kaldir.exe'])).encode()}
def ayni(k, d, ayrica={}):
    v = agac(k); v['kurulum.txt'] = ''.join(sorted(v.get('kurulum.txt', b'').decode().splitlines(True))).encode()
    b = {**beklenen(d), **ayrica}
    return v == b, f'fazla {sorted(set(v) - set(b))}, eksik {sorted(set(b) - set(v))}, farklı {[x for x in v if x in b and v[x] != b[x]]}'

# Kurma, güncelleme, kullanıcının dosyası
k = w / 'yer ş' / 'Nester'
c, e = kurulum(p1, k); bak('kurma', c == 0, e); bak('kurulan dosyalar', *ayni(k, bir))
(k / 'benim.txt').write_text('kalsın')
c, e = kurulum(p2, k); bak('güncelleme', c == 0, e); bak('güncellenen dosyalar', *ayni(k, iki, {'benim.txt': 'kalsın'.encode()}))
bak('boş kalan klasör', not (k / 'data/alt').exists())

# Program açıkken: kurulum da kaldırma da hiçbir şeye dokunmaz
s = subprocess.Popen([k / 'Nester.exe', '-n', '30', '127.0.0.1'], stdout=subprocess.DEVNULL); time.sleep(0.5)
c, e = kurulum(p1, k); bak('açıkken kurma', c == 1 and 'Neşter açık' in e, f'{c} {e}'); bak('açıkken dosyalar', *ayni(k, iki, {'benim.txt': 'kalsın'.encode()}))
kaldir(k, 3); bak('açıkken kaldırma', *ayni(k, iki, {'benim.txt': 'kalsın'.encode()}))
s.kill(); s.wait()

# Yapay zekâ uygulamasının açık tuttuğu nester-cli.exe güncellemeyi engellemez; eskisi sonraki kurulumda silinir
s = subprocess.Popen([k / 'nester-cli.exe', '-n', '30', '127.0.0.1'], stdout=subprocess.DEVNULL); time.sleep(0.5)
c, e = kurulum(p1, k); bak('komut satırı açıkken kurma', c == 0 and (k / 'nester-cli.exe').read_bytes() == ping, e)
bak('eskisi kenarda', len(list(k.glob('*.eski'))) == 1); s.kill(); s.wait()
c, e = kurulum(p1, k); bak('eskiler', c == 0 and not list(k.glob('*.eski')), e)

# Kaldırma: kullanıcının dosyası kalır, o da yoksa klasör gider
c, e = kaldir(k); bak('kaldırma', c == 0 and agac(k) == {'benim.txt': 'kalsın'.encode()}, f'{c} {e} {sorted(agac(k))}')
c, e = kurulum(p1, w / 'temiz'); (w / 'temiz/data/boş/iç').mkdir(parents=True); kaldir(w / 'temiz'); bak('temiz kaldırma', c == 0 and not (w / 'temiz').exists(), e)

# Bozuk ve yarım dosyalar
d = bytearray(p1.read_bytes()); d[d.rindex(b'\x0a\x51\xe5\xc0') + 60] ^= 0x55; (w / 'bozuk.exe').write_bytes(d)  # LZMS başlığından sonrası
c, e = kurulum(w / 'bozuk.exe', w / 'bozuk_yer'); bak('bozuk paket', c == 1 and 'bozuk' in e and not (w / 'bozuk_yer').exists(), f'{c} {e}')
c, e = calis(kur, '--sessiz'); bak('paketsiz', c == 1, f'{c} {e}')
(w / 'dosya').write_text('x'); c, e = kurulum(p1, w / 'dosya' / 'alt'); bak('yazılamayan yer', c == 1 and e, f'{c} {e}')
try: pathlib.Path(os.environ['TEMP'], 'nester-kaldir.exe').unlink()
except OSError: pass
print(f'{say} deneme, {kotu} hatalı'); sys.exit(kotu > 0)
