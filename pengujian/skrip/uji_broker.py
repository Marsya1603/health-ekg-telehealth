"""
Uji sisi broker untuk TC-01, TC-04, TC-05, TC-07 (bagian hitung), TC-15, TC-16, TC-20.
Jalankan DI SERVER (mtikserver) saat ESP32 menyala dan mengirim data (elektroda terpasang):

    ~/venv/bin/python uji_broker.py --durasi 180 --worker ~/worker_ascon.py

Skrip hanya MENDENGARKAN topik (tidak mengirim apa pun) dan tidak mengganggu worker.
Kunci ASCON dibaca dari file worker, tidak dicetak ke layar.
Simpan seluruh output terminal (screenshot) sebagai bukti Lampiran C.
"""
import argparse, json, re, statistics, time, datetime
from collections import Counter
import ascon
import paho.mqtt.client as mqtt

ap = argparse.ArgumentParser()
ap.add_argument("--host", default="127.0.0.1")
ap.add_argument("--port", type=int, default=1883)
ap.add_argument("--topik", default="telehealth/test")
ap.add_argument("--durasi", type=int, default=180, help="detik (TC-01 minta minimal 180)")
ap.add_argument("--worker", default="/home/mtik/worker_ascon.py")
a = ap.parse_args()

src = open(a.worker, encoding="utf-8").read()
m = re.search(r"ASCON_KEY\s*=\s*bytes\(\[(.*?)\]\)", src, re.S)
KEY = bytes(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", m.group(1)))
assert len(KEY) == 16, "Kunci ASCON tidak ditemukan di file worker"

msgs = []
def on_message(c, u, msg):
    msgs.append((time.time(), msg.payload))

cl = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="UjiBrokerPBL")
cl.on_message = on_message
cl.connect(a.host, a.port, 60)
cl.subscribe(a.topik)
mulai = datetime.datetime.now()
print(f"Mendengarkan '{a.topik}' selama {a.durasi} s ... (mulai {mulai:%Y-%m-%d %H:%M:%S})")
cl.loop_start(); time.sleep(a.durasi); cl.loop_stop()
selesai = datetime.datetime.now()

n = len(msgs)
print(f"\nSelesai {selesai:%Y-%m-%d %H:%M:%S} | pesan diterima: {n}")
if n == 0:
    raise SystemExit("Tidak ada pesan. Pastikan ESP32 menyala dan terhubung.")

nonces, overhead, pt_len, sampel, bad_tag, bad_json, bad_val = [], [], [], [], 0, 0, 0
kunci_field = Counter()
contoh_raw = msgs[0][1][:160]
for t, p in msgs:
    try:
        pkg = json.loads(p)
        nh, ch = pkg["nonce"], pkg["ciphertext"]
        int(nh, 16); int(ch, 16)
    except Exception:
        bad_json += 1; continue
    nonces.append(nh)
    pt = ascon.decrypt(KEY, bytes.fromhex(nh), b"", bytes.fromhex(ch), variant="Ascon-128")
    if pt is None:
        bad_tag += 1; continue
    pt_len.append(len(pt))
    overhead.append(len(nh) // 2 + len(ch) // 2 - len(pt))
    d = json.loads(pt)
    kunci_field.update(d.keys())
    raw = d.get("raw_ecg", [])
    sampel.append(len(raw))
    if any((not isinstance(v, int)) or v < 0 or v > 1023 for v in raw):
        bad_val += 1

dur = msgs[-1][0] - msgs[0][0]
tot_sampel = sum(sampel)
print("\n=== TC-04: paket & isi ===")
print(f"Laju paket          : {n / dur:.2f} paket/s (target 10 ± 1)")
print(f"Sampel per paket    : min {min(sampel)}, maks {max(sampel)}, modus {Counter(sampel).most_common(1)[0][0]} (target 25)")
print(f"Field plaintext     : {dict(kunci_field)}")
print("\n=== TC-01: laju sampel end-to-end ===")
print(f"Laju sampel         : {tot_sampel / dur:.1f} sampel/s selama {dur:.0f} s (target 250 ± 2%)")
print(f"Paket dgn nilai ADC di luar 0–1023 / bukan bilangan bulat: {bad_val}")
print("\n=== TC-05 & TC-16: isi yang terlihat di broker ===")
print(f"Contoh pesan mentah : {contoh_raw!r} ...")
print(f"Format nonce+ciphertext heksadesimal valid: {n - bad_json}/{n}")
print(f"Nonce unik          : {len(set(nonces))}/{len(nonces)} (lulus bila sama)")
print("\n=== TC-15: overhead ASCON-128 (biner) ===")
print(f"Ukuran plaintext    : {min(pt_len)}–{max(pt_len)} byte")
print(f"Overhead per paket  : {sorted(set(overhead))} byte (lulus bila selalu 32)")
print(f"Tag tidak valid     : {bad_tag}")
print("\n=== TC-20: privasi ===")
sensitif = [k for k in kunci_field if re.search(r"nama|name|nik|alamat|address|phone|telp|email", k, re.I)]
print(f"Field identitas pribadi di payload: {sensitif or 'tidak ada'}")
print("\n=== Untuk TC-07 (bandingkan dengan basis data) ===")
print(f"Total sampel dikirim: {tot_sampel}")
print("Jalankan di MySQL (sesuaikan nama database):")
print(f"  SELECT COUNT(*) FROM ekg_samples WHERE created_at BETWEEN '{mulai:%Y-%m-%d %H:%M:%S}' AND '{(selesai + datetime.timedelta(seconds=5)):%Y-%m-%d %H:%M:%S}';")
