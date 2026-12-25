#!/usr/bin/env python3
"""data/guid.txt üretir: Windows SDK'nın kimlik kitaplıklarındaki GUID'ler ve adları.
Kullanım: python tools/guid_uret.py ["C:/Program Files (x86)/Windows Kits/10/Lib/<sürüm>/um/x64"]
Satır: bellekteki 16 baytın onaltılığı, boşluk, ad."""
import glob, os, re, struct, sys

KITAPLIK = 'uuid dxguid strmiids wbemuuid mfuuid wmcodecdspuuid taskschd windowscodecs portabledeviceguids msxml6 msxml2 ksguid sapi propsys netcfgx evr'.split()
AD = re.compile(r'^(IID|CLSID|DIID|LIBID|CATID|GUID|SID|FMTID|FOLDERID|FOLDERTYPEID|BHID|MEDIATYPE|MEDIASUBTYPE|FORMAT|MF|MR|EVENT|DXVA|SPDFID|PIN|TIME|LOOK|D3D|DXGI|KS|WPD|CGID|OLE|VID|TID|APPID|TOID|EP|PARTITION|CODEC|ENCAPIPARAM)\w*$')
SIRA = ['IID_', 'CLSID_', 'DIID_', 'LIBID_', 'CATID_', 'FOLDERID_', 'GUID_']


def uyeler(d):
    p = 8
    while p + 60 <= len(d):
        ad, boy = d[p:p + 16], int(d[p + 48:p + 58])
        yield ad, d[p + 60:p + 60 + boy]
        p += 60 + boy + (boy & 1)


def simgeler(o):
    """Nesne dosyasındaki dış simgeler: (ad, en çok 32 bayt veri)."""
    if len(o) < 20:
        return
    makine, bolum = struct.unpack_from('<HH', o)
    if makine == 0 and bolum == 0xFFFF:  # büyük nesne ya da içe aktarma kaydı
        if len(o) < 56 or struct.unpack_from('<H', o, 4)[0] < 2:
            return
        n, sp, sn = struct.unpack_from('<III', o, 44)
        bas, uzun = 56, 20
    elif makine == 0x8664:
        n, (sp, sn, ek) = bolum, struct.unpack_from('<IIH', o, 8)
        bas, uzun = 20 + ek, 18
    else:
        return
    yer = [struct.unpack_from('<II', o, bas + 40 * i + 16) for i in range(n)]
    metin = sp + sn * uzun
    i = 0
    while i < sn:
        p = sp + i * uzun
        h = o[p:p + 8]
        if h[:4] == b'\0\0\0\0':
            q = metin + struct.unpack_from('<I', h, 4)[0]
            ad = o[q:o.find(b'\0', q)]
        else:
            ad = h.rstrip(b'\0')
        deger, sec = struct.unpack_from('<Ii' if uzun == 20 else '<Ih', o, p + 8)
        sinif, ekler = o[p + uzun - 2], o[p + uzun - 1]
        if sinif == 2 and 0 < sec <= n and yer[sec - 1][1]:
            boy, ptr = yer[sec - 1]
            if deger + 16 <= boy:
                yield ad.decode('latin1'), o[ptr + deger:ptr + min(boy, deger + 32)]
        i += 1 + ekler


def main():
    k = sys.argv[1] if len(sys.argv) > 1 else sorted(glob.glob('C:/Program Files (x86)/Windows Kits/10/Lib/*/um/x64'))[-1]
    bul = {}
    onem = lambda a: (next((i for i, s in enumerate(SIRA) if a.startswith(s)), len(SIRA)), len(a), a)
    for ad in KITAPLIK:
        try:
            d = open(os.path.join(k, ad + '.lib'), 'rb').read()
        except OSError:
            continue
        for _, o in uyeler(d):
            for s, v in simgeler(o):
                if not AD.match(s) or s.startswith('PKEY') or len(v) < 16 or v[:16] == bytes(16):
                    continue
                g = v[:16].hex().upper()
                if g not in bul or onem(s) < onem(bul[g]):
                    bul[g] = s
    y = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'guid.txt')
    with open(y, 'w', encoding='ascii', newline='\n') as f:
        f.writelines(f'{g} {a}\n' for g, a in sorted(bul.items()))
    print(len(bul), 'GUID,', os.path.getsize(y), 'bayt')


if __name__ == '__main__':
    main()
