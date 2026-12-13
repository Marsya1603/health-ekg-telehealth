/*
 * ============================================================
 *  ESP32 - Telehealth EKG + ASCON-128 AEAD (Smooth 250Hz Batch)
 *  - Akuisisi UART dari Arduino + Moving Average Filter
 *  - Deteksi R-Peak (BPM) & Lead-Off (Logika Asli) + OLED
 *  - Batching 25 Sampel/100ms agar grafik Web mulus 250Hz
 *  - Enkripsi End-to-End ASCON-128 AEAD via MQTT over WSS
 * ============================================================
 */

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <WebSocketsClient.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <vector>
#include <math.h>
#include "ascon128.h"

// ==================================================
// KONFIGURASI WAJIB - GANTI SESUAI SETUP KAMU
// ==================================================
const char* WIFI_SSID        = "NAMA_WIFI";
const char* WIFI_PASS        = "PASSWORD_WIFI";
const char* MQTT_HOST        = "broker.domain-anda.example";
const uint16_t MQTT_PORT     = 443;
const char* MQTT_TOPIC       = "telehealth/test";
const char* TARGET_DEVICE_ID = "DEV-VV9ALVAW";

// ==================================================
// KONFIGURASI KRIPTOGRAFI ASCON-128
// ==================================================
// GANTI dengan kunci rahasia 128-bit milik Anda (harus sama dengan worker).
// Kunci asli sengaja tidak disimpan di repository.
static const uint8_t ASCON_KEY[16] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

// ==================================================
// HARDWARE PIN
// ==================================================
#define ECG_RX_PIN 16
#define ECG_TX_PIN 17
#define OLED_SDA   21
#define OLED_SCL   22

HardwareSerial ECGSerial(2);
U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);

const uint16_t ACQUISITION_RATE_HZ = 250;
const uint32_t MQTT_PUBLISH_INTERVAL_MS = 100;
const int RESET_PIN = 0;
const unsigned long WIFI_CONNECT_TIMEOUT = 15000;

// ==================================================
// BUFFER BATCHING UNTUK GRAFIK WEB SMOOTH (250 Hz)
// ==================================================
// FIX: dulu 30. Loop ESP32 bisa > 120 ms (OLED I2C + kirim WSS/TLS), sehingga
// buffer penuh dan sampel TERTUA digeser/dibuang (log worker: selalu 30
// sampel/paket). 100 sampel = 400 ms cadangan.
const int ECG_BATCH_MAX = 100;
int ecgBatchBuffer[ECG_BATCH_MAX];
int ecgBatchCount = 0;

// ==================================================
// KONFIGURASI SINYAL (LOGIKA ASLI)
// ==================================================
const int LEAD_OFF_AMPLITUDE_THRESHOLD = 20;
const float R_PEAK_THRESHOLD_RATIO = 0.75;
const int LEAD_OFF_DEBOUNCE = 50;

#define MA_WINDOW 5
int maBuffer[MA_WINDOW];
int maIdx = 0;
bool maFilled = false;

int applyMovingAverage(int raw) {
    maBuffer[maIdx] = raw;
    maIdx = (maIdx + 1) % MA_WINDOW;
    if (maIdx == 0) maFilled = true;
    int count = maFilled ? MA_WINDOW : maIdx;
    long sum = 0;
    for (int i = 0; i < count; i++) sum += maBuffer[i];
    return (int)(sum / count);
}

// ==================================================
// GLOBAL STATE
// ==================================================
WebServer server(80);
DNSServer dnsServer;
Preferences prefs;
WebSocketsClient webSocket;

String statusMsg = "Menunggu WiFi";
bool isConnectingWiFi = false;
unsigned long wifiConnectStart = 0;
bool mqttReady = false;
unsigned long lastPing = 0, lastMqttPublish = 0;
unsigned long resetBtnDownStart = 0;
bool resetBtnPressed = false;

char uartBuffer[16];
uint8_t uartIndex = 0;
volatile int latestAdc = 0;
volatile int latestFiltered = 512;
bool ecgDataReceived = false;
unsigned long lastEcgSampleMs = 0;
int graphY[128];
float baseline = 512;
bool baselineInitialized = false;
int currentBpm = 0;
bool leadOff = true;

