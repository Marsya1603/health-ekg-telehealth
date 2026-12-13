"""
Uji TC-17 (integritas & autentikasi). Jalankan DI SERVER saat worker aktif:

    ~/venv/bin/python uji_tamper.py --worker ~/worker_ascon.py

Skrip mengambil satu paket asli dari broker lalu mengirim 3 x 10 paket uji ke topik yang sama:
  A. ciphertext diubah 1 bit         -> worker harus menolak (tag tidak valid)
  B. dienkripsi dengan kunci acak    -> worker harus menolak (tag tidak valid)
  C. kunci benar, device_code palsu  -> backend harus menolak (bukan perangkat terdaftar)
Sambil menjalankan, buka log worker:  tail -f /tmp/worker_ascon.log
Bukti: screenshot log worker + hasil query di akhir.
Catatan: paket C akan sampai ke backend; jika backend MENERIMANYA, catat sebagai temuan (Fail) di laporan.
"""
import argparse, json, os, re, time, datetime
import ascon
import paho.mqtt.client as mqtt

ap = argparse.ArgumentParser()
ap.add_argument("--host", default="127.0.0.1")
ap.add_argument("--port", type=int, default=1883)
ap.add_argument("--topik", default="telehealth/test")
ap.add_argument("--worker", default="/home/mtik/worker_ascon.py")
ap.add_argument("--jumlah", type=int, default=10)
a = ap.parse_args()

src = open(a.worker, encoding="utf-8").read()
m = re.search(r"ASCON_KEY\s*=\s*bytes\(\[(.*?)\]\)", src, re.S)
KEY = bytes(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", m.group(1)))

asli = {}
def on_message(c, u, msg):
    if not asli:
        asli["p"] = json.loads(msg.payload)
cl = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="UjiTamperPBL")
cl.on_message = on_message
cl.connect(a.host, a.port, 60); cl.subscribe(a.topik); cl.loop_start()
for _ in range(100):
    if asli: break
    time.sleep(0.1)
cl.unsubscribe(a.topik)
if not asli:
    raise SystemExit("Tidak ada paket asli. Nyalakan ESP32 dulu.")
nonce = bytes.fromhex(asli["p"]["nonce"]); ct = bytes.fromhex(asli["p"]["ciphertext"])
pt = ascon.decrypt(KEY, nonce, b"", ct, variant="Ascon-128")
data = json.loads(pt)

def kirim(label, buat):
    for _ in range(a.jumlah):
        n, c = buat()
        cl.publish(a.topik, json.dumps({"nonce": n.hex(), "ciphertext": c.hex()}))
        time.sleep(0.1)
    print(f"[{datetime.datetime.now():%H:%M:%S}] {label}: {a.jumlah} paket dikirim")

def a_flip():
    n = os.urandom(16); c = bytearray(ascon.encrypt(KEY, n, b"", pt, variant="Ascon-128"))
    c[len(c) // 2] ^= 0x01
    return n, bytes(c)
def b_kunci_salah():
    n = os.urandom(16)
    return n, ascon.encrypt(os.urandom(16), n, b"", pt, variant="Ascon-128")
def c_device_palsu():
    d = dict(data); d["device_code"] = "DEV-TIDAKTERDAFTAR"
    n = os.urandom(16)
    return n, ascon.encrypt(KEY, n, b"", json.dumps(d, separators=(",", ":")).encode(), variant="Ascon-128")

input("\nPaket asli sudah didapat. MATIKAN ESP32 sekarang (agar paket uji tidak tergabung dengan data asli di worker), lalu tekan Enter...")
mulai = datetime.datetime.now()
kirim("A. ciphertext diubah 1 bit", a_flip)
kirim("B. kunci salah", b_kunci_salah)
kirim("C. device_code tidak terdaftar", c_device_palsu)
time.sleep(2); cl.loop_stop()
print("\nCek log worker: A dan B harus muncul '[ERROR] Tag Autentikasi ASCON-128 tidak valid!' (20 kali);")
print("C harus muncul '[API DITOLAK] HTTP 422: ... perangkat tidak terdaftar: DEV-TIDAKTERDAFTAR'.")
print("Lulus TC-17 bila ketiganya ditolak dan tidak ada data baru tersimpan pada waktu uji.")
print(f"  -- waktu uji: {mulai:%Y-%m-%d %H:%M:%S}")
