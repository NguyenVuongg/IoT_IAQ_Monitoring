#include "web_page.h"

const char localWebPage[] PROGMEM = R"rawliteral(
<!doctype html>
<html lang="vi">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="theme-color" content="#eef6fc">
<meta name="color-scheme" content="light">
<title>IAQ-EDU Monitor — Bảng điều khiển</title>
<style>
:root{
  --navy:#153958;--ink:#17354c;--blue:#136dc4;--blue-2:#167cce;
  --teal:#078b9d;--pale:#edf6ff;--bg:#f3f8fc;--white:#fff;
  --line:#dce8f1;--muted:#6c8699;--good:#128b6b;--amber:#c47b18;
  --red:#d24d4d;--radius:18px;
  font-family:system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,sans-serif;
  font-size:14px;color:var(--ink);background:var(--bg);
}
*{box-sizing:border-box}
html{scroll-behavior:smooth}
body{margin:0;background:var(--bg);min-height:100vh}
button,select{font:inherit}
button{cursor:pointer}
button:focus-visible,select:focus-visible,a:focus-visible{outline:3px solid #87c9ec;outline-offset:3px}
a{text-decoration:none;color:inherit}
.app-shell{max-width:1240px;margin:0 auto;padding:0 30px 44px}
.topbar{background:#fff;border-bottom:1px solid var(--line)}
.top-inner{max-width:1240px;padding:17px 30px;margin:auto;display:flex;align-items:center;justify-content:space-between;gap:18px}
.identity{display:flex;align-items:center;gap:12px;min-width:0}
.brandmark{width:41px;height:41px;flex-shrink:0;background:#0c6dbd;border-radius:12px;display:grid;place-items:center}
.brandmark svg{width:25px;height:25px;stroke:#fff;fill:none;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.brandname{font-size:17px;font-weight:800;letter-spacing:-.6px;white-space:nowrap;line-height:1.1;color:#163a58}
.brandname span{color:#0b83a8}.branddesc{font-size:11px;color:var(--muted);padding-top:3px;white-space:nowrap}
.topright{display:flex;align-items:center;gap:11px;flex-shrink:0}
.top-room{font-size:12px;color:#52768e;background:#f1f7fb;padding:9px 13px;border-radius:8px;font-weight:650}
.connect{display:inline-flex;align-items:center;gap:7px;padding:9px 12px;background:#e9f8f2;border:1px solid #d1ebdd;border-radius:9px;color:#11825c;font-weight:650;font-size:12px;white-space:nowrap}
.connect.off{background:#fff2f0;border-color:#f5d7d3;color:#ba4d48}
.status-dot{width:7px;height:7px;border-radius:50%;background:currentColor;flex-shrink:0}
.navrow{display:flex;align-items:center;gap:5px;padding:15px 0 8px;overflow:auto;scrollbar-width:none}
.navrow::-webkit-scrollbar{display:none}
.navlink{display:flex;align-items:center;gap:8px;font-size:12px;font-weight:650;color:#6c8799;white-space:nowrap;padding:9px 14px;border-radius:8px}
.navlink.active{color:#126ab0;background:#e3f2fe}
.navlink:hover{color:#0f70b7;background:#eaf4fb}
.navlink svg{width:15px;height:15px;stroke:currentColor;stroke-width:1.8;fill:none;stroke-linecap:round;stroke-linejoin:round}
.page-heading{margin:18px 0 22px;display:flex;align-items:end;justify-content:space-between;gap:16px}
.overline{color:#1785b3;text-transform:uppercase;font-weight:760;letter-spacing:1.4px;font-size:10px;margin-bottom:7px}
h1{font-weight:790;font-size:clamp(23px,2.4vw,31px);line-height:1.18;letter-spacing:-.85px;margin:0 0 7px;color:#183f5e}
.page-heading p{font-size:13px;color:var(--muted);margin:0;line-height:1.55}
.update-chip{padding:10px 12px;background:#fff;border:1px solid var(--line);border-radius:10px;color:#54748a;font-size:11px;white-space:nowrap}
.card{background:var(--white);border:1px solid var(--line);border-radius:var(--radius);box-shadow:0 3px 20px rgba(24,78,121,.045)}
.overview{display:grid;grid-template-columns:1.06fr 1.38fr;gap:17px;margin-bottom:17px}
.aqi-card{padding:25px 27px;display:flex;flex-direction:column;min-height:320px;position:relative;overflow:hidden}
.aqi-card::before{content:"";position:absolute;left:0;right:0;top:0;height:4px;background:var(--blue)}
.aqi-eyebrow{font-size:13px;font-weight:730;color:#214960}
.aqi-sub{font-size:11px;color:var(--muted);margin-top:5px}
.aqi-main{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-top:19px;margin-bottom:14px}
.aqi-value{font-size:clamp(76px,8.2vw,103px);font-weight:780;line-height:1;letter-spacing:-7px;color:var(--blue);font-variant-numeric:tabular-nums}
.aqi-description{font-weight:690;font-size:15px;color:#198468}
.aqi-caption{color:var(--muted);font-size:11px;margin-top:4px}
.aqi-icon{width:112px;height:112px;flex-shrink:0;display:grid;place-items:center;border:1px solid #d9eaf5;border-radius:50%;background:#f2f9fe}
.aqi-icon svg{width:65px;height:65px;fill:none;stroke:#1682b1;stroke-width:1.5;stroke-linecap:round;stroke-linejoin:round}
.aqi-scale{margin-top:auto}
.scale-track{display:grid;grid-template-columns:repeat(6,1fr);gap:4px;margin-bottom:9px}
.scale-track i{height:8px;border-radius:4px}
.scale-track i:nth-child(1){background:#39ad85}.scale-track i:nth-child(2){background:#d2c45e}.scale-track i:nth-child(3){background:#dfa15e}.scale-track i:nth-child(4){background:#db6861}.scale-track i:nth-child(5){background:#9c72b1}.scale-track i:nth-child(6){background:#87506d}
.scale-labels{display:flex;justify-content:space-between;color:#7e98aa;font-size:10px}
.scale-labels strong{font-size:10px;color:#567c91}
.aqi-card.good .aqi-value,.aqi-card.good .aqi-description{color:var(--good)}
.aqi-card.moderate .aqi-value,.aqi-card.moderate .aqi-description{color:var(--amber)}
.aqi-card.bad .aqi-value,.aqi-card.bad .aqi-description{color:var(--red)}
.aqi-card.good::before{background:var(--good)}.aqi-card.moderate::before{background:#e1b151}.aqi-card.bad::before{background:var(--red)}
.metrics-grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:12px}
.metric{min-width:0;padding:17px 17px 15px;position:relative;display:flex;flex-direction:column;justify-content:space-between;min-height:150px}
.metric-title{display:flex;align-items:center;justify-content:space-between;gap:6px}
.metric-label{font-size:12px;color:#51748d;font-weight:720}
.metric-icon{width:30px;height:30px;background:#e9f5ff;border-radius:9px;display:grid;place-items:center;color:#1478bd;flex-shrink:0}
.metric-icon.teal{background:#e7f6f6;color:#0b92a1}
.metric-icon svg{width:18px;height:18px;fill:none;stroke:currentColor;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.metric-number{font-size:clamp(25px,2.8vw,35px);font-variant-numeric:tabular-nums;font-weight:760;line-height:1.2;letter-spacing:-1.3px;color:#1b4767;margin-top:13px;white-space:nowrap}
.metric-unit{font-size:12px;font-weight:550;letter-spacing:0;color:#7994a7;margin-left:3px}
.metric-sensor{color:#92a7b5;font-size:11px;margin-top:5px}
.alertbar{display:flex;align-items:center;justify-content:space-between;gap:20px;padding:16px 19px;margin-bottom:18px;background:#f3faff;border:1px solid #d6e9f8;border-radius:14px}
.alertleft{display:flex;align-items:center;gap:12px;min-width:0}
.alertmark{background:#deeffa;color:#127eb8;width:36px;height:36px;border-radius:10px;display:grid;place-items:center;flex-shrink:0}
.alertmark svg{width:19px;height:19px;fill:none;stroke:currentColor;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.alerttitle{font-size:13px;font-weight:740;color:#254c67}.alerttext{font-size:12px;color:#638297;margin-top:3px;line-height:1.4}
.alertstatus{font-size:11px;font-weight:720;padding:7px 11px;background:#def1e9;border-radius:7px;color:#0f8866;white-space:nowrap}
.alertbar.warn{background:#fff9ef;border-color:#f1e1be}.alertbar.warn .alertmark{background:#fff0d6;color:#c37a1b}.alertbar.warn .alertstatus{background:#ffe3bc;color:#aa5b13}
.alertbar.warn .alerttitle{color:#83521c}.alertbar.unavailable .alertstatus{background:#eaf1f5;color:#668397}
.section-head{display:flex;align-items:center;justify-content:space-between;gap:14px;margin-bottom:16px}
.section-head h2{font-size:18px;font-weight:780;letter-spacing:-.5px;margin:0;color:#234c67}
.section-head p{font-size:11px;color:var(--muted);margin:5px 0 0}
.lower-grid{display:grid;grid-template-columns:minmax(0,1.66fr) minmax(275px,1fr);gap:17px}
.chart-card,.devices-card{padding:23px 24px;min-width:0}
.tabbar{display:flex;gap:5px;margin:5px 0 15px;overflow-x:auto;padding-bottom:3px;scrollbar-width:none}
.tabbar::-webkit-scrollbar{display:none}
.chart-tab{border:1px solid transparent;background:transparent;font-size:11px;padding:8px 12px;border-radius:8px;color:#6b8ca2;white-space:nowrap;font-weight:700;transition:background .15s}
.chart-tab[aria-pressed="true"]{color:#126eb4;background:#e4f2fd;border-color:#d3e9f7}
.chart-tab:hover{background:#eef6fb}
.chart-container{height:235px;position:relative}
.chart-container canvas{display:block;width:100%;height:100%;touch-action:pan-y}
.chart-empty{position:absolute;inset:0;display:flex;align-items:center;justify-content:center;text-align:center;color:#829daf;font-size:12px;line-height:1.5;padding:28px;pointer-events:none}
.chart-foot{display:flex;justify-content:space-between;gap:12px;font-size:10px;color:#8da4b4;margin-top:10px;line-height:1.5}
.devices-list{display:grid;gap:1px;margin-top:6px}
.device-row{display:flex;align-items:center;gap:11px;padding:13px 0;border-bottom:1px solid #eaf0f4}
.device-row:last-child{border-bottom:0}
.device-symbol{height:35px;width:35px;border-radius:10px;background:#edf5fb;color:#297daa;display:grid;place-items:center;flex-shrink:0}
.device-symbol svg{width:19px;height:19px;stroke:currentColor;stroke-width:1.7;fill:none;stroke-linecap:round;stroke-linejoin:round}
.device-name{font-size:12px;font-weight:740;color:#274c66}.device-meta{font-size:10px;color:#91a7b5;margin-top:3px}
.device-copy{min-width:0;flex:1}
.device-status{display:inline-flex;align-items:center;gap:5px;font-size:10px;color:#108865;font-weight:740;white-space:nowrap}
.device-status::before{content:"";height:6px;width:6px;border-radius:50%;background:currentColor}
.device-status.fail{color:#c86056}.device-status.wait{color:#b78d47}
.local-note{background:#eff7fd;border:1px solid #deedf8;border-radius:11px;padding:13px 14px;margin-top:17px}
.local-note strong{font-size:11px;color:#2a617f;display:block;margin-bottom:4px}
.local-note p{font-size:11px;color:#718d9e;line-height:1.6;margin:0}
.page-footer{display:flex;justify-content:space-between;align-items:center;gap:12px;flex-wrap:wrap;padding:23px 3px 0;font-size:11px;color:#839cad}
.page-footer b{font-weight:730;color:#4f7e9b}
@media(max-width:1040px){.overview{grid-template-columns:1fr}.aqi-card{min-height:245px}.lower-grid{grid-template-columns:1fr 300px}}
@media(max-width:780px){.lower-grid{grid-template-columns:minmax(0,1fr)}.overview{gap:12px}.page-heading{margin-top:11px}.update-chip{display:none}.metrics-grid{gap:10px}}
@media(max-width:570px){
 .app-shell{padding:0 14px 32px}.top-inner{padding:13px 14px;gap:8px}.brandmark{width:36px;height:36px;border-radius:10px}.brandmark svg{width:21px;height:21px}
 .brandname{font-size:15px}.branddesc{font-size:10px}.top-room{display:none}.connect{padding:7px 9px;font-size:10px}
 .navrow{padding:8px 0 5px}.navlink{font-size:11px;padding:9px 11px}.page-heading{margin:14px 0 17px}.page-heading p{font-size:11px}
 h1{font-size:23px}.overview{margin-bottom:12px}.aqi-card{min-height:230px;padding:20px}.aqi-main{margin:12px 0}.aqi-value{font-size:80px}.aqi-icon{width:80px;height:80px}.aqi-icon svg{width:45px;height:45px}
 .metrics-grid{grid-template-columns:repeat(2,minmax(0,1fr))}.metric{padding:15px 14px;min-height:133px;border-radius:14px}.metric-number{font-size:27px}.metric-label{font-size:11px}.metric-unit{font-size:10px}
 .alertbar{padding:13px;gap:8px}.alertleft{gap:9px}.alertmark{width:31px;height:31px}.alerttitle{font-size:12px}.alerttext{font-size:11px}.alertstatus{font-size:10px;padding:6px 7px}
 .chart-card,.devices-card{padding:17px 15px}.section-head h2{font-size:16px}.chart-container{height:218px}
 .chart-tab{padding:7px 10px}.page-footer{font-size:10px}
}
@media(max-width:345px){.connect{font-size:0}.connect::after{content:"Online";font-size:10px}.connect.off::after{content:"Offline"}.metric-number{font-size:24px}.metric{padding:13px 11px}.aqi-value{font-size:70px}}
</style>
</head>
<body>
<header class="topbar"><div class="top-inner">
  <div class="identity"><div class="brandmark" aria-hidden="true"><svg viewBox="0 0 26 26"><path d="M3 15c4-5 7 5 11 0s7-5 9 0"/><path d="M3 21c4-5 7 5 11 0s7-5 9 0"/><path d="M7 7a6 6 0 0 1 11 1"/></svg></div>
  <div><div class="brandname">IAQ-EDU <span>Monitor</span></div><div class="branddesc">Giám sát không khí phòng học</div></div></div>
  <div class="topright"><span class="top-room" id="roomTag">H102</span><span class="connect off" id="online"><span class="status-dot"></span><span id="onlineText">Đang kết nối</span></span></div>
</div></header>
<main class="app-shell">
<nav class="navrow" aria-label="Điều hướng">
 <a class="navlink active" href="#overview"><svg viewBox="0 0 24 24"><path d="M3 11L12 4l9 7v9H3z"/><path d="M9 20v-6h6v6"/></svg>Tổng quan</a>
 <a class="navlink" href="#history"><svg viewBox="0 0 24 24"><path d="M3 17l5-5 4 2 5-7 4 3"/><path d="M3 21h18"/></svg>Lịch sử đo</a>
 <a class="navlink" href="#devices"><svg viewBox="0 0 24 24"><rect x="4" y="4" width="16" height="16" rx="3"/><path d="M9 4V1m6 3V1M9 23v-3m6 3v-3M4 9H1m3 6H1m22-6h-3m3 6h-3"/></svg>Thiết bị</a>
</nav>
<section class="page-heading" id="overview">
 <div><div class="overline">BẢNG ĐIỀU KHIỂN</div><h1 id="room">Phòng học H102</h1><p>Dữ liệu đo từ hệ thống cảm biến · Cập nhật tự động trên mạng Wi-Fi ESP32</p></div>
 <div class="update-chip" id="lastUpdate">Đang tải dữ liệu...</div>
</section>
<section class="overview" aria-label="Thông số môi trường">
 <article class="card aqi-card" id="aqiPanel">
  <div><div class="aqi-eyebrow">Chất lượng không khí</div><div class="aqi-sub">Chỉ số AQI dựa trên PM2.5</div></div>
  <div class="aqi-main"><div><div class="aqi-value" id="aqi">--</div><div class="aqi-description" id="quality">Đang nhận dữ liệu</div><div class="aqi-caption">AQI · US EPA PM2.5</div></div>
  <div class="aqi-icon" aria-hidden="true"><svg viewBox="0 0 70 70"><circle cx="35" cy="35" r="24" stroke-dasharray="5 7"/><path d="M17 42c6-8 13 8 20 0 6-7 12-7 17 0"/><path d="M20 31c5-7 11 6 17 0s10-6 14 0"/><path d="M26 21c4-4 8 4 12 0"/></svg></div></div>
  <div class="aqi-scale"><div class="scale-track" aria-hidden="true"><i></i><i></i><i></i><i></i><i></i><i></i></div><div class="scale-labels"><strong>0 · Tốt</strong><span>Trung bình</span><span>Nguy hại · 500</span></div></div>
 </article>
 <div class="metrics-grid">
  <article class="card metric"><div class="metric-title"><div class="metric-label">CO₂</div><div class="metric-icon"><svg viewBox="0 0 24 24"><circle cx="9" cy="12" r="5"/><path d="M14 10h5l2 2-2 2h-5"/></svg></div></div><div><div class="metric-number"><span id="co2">--</span><span class="metric-unit">ppm</span></div><div class="metric-sensor" id="co2Source">Chờ dữ liệu</div></div></article>
  <article class="card metric"><div class="metric-title"><div class="metric-label">PM2.5</div><div class="metric-icon teal"><svg viewBox="0 0 24 24"><circle cx="5" cy="7" r="1.5"/><circle cx="15" cy="5" r="1.5"/><circle cx="19" cy="15" r="2"/><circle cx="8" cy="17" r="2"/></svg></div></div><div><div class="metric-number"><span id="pm25">--</span><span class="metric-unit">µg/m³</span></div><div class="metric-sensor">PMS7003</div></div></article>
  <article class="card metric"><div class="metric-title"><div class="metric-label">PM10</div><div class="metric-icon"><svg viewBox="0 0 24 24"><path d="M3 7h12m-8 5h14M3 17h12"/><circle cx="17" cy="7" r="2"/><circle cx="5" cy="12" r="2"/></svg></div></div><div><div class="metric-number"><span id="pm10">--</span><span class="metric-unit">µg/m³</span></div><div class="metric-sensor">PMS7003</div></div></article>
  <article class="card metric"><div class="metric-title"><div class="metric-label">TVOC</div><div class="metric-icon teal"><svg viewBox="0 0 24 24"><path d="M6 20c-3-3 3-5 0-8S8 6 6 3m6 17c-3-3 3-5 0-8s2-6 0-9m6 17c-3-3 3-5 0-8s2-6 0-9"/></svg></div></div><div><div class="metric-number"><span id="tvoc">--</span><span class="metric-unit">ppb</span></div><div class="metric-sensor">CCS811</div></div></article>
  <article class="card metric"><div class="metric-title"><div class="metric-label">Nhiệt độ</div><div class="metric-icon"><svg viewBox="0 0 24 24"><path d="M10 15V5a3 3 0 0 1 6 0v10a5 5 0 1 1-6 0z"/><path d="M13 11v8"/></svg></div></div><div><div class="metric-number"><span id="temp">--</span><span class="metric-unit">°C</span></div><div class="metric-sensor">SCD41</div></div></article>
  <article class="card metric"><div class="metric-title"><div class="metric-label">Độ ẩm</div><div class="metric-icon teal"><svg viewBox="0 0 24 24"><path d="M12 3C8 9 5 13 5 16a7 7 0 0 0 14 0c0-3-3-7-7-13z"/><path d="M9 17a3 3 0 0 0 3 3"/></svg></div></div><div><div class="metric-number"><span id="hum">--</span><span class="metric-unit">%RH</span></div><div class="metric-sensor">SCD41</div></div></article>
 </div>
</section>
<section class="alertbar unavailable" id="alertBar" aria-live="polite">
 <div class="alertleft"><div class="alertmark"><svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="9"/><path d="M12 7v6m0 4h.01"/></svg></div><div><div class="alerttitle" id="alertTitle">Trạng thái môi trường</div><div class="alerttext" id="alertText">Đang chờ dữ liệu để đánh giá ngưỡng cảnh báo.</div></div></div>
 <div class="alertstatus" id="alertStatus">Đang kiểm tra</div>
</section>
<div class="lower-grid">
<section class="card chart-card" id="history"><div class="section-head"><div><h2>Lịch sử đo</h2><p>Lịch sử cảm biến · CO₂ chỉ gồm mẫu đo thực</p></div></div>
 <div class="tabbar" role="group" aria-label="Chọn thông số biểu đồ">
 <button class="chart-tab" data-series="co2" aria-pressed="true">CO₂</button>
 <button class="chart-tab" data-series="pm2_5" aria-pressed="false">PM2.5</button>
 <button class="chart-tab" data-series="aqi" aria-pressed="false">AQI</button>
 <button class="chart-tab" data-series="tvoc" aria-pressed="false">TVOC</button>
 <button class="chart-tab" data-series="temperature" aria-pressed="false">Nhiệt độ</button>
 <button class="chart-tab" data-series="humidity" aria-pressed="false">Độ ẩm</button>
 </div>
 <div class="chart-container"><canvas id="historyChart" aria-label="Biểu đồ đo lịch sử"></canvas><div class="chart-empty" id="chartEmpty">Đang tải dữ liệu lịch sử...</div></div>
 <div class="chart-foot"><span id="chartRange">Tối đa 120 mẫu gần nhất · Lưu 1 phút/mẫu</span><span>Lưu tại ESP32</span></div>
</section>
<section class="card devices-card" id="devices"><div class="section-head"><div><h2>Trạng thái thiết bị</h2><p>Kiểm tra kết nối các cảm biến</p></div></div>
 <div class="devices-list">
  <div class="device-row"><div class="device-symbol"><svg viewBox="0 0 24 24"><rect x="4" y="4" width="16" height="16" rx="3"/><path d="M8 10h8m-8 4h8"/></svg></div><div class="device-copy"><div class="device-name">PMS7003</div><div class="device-meta">PM1.0 · PM2.5 · PM10</div></div><div class="device-status wait" id="pmsState">Chờ dữ liệu</div></div>
  <div class="device-row"><div class="device-symbol"><svg viewBox="0 0 24 24"><rect x="5" y="5" width="14" height="14" rx="3"/><path d="M9 12h6m-3-3v6"/></svg></div><div class="device-copy"><div class="device-name">SCD41</div><div class="device-meta">CO₂</div></div><div class="device-status wait" id="scdState">Chờ dữ liệu</div></div>
  <div class="device-row"><div class="device-symbol"><svg viewBox="0 0 24 24"><path d="M8 15V6a3 3 0 0 1 6 0v9a4 4 0 1 1-6 0z"/><path d="M18 8v8"/></svg></div><div class="device-copy"><div class="device-name">Nhiệt độ & độ ẩm</div><div class="device-meta">Đọc từ SCD41</div></div><div class="device-status wait" id="envState">Chờ dữ liệu</div></div>
  <div class="device-row"><div class="device-symbol"><svg viewBox="0 0 24 24"><path d="M6 19c-3-3 3-5 0-8s2-5 0-7m6 15c-3-3 3-5 0-8s2-5 0-7m6 15c-3-3 3-5 0-8s2-5 0-7"/></svg></div><div class="device-copy"><div class="device-name">CCS811</div><div class="device-meta">TVOC</div></div><div class="device-status wait" id="ccsState">Chờ dữ liệu</div></div>
 </div>
 <div class="local-note"><strong>Truy cập bằng điện thoại</strong><p>Kết nối Wi-Fi <b>IAQ-EDU-H102</b>, rồi mở <b>http://192.168.4.1</b>. Không cần Internet.</p></div>
</section>
</div>
<footer class="page-footer"><span><b>IAQ-EDU Monitor</b> · PBL5 · Giám sát trong mạng nội bộ</span><span>AQI từ PM2.5</span></footer>
</main>
<script>
(function(){
'use strict';
const $=id=>document.getElementById(id);
const fmt=(v,dec=0)=>typeof v==='number'&&Number.isFinite(v)?v.toLocaleString('vi-VN',{minimumFractionDigits:dec,maximumFractionDigits:dec}):'--';
const seriesNames={co2:'CO₂',pm2_5:'PM2.5',aqi:'AQI',tvoc:'TVOC',temperature:'Nhiệt độ',humidity:'Độ ẩm'};
let records=[],selectedSeries='co2',online=false,historyBusy=false;
function setSensor(id,ok){let el=$(id);el.textContent=ok?'Hoạt động':'Mất dữ liệu';el.className='device-status '+(ok?'':'fail')}
function setAlerts(d){
 const sensors=d.sensors||{},issues=[];
 if(sensors.pms&&d.aqi!==null&&d.aqi>150)issues.push('AQI vượt 150');
 if(sensors.pms&&d.pm2_5!==null&&d.pm2_5>65)issues.push('PM2.5 vượt 65 µg/m³');
 if((sensors.scd||d.co2_source==='estimated')&&d.co2!==null&&d.co2>1500)issues.push(d.co2_source==='estimated'?'CO₂ mô phỏng vượt 1.500 ppm':'CO₂ vượt 1.500 ppm');
 if(sensors.environment&&d.temperature!==null&&d.temperature>38)issues.push('Nhiệt độ trên 38°C');
 const bar=$('alertBar');
 if(issues.length){bar.className='alertbar warn';$('alertTitle').textContent='Cảnh báo chất lượng không khí';$('alertText').textContent=issues.join(' · ');$('alertStatus').textContent='Vượt ngưỡng';}
 else if(!sensors.pms&&!sensors.scd&&!sensors.environment){bar.className='alertbar unavailable';$('alertTitle').textContent='Chưa có dữ liệu để đánh giá';$('alertText').textContent='Hệ thống đang chờ dữ liệu từ cảm biến.';$('alertStatus').textContent='Đang kiểm tra';}
 else {bar.className='alertbar';$('alertTitle').textContent='Chỉ số trong ngưỡng cảnh báo';$('alertText').textContent='Không có giá trị hợp lệ nào vượt ngưỡng cảnh báo của thiết bị.';$('alertStatus').textContent='Bình thường';}
}
async function refresh(){
 try{
  const r=await fetch('/api/status',{cache:'no-store'});if(!r.ok)throw Error('status');
  const d=await r.json();online=true;$('online').className='connect';$('onlineText').textContent='Đang hoạt động';
  $('room').textContent=d.room_name||d.room_id||'Phòng học';$('roomTag').textContent=d.room_id||'Phòng học';
  $('aqi').textContent=fmt(d.aqi);$('quality').textContent=d.quality||'Chưa đủ dữ liệu';
  $('co2Source').textContent=d.co2_source==='estimated'?'Mô phỏng (demo)':d.co2_source==='sensor'?'SCD41':'Chưa có dữ liệu';
  $('co2').textContent=fmt(d.co2);$('pm25').textContent=fmt(d.pm2_5);$('pm10').textContent=fmt(d.pm10);
  $('tvoc').textContent=fmt(d.tvoc);$('temp').textContent=fmt(d.temperature,1);$('hum').textContent=fmt(d.humidity,1);
  const a=d.aqi;$('aqiPanel').className='card aqi-card '+(typeof a!=='number'?'':a<=50?'good':a<=100?'moderate':'bad');
  const s=d.sensors||{};setSensor('pmsState',!!s.pms);setSensor('scdState',!!s.scd);setSensor('envState',!!s.environment);setSensor('ccsState',!!s.ccs);
  setAlerts(d);$('lastUpdate').textContent='Cập nhật '+new Date().toLocaleTimeString('vi-VN');
 }catch(err){online=false;$('online').className='connect off';$('onlineText').textContent='Mất kết nối';$('lastUpdate').textContent='Không kết nối được ESP32';}
}
async function loadHistory(){
 if(historyBusy)return;historyBusy=true;
 try{const r=await fetch('/api/history?limit=120',{cache:'no-store'});if(!r.ok)throw Error('history');const d=await r.json();records=Array.isArray(d)?d:[];drawHistory();}
 catch(err){$('chartEmpty').style.display='flex';$('chartEmpty').textContent='Chưa đọc được dữ liệu lịch sử từ ESP32.';}
 finally{historyBusy=false;}
}
function drawHistory(){
 const c=$('historyChart'),parent=c.parentElement,rect=parent.getBoundingClientRect(),w=Math.max(220,rect.width),h=Math.max(160,rect.height);
 if(!w||!h)return;
 const ratio=Math.min(window.devicePixelRatio||1,2);c.width=Math.round(w*ratio);c.height=Math.round(h*ratio);
 const ctx=c.getContext('2d');ctx.setTransform(ratio,0,0,ratio,0,0);ctx.clearRect(0,0,w,h);
 const points=records.map((r,i)=>({i:i,value:(selectedSeries==='co2' ? r.co2_source==='sensor' : selectedSeries==='tvoc' ? r.sensors.ccs : ['aqi','pm2_5'].includes(selectedSeries) ? r.sensors.pms : r.sensors.scd) ? r[selectedSeries] : null})).filter(p=>typeof p.value==='number'&&Number.isFinite(p.value));
 const empty=$('chartEmpty');if(!points.length){empty.style.display='flex';empty.textContent=records.length?'Chưa có dữ liệu hợp lệ cho '+seriesNames[selectedSeries]+'.':'Chưa có lịch sử đo. Vui lòng chờ hệ thống lưu mẫu đầu tiên.';return}
 empty.style.display='none';
 const left=48,right=w-13,top=12,bottom=h-29;let min=Math.min(...points.map(p=>p.value)),max=Math.max(...points.map(p=>p.value));
 const pad=Math.max((max-min)*.17,selectedSeries==='temperature'||selectedSeries==='humidity'?.5:1);min=Math.max(0,min-pad);max=max+pad;
 if(max<=min)max=min+1;
 const x=i=>left+i/Math.max(records.length-1,1)*(right-left),y=v=>bottom-(v-min)/(max-min)*(bottom-top);
 ctx.font='10px system-ui';ctx.textAlign='right';ctx.fillStyle='#93a8b6';ctx.strokeStyle='#eaf0f5';ctx.lineWidth=1;
 for(let i=0;i<=4;i++){const val=min+(max-min)*i/4,yy=y(val);ctx.beginPath();ctx.moveTo(left,yy);ctx.lineTo(right,yy);ctx.stroke();ctx.fillText(selectedSeries==='temperature'||selectedSeries==='humidity'?val.toFixed(1):Math.round(val).toString(),left-9,yy+3);}
 ctx.textAlign='left';ctx.fillText('Mẫu cũ',left,bottom+19);ctx.textAlign='right';ctx.fillText('Mẫu mới nhất',right,bottom+19);
 const lineColor=selectedSeries==='temperature'?'#d7894c':'#187cc6';
 // Only join consecutive valid records to avoid drawing through missing samples.
 const segments=[];let segment=[],last=-2;
 for(const p of points){if(p.i!==last+1&&segment.length){segments.push(segment);segment=[]}segment.push(p);last=p.i}
 if(segment.length)segments.push(segment);
 for(const seg of segments){
  if(seg.length>1){const gradient=ctx.createLinearGradient(0,top,0,bottom);gradient.addColorStop(0,'rgba(24,124,198,.16)');gradient.addColorStop(1,'rgba(24,124,198,0)');
   ctx.beginPath();ctx.moveTo(x(seg[0].i),bottom);ctx.lineTo(x(seg[0].i),y(seg[0].value));for(let i=1;i<seg.length;i++)ctx.lineTo(x(seg[i].i),y(seg[i].value));ctx.lineTo(x(seg[seg.length-1].i),bottom);ctx.closePath();ctx.fillStyle=gradient;ctx.fill();
  }
  ctx.beginPath();seg.forEach((p,i)=>i===0?ctx.moveTo(x(p.i),y(p.value)):ctx.lineTo(x(p.i),y(p.value)));ctx.strokeStyle=lineColor;ctx.lineWidth=2.5;ctx.lineJoin='round';ctx.lineCap='round';ctx.stroke();
 }
 const lastP=points[points.length-1];ctx.beginPath();ctx.arc(x(lastP.i),y(lastP.value),4,0,Math.PI*2);ctx.fillStyle=lineColor;ctx.fill();ctx.strokeStyle='#fff';ctx.lineWidth=2;ctx.stroke();
 $('chartRange').textContent=records.length+' mẫu gần nhất · Lưu 1 phút/mẫu';
}
Array.from(document.querySelectorAll('.chart-tab')).forEach(button=>button.addEventListener('click',()=>{
 selectedSeries=button.dataset.series;document.querySelectorAll('.chart-tab').forEach(b=>b.setAttribute('aria-pressed',b===button?'true':'false'));drawHistory();
}));
let resizeTimer=0;window.addEventListener('resize',()=>{clearTimeout(resizeTimer);resizeTimer=setTimeout(drawHistory,140)});
refresh();loadHistory();setInterval(refresh,2000);setInterval(loadHistory,60000);
})();
</script>
</body>
</html>

)rawliteral";