#define ECG_BUF_SIZE 625
int ecgBuf[ECG_BUF_SIZE];
int bufIdx = 0, bufFilled = 0;
#define MAX_PEAKS 10
unsigned long peakTimes[MAX_PEAKS];
int peakIdx = 0, peakCount = 0;
unsigned long lastBpmCalc = 0;
int leadOffCounter = 0;

// ==================================================
// HELPER KRIPTOGRAFI ASCON-128
// ==================================================
String bytesToHexString(const uint8_t* src, size_t len) {
    String out = "";
    out.reserve(len * 2);
    for (size_t i = 0; i < len; i++) {
        if (src[i] < 0x10) out += "0";
        out += String(src[i], HEX);
    }
    return out;
}

void generateNonce(uint8_t* nonce, size_t len) {
    for (size_t i = 0; i < len; i++) {
        nonce[i] = (uint8_t)esp_random();
    }
}

// ==================================================
// R-PEAK + LEAD-OFF DETECTION (DIPERBARUI 10 Des 2026)
// Lead-off kini terdeteksi bila:
//  (a) sinyal datar (seluruh elektroda lepas)  -> logika asli, ambang amplitudo, ATAU
//  (b) kualitas sinyal buruk (satu elektroda lepas: derau/baseline mengambang):
//      - rasio puncak (max-mean)/simpangan-rata2 < SQI_PEAK_RATIO_MIN  (tidak ada QRS menonjol)
//      - variasi interval R-R (CV) > SQI_RR_CV_MAX                    (puncak tidak teratur)
//      - tidak ada interval R-R valid dalam buffer 2,5 s
//    selama SQI_BAD_CHECKS detik berturut-turut. Pulih setelah SQI_GOOD_CHECKS detik baik.
// ==================================================
const float SQI_PEAK_RATIO_MIN = 2.5f;   // dilonggarkan dari 4.0
const float SQI_RR_CV_MAX      = 0.70f;  // dilonggarkan dari 0.50
const int   SQI_BAD_CHECKS     = 4;      // dari 2, tidak mudah jatuh ke NO SIG
const int   SQI_GOOD_CHECKS    = 2;
const bool  SQI_DEBUG          = true;   // cetak nilai SQI ke Serial Monitor tiap 1 s

bool flatOff = true;          // hasil logika asli (sinyal datar)
bool qualityBad = false;      // hasil pemeriksaan kualitas sinyal
int  sqiBadCount = 0, sqiGoodCount = 0;

