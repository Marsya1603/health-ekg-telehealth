# Panduan Menjalankan Uji Statistik QoS di RStudio

Skrip: `uji_statistik_qos.R` (folder `analisis-statistik/`). Cukup **base R**, jadi nggak perlu install package apa pun. Sudah dites jalan tanpa error di R 4.3 untuk keempat sesi.

---

## 1. Siapkan folder

Unduh folder `data-qos/` dan `analisis-statistik/` dari folder proyek, susunannya **persis** seperti ini (metode 1 = Plaintext, 2 = WSS, 3 = WSS+ASCON) dalam satu folder (misalnya `D:/PBL 2026/Projek PBL Telehealth`):

```
Projek PBL Telehealth/
├── data-qos/
│   ├── qos1-rumah/             ← QoS 1 (rumah, 00.00)
│   │   ├── qos1_rumah_metode1.csv
│   │   ├── qos1_rumah_metode2.csv
│   │   └── qos1_rumah_metode3.csv
│   ├── qos2-riset/             ← QoS 2 (ruang riset, 14.00)
│   │   ├── qos2_riset_metode1.csv
│   │   ├── qos2_riset_metode2.csv
│   │   └── qos2_riset_metode3.csv
│   ├── qos3-perpus/            ← QoS 3 (perpustakaan, 16.00)
│   │   ├── qos3_perpus_metode1.csv
│   │   ├── qos3_perpus_metode2.csv
│   │   └── qos3_perpus_metode3.csv
│   └── qos4-poli/              ← QoS 4 (poliklinik, 13.00)
│       ├── qos4_poli_metode1.csv
│       ├── qos4_poli_metode2.csv
│       └── qos4_poli_metode3.csv
└── analisis-statistik/
    └── uji_statistik_qos.R
```

> CSV QoS 1 dan QoS 2 yang sudah ada kolom olahan Excel (variasi delay, dll.) tetap aman, skrip hanya membaca 7 kolom pertama ekspor Wireshark.

## 2. Buka di RStudio

