// Trang /setup: WiFi, Telegram, tên cửa. Mật khẩu và token đã lưu không bao giờ gửi ra trang.
#pragma once
#include <pgmspace.h>

static const char SETUP_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="vi"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cài đặt gateway</title>
<style>
:root{--bg:#f4f5f7;--card:#fff;--fg:#1c1e21;--mute:#6b7280;--line:#d5d8dd;--ok:#2b8a3e;--warn:#c92a2a;--btn:#1c6fd1}
@media (prefers-color-scheme:dark){:root{--bg:#111315;--card:#1b1e21;--fg:#e9ecef;--mute:#9aa0a6;--line:#3a3f45;--ok:#51cf66;--warn:#ff6b6b;--btn:#3b8bea}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
main{max-width:560px;margin:0 auto;padding:16px}h1{font-size:20px;margin:4px 0 12px}h2{font-size:16px;margin:0 0 8px}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:12px}
label{display:block;font-size:14px;margin:10px 0 4px}input[type=text],input[type=password]{width:100%;font-size:16px;padding:10px;border:1px solid var(--line);border-radius:8px;background:var(--bg);color:var(--fg)}
.chk{display:flex;gap:8px;align-items:center;margin-top:12px}p{margin:6px 0;font-size:14px;color:var(--mute)}
button{font-size:16px;padding:12px 16px;border:0;border-radius:10px;background:var(--btn);color:#fff;width:100%;margin-top:4px}
button.s{background:none;color:var(--btn);border:1px solid var(--line);margin-top:10px}button.d{color:var(--warn)}
#msg{position:sticky;bottom:8px;display:none;padding:12px;border-radius:10px;background:var(--card);border:1px solid var(--line)}
.ok{color:var(--ok)}.bad{color:var(--warn)}a{color:var(--btn)}ol{padding-left:20px;margin:6px 0;font-size:14px;color:var(--mute)}
</style></head><body><main>
<h1>⚙️ Cài đặt gateway</h1>
<form id="f">
<div class="card"><h2>1. WiFi nhà</h2>
<label for="ssid">Tên WiFi</label><input type="text" id="ssid" list="aps" maxlength="32" autocapitalize="off" autocomplete="off" required><datalist id="aps"></datalist>
<label for="pass">Mật khẩu</label><input type="password" id="pass" maxlength="63" autocomplete="off">
<label class="chk"><input type="checkbox" id="show"> Hiện mật khẩu</label>
<p>Chỉ dùng được WiFi 2.4 GHz, không dùng được WiFi 5 GHz.</p></div>
<div class="card"><h2>2. Thông báo Telegram</h2><p id="tg"></p>
<ol><li>Trong Telegram, tìm <b>@BotFather</b>, gửi <b>/newbot</b> rồi đặt tên cho bot.</li>
<li>Chép mã token BotFather gửi lại, dán vào ô dưới.</li>
<li>Mở bot vừa tạo, bấm <b>Start</b> và nhắn một câu bất kỳ.</li></ol>
<p>WiFi DoorGateway không có Internet: làm bước 1 và 3 khi điện thoại đang dùng mạng khác, hoặc bỏ trống và điền sau.</p>
<label for="token">Token của bot</label><input type="text" id="token" maxlength="80" autocapitalize="off" autocomplete="off">
<label class="chk"><input type="checkbox" id="close"> Báo cả khi đóng cửa</label>
<button type="button" class="s" id="test">Gửi tin thử</button></div>
<div class="card"><h2>3. Tên các cửa</h2><p>Số trên nắp hộp trùng với số cửa. Đặt tên theo chỗ lắp, ví dụ “Cửa bếp”.</p><div id="names"></div></div>
<button>Lưu cài đặt</button></form>
<button class="s d" id="reset">Xoá hết cài đặt</button>
<p><a href="/">← Xem trạng thái cửa</a></p>
<div id="msg"></div></main>
<script>
const $=id=>document.getElementById(id);let S={};
function msg(t,c){const m=$('msg');m.textContent=t;m.className=c||'';m.style.display='block'}
async function post(u,o){const r=await fetch(u,{method:'POST',headers:{'X-Door':'1'},body:new URLSearchParams(o||{})});
 const j=await r.json();if(!r.ok)throw Error(j.error||'Lỗi');return j}
async function load(){S=await(await fetch('/api/settings',{cache:'no-store'})).json();
 $('ssid').value=S.ssid;$('pass').placeholder=S.has_pass?'(đã lưu, để trống nếu không đổi)':'';
 $('token').placeholder=S.has_token?'(đã lưu, để trống nếu không đổi)':'123456789:ABC...';$('close').checked=S.close;
 for(const a of S.aps){const o=document.createElement('option');o.value=a;$('aps').append(o)}
 for(const n of S.names){const l=document.createElement('label'),i=document.createElement('input');
  l.textContent='Cảm biến …'+n.mac.slice(-5);i.type='text';i.maxLength=24;i.value=n.name;i.dataset.mac=n.mac;l.append(i);$('names').append(l)}
 tg()}
function tg(){const t=[['Chưa cài đặt.',''],['Đang chờ bạn nhắn một câu cho bot…','bad'],['Đang hoạt động.','ok'],['Token sai, hãy kiểm tra lại.','bad'],['Đang nối hoặc thử gửi lại…','']][S.tg];
 $('tg').textContent='Trạng thái: '+t[0];$('tg').className=t[1]}
setInterval(async()=>{try{S.tg=(await(await fetch('/api/state',{cache:'no-store'})).json()).tg;tg()}catch(e){}},4000);
$('show').onchange=e=>$('pass').type=e.target.checked?'text':'password';
$('f').onsubmit=async e=>{e.preventDefault();
 const o={ssid:$('ssid').value,pass:$('pass').value,token:$('token').value.trim(),close:$('close').checked?1:0};
 document.querySelectorAll('[data-mac]').forEach(i=>o['n_'+i.dataset.mac]=i.value);
 try{const r=await post('/api/settings',o);$('pass').value=$('token').value='';
  msg(r.restart?'Đã lưu. Gateway đang khởi động lại. Nối điện thoại về WiFi nhà, rồi mở http://door-gateway.local. Nếu sau 1 phút WiFi DoorGateway lại hiện ra thì tên hoặc mật khẩu WiFi bị sai.':'Đã lưu.','ok')}
 catch(x){msg('Chưa lưu được: '+x.message,'bad')}};
$('test').onclick=async()=>{try{await post('/api/test');msg('Đã gửi tin thử, xem Telegram của bạn.','ok')}catch(x){msg(x.message,'bad')}};
$('reset').onclick=async()=>{if(!confirm('Xoá WiFi, Telegram và tên cửa đã lưu?'))return;
 try{await post('/api/reset');msg('Đã xoá. Gateway đang khởi động lại.','ok')}catch(x){msg(x.message,'bad')}};
load().catch(()=>msg('Không đọc được cài đặt, hãy tải lại trang.','bad'));
</script></body></html>)HTML";
