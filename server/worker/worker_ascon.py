import json
import queue
import threading
import time
import ascon
import requests
import paho.mqtt.client as mqtt

# ==================================================
# Worker ASCON-128 -> Laravel (versi perbaikan grafik)
# Perubahan dari /home/mtik/worker_ascon.py:
#  1. Antrean TIDAK lagi membuang paket (dulu Queue(maxsize=1) + buang
#     paket lama -> sampel hilang setiap kali POST belum selesai saat
#     paket berikutnya datang). Sekarang FIFO berurutan, kapasitas 300
#     paket (~30 detik); paket baru hanya dibuang bila Laravel macet
#     total, dan jumlahnya dicatat di log.
#  2. Log menampilkan jumlah sampel per paket (harus ~25) + paket dibuang,
#     untuk memastikan firmware batch yang ter-flash.
#  3. Bila antrean menumpuk, s.d. 10 paket digabung jadi 1 POST (raw_ecg
#     disambung urut) supaya worker mengejar laju paket ESP32.
# ==================================================

MQTT_BROKER = "127.0.0.1"
MQTT_PORT = 1883
MQTT_TOPIC = "telehealth/test"

API_CANDIDATES = [
    "http://127.0.0.1:8080",
    "http://127.0.0.1",
    "http://127.0.0.1:8000",
]
API_ENDPOINT = None

http_session = requests.Session()
forward_queue = queue.Queue(maxsize=300)
packet_counter = 0
dropped_counter = 0


def cari_api_endpoint():
    global API_ENDPOINT
    print("[API] Mencari alamat Laravel...")
    for base in API_CANDIDATES:
        try:
            r = http_session.get(f"{base}/api/ekg/latest", timeout=2)
            if r.status_code == 200:
                API_ENDPOINT = f"{base}/api/ekg/ingest"
                print(f"[API] Terhubung ke Laravel: {API_ENDPOINT}\n")
                return
        except requests.RequestException:
            pass
    print("[API] PERINGATAN: Alamat Laravel belum ditemukan!\n")


MAX_MERGE = 10  # maks paket ESP32 yang digabung per POST (~250-300 sampel)


def gabung_paket(items):
    """Gabungkan beberapa paket berurutan jadi SATU payload ingest.
    raw_ecg disambung urut; bpm/lead_off ikut paket terakhir. Format tetap
    sama persis dengan yang diterima /api/ekg/ingest -> Laravel tak perlu diubah."""
    if len(items) == 1:
        return items[0]
    raw = []
    for it in items:
        r = it.get("raw_ecg")
        raw.extend(r if isinstance(r, list) else [r])
    merged = dict(items[-1])
    merged["raw_ecg"] = raw
    return merged


def api_forward_worker():
    """Kirim ke Laravel berurutan. Bila antrean menumpuk (POST lebih lambat
    dari laju paket), beberapa paket digabung dalam satu POST supaya
    worker mengejar laju dan antrean kembali ~0."""
    global packet_counter
    while True:
        items = [forward_queue.get()]
        while len(items) < MAX_MERGE:
            try:
                items.append(forward_queue.get_nowait())
            except queue.Empty:
                break
        ecg_data = gabung_paket(items)
        if API_ENDPOINT is None:
            cari_api_endpoint()
            if API_ENDPOINT is None:
                time.sleep(1)
                continue
        try:
            t0 = time.perf_counter()
            resp = http_session.post(API_ENDPOINT, json=ecg_data, timeout=3)
            post_ms = (time.perf_counter() - t0) * 1000
            before = packet_counter
            packet_counter += len(items)
            if resp.status_code != 200:
                print(f"[API DITOLAK] HTTP {resp.status_code}: {resp.text[:150]}")
            elif packet_counter // 10 != before // 10:
                r0 = items[-1].get("raw_ecg")
                n = len(r0) if isinstance(r0, list) else 1
                print(f"[LIVE OK] {packet_counter} paket | sampel/paket: {n} | "
                      f"gabung: {len(items)} | POST: {post_ms:.0f} ms | "
                      f"antrean: {forward_queue.qsize()} | dibuang: {dropped_counter} | "
                      f"BPM: {ecg_data.get('bpm')} | LeadOff: {ecg_data.get('lead_off')}")
        except requests.RequestException as api_err:
            print(f"[API ERROR] {api_err}")


# GANTI dengan kunci rahasia 128-bit yang sama dengan firmware ESP32.
# Kunci asli sengaja tidak disimpan di repository.
ASCON_KEY = bytes([
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
])
ASSOCIATED_DATA = b""


def on_connect(client, userdata, flags, reason_code, properties):
    if reason_code == 0:
        print(f"[CONNECTED] Broker MQTT ({MQTT_BROKER}:{MQTT_PORT}) -> Topic '{MQTT_TOPIC}'")
        client.subscribe(MQTT_TOPIC)
    else:
        print(f"[ERROR] Gagal konek Broker, kode: {reason_code}")


def on_message(client, userdata, msg):
    global dropped_counter
    try:
        encrypted_pkg = json.loads(msg.payload.decode("utf-8", errors="ignore"))
        nonce_hex = encrypted_pkg.get("nonce")
        cipher_hex = encrypted_pkg.get("ciphertext")
        if not nonce_hex or not cipher_hex:
            return

        plaintext_bytes = ascon.decrypt(
            ASCON_KEY,
            bytes.fromhex(nonce_hex),
            ASSOCIATED_DATA,
            bytes.fromhex(cipher_hex),
            variant="Ascon-128"
        )
        if plaintext_bytes is None:
            print("[ERROR] Tag Autentikasi ASCON-128 tidak valid!")
            return

        ecg_data = json.loads(plaintext_bytes.decode("utf-8"))
        ecg_data.setdefault("lead_off", ecg_data.get("bpm", 0) == 0)

        try:
            forward_queue.put_nowait(ecg_data)  # FIFO, tidak membuang paket lama
        except queue.Full:
            dropped_counter += 1  # hanya terjadi bila Laravel macet > ~30 detik

    except Exception as e:
        print(f"[ERROR] {e}")


def main():
    print("[SYSTEM] Memulai Python Worker ASCON-128 (FIFO, tanpa buang paket)...")
    cari_api_endpoint()
    threading.Thread(target=api_forward_worker, daemon=True).start()

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="PythonWorkerASCON")
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(MQTT_BROKER, MQTT_PORT, keepalive=60)
    client.loop_forever()


if __name__ == "__main__":
    main()
