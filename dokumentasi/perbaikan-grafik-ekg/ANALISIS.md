# Analisis & Perbaikan Grafik EKG Dashboard

Sumber: `telehealth-ekg.zip` (versi terbaru). Nomor baris merujuk ke file ASLI di zip.
Patch: `fix-grafik-ekg.patch` (jalankan dari root proyek Laravel: `git apply fix-grafik-ekg.patch`).
File jadi: folder `file-hasil/` (tinggal timpa).

## A. Terbukti dari kode

### 1. Realtime hanya membaca SATU paket terakhir → paket hilang
- `app/Http/Controllers/EkgController.php:127` — `Cache::put(self::CACHE_KEY, $data, ...)` menimpa paket sebelumnya.
- `resources/views/partials/ecg-view.blade.php:603` — browser polling `/api/v1/ekg/latest` tiap 100 ms, dan `busy` (baris 600) melewati tick kalau fetch sebelumnya belum selesai.
- Bukti jaringan: di `qos_rs_metode*.csv` paket datang berpasangan ("Publish Message [...], Publish Message [...]" dalam satu segmen TCP), lalu jeda ±300 ms. Paket ke-1 dari pasangan itu ditimpa paket ke-2 sebelum sempat dipolling. Ditambah RTT lewat Cloudflare > 100 ms, sebagian besar paket tidak pernah sampai ke grafik.

### 2. Estimasi "pace" bikin jendela melar & titik jarang
- `ecg-view.blade.php:223-239` (`HEKG_PACING`) menghitung ms/sampel = jarak antar paket yang DITERIMA ÷ 25. Kalau 2 dari 3 paket hilang: 300 ms ÷ 25 = 12 ms/sampel. `MAX_POINTS = 1500` (baris 496) seharusnya 6 detik, jadi ±18–20 detik. Ini cocok dengan gejala "jendela ~20 detik, titik jarang".
- Sampel dari paket yang berjauhan disambung langsung, sehingga muncul garis lurus antar potongan sinyal dan saringan HP ikut menghasilkan transien.

### 3. Sumbu-X bisa mundur → garis diagonal bolak-balik
- Data live memakai jam estimasi (`xTerakhir + stepMs`), sementara flatline (`pushFlatline`, baris 551-565) memakai jam dinding `Date.now()`. Kalau jam estimasi sudah di depan jam dinding (akibat poin 2), titik flatline ditaruh DI BELAKANG titik terakhir. Chart.js dengan `normalized: true` mengasumsikan x terurut, jadi garisnya menyilang.

### 4. Lead-off (nilai 0) digambar sebagai ≈ −8 mV
- Firmware: `esp32_ascon.ino` → `sampleToQueue = leadOff ? 0 : filtered`.
- Web: nilai 0 tetap masuk `HEKG_FILTER.push()` lalu dikali `HEKG_MV_PER_UNIT` (baris 671). Lompatan 512 → 0 = (0 − 512) × 3300/1023/205 = **−8,06 mV**. Nilai 1023 (ADC mentok atas) = +8,04 mV. Jadi rentang "±8 mV" = seluruh rentang ADC, dan "mentok −8 mV" = sampel 0 (lead-off/putus).
- Hal yang sama terjadi di riwayat awal (baris 249-251).

### 5. Faktor ADC→mV memakai Vref yang salah
- `ecg-view.blade.php:147`: `3300 / 1023 / 205` mengasumsikan ADC ESP32 3,3 V. Padahal A0 dibaca oleh **Arduino Uno** (`uno_ekg_250hz.ino`, `analogRead` tanpa `analogReference` → 5 V). Seharusnya `5000 / 1023 / G`.

### 6. Timestamp di DB saling tumpang-tindih
- `EkgController.php:375-388`: `sampled_at` tiap paket dihitung mundur dari waktu TERIMA server. Dua paket yang tiba selisih ~10 ms akan punya rentang waktu yang hampir sama, sehingga saat diurutkan per waktu bentuknya zig-zag (riwayat/rekap).