void processEcgSampleForBpm(int val, unsigned long t) {
    ecgBuf[bufIdx] = val;
    bufIdx = (bufIdx + 1) % ECG_BUF_SIZE;
    if (bufIdx == 0) bufFilled = ECG_BUF_SIZE;
    int n = bufFilled ? ECG_BUF_SIZE : bufIdx;
    if (n < 50) return;

    long sum = 0; int mx = 0, mn = 1023;
    for (int i = 0; i < n; i++) {
        sum += ecgBuf[i];
        if (ecgBuf[i] > mx) mx = ecgBuf[i];
        if (ecgBuf[i] < mn) mn = ecgBuf[i];
    }
    int mean = sum / n;
    int amplitude = mx - mean;

    // (a) logika asli: sinyal datar
    if (amplitude < LEAD_OFF_AMPLITUDE_THRESHOLD) {
        leadOffCounter++;
        if (leadOffCounter > LEAD_OFF_DEBOUNCE) {
            flatOff = true;
            currentBpm = 0;
            peakCount = 0;
        }
    } else {
        leadOffCounter = 0;
        flatOff = false;

        int thr = mean + (int)((mx - mean) * R_PEAK_THRESHOLD_RATIO);
        int curr = ecgBuf[(bufIdx - 1 + ECG_BUF_SIZE) % ECG_BUF_SIZE];
        int p1 = ecgBuf[(bufIdx - 2 + ECG_BUF_SIZE) % ECG_BUF_SIZE];
        int p2 = ecgBuf[(bufIdx - 3 + ECG_BUF_SIZE) % ECG_BUF_SIZE];
        int nxt = ecgBuf[bufIdx % ECG_BUF_SIZE];

        bool isPeak = (curr > thr && curr > p1 && curr > p2 && curr >= nxt);
        if (isPeak && peakCount > 0) {
            unsigned long last = peakTimes[(peakIdx - 1 + MAX_PEAKS) % MAX_PEAKS];
            if (t - last < 300) isPeak = false;
        }
        if (isPeak) {
            peakTimes[peakIdx] = t;
            peakIdx = (peakIdx + 1) % MAX_PEAKS;
            if (peakCount < MAX_PEAKS) peakCount++;
        }
    }

    if (t - lastBpmCalc > 1000) {
        lastBpmCalc = t;
        int bpm = 0; float rrCv = 0; int cnt = 0;

        if (!flatOff && peakCount >= 2) {
            unsigned long sorted[MAX_PEAKS];
            int s = (peakIdx - peakCount + MAX_PEAKS) % MAX_PEAKS;
            for (int i = 0; i < peakCount; i++) sorted[i] = peakTimes[(s + i) % MAX_PEAKS];
            long iv[MAX_PEAKS]; long total = 0;
            for (int i = 1; i < peakCount; i++) {
                long d = sorted[i] - sorted[i - 1];
                if (d >= 300 && d <= 2000) { iv[cnt++] = d; total += d; }
            }
            if (cnt > 0) {
                float m = (float)total / cnt;
                bpm = (int)(60000.0f / m);
                if (cnt >= 2) {
                    float var = 0;
                    for (int i = 0; i < cnt; i++) var += (iv[i] - m) * (iv[i] - m);
                    rrCv = sqrtf(var / cnt) / m;
                }
            }
        }

        // (b) indeks kualitas sinyal
        float mad = 0;
        for (int i = 0; i < n; i++) mad += fabsf((float)(ecgBuf[i] - mean));
        mad /= n;
        float peakRatio = mad > 0.5f ? amplitude / mad : 0;

        bool bad = false;
        if (!flatOff) {
            bool noRR = (cnt == 0);
            bool lowRatio = (peakRatio < SQI_PEAK_RATIO_MIN);
            bool irregular = (cnt >= 4 && rrCv > SQI_RR_CV_MAX);
            bool bpmOut = (bpm != 0 && (bpm < 30 || bpm > 200));
            bad = noRR || lowRatio || irregular || bpmOut;
        }
        if (bad) { sqiBadCount++; sqiGoodCount = 0; }
        else     { sqiGoodCount++; sqiBadCount = 0; }
        if (!qualityBad && sqiBadCount >= SQI_BAD_CHECKS) { qualityBad = true; peakCount = 0; }
        if (qualityBad && sqiGoodCount >= SQI_GOOD_CHECKS) qualityBad = false;

        currentBpm = (flatOff || qualityBad || bpm < 30 || bpm > 200) ? 0 : bpm;

        if (SQI_DEBUG) {
            Serial.printf("[SQI] amp=%d mad=%.1f ratio=%.2f rr_cnt=%d rr_cv=%.2f bpm=%d flat=%d bad=%d -> %s\n",
                          amplitude, mad, peakRatio, cnt, rrCv, bpm, flatOff, qualityBad,
                          (flatOff || qualityBad) ? "NO SIG" : "LIVE");
        }
    }

    leadOff = flatOff || qualityBad;
}

// ==================================================
// MQTT BINARY FRAME
// ==================================================
void addMqttString(std::vector<uint8_t>& out, const char* value) {
    size_t n = strlen(value);
    out.push_back((uint8_t)((n >> 8) & 0xFF));
    out.push_back((uint8_t)(n & 0xFF));
    for (size_t i = 0; i < n; i++) out.push_back((uint8_t)value[i]);
}

void appendRemainingLength(std::vector<uint8_t>& packet, size_t length) {
    do {
        uint8_t encoded = length % 128;
        length /= 128;
        if (length > 0) encoded |= 0x80;
        packet.push_back(encoded);
    } while (length > 0);
}

