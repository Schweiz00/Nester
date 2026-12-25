# Betik dilinin denemesi: python betik_test.py nester-cli.exe [incelenecek dosya]
import subprocess, sys, tempfile, os
cli = sys.argv[1]
dosya = sys.argv[2] if len(sys.argv) > 2 else r'C:\Windows\System32\where.exe'

# betik, beklenen çıktı ('HATA: ' ile başlayan son satır betiği durduran hatadır)
DENEMELER = [
    ('x = 5\ny = x * 2 + 1\nyaz "x=$x y=$(y + 1)", y', 'x=5 y=12 11'),
    ('x = 5\neğer x == 4\nyaz "dört"\ndeğilse eğer x == 5\nyaz "beş"\ndeğilse\nyaz "yok"\nson', 'beş'),
    ('x = 1\neger x != 1\nyaz 1\ndegilse\nyaz 2\nson', '2'),
    ('döngü i = 1..5\neğer i == 2\natla\nson\neğer i == 4\nkır\nson\nyaz i\nson', '1\n3'),
    ('döngü i = 3..1\nyaz i\nson', '3\n2\n1'),
    ('döngü 2\nyaz "a"\nson', 'a\na'),
    ('n = 0\ndöngü\nn += 1\neğer n >= 1000\nkır\nson\nson\nyaz n', '1000'),
    ('n = 0\niken n < 3\nn += 1\nson\nyaz n', '3'),
    ('her c: ["p", 7]\nyaz c\nson', 'p\n7'),
    ('işlev fakt(n)\neğer n < 2\ndön 1\nson\ndön n * fakt(n - 1)\nson\nyaz fakt(10)', '3628800'),
    ('x = 1\nişlev f(a)\nyerel = a\nx = 9\nson\nf(3)\nyaz x', '9'),
    ('l = [3, 1, 2]\nl += 9\nl[0] = 7\nl[-1] -= 1\nyaz l, uzunluk(l), sirala(l), ters(l)', '[7, 1, 2, 8] 4 [1, 2, 7, 8] [8, 2, 1, 7]'),
    ('a = [1]\nb = a + 2\nyaz a, b', '[1] [1, 2]'),
    ('yaz 9 içinde [9], "er" içinde "merhaba", 5 icinde [1]', '1 1 0'),
    ('yaz parca("merhaba", 1, 3), parca("merhaba", -2), bol("a,b,c", ","), birlestir(["x", "y"], "-")', 'er ba [a, b, c] x-y'),
    (r'yaz bul("ad=42;", "ad=(\d+)"), hepsi("a1b22c", "\d+"), degistir("aXbX", "X", "--")', '[42] [1, 22] a--b--'),
    ('yaz onalti(255, 4), sayi("0x10"), sayi("-3"), 0xFF & 0x0F, 1 << 4, 256 >> 2, 7 % 3, -7 / 2, ~0, 5 ^ 1', '00FF 16 -3 15 16 64 1 -3 -1 4'),
    ('yaz değil 0, doğru, yanlış, "a" < "b", 0 veya 3, 1 ve 0, 2 + 3 * 4, (2 + 3) * 4', '1 1 0 1 3 0 14 20'),
    ("x = 1\nyaz 'tek $x', \"$$x \\$x\", \"satır\\tsekme\"", 'tek $x $x $x satır\tsekme'),
    ('yaz enaz(2, 3), encok(2, 3), kucuk("ABC"), satirlar("a\\nb")', '2 3 abc [a, b]'),
    ('yaz uzunluk(fonksiyonlar()) > 3, uzunluk(fonksiyonlar("hepsi")) >= uzunluk(fonksiyonlar())', '1 1'),
    ('f = fonksiyonlar()[0]\nad $f benim_$(1 + 1)\nyaz ad(f), adres("benim_2") == f', 'benim_2 1'),
    ('f = fonksiyonlar()[0]\nk = komutlar(f)\nyaz k[0] == f, sonraki(k[0]) == k[1], uzunluk(satir(k[0])) > 2, boy(f) > 0, oku(f, 1) == sayi("0x" + baytlar(f, 1))', '1 1 1 1 1'),
    ('yaz oldu("ad yokboyle abc"), hata()', '0 bulunamadı: yokboyle'),
    ('yaz calisiyor(), durdu()', '0 0'),
    ('yaz degerler', '[bir, iki üç]'),
    ('yaz 1\nçıkış 3\nyaz 2', '1'),
    ('# yalnız açıklama\n> yaz 1', '1'),
    # hatalar
    ('yaz 1\nyaz yokki', '1\nHATA: satır 2: böyle bir değişken yok: yokki'),
    ('eğer 1\nyaz 1', "HATA: satır 1: bloğun 'son' satırı yok"),
    ('yaz 1\nson', "HATA: satır 2: fazladan 'son'"),
    ('yaz 5 / 0', 'HATA: satır 1: sıfıra bölme'),
    ('yaz (1 + 2', "HATA: satır 1: ')' bekleniyordu"),
    ('yaz 1F', 'HATA: satır 1: onaltılı sayının başına 0x yazılır: 0x1F'),
    ('yaz "abc', 'HATA: satır 1: tırnak kapanmıyor'),
    ('l = [1]\nyaz l[1]', 'HATA: satır 2: sıra 1 yok, 1 öge var'),
    ('kır', "HATA: satır 1: 'kır' ve 'atla' yalnız döngüde kullanılır"),
    ('işlev f()\ndön f()\nson\nf()', 'HATA: satır 2: işlev çok derine indi'),
    ('yaz yoki(1)', 'HATA: satır 1: böyle bir işlev yok: yoki (yardim betik)'),
    ('yaz bul("a", "(")', 'HATA: satır 1: düzenli ifade anlaşılmadı'),
    ('yaz oku("yokboyle", 4)', 'HATA: satır 1: bulunamadı: yokboyle'),
]
KODLAR = {'çıkış 3': 3}


def kos(ab, kac=0):
    b, beklenen = ab
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'b.txt')
        open(p, 'w', encoding='utf-8', newline='').write(b)
        r = subprocess.run([cli, dosya, 'betik', p, 'bir', 'iki üç'], capture_output=True, timeout=60)
    # ilk üç satır dosyanın kimliği
    cikti = '\n'.join(r.stdout.decode('utf-8', 'replace').replace('\r', '').split('\n')[3:]).strip('\n')
    kod = next((v for k, v in KODLAR.items() if k in b), 1 if 'HATA: ' in beklenen else 0)
    return cikti == beklenen and r.returncode == kod, f'{b!r}\n  beklenen {beklenen!r}\n  gelen    {cikti!r} kod {r.returncode}'


from concurrent.futures import ThreadPoolExecutor
with ThreadPoolExecutor(6) as ex:
    sonuc = list(ex.map(kos, DENEMELER))
for ok, s in sonuc:
    if not ok: print(s)
kotu = sum(not ok for ok, _ in sonuc)
print(f'betik: {len(sonuc)} deneme, {kotu} hatalı')
sys.exit(bool(kotu))