1. Buka RStudio → **File → Open File…** → pilih `analisis-statistik/uji_statistik_qos.R`.
2. Di baris paling atas bagian **PENGATURAN**, ganti path folder:
   ```r
   FOLDER_PROYEK <- "D:/PBL 2026/Projek PBL Telehealth"
   ```
   Penting: pakai garis miring biasa `/`, bukan `\`. Kalau mau pakai backslash, harus dobel (`D:\\PBL 2026\\...`).
   Cara cepat dapat path-nya: di Windows Explorer klik kanan folder → *Copy as path*, tempel, lalu ganti `\` jadi `/`.
3. Simpan (**Ctrl+S**).

## 3. Jalankan

Klik tombol **Source** di kanan atas editor (atau **Ctrl+Shift+S**). Prosesnya ±10–30 detik karena ada sekitar 60 ribu frame.

Kalau mau jalan baris per baris buat belajar alurnya, blok semua lalu **Ctrl+Enter**.

## 4. Baca hasilnya

Di **Console** akan muncul tiga bagian:

1. **Tabel deskriptif per sesi** – jumlah frame, durasi, delay, jitter, throughput. Angka QoS 1 dan QoS 2 sama persis dengan Tabel 3.3 di Excel/laporan, jadi cara hitungnya sudah konsisten.
2. **RINGKASAN P-VALUE** – satu baris per sesi × parameter.
3. **POST-HOC** – perbandingan pasangan metode (Plaintext vs WSS, Plaintext vs WSS+ASCON, WSS vs WSS+ASCON).

File yang tersimpan di `analisis-statistik/output/`:

| File | Isi |
|---|---|
| `1_deskriptif_qos.csv` | Rata-rata delay, jitter, throughput per sesi & metode (bahan tabel BAB IV) |
| `2_ringkasan_uji_statistik.csv` | Lengkap: p normalitas tiap metode, p Levene, p ANOVA + eta², p Welch, p Kruskal-Wallis + epsilon², uji yang dipakai |
| `3_posthoc.csv` | p-value post-hoc per pasangan |
| `4_tabel_pvalue_laporan.csv` | Versi ringkas untuk ditempel ke laporan |
| `boxplot_QoS_*.png` | Boxplot 3 parameter per sesi (titik merah = rata-rata, outlier disembunyikan supaya kotak terbaca) |

Buka CSV pakai Excel. Kalau angka jadi berantakan karena setelan regional Indonesia, pakai **Data → From Text/CSV** dan pilih pemisah koma.

## 5. Cara skrip menghitung (biar bisa dijelaskan saat sidang)

Rekaman Wireshark diekspor dengan kolom **Time = delta time displayed** (selisih waktu dengan frame sebelumnya).

| Parameter | Data per observasi | Rata-rata (sama dengan Excel) |
|---|---|---|
| Delay | delta time tiap frame × 1000 (ms), frame pertama dibuang | mean delta |
| Jitter | \|delay_i − delay_(i−1)\| (ms), sama dengan kolom “variasi delay” di Excel | mean variasi delay |
| Throughput | total byte tiap 1 detik × 8 / 1000 (kbps), detik terakhir yang tidak penuh dibuang | total byte × 8 / durasi |

Alur keputusan uji (α = 0,05):

1. **Normalitas** tiap metode: Shapiro-Wilk kalau n ≤ 5000, Kolmogorov-Smirnov kalau n > 5000 (Shapiro di R maksimal 5000 data).
2. **Homogenitas varians**: Levene (median-centered, sama dengan default `car::leveneTest`).
3. **Uji utama**:
   - normal & homogen → **One-Way ANOVA** → post-hoc **Tukey HSD**
   - normal tapi tidak homogen → **Welch ANOVA** → pairwise t Bonferroni
   - tidak normal → **Kruskal-Wallis** → **pairwise Wilcoxon Bonferroni**
4. Nilai p ANOVA klasik tetap dicetak sebagai pembanding, karena BAB III menyebut One-Way ANOVA.

## 6. Hasil yang keluar sekarang (untuk gambaran)

- **Semua data tidak normal dan variansnya tidak homogen**, jadi skrip otomatis memakai **Kruskal-Wallis**. ANOVA juga tetap signifikan, jadi kesimpulannya sama.
- Di **keempat sesi**, delay, jitter, dan throughput **berbeda signifikan** antar-metode (p < 0,001).
- Post-hoc yang **tidak** signifikan:
  - QoS 2, throughput: Plaintext vs WSS (p = 1,00)
  - QoS 4, jitter: Plaintext vs WSS (p = 0,92); Plaintext vs WSS+ASCON hanya signifikan tipis (p = 0,029)
- Selebihnya semua pasangan signifikan (p < 0,001). Jadi WSS+ASCON vs WSS **selalu** berbeda signifikan. Arahnya: di QoS 2, 3, dan 4 delay & jitter rata-rata WSS+ASCON **lebih rendah** dari WSS, sedangkan di QoS 1 sedikit **lebih tinggi** (17,12 vs 13,34 ms). Artinya ASCON tidak konsisten menambah delay; perbedaan lebih dipengaruhi kondisi jaringan saat rekaman.

Catatan penting untuk pembahasan BAB V:

- Jumlah data per metode ribuan frame, jadi selisih kecil pun gampang jadi “signifikan”. Lihat juga **ukuran efek** (kolom `epsilon2_KW` / `eta2_ANOVA` di file 2). Untuk throughput efeknya besar (ε² 0,62–0,85), sedangkan untuk delay/jitter umumnya kecil sampai sedang (ε² 0,005–0,24).
- Delay di sini adalah **inter-arrival time** antarframe di titik capture, bukan delay satu arah ESP32 → server (sama seperti keterbatasan yang sudah ditulis di BAB III).
- Rekaman WSS/WSS+ASCON bisa ikut memuat trafik TLS lain lewat IP Cloudflare yang sama, jadi jumlah frame dan throughput metode 2 dan 3 tidak sepenuhnya “apple to apple” dengan plaintext.

## 7. Error yang sering muncul

| Pesan | Solusi |
|---|---|
| `File tidak ditemukan: ...` | Cek `FOLDER_PROYEK` dan susunan folder di langkah 1 (huruf besar/kecil nama folder dan file). |
| `'\P' is an unrecognized escape` | Path pakai `\`. Ganti jadi `/`. |
| Boxplot tidak muncul di panel Plots | Memang sengaja langsung disimpan jadi PNG di folder `output/`. |
| Mau ganti α atau lebar bin throughput | Ubah `ALPHA` / `BIN_THROUGHPUT_DETIK` di bagian PENGATURAN. |