void sendMqttConnect() {
    std::vector<uint8_t> body;
    addMqttString(body, "MQTT");
    body.push_back(4); body.push_back(2); body.push_back(0); body.push_back(30);
    addMqttString(body, TARGET_DEVICE_ID);
    std::vector<uint8_t> packet;
    packet.push_back(0x10);
    appendRemainingLength(packet, body.size());
    packet.insert(packet.end(), body.begin(), body.end());
    webSocket.sendBIN(packet.data(), packet.size());
    Serial.println("[MQTT] CONNECT dikirim");
}

void publishMqtt(const String& payload) {
    std::vector<uint8_t> body;
    addMqttString(body, MQTT_TOPIC);
    for (size_t i = 0; i < payload.length(); i++) body.push_back((uint8_t)payload[i]);
    std::vector<uint8_t> packet;
    packet.push_back(0x30);
    appendRemainingLength(packet, body.size());
    packet.insert(packet.end(), body.begin(), body.end());
    if (webSocket.sendBIN(packet.data(), packet.size())) {
        Serial.println("[PUBLISH ENCRYPTED ECG BATCH] OK");
    }
}

void publishLatestEcg() {
    if (!mqttReady || !webSocket.isConnected() || !ecgDataReceived) return;
    if (ecgBatchCount == 0) return;
    // FIX: kirim tiap 100 ms ATAU begitu sudah >= 25 sampel (loop lambat
    // tidak lagi menumpuk sampel sampai buffer penuh).
    if (millis() - lastMqttPublish < MQTT_PUBLISH_INTERVAL_MS && ecgBatchCount < 25) return;

    lastMqttPublish = millis();

    // Susun batch array 250Hz untuk grafik web
    String samplesArray = "[";
    for (int i = 0; i < ecgBatchCount; i++) {
        samplesArray += String(ecgBatchBuffer[i]);
        if (i < ecgBatchCount - 1) samplesArray += ",";
    }
    samplesArray += "]";
    ecgBatchCount = 0;

    int bpmToSend = leadOff ? 0 : currentBpm;

    String rawPayload = "{";
    rawPayload += "\"device_code\":\"" + String(TARGET_DEVICE_ID) + "\",";
    rawPayload += "\"raw_ecg\":" + samplesArray + ",";
    rawPayload += "\"bpm\":" + String(bpmToSend) + ",";
    rawPayload += "\"sampling_rate\":" + String(ACQUISITION_RATE_HZ) + ",";
    rawPayload += "\"lead_off\":" + String(leadOff ? "true" : "false");
    rawPayload += "}";

    size_t mlen = rawPayload.length();
    size_t clen = mlen + ASCON_128_TAG_LEN;
    std::vector<uint8_t> cipherBuffer(clen);

    uint8_t nonce[ASCON_128_NONCE_LEN];
    generateNonce(nonce, ASCON_128_NONCE_LEN);

    const uint8_t* ad = (const uint8_t*)"";
    size_t adlen = 0;

    ascon_aead_encrypt(
        cipherBuffer.data(),
        (const uint8_t*)rawPayload.c_str(), mlen,
        ad, adlen,
        nonce,
        ASCON_KEY
    );

    String encryptedJson = "{"
        "\"nonce\":\"" + bytesToHexString(nonce, ASCON_128_NONCE_LEN) + "\","
        "\"ciphertext\":\"" + bytesToHexString(cipherBuffer.data(), clen) + "\""
    "}";

    publishMqtt(encryptedJson);
}

// ==================================================
// PROSES DATA DARI ARDUINO
// ==================================================
void addGraphSample(int adcValue) {
    latestAdc = adcValue;
    ecgDataReceived = true;
    lastEcgSampleMs = millis();

    int filtered = applyMovingAverage(adcValue);
    latestFiltered = filtered;

    processEcgSampleForBpm(filtered, millis());

    // Masukkan sampel ke antrean batch untuk grafik web
    int sampleToQueue = leadOff ? 0 : filtered;
    if (ecgBatchCount < ECG_BATCH_MAX) {
        ecgBatchBuffer[ecgBatchCount++] = sampleToQueue;
    } else {
        for (int i = 0; i < ECG_BATCH_MAX - 1; i++) {
            ecgBatchBuffer[i] = ecgBatchBuffer[i + 1];
        }
        ecgBatchBuffer[ECG_BATCH_MAX - 1] = sampleToQueue;
    }

    if (leadOff) {
        if (!baselineInitialized) { baseline = 512; baselineInitialized = true; }
        for (int i = 0; i < 127; i++) graphY[i] = graphY[i + 1];
        graphY[127] = 47;
    } else {
        if (!baselineInitialized) { baseline = (float)filtered; baselineInitialized = true; }
        else baseline += 0.001f * ((float)filtered - baseline);

        float centered = (float)filtered - baseline;
        int y = 47 - (int)(centered * 0.8f);
        y = constrain(y, 10, 64);
        for (int i = 0; i < 127; i++) graphY[i] = graphY[i + 1];
        graphY[127] = y;
    }
}

