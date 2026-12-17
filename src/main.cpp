/*
 * Node pH Terisolasi - Wemos D1 mini (ESP8266)
 * ------------------------------------------------------------
 * Hanya ESP + modul pH (tanpa LCD). Semua dipantau lewat web server:
 *   http://ph-node.local/  atau  http://<IP>/
 *   - nilai pH & tegangan Po (live, grafik 10 menit)
 *   - kalibrasi pH 7 / pH 4 / 1 titik
 *   - pengaturan API (URL, key, device ID, interval) & kirim manual
 *
 * Wiring  : 5V -> V+, G -> G (yang dekat V+)
 *           Po -> R1 1k -> A0, titik tengah -> R2 2k -> G
 * Kirim   : HTTP(S) POST JSON ke URL API tiap N detik
 * Setup WiFi: sambung HP ke WiFi "PH-Node-Setup" (192.168.4.1).
 * Serial 115200 tetap bisa dipakai: ph7 | ph4 | ph 7.3 | info | api <url>
 *   key <token> | id <nama> | interval <detik> | kirim | wifireset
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

String fnum(float v, int dec) { return isnan(v) ? String("null") : String(v, dec); }

// ===================== KIRIM KE API =====================
int lastCode = 0;               // kode HTTP terakhir (0 = belum pernah)
unsigned long lastSendAt = 0;   // millis saat kirim terakhir
String lastMsg = "-";

String jsonPayload() {
  String o = "{\"device_id\":\"";
  o += cfg.deviceId;
  o += "\",\"ph\":" + fnum(phVal, 2);
  o += ",\"v_ph\":" + fnum(phV, 3);
  o += ",\"rssi\":";
  o += WiFi.RSSI();
  o += ",\"uptime\":";
  o += millis() / 1000;
  o += "}";
  return o;
}

bool sendData() {
  lastSendAt = millis();
  if (!cfg.apiUrl[0]) {
    lastCode = -100; lastMsg = "URL API belum diisi";
    Serial.println(lastMsg);
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    lastCode = -101; lastMsg = "WiFi belum tersambung";
    Serial.println("Kirim batal: " + lastMsg);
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
    lastCode = -102; lastMsg = "URL tidak valid";
    Serial.println("Kirim gagal: " + lastMsg);
    return false;
  }
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  if (cfg.apiKey[0]) http.addHeader("X-API-Key", cfg.apiKey);

  String body = jsonPayload();
  int code = http.POST(body);
  String resp = code > 0 ? http.getString() : http.errorToString(code);
  http.end();

  if (resp.length() > 120) resp = resp.substring(0, 120) + "...";
  lastCode = code;
  lastMsg  = resp;
  Serial.printf("POST %d  %s  -> %s\n", code, body.c_str(), resp.c_str());
  return code >= 200 && code < 300;
}

// ===================== PERINTAH (dipakai Serial & web) =====================
String calInfo() {
  char b[96];
  snprintf(b, sizeof(b), "phV7=%.3fV phV4=%.3fV (%.3f V/pH)",
           cfg.phV7, cfg.phV4, (cfg.phV4 - cfg.phV7) / 3.0f);
  return String(b);
}

String calPH7() {
  float span = cfg.phV4 - cfg.phV7;           // kemiringan dipertahankan
  cfg.phV7 = readPoVolt();
  cfg.phV4 = cfg.phV7 + span;
  saveCfg();
  return "OK pH7 = " + String(cfg.phV7, 3) + " V (lanjutkan pH 4 bila punya buffernya)";
}

String calPH4() {
  float v = readPoVolt();
  if (fabsf(v - cfg.phV7) < 0.1f)
    return "Gagal: tegangan pH4 (" + String(v, 3) + " V) hampir sama dengan pH7 (" +
           String(cfg.phV7, 3) + " V). Probe sudah di buffer pH 4?";
  cfg.phV4 = v;
  saveCfg();
  return "OK pH4 = " + String(cfg.phV4, 3) + " V, kemiringan " +
         String((cfg.phV4 - cfg.phV7) / 3.0f, 3) + " V/pH";
}

String calPoint(float x) {
  if (x <= 0 || x > 14) return "Gagal: nilai pH harus 0-14, mis. 7.2";
  float v = readPoVolt();
  float span = cfg.phV4 - cfg.phV7;
  cfg.phV7 = v + (x - 7.0f) * span / 3.0f;
  cfg.phV4 = cfg.phV7 + span;
  saveCfg();
  return "OK: " + String(v, 3) + " V = pH " + String(x, 2) + " (pH7 = " + String(cfg.phV7, 3) + " V)";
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

// ===================== WEB DASHBOARD =====================
ESP8266WebServer server(80);

const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="id"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Node pH</title><style>
:root{--bg:#f4f6f8;--card:#fff;--tx:#1d2733;--mu:#6b7785;--ac:#0f6e56;--bd:#dfe4ea}
@media(prefers-color-scheme:dark){:root{--bg:#12171c;--card:#1b222a;--tx:#e6ebf0;--mu:#93a0ad;--ac:#5dcaa5;--bd:#2c3640}}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,sans-serif;background:var(--bg);color:var(--tx)}
main{max-width:520px;margin:auto;padding:14px}
.c{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px;margin-bottom:12px}
h1{font-size:18px;margin:4px 0 12px}h2{font-size:15px;margin:0 0 10px}
.big{font-size:56px;font-weight:600;color:var(--ac);line-height:1}.mu{color:var(--mu);font-size:13px}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin:6px 0}
button{background:var(--ac);color:#fff;border:0;border-radius:8px;padding:9px 12px;font-size:14px;cursor:pointer}
button.s{background:transparent;color:var(--ac);border:1px solid var(--ac)}
input{flex:1;min-width:0;padding:8px;border:1px solid var(--bd);border-radius:8px;background:var(--bg);color:var(--tx);font-size:14px}
label{font-size:13px;color:var(--mu);display:block;margin-top:8px}
canvas{width:100%;height:140px}#msg{font-size:13px;min-height:18px;margin-top:8px}
</style></head><body><main>
<h1 id="dev">Node pH</h1>
<div class="c"><div class="row" style="justify-content:space-between;align-items:flex-end">
<div><div class="mu">pH air</div><div class="big" id="ph">-</div></div>
<div style="text-align:right" class="mu">Po <b id="v">-</b> V<br>WiFi <b id="rssi">-</b> dBm<br>Uptime <b id="up">-</b></div></div>
<canvas id="cv" width="480" height="140"></canvas><div class="mu">Grafik 10 menit terakhir (selama halaman terbuka)</div></div>
<div class="c"><h2>Kirim ke API</h2><div class="mu" id="api">-</div>
<div class="row"><button class="s" onclick="cmd('kirim')">Kirim sekarang</button></div></div>
<div class="c"><h2>Kalibrasi</h2><div class="mu" id="cal">-</div>
<div class="row"><button onclick="cmd('ph7')">Probe di buffer pH 7</button><button onclick="cmd('ph4')">Probe di buffer pH 4</button></div>
<div class="row"><input id="p1" type="number" step="0.01" placeholder="pH saat ini, mis. 7.2"><button class="s" onclick="cmd('ph1',{ph:$('p1').value})">Kalibrasi 1 titik</button></div>
<div class="mu">Celup probe, tunggu bacaan stabil ±1 menit, baru tekan tombol.</div></div>
<div class="c"><h2>Pengaturan</h2>
<label>URL API (POST)</label><input id="url" placeholder="https://server/api/ph">
<label>API key (opsional, kosongkan bila tidak dipakai)</label><input id="key" placeholder="(tidak diubah)">
<label>Device ID</label><input id="id">
<label>Interval kirim (detik)</label><input id="iv" type="number" min="5" max="3600">
<div class="row"><button onclick="save()">Simpan</button></div></div>
<div id="msg"></div>
</main><script>
const $=i=>document.getElementById(i),H=[];let loaded=0;
function up(s){const h=Math.floor(s/3600),m=Math.floor(s%3600/60);return h+'j '+m+'m'}
function draw(){const c=$('cv'),x=c.getContext('2d'),W=c.width,Hh=c.height;x.clearRect(0,0,W,Hh);
const v=H.filter(a=>a!=null);if(v.length<2)return;let lo=Math.min(...v),hi=Math.max(...v);
if(hi-lo<0.5){const m=(hi+lo)/2;lo=m-0.25;hi=m+0.25}
x.strokeStyle=getComputedStyle(document.body).getPropertyValue('--bd');x.fillStyle=getComputedStyle(document.body).getPropertyValue('--mu');x.font='11px sans-serif';
[hi,(hi+lo)/2,lo].forEach((t,i)=>{const y=6+i*(Hh-12)/2;x.beginPath();x.moveTo(34,y);x.lineTo(W,y);x.stroke();x.fillText(t.toFixed(2),0,y+4)});
x.strokeStyle=getComputedStyle(document.body).getPropertyValue('--ac');x.lineWidth=2;x.beginPath();
H.forEach((p,i)=>{if(p==null)return;const X=34+i*(W-34)/299,Y=6+(hi-p)/(hi-lo)*(Hh-12);i?x.lineTo(X,Y):x.moveTo(X,Y)});x.stroke()}
async function poll(){try{const d=await (await fetch('/api/data')).json();
$('dev').textContent='Node pH · '+d.device_id;$('ph').textContent=d.ph==null?'-':d.ph.toFixed(2);
$('v').textContent=d.v_ph==null?'-':d.v_ph.toFixed(3);$('rssi').textContent=d.rssi;$('up').textContent=up(d.uptime);
$('cal').textContent='Kalibrasi: '+d.cal;
$('api').textContent=d.api_url?('Tiap '+d.interval+' dtk ke '+d.api_url+' — terakhir: '+(d.last_code?d.last_code+' '+d.last_msg+' ('+d.last_ago+' dtk lalu)':'belum')):'URL API belum diisi';
if(!loaded){$('url').value=d.api_url;$('id').value=d.device_id;$('iv').value=d.interval;loaded=1}
H.push(d.ph);if(H.length>300)H.shift();draw()}catch(e){}}
async function cmd(c,extra){$('msg').textContent='Memproses...';const b=new URLSearchParams({c,...(extra||{})});
const r=await fetch('/api/cmd',{method:'POST',body:b});$('msg').textContent=await r.text();poll()}
async function save(){const b=new URLSearchParams({url:$('url').value,id:$('id').value,interval:$('iv').value});
if($('key').value)b.append('key',$('key').value);const r=await fetch('/api/config',{method:'POST',body:b});
$('msg').textContent=await r.text();$('key').value='';loaded=0;poll()}
poll();setInterval(poll,2000);
</script></body></html>)HTML";

String jsonEsc(const char *s) {
  String o;
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') o += '\\';
    o += *s;
  }
  return o;
}

void handleData() {
  String o = jsonPayload();
  o.remove(o.length() - 1);   // buang '}' lalu tambah info dashboard
  o += ",\"cal\":\"" + calInfo() + "\"";
  o += ",\"api_url\":\"" + jsonEsc(cfg.apiUrl) + "\"";
  o += ",\"api_key_set\":";
  o += cfg.apiKey[0] ? "true" : "false";
  o += ",\"interval\":";
  o += cfg.intervalS;
  o += ",\"last_code\":";
  o += lastCode;
  o += ",\"last_msg\":\"" + jsonEsc(lastMsg.c_str()) + "\"";
  o += ",\"last_ago\":";
  o += lastSendAt ? (millis() - lastSendAt) / 1000 : 0;
  o += "}";
  server.send(200, "application/json", o);
}

void handleCmdWeb() {
  String c = server.arg("c"), r;
  if (c == "ph7")       r = calPH7();
  else if (c == "ph4")  r = calPH4();
  else if (c == "ph1")  r = calPoint(server.arg("ph").toFloat());
  else if (c == "kirim") {
    readSensor();
    r = sendData() ? "Terkirim: " + String(lastCode) : "Gagal kirim: " + String(lastCode) + " " + lastMsg;
  } else {
    server.send(400, "text/plain", "Perintah tidak dikenal");
    return;
  }
  readSensor();
  Serial.println(r);
  server.send(200, "text/plain", r);
}

void handleConfigWeb() {
  if (server.hasArg("url"))  strlcpy(cfg.apiUrl, server.arg("url").c_str(), sizeof(cfg.apiUrl));
  if (server.hasArg("key"))  strlcpy(cfg.apiKey, server.arg("key").c_str(), sizeof(cfg.apiKey));
  if (server.hasArg("id") && server.arg("id").length())
    strlcpy(cfg.deviceId, server.arg("id").c_str(), sizeof(cfg.deviceId));
  if (server.hasArg("interval"))
    cfg.intervalS = constrain(server.arg("interval").toInt(), 5L, 3600L);
  saveCfg();
  server.send(200, "text/plain", "Pengaturan disimpan");
}

void setupServer() {
  server.on("/", []() { server.send_P(200, "text/html", PAGE); });
  server.on("/api/data", HTTP_GET, handleData);
  server.on("/api/cmd", HTTP_POST, handleCmdWeb);
  server.on("/api/config", HTTP_POST, handleConfigWeb);
  server.begin();
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// ===================== PERINTAH SERIAL =====================
void printInfo() {
  Serial.printf("Device   : %s\n", cfg.deviceId);
  Serial.println("Kalibrasi: " + calInfo());
  Serial.printf("API      : %s\n", cfg.apiUrl[0] ? cfg.apiUrl : "(kosong)");
  Serial.printf("API key  : %s\n", cfg.apiKey[0] ? "(terisi)" : "(kosong)");
  Serial.printf("Interval : %lu detik\n", (unsigned long)cfg.intervalS);
  Serial.printf("WiFi     : %s  IP %s  RSSI %d dBm  http://" HOSTNAME ".local/\n",
                WiFi.status() == WL_CONNECTED ? WiFi.SSID().c_str() : "(putus)",
                WiFi.localIP().toString().c_str(), WiFi.RSSI());
}

void printHelp() {
  Serial.println("Dashboard: http://" HOSTNAME ".local/ atau http://<IP>/");
  Serial.println("ph7 | ph4 | ph <nilai> | api <url> | key <token> ('key -' hapus)");
  Serial.println("id <nama> | interval <s> | kirim | info | wifireset");
}

void handleSerial(String cmd) {
  cmd.trim();
  if (!cmd.length()) return;
  String lc = cmd; lc.toLowerCase();

  if (lc == "ph7") {
    Serial.println(calPH7());
  } else if (lc == "ph4") {
    Serial.println(calPH4());
  } else if (lc.startsWith("ph ")) {
    Serial.println(calPoint(cmd.substring(3).toFloat()));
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
    cfg.intervalS = constrain(cmd.substring(9).toInt(), 5L, 3600L);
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
    if (c == '\n' || c == '\r') { handleSerial(serialBuf); serialBuf = ""; }
    else if (serialBuf.length() < 200) serialBuf += c;
  }

  unsigned long now = millis();
  if (now - lastRead >= READ_MS) {
    lastRead = now;
    readSensor();
    Serial.printf("{\"ph\":%s,\"v_ph\":%.3f}\n", fnum(phVal, 2).c_str(), phV);
  }
  // baca dulu, baru kirim: ADC tidak terganggu lonjakan arus WiFi
  if (now - lastSend >= cfg.intervalS * 1000UL) {
    lastSend = now;
    readSensor();
    sendData();
  }
}
