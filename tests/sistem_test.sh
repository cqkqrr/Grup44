#!/bin/sh
# sistem_test.sh - Programı kısa yapılandırmalarla uçtan uca sınar.
# Program, öğe sayısı/toplamı tutmazsa veya karşılıklı dışlama bozulursa
# 2 koduyla çıkar; bu yüzden her koşu aynı zamanda bir doğruluk testidir.
# Birbirinden bağımsız koşular aynı anda çalıştırılır.
APP=$1
OUT=build/tests
mkdir -p "$OUT"
fail=0

run() { # ad, yapılandırma
    "$APP" "$2" -q > "$OUT/$1.txt" 2>&1
    echo $? > "$OUT/$1.kod"
}

result() { # açıklama, koşul sonucu
    if [ "$2" -eq 0 ]; then echo "  [GEÇTİ] $1"; else echo "  [KALDI] $1"; fail=1; fi
}

echo "Sistem testleri (yaklaşık 10 s):"
run stres tests/configs/stres.conf &
run kilit tests/configs/kilit.conf &
run dolu tests/configs/dolu_dongu.conf &
run notepad tests/configs/notepad.conf &
run cift tests/configs/cift_kilit.conf &
wait

for t in stres kilit dolu notepad cift; do
    [ "$(cat "$OUT/$t.kod")" = 0 ]
    result "$t: temiz çıkış ve senkronizasyon doğrulaması" $?
done
grep -q "Tespit edilen kilitlenme  : 0 " "$OUT/stres.txt"
result "stres: güvenli kipte yanlış kilitlenme alarmı yok" $?
grep -q "KİLİTLENME #2" "$OUT/kilit.txt"
result "kilit: kilitlenme bulunur, çözülür ve sistem devam eder" $?
grep -q "KİLİTLENME #1" "$OUT/dolu.txt"
result "dolu: tampon kapasitesi kaynaklı kilitlenme bulunur" $?

grep -q "Tespit edilen kilitlenme  : 2 " "$OUT/cift.txt"
result "cift: aynı anda var olan iki bağımsız kilitlenme de birer kez raporlanır" $?

"$APP" yok.conf > /dev/null 2>&1
[ $? -eq 1 ]
result "olmayan dosyada hata kodu 1" $?

[ $fail -eq 0 ] && echo "Tüm sistem testleri geçti"
exit $fail