void readArduinoSerial() {
    while (ECGSerial.available() > 0) {
        char c = (char)ECGSerial.read();
        if (c == '\n') {
            uartBuffer[uartIndex] = '\0';
            if (uartIndex > 0) {
                char* endPtr = nullptr;
                long value = strtol(uartBuffer, &endPtr, 10);
                if (endPtr != uartBuffer && *endPtr == '\0' && value >= 0 && value <= 1023) {
                    addGraphSample((int)value);
                }
            }
            uartIndex = 0;
        } else if (c == '\r') {
        } else if (c >= '0' && c <= '9') {
            if (uartIndex < sizeof(uartBuffer) - 1) uartBuffer[uartIndex++] = c;
            else uartIndex = 0;
        } else {
            uartIndex = 0;
        }
    }
}

// ==================================================
// OLED DISPLAY
// ==================================================
void drawOLED() {
    display.clearBuffer();
    display.setFont(u8g2_font_6x10_tr);
    display.drawStr(0, 9, "TELEHEALTH EKG");

    bool sampleFresh = ecgDataReceived && (millis() - lastEcgSampleMs < 500);
    if (leadOff) display.drawStr(95, 9, "NO SIG");
    else display.drawStr(sampleFresh ? 102 : 96, 9, sampleFresh ? "LIVE" : "WAIT");
    display.drawHLine(0, 12, 128);

    display.drawStr(0, 24, "HEART RATE:");
    char bpmText[16];
    if (leadOff || currentBpm == 0) strcpy(bpmText, "-- BPM");
    else snprintf(bpmText, sizeof(bpmText), "%d BPM", currentBpm);
    display.setFont(u8g2_font_7x14B_tr);
    display.drawStr(75, 24, bpmText);

    display.setFont(u8g2_font_6x10_tr);
    display.drawHLine(0, 28, 128);
    display.drawFrame(0, 30, 128, 34);

    if (ecgDataReceived) {
        for (int x = 1; x < 128; x++) {
            display.drawLine(x - 1, graphY[x - 1], x, graphY[x]);
        }
    }

    if (leadOff) display.drawStr(0, 58, "ELEKTRODA BELUM TERPASANG");
    else display.drawStr(0, 58, "MONITORING EKG AKTIF");

    display.sendBuffer();
}

// ==================================================
// WEBSOCKET EVENT
// ==================================================
void onWebSocketEvent(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED:
            Serial.println("[WSS] Cloudflare TERHUBUNG");
            mqttReady = false;
            sendMqttConnect();
            break;
        case WStype_BIN:
            if (length >= 4 && payload[0] == 0x20) {
                if (payload[3] == 0) {
                    mqttReady = true;
                    lastPing = millis();
                    lastMqttPublish = 0;
                    Serial.println("[MQTT] CONNECT BERHASIL!");
                }
            }
            break;
        case WStype_DISCONNECTED:
            mqttReady = false;
            Serial.println("[WSS] Terputus; reconnect...");
            break;
        default: break;
    }
}

