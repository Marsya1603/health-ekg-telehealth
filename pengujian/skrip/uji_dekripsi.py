"""Ukur waktu enkripsi & dekripsi ASCON-128 di server (library yang sama dengan worker).
Jalankan: ~/venv/bin/python /tmp/uji_dekripsi.py
"""
import os, time, statistics, json, ascon

KEY = os.urandom(16)
ITER, WARMUP = 1000, 50
# payload mirip paket asli: 25 sampel, ±188 byte
pt = json.dumps({"device_code": "DEV-XXXXXXXX", "raw_ecg": [512 + i for i in range(25)],
                 "bpm": 75, "sampling_rate": 250, "lead_off": False}, separators=(",", ":")).encode()
pt = pt.ljust(188, b" ")

def ukur(fn):
    for _ in range(WARMUP): fn()
    t = []
    for _ in range(ITER):
        a = time.perf_counter_ns(); fn(); t.append((time.perf_counter_ns() - a) / 1000)
    return statistics.mean(t), statistics.median(t), min(t), max(t), statistics.stdev(t)

nonce = os.urandom(16)
ct = ascon.encrypt(KEY, nonce, b"", pt, variant="Ascon-128")
assert ascon.decrypt(KEY, nonce, b"", ct, variant="Ascon-128") == pt
enc = ukur(lambda: ascon.encrypt(KEY, nonce, b"", pt, variant="Ascon-128"))
dec = ukur(lambda: ascon.decrypt(KEY, nonce, b"", ct, variant="Ascon-128"))
print(f"Payload {len(pt)} B, {ITER} iterasi (+{WARMUP} warmup), pustaka Python 'ascon'")
print(f"{'':10}{'rata2':>10}{'median':>10}{'min':>10}{'maks':>10}{'SD':>10}  (µs)")
for n, r in (("Enkripsi", enc), ("Dekripsi", dec)):
    print(f"{n:10}" + "".join(f"{x:10.1f}" for x in r))
print(f"Dekripsi rata2 = {dec[0]/1000:.2f} ms per paket; beban 10 paket/s = {dec[0]*10/1e6*100:.2f}% waktu CPU satu core")
