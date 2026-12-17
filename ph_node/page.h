// Halaman dashboard web (dipisah dari .ino agar Arduino IDE tidak salah mengurai)
#pragma once
#include <Arduino.h>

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
