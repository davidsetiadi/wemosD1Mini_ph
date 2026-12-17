/*
 * Node pH Terisolasi - Wemos D1 mini (ESP8266)
 * ------------------------------------------------------------
 * Sensor  : modul PH-4502C, catu & adaptor sendiri (terpisah dari box utama)
 * Wiring  : 5V -> V+, G -> G (yang dekat V+)
 *           Po -> R1 1k -> A0, titik tengah -> R2 2k -> G
 * Kirim   : HTTP(S) POST JSON ke URL API tiap N detik
 * Lokal   : GET http://ph-node.local/api/data (untuk tes)
 *
 * Setup WiFi + URL API: sambung HP ke WiFi "PH-Node-Setup" (192.168.4.1).
 * Kalibrasi lewat Serial 115200 (ketik lalu Enter), sama dengan bioflok_nila:
 *   ph7 | ph4 | ph 7.3 | info | api <url> | key <token> | id <nama>
 *   interval <detik> | kirim | wifireset
 */
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include <EEPROM.h>
#include <memory>

#define HOSTNAME  "ph-node"
#define AP_NAME   "PH-Node-Setup"
#define ADC_FULL  3.2f    // A0 D1 mini: 0-3.2V -> 0-1023 (divider internal 220k/100k)
#define DIV_PH    1.5f    // divider luar (1k + 2k) / 2k
#define SAMPLES   41
#define READ_MS   2000UL  // baca sensor tiap 2 detik

// ===================== KONFIGURASI (EEPROM) =====================
struct Config {
  uint32_t magic;
  float    phV7;          // tegangan Po pada buffer pH 7
  float    phV4;          // tegangan Po pada buffer pH 4
  uint32_t intervalS;     // jeda kirim ke API (detik)
  char     apiUrl[160];
  char     apiKey[64];
  char     deviceId[32];
};
const uint32_t MAGIC = 0x50480002;
Config cfg;

void saveCfg() {
  EEPROM.put(0, cfg);
  EEPROM.commit();
}

void loadCfg() {
  EEPROM.begin(sizeof(Config));
  EEPROM.get(0, cfg);
  if (cfg.magic != MAGIC) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic     = MAGIC;
    cfg.phV7      = 2.50f;
    cfg.phV4      = 3.04f;
    cfg.intervalS = 30;
    strlcpy(cfg.deviceId, "ph-kolam-1", sizeof(cfg.deviceId));
    saveCfg();
  }
  cfg.apiUrl[sizeof(cfg.apiUrl) - 1]     = 0;
  cfg.apiKey[sizeof(cfg.apiKey) - 1]     = 0;
  cfg.deviceId[sizeof(cfg.deviceId) - 1] = 0;
}

// ===================== SENSOR =====================
float phV = NAN, phVal = NAN;

// Median-trim: 41 sampel, buang 10 terendah & 10 tertinggi, rata-ratakan sisanya
float readPoVolt() {
  uint16_t s[SAMPLES];
  for (int i = 0; i < SAMPLES; i++) {
    s[i] = analogRead(A0);
    delay(2);
  }
  for (int i = 1; i < SAMPLES; i++) {
    uint16_t k = s[i]; int j = i - 1;
    while (j >= 0 && s[j] > k) { s[j + 1] = s[j]; j--; }
    s[j + 1] = k;
  }
  uint32_t sum = 0;
  for (int i = 10; i < SAMPLES - 10; i++) sum += s[i];
  float raw = (float)sum / (SAMPLES - 20);
  return raw * ADC_FULL / 1023.0f * DIV_PH;
}

float calcPH(float v) {
  float span = cfg.phV7 - cfg.phV4;
  if (fabsf(span) < 0.01f) return NAN;
  float ph = 7.0f + (v - cfg.phV7) * 3.0f / span;
  return constrain(ph, 0.0f, 14.0f);
}

void readSensor() {
  phV   = readPoVolt();
  phVal = calcPH(phV);
}

// ===================== KIRIM KE API =====================
String jsonData() {
  String o = "{\"device_id\":\"";
  o += cfg.deviceId;
  o += "\",\"ph\":";
  o += isnan(phVal) ? String("null") : String(phVal, 2);
  o += ",\"v_ph\":";
  o += isnan(phV) ? String("null") : String(phV, 3);
  o += ",\"rssi\":";
  o += WiFi.RSSI();
  o += ",\"uptime\":";
  o += millis() / 1000;
  o += "}";
  return o;
}

