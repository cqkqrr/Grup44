# Üretici–Tüketici Sistemi ve Kilitlenme Analizi

Sakarya Üniversitesi, Bilgisayar Mühendisliği, 2026–2027 Güz İşletim Sistemleri Dersi Projesi

**Grup 44**

| Numara | Ad Soyad | Şube |
|---|---|---|
| B231210079 | Arda Çakar | 1B |
| B231210303 | Ayşe Aleyna Çelik | 1B |
| B241210015 | Batuhan Bozat | 1B |

C dilinde, pthread ile yazılmış çok iş parçacıklı bir üretici–tüketici sistemi. İş parçacıkları
sınırlı tamponlar üzerinden haberleşir; ayrı bir izleyici iş parçacığı kilitlenmeleri tespit eder,
kullanıcıya gösterir ve istenirse çözer.

## Derleme ve çalıştırma

Gerekenler: GCC ve GNU Make. Windows'ta [w64devkit](https://github.com/skeeto/w64devkit) ile
geliştirildi ve denendi. Linux'ta da (Ubuntu 26.04, GCC 15.2) derlenip test edildi.

```
make                  # bin/prodcons (Windows'ta bin/prodcons.exe)
make run              # ödevdeki örnek yapılandırma (20 s)
make test             # birim ve sistem testleri (~10 s)
make deneyler         # beş deney, sırayla (5 dakika)
make -j5 deneyler     # beş deney, aynı anda (1 dakika)
make ekdeneyler       # Deney 3'ün karşılaştırma koşuları ve boş tampon deneyi
make clean
```

Elle çalıştırma:

```
./bin/prodcons configs/deney3.conf                 # tüm olaylar terminalde
./bin/prodcons configs/deney3.conf -q -l olay.log  # terminalde özet, dosyada tüm olaylar
```

| Seçenek | Anlamı |
|---|---|
| `-q` | Terminalde yalnızca sistem ve kilitlenme olaylarını gösterir |
| `-l dosya` | Tüm olayları dosyaya yazar |
| `-c dosya` | Metrikleri CSV dosyasına ekler |

Çıkış kodu: `0` başarılı, `1` yapılandırma/kaynak hatası, `2` senkronizasyon doğrulaması başarısız.

## Yapılandırma dosyası

```
A[22]      //A tamponunun boyutu
t:20       //çalışma süresi (saniye)
P1>A       //P1 üreticisi A'ya yazar
A>C1       //C1 tüketicisi A'dan okur
B>C3>A     //C3 tüketicisi B'den okur, A'ya yazar
P1:2       //P1'in aralığı (milisaniye)
```

İsteğe bağlı ek ayarlar:

| Ayar | Varsayılan | Anlamı |
|---|---|---|
| `lock:safe` / `lock:nested` | `safe` | Aktaran tüketici tek kilit mi tutar, iki kilidi iç içe mi alır |
| `hold:1` | 1 ms | `nested` kipte iki kilit arasındaki bekleme |
| `recover:on` / `recover:off` | `on` | Kilitlenme bulununca kurban seçilip çözülsün mü |
| `detect:50` | 50 ms | Kilitlenme tarama aralığı |

## Dizin yapısı

```
Grup44/
├── Makefile
├── README.md
├── configs/            deney ve örnek yapılandırmaları
├── src/
│   ├── main.c          program akışı
│   ├── types.h         ortak veri yapıları
│   ├── config.c/.h     yapılandırma ayrıştırıcısı
│   ├── buffer.c/.h     sınırlı tampon
│   ├── sync.c/.h       izlenen mutex ve semafor işlemleri
│   ├── producer.c/.h   üretici iş parçacığı
│   ├── consumer.c/.h   tüketici iş parçacığı
│   ├── deadlock.c/.h   kilitlenme tespiti ve kurtarma
│   ├── metrics.c/.h    metrikler ve doğrulama
│   └── common/         logger ve yardımcı fonksiyonlar
├── tests/              birim ve sistem testleri
├── results/            deneylerin terminal çıktıları ve CSV sonuçları
└── docs/REPORT.pdf     teknik rapor
```
