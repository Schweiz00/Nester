# Ghidra'nın işlemci tanımlarını (.slaspec) derleyip data\islemci altına koyar.
# Kullanım: islemci_derle.py <sleighc.exe> <Ghidra\Processors klasörü> <çıktı klasörü> [İŞLEMCİ ...]
# İşlemci yazılmazsa yalnız x86 derlenir: Neşter yalnız Windows programlarını açıyor. "hepsi" 178 dilin tamamını derler.
# Tanımlar yalnız Ghidra'nın yeni sürümüne geçerken yeniden derlenir; sonuç projede durur.
import os, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

ATLA = {'Toy', 'DATA'}  # Ghidra'nın kendi testleri için

def main():
    arac, kaynak, hedef = (os.path.abspath(a) for a in sys.argv[1:4])
    istenen = set(sys.argv[4:]) or {'x86'}
    t0 = time.time()
    gecici = tempfile.mkdtemp(prefix='islemci_')  # araç yalnız ASCII yolları açabiliyor
    exe = shutil.copy(arac, os.path.join(gecici, 'sleighc.exe'))
    isler, diller = [], 0
    os.makedirs(hedef, exist_ok=True)
    for p in sorted(os.listdir(kaynak)):
        d = os.path.join(kaynak, p, 'data', 'languages')
        if p in ATLA or not os.path.isdir(d) or ('hepsi' not in istenen and p not in istenen):
            continue
        w = os.path.join(gecici, p, 'data', 'languages')
        shutil.copytree(d, w)
        gerek = set()
        for f in os.listdir(d):
            if not f.endswith('.ldefs'):
                continue
            t = open(os.path.join(d, f), encoding='utf-8', errors='replace').read()
            t = re.sub(r'<!--.*?-->', '', t, flags=re.S)
            diller += len(re.findall(r'<language\b', t))
            gerek.add(f)
            gerek |= set(re.findall(r'(?:slafile|processorspec|spec)="([^"]+)"', t))
        isler += [(p, w, f) for f in sorted(gerek)]

    def yap(i):
        p, w, f = i
        cikti = os.path.join(w, f)
        if f.endswith('.sla'):
            if not os.path.exists(cikti[:-4] + '.slaspec'):
                return f'{p}/{f}: tanımı yok'
            r = subprocess.run([exe, f[:-4] + '.slaspec', f], cwd=w, capture_output=True, text=True, errors='replace')
            if r.returncode or not os.path.exists(cikti):
                return f'{p}/{f}: {(r.stdout + r.stderr).strip()[-300:]}'
        elif not os.path.exists(cikti):
            return f'{p}/{f}: yok'
        os.makedirs(os.path.join(hedef, p), exist_ok=True)
        shutil.copyfile(cikti, os.path.join(hedef, p, f))

    with ThreadPoolExecutor(os.cpu_count()) as h:
        hata = [x for x in h.map(yap, sorted(isler, key=lambda i: not i[2].endswith('.sla'))) if x]
    shutil.rmtree(gecici, ignore_errors=True)
    boy = sum(os.path.getsize(os.path.join(a, f)) for a, _, fs in os.walk(hedef) for f in fs)
    print(f'{len(isler)} dosya, {diller} dil, {boy / 1e6:.1f} MB, {time.time() - t0:.0f} sn')
    for x in hata:
        print('HATA', x)
    return 1 if hata else 0

sys.exit(main())