bool sendData() {
  if (!cfg.apiUrl[0]) {
    Serial.println("API belum diisi. Ketik: api https://server/endpoint");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Kirim batal: WiFi belum tersambung");
    return false;
  }

  std::unique_ptr<WiFiClient> client;
  if (strncmp(cfg.apiUrl, "https", 5) == 0) {
    WiFiClientSecure *sc = new WiFiClientSecure();
    sc->setInsecure();               // tanpa cek sertifikat (cukup untuk server sendiri)
    client.reset(sc);
  } else {
    client.reset(new WiFiClient());
  }

  HTTPClient http;
  if (!http.begin(*client, cfg.apiUrl)) {
    Serial.println("Kirim gagal: URL tidak valid");
    return false;
  }
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  if (cfg.apiKey[0]) http.addHeader("X-API-Key", cfg.apiKey);

  String body = jsonData();
  int code = http.POST(body);
  String resp = code > 0 ? http.getString() : http.errorToString(code);
  http.end();

  if (resp.length() > 120) resp = resp.substring(0, 120) + "...";
  Serial.printf("POST %d  %s  -> %s\n", code, body.c_str(), resp.c_str());
  return code >= 200 && code < 300;
}

// ===================== WIFI + PORTAL =====================
bool paramsChanged = false;

void runWiFiManager(bool forcePortal) {
  WiFiManager wm;
  WiFiManagerParameter pUrl("api", "URL API (HTTP POST)", cfg.apiUrl, sizeof(cfg.apiUrl) - 1);
  WiFiManagerParameter pKey("key", "API key (opsional)", cfg.apiKey, sizeof(cfg.apiKey) - 1);
  WiFiManagerParameter pId("dev", "Device ID", cfg.deviceId, sizeof(cfg.deviceId) - 1);
  wm.addParameter(&pUrl);
  wm.addParameter(&pKey);
  wm.addParameter(&pId);
  wm.setSaveConfigCallback([]() { paramsChanged = true; });
  wm.setSaveParamsCallback([]() { paramsChanged = true; });
  wm.setConfigPortalTimeout(180);    // 3 menit, lalu lanjut jalan offline

  paramsChanged = false;
  bool ok = forcePortal ? wm.startConfigPortal(AP_NAME) : wm.autoConnect(AP_NAME);

  if (paramsChanged) {
    strlcpy(cfg.apiUrl,   pUrl.getValue(), sizeof(cfg.apiUrl));
    strlcpy(cfg.apiKey,   pKey.getValue(), sizeof(cfg.apiKey));
    if (strlen(pId.getValue())) strlcpy(cfg.deviceId, pId.getValue(), sizeof(cfg.deviceId));
    saveCfg();
    Serial.println("Pengaturan API disimpan");
  }
  Serial.println(ok ? "WiFi tersambung" : "WiFi belum tersambung, tetap membaca sensor");
}

// ===================== WEB LOKAL =====================
ESP8266WebServer server(80);

