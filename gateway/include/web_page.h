// Trang web của gateway: một file HTML tự chứa, lấy dữ liệu từ /api/state mỗi 2 giây.
#pragma once
#include <pgmspace.h>

static const char WEB_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="vi"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cảm biến cửa</title>
<style>
:root{--bg:#f4f5f7;--card:#fff;--fg:#1c1e21;--mute:#6b7280;--line:#e5e7eb;
--open:#d9480f;--open-bg:#fff4e6;--close:#2b8a3e;--close-bg:#ebfbee;--warn:#c92a2a}
@media (prefers-color-scheme:dark){:root{--bg:#111315;--card:#1b1e21;--fg:#e9ecef;--mute:#9aa0a6;
--line:#2c3035;--open:#ff922b;--open-bg:#2b1d0e;--close:#51cf66;--close-bg:#10261a;--warn:#ff6b6b}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);
font:15px/1.45 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
main{max-width:640px;margin:0 auto;padding:16px}
header{display:flex;justify-content:space-between;align-items:baseline;gap:8px;flex-wrap:wrap}
h1{font-size:20px;margin:4px 0 12px}h2{font-size:15px;margin:24px 0 8px;color:var(--mute);font-weight:600}
.meta{color:var(--mute);font-size:13px}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:12px}
.state{display:flex;align-items:center;gap:14px;border-radius:10px;padding:14px;margin:10px 0}
.state.open{background:var(--open-bg);color:var(--open)}.state.close{background:var(--close-bg);color:var(--close)}
.state b{font-size:26px;letter-spacing:.5px}.state span{font-size:13px;opacity:.85}
.ico{font-size:34px;line-height:1}
.name{font-weight:600;font-size:16px}
.grid{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;font-size:13px}
.grid div{color:var(--mute)}.grid strong{display:block;color:var(--fg);font-size:15px;font-variant-numeric:tabular-nums}
.bar{height:6px;background:var(--line);border-radius:3px;margin-top:4px;overflow:hidden}
.bar i{display:block;height:100%;background:var(--close)}
.low strong,.low{color:var(--warn)!important}.low .bar i{background:var(--warn)}
ul{list-style:none;margin:0;padding:0}
li{display:flex;gap:10px;align-items:center;padding:9px 2px;border-bottom:1px solid var(--line);font-size:14px}
li:last-child{border:0}.dot{width:9px;height:9px;border-radius:50%;flex:none}
.dot.open{background:var(--open)}.dot.close{background:var(--close)}
li .t{margin-left:auto;color:var(--mute);font-size:12px;text-align:right;white-space:nowrap}
.empty{color:var(--mute);text-align:center;padding:20px 0}
#err{display:none;color:var(--warn);font-size:13px;margin-bottom:8px}
</style></head><body><main>
<header><h1>🚪 Cảm biến cửa</h1><div class="meta" id="info">…</div></header>
<div id="err">Mất kết nối với gateway – đang thử lại…</div>
<div id="nodes"></div>
<h2>Lịch sử</h2>
<div class="card"><ul id="log"></ul></div>
<p class="meta">Lịch sử lưu trong RAM của gateway, sẽ mất khi gateway khởi động lại. <a href="/setup" style="color:inherit">Cài đặt</a></p>
</main>
<script>
const $=id=>document.getElementById(id);
const esc=s=>String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
function ago(s){if(s<5)return'vừa xong';if(s<60)return s+' giây trước';
 if(s<3600)return Math.floor(s/60)+' phút trước';if(s<86400)return Math.floor(s/3600)+' giờ trước';
 return Math.floor(s/86400)+' ngày trước'}
function dur(s){if(s<60)return s+' giây';if(s<3600)return Math.floor(s/60)+' phút';
 if(s<86400)return Math.floor(s/3600)+' giờ '+Math.floor(s%3600/60)+' phút';return Math.floor(s/86400)+' ngày'}
function clock(t){const d=new Date(t*1000),p=n=>String(n).padStart(2,'0');
 return p(d.getHours())+':'+p(d.getMinutes())+':'+p(d.getSeconds())+' '+p(d.getDate())+'/'+p(d.getMonth()+1)}
// LiFePO4: ~3.0 V cạn, ~3.4 V đầy (đo lúc nghỉ)
const pct=mv=>Math.max(0,Math.min(100,Math.round((mv-3000)/4)));
function render(d){
 $('info').textContent='WiFi: '+d.wifi+' · kênh '+d.channel+' · chạy '+dur(d.uptime);
 $('nodes').innerHTML=d.nodes.length?d.nodes.map(n=>{
  const o=n.door==1,c=o?'open':'close';
  return `<div class="card"><div class="name">${esc(n.name)}</div>
  <div class="state ${c}"><div class="ico">${o?'🚪':'🔒'}</div><div><b>${o?'ĐANG MỞ':'ĐANG ĐÓNG'}</b><br>
  <span>đã ${o?'mở':'đóng'} ${dur(n.changed)}</span></div></div>
  <div class="grid"><div class="${n.low?'low':''}">Pin<strong>${(n.vbat/1000).toFixed(2)} V${n.low?' ⚠️':''}</strong>
  <div class="bar"><i style="width:${pct(n.vbat)}%"></i></div></div>
  <div>Tín hiệu cuối<strong>${ago(n.seen)}</strong></div>
  <div>Số lần thức<strong>${n.wakes}${n.lost?` <span class="low">(mất ${n.lost})</span>`:''}</strong></div></div></div>`}).join('')
  :'<div class="card empty">Chưa nhận được gói nào từ cảm biến.<br>Thử đóng/mở cửa.</div>';
 $('log').innerHTML=d.log.length?d.log.map(e=>{const o=e.door==1;
  return `<li><span class="dot ${o?'open':'close'}"></span><span>${esc(e.name)}: <b>${o?'Mở':'Đóng'}</b>${e.low?' · <span class="low">pin yếu</span>':''}</span>
  <span class="t">${e.t?clock(e.t)+'<br>':''}${ago(e.ago)}</span></li>`}).join('')
  :'<li class="empty" style="display:block">Chưa có sự kiện</li>';
}
async function tick(){try{const r=await fetch('/api/state',{cache:'no-store'});render(await r.json());
 $('err').style.display='none'}catch(e){$('err').style.display='block'}setTimeout(tick,2000)}
tick();
</script></body></html>)HTML";
