# Node pH Terisolasi — Wemos D1 mini (ESP8266)

Firmware node sensor pH yang berdiri sendiri: mikrokontroler dan adaptor terpisah dari box sensor kolam bioflok, sehingga probe pH tidak terganggu arus dari sensor TDS (tidak ada ground bersama). Data dikirim lewat WiFi langsung ke API (HTTP/HTTPS POST JSON).

Pendamping [bioflok_nila](https://github.com/davidsetiadi/bioflok_nila) — perintah kalibrasi sama.

## Wiring

![Wiring](docs/wiring.svg)

| Modul pH (PH-4502C) | Ke | Wemos D1 mini |
|---|---|---|
| V+ | langsung | 5V |
| G (yang dekat V+) | langsung | G |
| Po | R1 **1k** seri → titik tengah | A0 |
| — | titik tengah → R2 **2k** | G |

- Pin A0 D1 mini menerima 0–3,2V (divider internal 220k/100k). Divider 1k/2k mengubah Po 0–5V menjadi 0–3,33V; bacaan baru mentok bila Po > 4,8V (pH sangat asam), aman untuk kolam (pH 6–9).
- **Sebelum menyambung A0**, setel offset modul: short-kan BNC (tengah ke luar), putar trimpot offset sampai **Po = 2,50V**.
- Pakai **adaptor USB 5V sendiri**. Jangan ada kabel (termasuk GND) ke box sensor lain. Beri jarak probe pH ±20–30 cm dari probe TDS.

## Setup WiFi & API
1. Flash, lalu sambungkan HP ke WiFi **PH-Node-Setup** (atau buka `192.168.4.1`).
2. Pilih WiFi, isi password, **URL API**, **API key** (opsional), dan **Device ID**, lalu Save.
3. Buka dashboard `http://ph-node.local/` atau `http://<IP>/` dari HP/laptop yang satu WiFi.

## Dashboard web (tanpa LCD)
- pH dan tegangan Po live (update tiap 2 detik) + grafik 10 menit
- Status kirim ke API terakhir + tombol **Kirim sekarang**
- Tombol kalibrasi **pH 7**, **pH 4**, dan **1 titik**
- Pengaturan URL API, API key, device ID, interval

Endpoint: `GET /api/data`, `POST /api/cmd` (`c=ph7|ph4|ph1&ph=7.2|kirim`), `POST /api/config` (`url`, `key`, `id`, `interval`).

Data dikirim tiap 30 detik (ubah dengan `interval <detik>`):

```http
POST <URL API>
Content-Type: application/json
X-API-Key: <api key>        (hanya bila diisi)

{"device_id":"ph-kolam-1","ph":7.12,"v_ph":2.512,"rssi":-61,"uptime":3600}
```

Nama field bisa disesuaikan di fungsi `jsonPayload()` pada `ph_node/ph_node.ino`.

## Perintah Serial (115200, ketik lalu Enter)
| Perintah | Kegunaan |
|---|---|
| `ph7` | Probe di buffer pH 7, tunggu stabil ±1 menit, lalu ketik |
| `ph4` | Probe di buffer pH 4 (bilas dulu), lalu ketik |
| `ph 7.3` | Kalibrasi 1 titik sesuai pH meter/lakmus |
| `api <url>` | Set URL endpoint POST |
| `key <token>` | Set API key (`key -` untuk hapus) |
| `id <nama>` | Set device_id |
| `interval <s>` | Jeda kirim, 5–3600 detik |
| `kirim` | Kirim data sekarang |
| `info` | Lihat pengaturan & kalibrasi |
| `wifireset` | Buka ulang portal PH-Node-Setup |

Kalibrasi dan pengaturan tersimpan di flash (EEPROM).

## Build & flash
**Tanpa install:** buka https://davidsetiadi.github.io/flasher/ di Chrome/Edge, pilih **Node pH (Wemos D1 mini)**, Connect, Install. Atau unduh `ph_node_d1mini.bin` dari Releases dan flash di alamat `0x0`.

**Arduino IDE:** unduh repo (Code → Download ZIP), buka `ph_node/ph_node.ino` (tab `page.h` ikut terbuka). Board: **LOLIN(WEMOS) D1 R2 & mini**, library: **WiFiManager by tzapu**.

**PlatformIO:**
```
pio run -t upload
pio device monitor
```
