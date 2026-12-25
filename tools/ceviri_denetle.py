# ayikla/ceviri.h: her anahtar x64dbg'nin kaynağında geçmeli, çevirideki % alanları aynı sırada olmalı, satır sonu korunmalı
import glob, os, re, sys
sys.stdout.reconfigure(encoding='utf-8')
kok = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
kaynak = set()
for f in glob.glob(kok + '/third_party/x64dbg/**/*.cpp', recursive=True) + glob.glob(kok + '/third_party/x64dbg/**/*.h', recursive=True):
    t = open(f, encoding='utf-8', errors='replace').read()
    for m in re.finditer(r'(?:QT_TRANSLATE_NOOP|QT_TRANSLATE_NOOP3)\(\s*"DBG"\s*,\s*((?:"(?:[^"\\]|\\.)*"\s*)+)', t):
        kaynak.add(''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))))
alan = lambda s: re.findall(r'%[-+ #0]*\d*(?:\.\d+)?(?:ll|l|h|z)?[a-zA-Z]', s.replace('%%', ''))
hata, n, gorulen = 0, 0, set()
for m in re.finditer(r'^\s*\{"((?:[^"\\]|\\.)*)", "((?:[^"\\]|\\.)*)"\},$', open(kok + '/ayikla/ceviri.h', encoding='utf-8').read(), re.M):
    a, b = m.groups(); n += 1
    for kotu, ne in ((a not in kaynak, 'kaynakta yok'), (alan(a) != alan(b), 'alanlar farklı'), (a.endswith('\\n') != b.endswith('\\n'), 'satır sonu farklı'), (a in gorulen, 'iki kez')):
        if kotu: hata += 1; print(ne + ':', a, '->', b)
    gorulen.add(a)
print(f'{n} çeviri, x64dbg kaynağında {len(kaynak)} metin, {hata} hata')
sys.exit(1 if hata or not n else 0)