### 7. Lain-lain
- Kolom `ekg_samples.value_mv` sebenarnya berisi ADC mentah 0–1023 (bukan mV). Konversi hanya di tampilan.
- `ecg-view` menerima `$pollUrl` (endpoint DB `after_id`, lengkap) tetapi tidak memakainya; grafik live hanya membaca cache.

### 8. Worker di server membuang paket (Queue maxsize=1)
- Worker yang aktif adalah `/home/mtik/worker_ascon.py` di server (bukan versi GitHub). Worker ini POST ke `/api/ekg/ingest` (rute ini ADA di zip, jadi rute sudah cocok).
- `forward_queue = queue.Queue(maxsize=1)`. Di `on_message`, kalau antrean penuh, paket lama dibuang lalu diganti paket terbaru. Artinya setiap paket yang datang saat POST sebelumnya belum selesai DIBUANG. Paket MQTT memang datang berdempetan (2–3 paket sekaligus setelah jeda ±300 ms, terlihat di capture), jadi sampel hilang sudah sejak di worker, sebelum sampai ke Laravel.
- Perbaikan: `worker_ascon_fix.py` memakai antrean FIFO 300 paket tanpa membuang, dikirim berurutan, dan log menampilkan `sampel/paket` serta `dibuang`.

### 9. Firmware di GitHub hanya mengirim 1 sampel per paket
- `firmware/esp32_ekg_ascon/esp32_ekg_ascon.ino:260`: `"raw_ecg":` + `String(valueToSend)`, yaitu satu nilai tiap 100 ms = **10 sampel/detik**, bukan 250. Kalau ESP32 di-flash dengan versi GitHub ini (bukan `kode/esp32_ascon.ino` yang mengirim batch 25), grafik pasti berupa titik jarang yang disambung garis lurus panjang, dan PQRST mustahil terlihat. Gejalanya identik dengan screenshot.

## B. Dugaan (perlu dicek)
1. **Firmware yang ter-flash.** Log worker lama tidak mencetak isi `raw_ecg`. Pakai `worker_ascon_fix.py`: `sampel/paket` harus ±25. Kalau 1, berarti ESP32 masih memakai firmware GitHub (poin 9).
2. **Screenshot vs kode zip beda.** Di zip, sumbu-Y `ecg-view` dikunci −2…+3 mV dan `ekg/live` auto-scale ADC mentah. Kalau screenshot menunjukkan ±8 mV, kemungkinan server masih menjalankan versi lama, atau screenshot dari halaman lain. Mohon sebutkan URL halamannya.
3. **Penguatan Olimex (G = 205)** belum terverifikasi; cek manual/skematik SHIELD-EKG-EMG. Kalau G salah, amplitudo mV akan salah skala, tetapi bentuk gelombangnya tidak berubah.
4. **Buffer ESP32 (30 sampel)**: kalau `loop()` tersendat > 120 ms (OLED, WSS, String), sampel lama digeser dan hilang tanpa penanda. Bisa dicek dari log serial jumlah sampel per publish.
5. **Throttle 1200/menit per IP**: kalau beberapa tab dashboard dibuka dari IP yang sama (polling 10×/detik per tab), bisa kena HTTP 429 → status "Gagal memuat".
6. **Lead-off bergetar**: ambang `amplitude < 20` ADC dengan debounce 50 sampel; sinyal lemah atau elektroda kendur bisa membuat status bolak-balik dalam satu batch.