// ==================================================
// SETUP
// ==================================================
void setup() {
    Serial.begin(115200);
    delay(1000);

    // FIX: buffer RX UART default 256 byte (~200 ms data @250 Hz). Diperbesar
    // agar byte tidak hilang saat loop tersendat. Harus SEBELUM begin().
    ECGSerial.setRxBufferSize(2048);
    ECGSerial.begin(115200, SERIAL_8N1, ECG_RX_PIN, ECG_TX_PIN);

    Wire.begin(OLED_SDA, OLED_SCL);
    // FIX: I2C 400 kHz. Di 100 kHz, sendBuffer() 1 KB butuh ~90 ms per frame.
    display.setBusClock(400000);
    display.begin();
    delay(100);
    display.setContrast(255);

    display.clearBuffer();
    display.setFont(u8g2_font_6x10_tr);
    display.drawStr(0, 20, "TELEHEALTH EKG");
    display.drawStr(0, 40, "Initializing...");
    display.sendBuffer();

    for (int i = 0; i < 128; i++) graphY[i] = 47;
    for (int i = 0; i < MA_WINDOW; i++) maBuffer[i] = 512;

    pinMode(RESET_PIN, INPUT_PULLUP);

    Serial.println("\n==========================================");
    Serial.print("DEVICE ID    : "); Serial.println(TARGET_DEVICE_ID);
    Serial.print("ECG RATE     : "); Serial.print(ACQUISITION_RATE_HZ); Serial.println(" Hz");
    Serial.print("WIFI SSID    : "); Serial.println(WIFI_SSID);
    Serial.print("MQTT HOST    : "); Serial.println(MQTT_HOST);
    Serial.println("ENCRYPTION   : ASCON-128 AEAD (250Hz BATCH)");
    Serial.println("==========================================");

    Serial.println("[BOOT] Menghubungkan ke WiFi...");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    isConnectingWiFi = true;
    wifiConnectStart = millis();
    statusMsg = "Mencoba WiFi: " + String(WIFI_SSID);

    webSocket.onEvent(onWebSocketEvent);
    webSocket.setReconnectInterval(5000);
    webSocket.beginSSL(MQTT_HOST, MQTT_PORT, "/mqtt", nullptr, "mqtt");

    Serial.println("[SYSTEM] ESP32 siap");
}

// ==================================================
// LOOP
// ==================================================
void loop() {
    readArduinoSerial();

    static unsigned long lastOledUpdate = 0;
    // FIX: OLED 10 fps (dulu 25 fps / 40 ms) supaya loop tidak tersita I2C.
    if (millis() - lastOledUpdate >= 100) {
        lastOledUpdate = millis();
        drawOLED();
    }

    if (digitalRead(RESET_PIN) == LOW) {
        if (!resetBtnPressed) {
            resetBtnPressed = true;
            resetBtnDownStart = millis();
        } else if (millis() - resetBtnDownStart > 5000) {
            Serial.println("[RESET] Reset WiFi...");
            WiFi.disconnect(true, true);
            webSocket.disconnect();
            mqttReady = false; isConnectingWiFi = false;
            resetBtnPressed = false;
            delay(500); ESP.restart();
        }
    } else {
        resetBtnPressed = false;
    }

    if (WiFi.status() == WL_CONNECTED) {
        if (isConnectingWiFi) {
            isConnectingWiFi = false;
            Serial.print("[WIFI] IP: "); Serial.println(WiFi.localIP());
            statusMsg = "WiFi OK, membuka WSS...";
        }
        webSocket.loop();
    } else {
        if (!isConnectingWiFi) {
            Serial.println("[WIFI] Terputus; reconnect...");
            WiFi.disconnect();
            WiFi.begin(WIFI_SSID, WIFI_PASS);
            isConnectingWiFi = true; wifiConnectStart = millis();
            mqttReady = false;
        } else if (millis() - wifiConnectStart > WIFI_CONNECT_TIMEOUT) {
            Serial.println("[WIFI] Timeout, coba lagi...");
            WiFi.disconnect();
            WiFi.begin(WIFI_SSID, WIFI_PASS);
            wifiConnectStart = millis();
        }
    }

    readArduinoSerial();   // FIX: kuras UART lagi setelah OLED/WSS sebelum publish
    publishLatestEcg();

    if (mqttReady && webSocket.isConnected() && millis() - lastPing >= 25000) {
        const uint8_t ping[] = {0xC0, 0x00};
        webSocket.sendBIN(ping, 2);
        lastPing = millis();
    }
}