void setupServer() {
  server.on("/", []() {
    server.send(200, "text/plain",
                "Node pH " + String(cfg.deviceId) + "\npH: " + String(phVal, 2) +
                "\nPo: " + String(phV, 3) + " V\nData JSON: /api/data\n");
  });
  server.on("/api/data", []() { server.send(200, "application/json", jsonData()); });
  server.begin();
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// ===================== PERINTAH SERIAL =====================
void printInfo() {
  Serial.printf("Device   : %s\n", cfg.deviceId);
  Serial.printf("Kalibrasi: phV7=%.3fV phV4=%.3fV (%.3f V/pH)\n",
                cfg.phV7, cfg.phV4, (cfg.phV4 - cfg.phV7) / 3.0f);
  Serial.printf("API      : %s\n", cfg.apiUrl[0] ? cfg.apiUrl : "(kosong)");
  Serial.printf("API key  : %s\n", cfg.apiKey[0] ? "(terisi)" : "(kosong)");
  Serial.printf("Interval : %lu detik\n", (unsigned long)cfg.intervalS);
  Serial.printf("WiFi     : %s  IP %s  RSSI %d dBm  http://" HOSTNAME ".local/\n",
                WiFi.status() == WL_CONNECTED ? WiFi.SSID().c_str() : "(putus)",
                WiFi.localIP().toString().c_str(), WiFi.RSSI());
}

void printHelp() {
  Serial.println("ph7            : probe di buffer pH 7, tunggu stabil, lalu ketik");
  Serial.println("ph4            : probe di buffer pH 4 (bilas dulu), lalu ketik");
  Serial.println("ph <nilai>     : kalibrasi 1 titik, mis. 'ph 7.3'");
  Serial.println("api <url>      : URL endpoint POST, mis. 'api https://server/api/ph'");
  Serial.println("key <token>    : API key (header X-API-Key), 'key -' untuk hapus");
  Serial.println("id <nama>      : device_id yang dikirim");
  Serial.println("interval <s>   : jeda kirim (5-3600 detik)");
  Serial.println("kirim          : kirim data sekarang");
  Serial.println("info           : lihat pengaturan");
  Serial.println("wifireset      : hapus WiFi, buka portal " AP_NAME);
}

void handleCmd(String cmd) {
  cmd.trim();
  if (!cmd.length()) return;
  String lc = cmd; lc.toLowerCase();

  if (lc == "ph7") {
    float span = cfg.phV4 - cfg.phV7;           // kemiringan dipertahankan
    cfg.phV7 = readPoVolt();
    cfg.phV4 = cfg.phV7 + span;
    saveCfg();
    Serial.printf("OK pH7 = %.3f V (lanjutkan 'ph4' bila punya buffer pH 4)\n", cfg.phV7);
  } else if (lc == "ph4") {
    float v = readPoVolt();
    if (fabsf(v - cfg.phV7) < 0.1f) {
      Serial.printf("Gagal: tegangan pH4 (%.3f V) hampir sama dengan pH7 (%.3f V)\n", v, cfg.phV7);
    } else {
      cfg.phV4 = v;
      saveCfg();
      Serial.printf("OK pH4 = %.3f V, kemiringan %.3f V/pH\n", cfg.phV4, (cfg.phV4 - cfg.phV7) / 3.0f);
    }
  } else if (lc.startsWith("ph ")) {
    float x = cmd.substring(3).toFloat();
    if (x <= 0 || x > 14) {
      Serial.println("Gagal: contoh 'ph 7.2'");
    } else {
      float v = readPoVolt();
      float span = cfg.phV4 - cfg.phV7;
      cfg.phV7 = v + (x - 7.0f) * span / 3.0f;
      cfg.phV4 = cfg.phV7 + span;
      saveCfg();
      Serial.printf("OK: %.3f V = pH %.2f (pH7 = %.3f V)\n", v, x, cfg.phV7);
    }
  } else if (lc.startsWith("api ")) {
    strlcpy(cfg.apiUrl, cmd.substring(4).c_str(), sizeof(cfg.apiUrl));
    saveCfg();
    Serial.printf("OK API = %s\n", cfg.apiUrl);
  } else if (lc.startsWith("key ")) {
    String k = cmd.substring(4);
    if (k == "-") k = "";
    strlcpy(cfg.apiKey, k.c_str(), sizeof(cfg.apiKey));
    saveCfg();
    Serial.println(k.length() ? "OK API key disimpan" : "OK API key dihapus");
  } else if (lc.startsWith("id ")) {
    strlcpy(cfg.deviceId, cmd.substring(3).c_str(), sizeof(cfg.deviceId));
    saveCfg();
    Serial.printf("OK device_id = %s\n", cfg.deviceId);
  } else if (lc.startsWith("interval ")) {
    long s = cmd.substring(9).toInt();
    cfg.intervalS = constrain(s, 5L, 3600L);
    saveCfg();
    Serial.printf("OK interval = %lu detik\n", (unsigned long)cfg.intervalS);
  } else if (lc == "kirim") {
    readSensor();
    sendData();
  } else if (lc == "info") {
    printInfo();
  } else if (lc == "wifireset") {
    WiFi.disconnect(true);
    runWiFiManager(true);
  } else {
    printHelp();
  }
}

// ===================== MAIN =====================
unsigned long lastRead = 0, lastSend = 0;
String serialBuf;

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n== Node pH (Wemos D1 mini) ==");
  loadCfg();

  WiFi.mode(WIFI_STA);
  WiFi.hostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  runWiFiManager(false);
  setupServer();

  readSensor();
  printInfo();
  printHelp();
  lastSend = millis() - cfg.intervalS * 1000UL + 5000UL;   // kirim pertama ~5 detik lagi
}

void loop() {
  server.handleClient();
  MDNS.update();

  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { handleCmd(serialBuf); serialBuf = ""; }
    else if (serialBuf.length() < 200) serialBuf += c;
  }

  unsigned long now = millis();
  if (now - lastRead >= READ_MS) {
    lastRead = now;
    readSensor();
    Serial.printf("{\"ph\":%s,\"v_ph\":%.3f}\n",
                  isnan(phVal) ? "null" : String(phVal, 2).c_str(), phV);
  }
  // baca dulu, baru kirim: ADC tidak terganggu lonjakan arus WiFi
  if (now - lastSend >= cfg.intervalS * 1000UL) {
    lastSend = now;
    readSensor();
    sendData();
  }
}