## C. Isi patch
0. Worker: `worker_ascon_fix.py` (pengganti `/home/mtik/worker_ascon.py`).
1. `EkgController@ingest`: ring buffer 50 paket per perangkat + nomor `seq` monoton (pakai lock).
2. `EkgController@latest`: parameter `after_seq`; respons menyertakan `packets[]` (semua paket setelah seq itu). Field lama tetap ada (kompatibel dengan widget admin & `ekg/live`).
3. `persistPacket`: jam sampel dilanjutkan dari sampel terakhir sesi (+1000/fs ms) dan hanya di-reset kalau melenceng > 1 detik.
4. `ecg-view.blade.php`:
   - menggambar SEMUA paket baru; kalau seq meloncat, garis diputus (celah `null`), tidak disambung;
   - jarak sampel tetap 1000/sampling_rate (4 ms), di-reset ke jam dinding kalau melenceng > 1,5 detik;
   - nilai 0/lead-off ditampilkan sebagai celah, bukan −8 mV, dan saringan di-reset;
   - flatline selalu maju (x monoton) di 0 mV;
   - Vref 5 V (Uno), G dibuat konstanta terpisah;
   - polling 200 ms (ring buffer menahan 5 detik, jadi tidak ada yang hilang).

Simulasi Node (stub Chart.js; paket berdempetan + 1 paket hilang + 1 paket lead-off): x selalu naik, ada celah di paket hilang/lead-off, dan tidak ada nilai −8 mV.
Patch BELUM diuji di Laravel/MySQL asli.

## D. Cara uji di server
0. Ganti worker: backup `/home/mtik/worker_ascon.py`, salin `worker_ascon_fix.py` ke sana, lalu restart. Di log harus muncul `sampel/paket: 25` dan `dibuang: 0`.
1. `git apply fix-grafik-ekg.patch`, lalu `php artisan cache:clear`.
2. Buka DevTools → Network: `/api/v1/ekg/latest?...&after_seq=N` harus mengembalikan `packets` berisi ±2 paket per polling, dengan `seq` berurutan.
3. Penghitung "sampel" di halaman harus naik ±250/detik.
4. Lepas elektroda: grafik harus putus (kosong), bukan turun ke −2/−8 mV.

## E. Revisi v2 (setelah screenshot 2 Des, 18.38)
Patch v1 sudah membuat grafik rapat (pola berulang ±0,75 s ≈ 80 BPM), tetapi masih ada 3 masalah:
1. **R-peak terpotong**: sumbu-Y dikunci −2…+3 mV. Sekarang sumbu-Y otomatis: persentil 0,5–99,5 % dari 6 detik terakhir, dibulatkan ke kotak besar 0,5/1/2/5/10 mV. Melebar seketika, menyempit hanya bila 5 detik berturut-turut jauh lebih kecil.
2. **Potongan datar 0 mV ±0,1–0,2 s**: ini flatline palsu. Flatline menyala bila 400 ms tanpa paket, padahal paket datang berkelompok tiap ±300 ms ditambah jitter. Sekarang memakai *jitter buffer*: sampel diputar dengan tunda 700 ms (25 fps), dan flatline baru muncul setelah 1,5 detik benar-benar tanpa data, dipisah celah dari sinyal asli.
3. **Derau frekuensi tinggi**: tingkat-3 saringan diganti low-pass Butterworth orde-2 40 Hz (dulu rata-rata 12 ms). Notch 50 Hz dan penghapus baseline 0,4 s tetap.
4. **Gain** dipindah ke `config/healthekg.php` → `HEALTHEKG_ECG_GAIN` (default 205). Dengan Vref 5 V dan G = 205, R-peak terbaca > 3 mV, padahal R-peak normal ±0,5–2,5 mV. Ini indikasi kuat penguatan sebenarnya LEBIH BESAR dari 205. Cek manual/skematik Olimex SHIELD-EKG-EMG, lalu isi `.env`.

Simulasi Node (paket datang 3-3 tiap 300 ms + jitter 80 ms, 15 detik): sumbu-X monoton, tidak ada titik flatline maupun celah palsu, jendela 6 s berisi ±1.750 titik (≈250/s).

File: `fix-grafik-ekg-v2-lanjutan.patch` (di atas v1 yang sudah terpasang) atau `fix-grafik-ekg.patch` (lengkap dari zip). File jadi ada di `file-hasil/`.
