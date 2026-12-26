# Yapay zekâ bağlantısının iki dönemini de (initialize ile başlayan eski, durumsuz yeni) nester-cli mcp üzerinden dener.
# Kullanım: python mcp_test.py <nester-cli.exe> <çalışma klasörü> [incelenecek program]
import json, os, queue, subprocess, sys, threading, time

cli, folder = sys.argv[1], sys.argv[2]
target = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.environ['WINDIR'], 'System32', 'where.exe')
os.makedirs(folder, exist_ok=True)
bad = 0


def check(name, ok, seen=''):
    global bad
    bad += not ok
    print(('tamam  ' if ok else 'HATA   ') + name + ('' if ok else '  -> ' + str(seen)[:600]))


class Client:
    def __init__(self, *args):
        env = dict(os.environ, NESTER_KLASOR=folder)
        self.p = subprocess.Popen([cli, 'mcp', *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        self.q, self.n, self.other = queue.Queue(), 0, []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for l in self.p.stdout:
            self.q.put(json.loads(l.decode('utf-8')))
        self.q.put(None)

    def send(self, o):
        self.p.stdin.write((json.dumps(o, ensure_ascii=False) + '\n').encode('utf-8'))
        self.p.stdin.flush()

    def ask(self, method, params=None, meta=None, wait=True):
        self.n += 1
        p = dict(params or {})
        if meta:
            p['_meta'] = meta
        self.send({'jsonrpc': '2.0', 'id': self.n, 'method': method, 'params': p})
        return self.answer(self.n) if wait else self.n

    def answer(self, id, most=60):
        end = time.time() + most
        for m in self.other:
            if m.get('id') == id:
                self.other.remove(m)
                return m
        while True:
            m = self.q.get(timeout=max(0.1, end - time.time()))
            if m is None:
                return {'closed': True}
            if m.get('id') == id and 'method' not in m:
                return m
            self.other.append(m)

    def call(self, text, meta=None, **k):
        return self.ask('tools/call', {'name': 'nester', 'arguments': {'komut': text}}, meta, **k)

    def close(self):
        self.p.stdin.close()
        try:
            return self.p.wait(20)
        except subprocess.TimeoutExpired:
            self.p.kill()
            return 'kapanmadı'


def text(m):
    return m.get('result', {}).get('content', [{}])[0].get('text', '')


# --- eski dönem
c = Client(target)
r = c.ask('tools/list')
check('el sıkışmadan istek reddedilir', r.get('error', {}).get('code') == -32602, r)
r = c.ask('initialize', {'protocolVersion': '2025-06-18', 'capabilities': {}, 'clientInfo': {'name': 'deneme', 'version': '1'}})
check('initialize istemcinin sürümüyle yanıtlar', r['result']['protocolVersion'] == '2025-06-18' and 'tools' in r['result']['capabilities'] and 'ozet' in r['result']['instructions'], r)
check('dışarıya verilen yönerge ilgisiz sohbetlere karışmaz', 'yok say' in r['result']['instructions'].split('\n')[0] and 'içinden konuşuyor' not in r['result']['instructions'], r)
c.send({'jsonrpc': '2.0', 'method': 'notifications/initialized'})
check('ping', c.ask('ping').get('result') == {}, '')
r = c.ask('tools/list')
tool = r['result']['tools'][0]
check('tek araç', len(r['result']['tools']) == 1 and tool['name'] == 'nester' and tool['inputSchema']['required'] == ['komut'], r)
check('açıklama kesilmeden sığar', len(tool['description']) <= 2048, len(tool['description']))
r = c.call('ozet')
check('ozet', not r['result']['isError'] and 'dosya: ' in text(r) and 'fonksiyon' in text(r), r)
r = c.call('ad main deneme_adi\nkod deneme_adi 1-2\nyok-boyle\nfonksiyonlar deneme')
t = text(r)
check('birkaç komut, hata ötekileri durdurmaz', not r['result']['isError'] and t.count('\n> ') == 3 and 'hata: bilinmeyen komut' in t and t.count('deneme_adi') >= 3, t)
r = c.call('yok-boyle')
check('tek hatalı komut', r['result']['isError'] and 'yardim' in text(r), r)
r = c.call('')
check('boş komut', r['result']['isError'], r)
r = c.call('calistir')
check('izin verilmeden çalıştırılmaz', r['result']['isError'] and '--izin' in text(r), r)
r = c.ask('tools/call', {'name': 'baska', 'arguments': {}})
check('bilinmeyen araç', r.get('error', {}).get('code') == -32602, r)
r = c.ask('yok/boyle')
check('bilinmeyen istek', r.get('error', {}).get('code') == -32601, r)
c.p.stdin.write(b'{bozuk\n')
c.p.stdin.flush()
check('bozuk satır', c.answer(None).get('error', {}).get('code') == -32700)
r = c.call('tip struct Deneme {\n  int a;\n  char* b;\n};\nalanlar Deneme')
check('birkaç satırlık tip bildirimi', not r['result']['isError'] and '+0x8' in text(r) or '+0x4' in text(r), r)
r = c.call('n = 0\nher f: fonksiyonlar()\n  n += 1\n  eğer n == 3\n    kır\n  son\nson\nyaz "n=$n"')
check('döngülü betik', not r['result']['isError'] and text(r) == 'n=3\n', r)
r = c.call('yaz 1\ndöngü\n  yaz yokki\nson')
check('betiğin hatası satırıyla', r['result']['isError'] and text(r) == '1\nhata: satır 3: böyle bir değişken yok: yokki', r)
r = c.call('döngü i = 1..200000\n  yaz "satır $i"\nson')
check('betiğin uzun çıktısı kesilir', len(text(r)) < 17000 and 'satır daha yazılmadı' in text(r), len(text(r)))
r = c.call('x = 1\nkomut("calistir")\nyaz "sonra"')
check('betikten de izinsiz çalıştırılmaz', r['result']['isError'] and '--izin' in text(r) and 'sonra' not in text(r), r)
r = c.call('yaz dosya("C:/Windows/win.ini")')
check('betik dosya okuyamaz', r['result']['isError'] and 'dosya okuyamaz' in text(r), r)
check('betik yardımı', 'döngü' in text(c.call('yardim betik')))
r = c.call('kod deneme_adi')
long = c.call('fonksiyonlar 5000')
check('uzun çıktı kesilir', len(text(long)) < 17000, len(text(long)))
ids = [c.call(x, wait=False) for x in ('ozet', 'bolumler', 'apiler 3', 'ping-degil')]
check('aynı anda gelen istekler', all(c.answer(i) for i in ids))
check('kapanış', c.close() == 0)

# --- yeni dönem
v = 'io.modelcontextprotocol/'
meta = {v + 'protocolVersion': '2026-07-28', v + 'clientCapabilities': {}, v + 'clientInfo': {'name': 'yeni', 'version': '1'}}
c = Client('--sure', '1', '--izin', target)
r = c.ask('server/discover', {}, meta)
check('server/discover', r['result']['supportedVersions'] == ['2026-07-28'] and r['result']['resultType'] == 'complete' and r['result']['_meta'][v + 'serverInfo']['name'] == 'nester', r)
r = c.ask('tools/list', {}, dict(meta, **{v + 'protocolVersion': '1999-01-01'}))
check('bilinmeyen sürüm', r['error']['code'] == -32022 and r['error']['data']['supported'] == ['2026-07-28'], r)
r = c.ask('tools/list', {}, {v + 'protocolVersion': '2026-07-28'})
check('eksik alan', r['error']['code'] == -32602, r)
r = c.ask('tools/list', {}, meta)
check('araç listesi', r['result']['tools'][0]['name'] == 'nester' and r['result']['ttlMs'] > 0, r)
r = c.call('ozet', meta)
for _ in range(60):  # ilk açılış süreyi aşabilir; iş bitmeden ilerlenmez, yoksa sonraki `sonuc` onun çıktısını verir
    if 'İş sürüyor' not in text(r):
        break
    r = c.call('sonuc', meta)
check('ozet', 'dosya: ' in text(r), r)
r = c.call('baslat\nbekle 4\nbitir', dict(meta, progressToken='p1'))
check('süren iş sonraya bırakılır', 'İş sürüyor' in text(r), r)
for _ in range(30):
    r = c.call('sonuc', meta)
    if 'İş sürüyor' not in text(r):
        break
check('sonuc', 'Durdu' in text(r) and 'Program' in text(r), r)
check('süren iş yok', text(c.call('sonuc', meta)) == 'süren iş yok')
i = c.call('calistir 30', meta, wait=False)
time.sleep(0.7)
c.send({'jsonrpc': '2.0', 'method': 'notifications/cancelled', 'params': {'requestId': i, '_meta': meta}})
time.sleep(1.5)
r = c.call('durum', meta)
check('vazgeçilen istek yanıtlanmaz', not any(m.get('id') == i for m in c.other), c.other)
t0 = time.time()
code = c.close()
check('kapanış', code == 0 and time.time() - t0 < 15, code)

print('sonuç:', 'iyi' if not bad else f'{bad} hata')
sys.exit(1 if bad else 0)
