# HealthEKG Telehealth

Aplikasi web pemantauan **Elektrokardiogram (EKG) jarak jauh berbasis IoT**
sesuai PRD: ESP32 + Olimex SHIELD-EKG-EMG → MQTT over TCP/IP → Worker Python
(ASCON-128) → MySQL → Dashboard Laravel.

**Bahasa antarmuka:** Indonesia · **Deployment:** server fisik Ubuntu ·
**Framework:** Laravel 12 (PHP 8.2+) ·
**Prinsip:**
keadaan kosong ditampilkan apa adanya.

## Tiga Role

| Role | Fokus | Menu utama |
|------|-------|-----------|
| Admin Puskesmas | Administrasi | Dashboard, pasien, dokter, pengguna, perangkat, sesi, riwayat EKG, laporan |
| Dokter | Pemantauan klinis | Dashboard, pasien saya, monitoring EKG live, riwayat, catatan |
| Pasien | Informasi mandiri | Dashboard, EKG saya, riwayat, info perangkat |


Hak akses diterapkan di **backend** (middleware role + filter query per
controller), bukan sekadar menyembunyikan menu. Semua tindakan sensitif
tercatat pada audit log.

## Keamanan

- Autentikasi sesi Laravel; password hash; rate limit login; CSRF; wajib ganti
  password awal.
- ASCON-128 (authenticated encryption) pada payload EKG: verifikasi tag sebelum
  data dipakai, deteksi pemakaian ulang nonce, kunci hanya di worker/perangkat.
- Kredensial broker tidak pernah masuk aplikasi web/frontend/log.
- Network Engineer hanya melihat metadata teknis, bukan isi data kesehatan.

## Struktur Proyek

```
health-ekg-telehealth/
├── app/                # Models, Controllers (4 role), Middleware, Services, Commands
├── bootstrap/          # Bootstrap Laravel 12
├── config/             # app, database, healthekg (khusus aplikasi)
├── database/migrations # 17 migration (additive, aman dijalankan)
├── docs/               # INSTALL.md (langkah migrate), API.md, TESTING.md, PAYLOAD-FORMAT.md
├── public/assets/      # CSS, JS, Chart.js (lokal, tanpa CDN)
├── resources/views     # Blade: layouts, komponen, 4 modul role
├── routes/             # web.php, console.php (scheduler)
└── worker/             # mqtt_worker.py (MQTT+ASCON), ascon_tool.py (uji), README
```

## Mulai Cepat

Panduan lengkap (instalasi, migrate, akun awal, worker, broker, produksi):

```bash
docs/INSTALL.md        # ← mulai dari sini
```

Ringkas:

```bash
composer install
cp .env.example .env && php artisan key:generate   # isi DB di .env
php artisan migrate                                # MIGRASI database
php artisan app:create-admin                       # akun admin pertama
php artisan serve                                  # jalankan web
```

Lalu (opsional saat uji): scheduler + Mosquitto + worker Python
(`worker/README.md`).

## Dokumentasi

| Dokumen | Isi |
|---------|-----|
| `docs/INSTALL.md` | Langkah instalasi & migrasi lengkap + troubleshooting |
| `docs/API.md` | Endpoint JSON & model keamanan API |
| `docs/PAYLOAD-FORMAT.md` | Kontrak frame MQTT + ASCON-128 untuk firmware ESP32 |
| `docs/TESTING.md` | Test otomatis + checklist uji manual end-to-end |
| `worker/README.md` | Worker Python, systemd, uji pipeline |

## Catatan Transparansi

- BPM/diagnosis otomatis **belum** diimplementasikan (tidak ditampilkan nilai buatan).
- Header MQTT/TCP/IP/TLS tidak diukur di server — observasi lapisan itu
  memerlukan Wireshark di jaringan perangkat; ukuran lapisan aplikasi terukur penuh.
- Real-time memakai polling API (sesuai opsi PRD); WebSocket dapat ditambah nanti.

# Telehealth EKG

**Sistem Telehealth EKG Berbasis Sensor Olimex Menggunakan Algoritma Kriptografi Ringan ASCON-128**

Proyek ini bertujuan membangun sistem pemantauan aktivitas jantung secara jarak jauh menggunakan sensor EKG Olimex dan ESP32. Data EKG dikirimkan ke server untuk diproses, disimpan, dan ditampilkan melalui dashboard web secara real-time.

## Teknologi
- Olimex SHIELD-EKG-EMG
- ESP32
- MQTT / TCP/IP
- Laravel REST API
- MySQL
- Ubuntu Server, Nginx
- ASCON-128
- Cloudflare Tunnel

## Tim dan Pembagian Tugas

| Nama Anggota | Domain Utama | Rincian Tanggung Jawab (Scope) |
|---|---|---|
| Doni Alamsyah | Monitoring & Data Acquisition (Pemantauan & Akuisisi) | Bertanggung jawab pada akuisisi sinyal EKG menggunakan sensor Olimex dan ESP32, serta pengembangan Dashboard Web Telehealth (UI/UX) agar dokter dapat memantau grafik EKG dan BPM secara real-time. |
| Muhammad Marsya Nazmul Hakim | System Architecture & Infrastructure (Arsitektur & Infrastruktur) | Bertanggung jawab pada perancangan topologi jaringan Edge-to-Cloud, penyediaan Virtual Private Server (VPS), pembuatan REST API menggunakan Laravel, dan manajemen database MySQL untuk rekam medis historis. |
| Rafi Zinedine Rahman | Network Security & QoS Analysis (Keamanan & Analisis Performa) | Bertanggung jawab pada konfigurasi MQTT Broker, implementasi enkripsi jalur transmisi (MQTTS) dan eksperimen Payload (E2EE), serta analisis Quality of Service (Delay, Packet Loss, dan Overhead) menggunakan Wireshark. |

## Dokumentasi

Repository ini berisi dokumentasi konfigurasi server, deployment Laravel, pengelolaan database, REST API, monitoring, dan infrastruktur sistem Telehealth EKG.

## Repository

Dikembangkan sebagai proyek akademik mahasiswa Politeknik Negeri Jakarta.

