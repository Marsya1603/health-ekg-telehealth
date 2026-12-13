/*
 * Benchmark ASCON-128 AEAD vs AES-128-CBC + HMAC-SHA256 pada ESP32
 * Proyek Telehealth EKG - Kelompok 1 PBL TMJ 5A PNJ
 *
 * Cara pakai:
 * 1. Salin file "ascon128.h" (dan .c/.cpp pasangannya bila ada) dari folder
 *    sketch esp32_ascon_fix ke folder sketch ini.
 * 2. Flash ke ESP32 yang sama dengan perangkat EKG (board: ESP32 Dev Module).
 * 3. Buka Serial Monitor 115200 baud, tunggu tabel hasil muncul.
 * Tidak perlu Wi-Fi, sensor, maupun OLED.
 *
 * Payload uji identik dengan rawPayload firmware: JSON 25 sampel EKG.
 * Kunci di sini hanya kunci uji, BUKAN ASCON_KEY perangkat.
 * AES-128 dan HMAC-SHA256 ditulis langsung di sketch (implementasi perangkat lunak,
 * diverifikasi terhadap pustaka cryptography/hashlib Python), tanpa library tambahan.
 */
#include <Arduino.h>
#include "ascon128.h"

static const int ITER = 1000;      // jumlah pengulangan per algoritma
static const int WARMUP = 50;      // pemanasan agar cache stabil

static const uint8_t KEY_ASCON[16] = {0xA0,0xA1,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xAB,0xAC,0xAD,0xAE,0xAF};
static const uint8_t KEY_AES[16]   = {0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,0x1C,0x1D,0x1E,0x1F};
static const uint8_t KEY_HMAC[32]  = {0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2A,0x2B,0x2C,0x2D,0x2E,0x2F,
                                      0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F};

// ===== AES-128 (software, FIPS-197) =====
static const uint8_t AES_SBOX[256] = {
0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16};

static void aes128_key_expand(const uint8_t key[16], uint8_t rk[176]) {
  static const uint8_t rcon[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
  memcpy(rk, key, 16);
  for (int i = 4; i < 44; i++) {
    uint8_t t[4];
    memcpy(t, rk + (i - 1) * 4, 4);
    if (i % 4 == 0) {
      uint8_t u = t[0];
      t[0] = AES_SBOX[t[1]] ^ rcon[i / 4 - 1];
      t[1] = AES_SBOX[t[2]]; t[2] = AES_SBOX[t[3]]; t[3] = AES_SBOX[u];
    }
    for (int j = 0; j < 4; j++) rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
  }
}
static inline uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static void aes128_encrypt_block(const uint8_t rk[176], uint8_t s[16]) {
  for (int i = 0; i < 16; i++) s[i] ^= rk[i];
  for (int r = 1; r <= 10; r++) {
    for (int i = 0; i < 16; i++) s[i] = AES_SBOX[s[i]];
    uint8_t t;
    t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
    t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
    t = s[3]; s[3] = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = t;
    if (r != 10) {
      for (int c = 0; c < 4; c++) {
        uint8_t* p = s + c * 4;
        uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3], all = a0 ^ a1 ^ a2 ^ a3;
        p[0] ^= all ^ xtime(a0 ^ a1); p[1] ^= all ^ xtime(a1 ^ a2);
        p[2] ^= all ^ xtime(a2 ^ a3); p[3] ^= all ^ xtime(a3 ^ a0);
      }
    }
    for (int i = 0; i < 16; i++) s[i] ^= rk[r * 16 + i];
  }
}
static void aes128_cbc_encrypt(const uint8_t rk[176], const uint8_t iv[16], uint8_t* buf, size_t len) {
  uint8_t prev[16]; memcpy(prev, iv, 16);
  for (size_t off = 0; off < len; off += 16) {
    for (int i = 0; i < 16; i++) buf[off + i] ^= prev[i];
    aes128_encrypt_block(rk, buf + off);
    memcpy(prev, buf + off, 16);
  }
}

// ===== SHA-256 dan HMAC-SHA256 (software, FIPS 180-4 / RFC 2104) =====
static const uint32_t SHA_K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static inline uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

