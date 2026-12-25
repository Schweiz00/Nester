# Dışarıdan bağlanan bir yapay zekânın açık Neşter penceresini kullanmasını dener: pencere belleğe çizilir (senaryo kipi),
# bağlantı gerçektir (nester-cli mcp <-> boru <-> pencere). İzin sorularını senaryo yanıtlar.
# Kullanım: python pencere_test.py <Nester.exe'nin klasörü> <çalışma klasörü> <incelenecek program>
import os, re, shutil, subprocess, sys, time

sys.argv = [sys.argv[0]] + [a.replace('\\', '/') for a in sys.argv[1:]]
folder, work, target = sys.argv[1:4]
os.makedirs(work + '/baska', exist_ok=True)
shutil.copy(target, work + '/hedef.exe')
target = work + '/hedef.exe'
here = os.path.dirname(os.path.abspath(__file__))
bad = 0


def check(name, ok, seen=''):
    global bad
    bad += not ok
    print(('tamam  ' if ok else 'HATA   ') + name + ('' if ok else '  -> ' + str(seen)[:700]), flush=True)


# mcp_test.py'deki istemci; dosyanın kendisi çalıştırılmadan yalnız sınıfı alınır
source = open(os.path.join(here, 'mcp_test.py'), encoding='utf-8').read()
space = {'__name__': 'istemci'}
exec(source[:source.index('# --- eski dönem')].replace("sys.argv[1], sys.argv[2]", repr((folder + '/nester-cli.exe', work))[1:-1]).replace("sys.argv[3] if len(sys.argv) > 3 else", ''), space)
Client, text = space['Client'], space['text']


def connect(*args):
    c = Client(*args)
    c.ask('initialize', {'protocolVersion': '2025-11-25', 'capabilities': {}, 'clientInfo': {'name': 'deneme-istemci', 'version': '1'}})
    return c


other = os.path.join(os.environ['WINDIR'], 'System32', 'where.exe').replace('\\', '/')
scene = work + '/pencere.txt'
with open(scene, 'w', encoding='utf-8') as f:
    f.write(f'''boyut 1280 800
ac {target}
izin hayir 25
izin evet 25
izin hep 25
izin evet 25
sayfa Assistant
uyu 1500
resim {work}/dis.png
uyu 60000
''')
env = dict(os.environ, NESTER_KLASOR=work)
p = subprocess.Popen([folder + '/Nester.exe', '--senaryo', scene], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
try:
    a = connect('--pencere', str(p.pid))
    for _ in range(100):
        r = a.call('ekran')
        if 'dosya: ' in text(r):
            break
        time.sleep(0.1)
    check('ekran', os.path.basename(target) in text(r) and 'sayfa: ' in text(r), r)
    r = text(a.call('ad main yeni_ad\nyorum yeni_ad deneme yorumu\ngoster yeni_ad asm\nekran'))
    check('ad ve goster pencerede görünür', 'sayfa: Assembly' in r and 'yeni_ad' in r.split('> ekran')[-1], r)
    r = a.call('calistir 3')
    check('izin verilmeyince çalışmaz', r['result']['isError'] and 'izin vermedi' in text(r), r)
    r = a.call('baslat')
    check('izin verilince başlar', not r['result']['isError'] and 'Durdu' in text(r), r)
    t0 = time.time()
    r = a.call('gir 2\nyazmac\nkes yeni_ad\ndevam 10\ndurum')
    check('adımlar için yeniden sorulmaz', not r['result']['isError'] and time.time() - t0 < 12 and 'yeni_ad' in text(r).split('> durum')[-1], r)
    i = a.call('bekle 40', wait=False)
    b = connect('--pencere', str(p.pid))
    t0 = time.time()
    j = b.call('fonksiyonlar 3', wait=False)
    time.sleep(0.5)
    a.send({'jsonrpc': '2.0', 'method': 'notifications/cancelled', 'params': {'requestId': i}})
    r = b.answer(j)
    check('vazgeçilen iş bırakılır, sıradaki çalışır', time.time() - t0 < 10 and 'yeni_ad' in text(r), r)
    check('vazgeçilen istek yanıtlanmaz', not any(m.get('id') == i for m in a.other), a.other)
    r = a.call('bitir\ndurum')
    check('bitir', 'bitti' in text(r), r)
    r = text(a.call('yama yeni_ad :don=5\nkod yeni_ad\nyamalar\nyama-sil hepsi\nkod yeni_ad 1-3'))
    parts = r.split('\n> ')
    check('yama ve geri alma', 'return 5' in parts[1] and 'return 5' not in parts[4], r)
    r = text(a.call('x = 5\nyama yeni_ad :don=$x\nyaz satir("yeni_ad")\nyama-sil hepsi\nyaz bul(satir("yeni_ad"), "^mov +eax, 5")'))
    check('betikte yamadan sonra yeni hâli görülür', re.search(r'\nmov +eax, 5.*\n\[\]\n$', r), r)
    t0 = time.time()
    r = text(a.call('l = fonksiyonlar("hepsi")\nson_ = enaz(uzunluk(l), 400)\ndöngü i = 0..son_ - 1\n  ad $(l[i]) toplu_$i\nson\nyaz ad(l[0]) == "toplu_0" ve ad(l[son_ - 1]) == "toplu_$(son_ - 1)"\nher f: l\n  ad $f\nson\nad main yeni_ad\nyaz uzunluk(fonksiyonlar("toplu_"))'))
    check('betikle toplu ad verme', r == '1\n0\n' and time.time() - t0 < 8, (r, time.time() - t0))
    r = a.call('calistir 4')
    check('hep izin', not r['result']['isError'] and 'Çalıştırma' in text(r), r)
    t0 = time.time()
    r = a.call('calistir 4')
    check('hep izinden sonra sorulmaz', not r['result']['isError'] and 'Çalıştırma' in text(r), r)
    r = a.call('yama yeni_ad :don=1\nyama-yaz "' + work + f'/kopya{os.getpid()}.exe"')
    check('yamalı kopya dosyanın yanına sormadan yazılır', 'yazıldı' in text(r), r)
    r = a.call(f'yama-yaz yanina{os.getpid()}.exe')
    check('klasörsüz ad dosyanın yanına yazılır', 'yazıldı' in text(r) and os.path.exists(work + f'/yanina{os.getpid()}.exe'), r)
    r = a.call('yama-yaz ' + work + f'/baska/kopya{os.getpid()}.exe')
    check('başka klasöre yazarken yine sorulur', 'yazıldı' in text(r), r)
    time.sleep(2.5)
    r = a.call('ac ' + other)
    check('ac', not r['result']['isError'] and 'where.exe' in text(r), r)
    r = a.call('ac Z:/yok/boyle.exe')
    check('olmayan dosya', r['result']['isError'], r)
    b.p.kill()
    r = a.call('ekran')
    check('öteki istemci kopunca sürer', 'where.exe' in text(r), r)
    a.close()
finally:
    p.kill()
    seen = p.stdout.read().decode('utf-8', 'replace')
check('sorular tam beklenen yerde', seen.count('izin hayir: calistir 3') == 1 and seen.count('izin evet: baslat') == 1 and seen.count('izin hep: calistir 4') == 1 and 'izin evet: yama-yaz ' + work + '/baska' in seen, seen)
print('sonuç:', 'iyi' if not bad else f'{bad} hata')
sys.exit(1 if bad else 0)