// Fungsi ditulis sebagai method agar preprosesor Arduino tidak membuat prototipe yang salah urutan.
struct Sha256 {
  uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t n;
  void block(const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i*4] << 24 | (uint32_t)p[i*4+1] << 16 | (uint32_t)p[i*4+2] << 8 | p[i*4+3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = ror32(w[i-15], 7) ^ ror32(w[i-15], 18) ^ (w[i-15] >> 3);
      uint32_t s1 = ror32(w[i-2], 17) ^ ror32(w[i-2], 19) ^ (w[i-2] >> 10);
      w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t t1 = hh + (ror32(e,6) ^ ror32(e,11) ^ ror32(e,25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i];
      uint32_t t2 = (ror32(a,2) ^ ror32(a,13) ^ ror32(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
  }
  void init() {
    static const uint32_t iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(h, iv, sizeof(iv)); len = 0; n = 0;
  }
  void update(const uint8_t* d, size_t l) {
    len += l;
    while (l--) { buf[n++] = *d++; if (n == 64) { block(buf); n = 0; } }
  }
  void final(uint8_t out[32]) {
    uint64_t bits = len * 8;
    uint8_t pad = 0x80; update(&pad, 1);
    uint8_t z = 0; while (n != 56) update(&z, 1);
    uint8_t lb[8]; for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(lb, 8);
    for (int i = 0; i < 8; i++) { out[i*4] = h[i] >> 24; out[i*4+1] = h[i] >> 16; out[i*4+2] = h[i] >> 8; out[i*4+3] = h[i]; }
  }
};
static void hmac_sha256(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]) {
  uint8_t k0[64] = {0}, ipad[64], opad[64], inner[32];
  memcpy(k0, key, klen);              // kunci HMAC uji 32 byte (< 64)
  for (int i = 0; i < 64; i++) { ipad[i] = k0[i] ^ 0x36; opad[i] = k0[i] ^ 0x5c; }
  Sha256 c; c.init(); c.update(ipad, 64); c.update(msg, mlen); c.final(inner);
  c.init(); c.update(opad, 64); c.update(inner, 32); c.final(out);
}

String payload;

String buildPayload() {
  String s = "{\"device_code\":\"DEV-VV9ALVAW\",\"raw_ecg\":[";
  for (int i = 0; i < 25; i++) {
    s += String(480 + (i * 37) % 90);   // nilai ADC 3 digit, seperti data nyata
    if (i < 24) s += ",";
  }
  s += "],\"bpm\":75,\"sampling_rate\":250,\"lead_off\":false}";
  return s;
}

void randomBytes(uint8_t* b, size_t n) { for (size_t i = 0; i < n; i++) b[i] = (uint8_t)esp_random(); }

// ---------- ASCON-128 AEAD: nonce 16 B + (ciphertext + tag 16 B) ----------
uint32_t runAscon(size_t& outLen) {
  const uint8_t* m = (const uint8_t*)payload.c_str();
  size_t mlen = payload.length();
  size_t clen = mlen + ASCON_128_TAG_LEN;
  uint8_t* c = (uint8_t*)malloc(clen);
  uint8_t nonce[ASCON_128_NONCE_LEN];

  for (int i = 0; i < WARMUP; i++) {
    randomBytes(nonce, sizeof(nonce));
    ascon_aead_encrypt(c, m, mlen, (const uint8_t*)"", 0, nonce, KEY_ASCON);
  }
  uint32_t total = 0;
  for (int i = 0; i < ITER; i++) {
    randomBytes(nonce, sizeof(nonce));             // di luar pengukuran (sama untuk AES)
    uint32_t t0 = micros();
    ascon_aead_encrypt(c, m, mlen, (const uint8_t*)"", 0, nonce, KEY_ASCON);
    total += micros() - t0;
  }
  outLen = ASCON_128_NONCE_LEN + clen;
  free(c);
  return total;
}

// ---------- AES-128-CBC (PKCS#7) + HMAC-SHA256 (encrypt-then-MAC): IV 16 B + ciphertext + HMAC 32 B ----------
uint32_t runAesHmac(size_t& outLen, size_t& padLen) {
  const uint8_t* m = (const uint8_t*)payload.c_str();
  size_t mlen = payload.length();
  padLen = 16 - (mlen % 16);                       // PKCS#7 selalu menambah 1..16 byte
  size_t plen = mlen + padLen;
  uint8_t* buf = (uint8_t*)malloc(plen);
  uint8_t* out = (uint8_t*)malloc(16 + plen);     // IV || ciphertext (input HMAC)
  uint8_t iv[16], mac[32];
  uint8_t rk[176];
  aes128_key_expand(KEY_AES, rk);

  auto once = [&]() {
    memcpy(buf, m, mlen);
    memset(buf + mlen, (int)padLen, padLen);
    memcpy(out, iv, 16);
    memcpy(out + 16, buf, plen);
    aes128_cbc_encrypt(rk, iv, out + 16, plen);
    hmac_sha256(KEY_HMAC, sizeof(KEY_HMAC), out, 16 + plen, mac);
  };

  for (int i = 0; i < WARMUP; i++) { randomBytes(iv, 16); once(); }
  uint32_t total = 0;
  for (int i = 0; i < ITER; i++) {
    randomBytes(iv, 16);
    uint32_t t0 = micros();
    once();                                        // termasuk padding agar adil
    total += micros() - t0;
  }
  outLen = 16 + plen + 32;
  free(buf); free(out);
  return total;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  payload = buildPayload();
  size_t mlen = payload.length();

  Serial.println();
  Serial.println("=== BENCHMARK ASCON-128 vs AES-128-CBC + HMAC-SHA256 (ESP32) ===");
  Serial.printf("CPU          : %u MHz\n", getCpuFrequencyMhz());
  Serial.printf("Plaintext    : %u byte (JSON 25 sampel)\n", (unsigned)mlen);
  Serial.printf("Iterasi      : %d per algoritma\n\n", ITER);

  size_t aLen;
  uint32_t tA = runAscon(aLen);
  size_t bLen, pad;
  uint32_t tB = runAesHmac(bLen, pad);

  Serial.println("Algoritma               | Rata-rata (us) | Ukuran paket (byte) | Overhead (byte) | Overhead (%)");
  Serial.printf("ASCON-128 AEAD          | %14.2f | %19u | %15u | %11.2f\n",
                (double)tA / ITER, (unsigned)aLen, (unsigned)(aLen - mlen), 100.0 * (aLen - mlen) / mlen);
  Serial.printf("AES-128-CBC + HMAC-256  | %14.2f | %19u | %15u | %11.2f\n",
                (double)tB / ITER, (unsigned)bLen, (unsigned)(bLen - mlen), 100.0 * (bLen - mlen) / mlen);
  Serial.printf("\nPadding AES  : %u byte\n", (unsigned)pad);
  Serial.println("Catatan: ASCON-128 dan AES-128 sama-sama implementasi perangkat lunak (tanpa akselerator).");
  Serial.println("=== SELESAI (tekan tombol EN untuk mengulang) ===");
}

void loop() {}
