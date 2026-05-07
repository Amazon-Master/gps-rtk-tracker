/*
 * web_dashboard.cpp — Lightweight ESP32 dashboard
 */

#include "web_dashboard.h"
#include "config.h"

#if ENABLE_WEB_DASHBOARD

#include <WiFi.h>
#include <math.h>
#include <Preferences.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "app_log.h"
#include "battery.h"
#include "gnss.h"
#include "leds.h"
#include "lora_p2p.h"
#include "lora_ttn.h"
#include "ntrip.h"
#include "radio_manager.h"
#include "runtime_config.h"

#ifdef __has_include
#if __has_include(<ESPmDNS.h>)
#include <ESPmDNS.h>
#define WEB_DASHBOARD_HAS_MDNS 1
#endif
#endif

#ifndef WEB_DASHBOARD_HAS_MDNS
#define WEB_DASHBOARD_HAS_MDNS 0
#endif

struct RoutePoint {
  double lat;
  double lon;
  float alt;
  float speed_knots;
  float course_deg;
  GnssFixType fixType;
  int numSats;
  unsigned long ms;
  double distance_m;
};

struct SurveyMark {
  char name[24];
  double lat;
  double lon;
  float alt;
  GnssFixType fixType;
  int numSats;
  unsigned long ms;
  uint16_t sampleCount;
  float rms_m;
  uint16_t duration_s;
};

enum DashboardStreamType {
  STREAM_NONE,
  STREAM_LOGS,
  STREAM_EXPORT_CSV,
  STREAM_EXPORT_JSON,
  STREAM_EXPORT_GEOJSON,
  STREAM_EXPORT_KML,
};

static const uint16_t WEB_STREAM_RECORDS_PER_PASS = 4;
static const int WEB_STREAM_MIN_WRITE_SPACE = 256;
static const unsigned long WEB_STREAM_TIMEOUT_MS = 5000;

static WiFiServer server(WEB_DASHBOARD_PORT);
static WiFiClient activeClient;
static RoutePoint route[WEB_ROUTE_MAX_POINTS];
static RoutePoint precisionHistory[WEB_PRECISION_MAX_POINTS];
static SurveyMark surveyMarks[WEB_SURVEY_MAX_MARKS];
static int routeCount = 0;
static int precisionCount = 0;
static int surveyMarkCount = 0;
static unsigned long fixModeMs[7] = {};
static unsigned long lastFixModeSampleMs = 0;
static unsigned long lastSampleMs = 0;
static unsigned long lastServerPollMs = 0;
static unsigned long requestStartMs = 0;
static unsigned long lastClientByteMs = 0;
static bool serverStarted = false;
static bool mdnsStarted = false;
static char statusJson[49152];
static char requestLine[2048];
static size_t requestLineLen = 0;
static bool requestLineComplete = false;
static char headerLine[256];
static size_t headerLineLen = 0;
static bool headersComplete = false;
static size_t requestContentLength = 0;
static char requestBody[2048];
static size_t requestBodyLen = 0;
static DashboardStreamType activeStream = STREAM_NONE;
static uint16_t streamIndex = 0;
static uint16_t streamCount = 0;
static unsigned long streamLastProgressMs = 0;
static unsigned long restartAtMs = 0;
static char logStreamSnapshot[WEB_LOG_MAX_LINES][WEB_LOG_LINE_LEN];

static void close_active_client();
static void dispatch_request();
static void load_survey_marks();
static void save_survey_marks();

static const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!doctype html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>GPS RTK Tracker</title>
  <style>
    :root{color-scheme:dark;--bg:#0c1116;--panel:#151d24;--line:#2a3945;--muted:#91a5b4;--text:#eef5f9;--ok:#50d890;--warn:#f2c14e;--bad:#ff6b6b;--blue:#67b7ff}
    *{box-sizing:border-box}
    body{font-family:system-ui,-apple-system,Segoe UI,sans-serif;margin:0;background:var(--bg);color:var(--text)}
    header{position:sticky;top:0;z-index:2;background:#0c1116f2;border-bottom:1px solid var(--line);padding:12px 14px}
    h1{font-size:1.1rem;margin:0 0 10px}
    nav{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}
    button,.link{border:1px solid var(--line);border-radius:7px;background:#18222b;color:var(--text);font-weight:700;padding:10px;text-align:center;text-decoration:none}
    input,select{border:1px solid var(--line);border-radius:7px;background:#18222b;color:var(--text);font-weight:700;padding:10px;min-width:0}
    button.active{background:var(--blue);color:#06111b;border-color:var(--blue)}
    .smallbtn{padding:7px 9px;font-size:.85rem}
    main{padding:14px;max-width:900px;margin:auto}
    .grid{display:grid;gap:10px;grid-template-columns:repeat(2,minmax(0,1fr))}
    .card{border:1px solid var(--line);border-radius:8px;padding:12px;background:var(--panel)}
    .wide{grid-column:1/-1}
    .label{color:var(--muted);font-size:.76rem;text-transform:uppercase;letter-spacing:.04em}
    .value{font-size:1.15rem;margin-top:4px;overflow-wrap:anywhere}
    canvas{width:100%;height:300px;background:#091018;border:1px solid var(--line);border-radius:8px;touch-action:none}
    canvas.sky{aspect-ratio:1/1;height:auto;max-height:520px}
    #map{width:100%;height:360px;border:1px solid var(--line);border-radius:8px;background:#091018}
    table{width:100%;border-collapse:collapse;font-size:.85rem}
    th,td{padding:6px;border-bottom:1px solid var(--line);text-align:left}
    th{color:var(--muted);font-weight:600}
    pre{white-space:pre-wrap;word-break:break-word;max-height:330px;overflow:auto;margin:0;color:#d2dee7;font-size:.82rem}
    .row{display:flex;gap:8px;flex-wrap:wrap}
    .chips{display:flex;gap:8px;flex-wrap:wrap;margin-top:8px}
    .chip{border:1px solid var(--line);border-radius:999px;padding:5px 8px;background:#101923;font-size:.85rem}
    .bar{height:10px;background:#243542;border-radius:999px;overflow:hidden;margin-top:5px}.bar span{display:block;height:100%;background:var(--blue)}
    .hide{display:none}
    .good{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}
    .formgrid{display:grid;gap:8px;grid-template-columns:1fr}
    .hint{color:var(--muted);font-size:.88rem;line-height:1.35;margin:7px 0 0}
    .modal{position:fixed;inset:0;z-index:5;background:#0009;display:flex;align-items:center;justify-content:center;padding:16px}
    .modal.hide{display:none}.modalbox{width:min(420px,100%);border:1px solid var(--line);border-radius:8px;background:var(--panel);padding:14px}
    @media(min-width:720px){nav{grid-template-columns:repeat(6,1fr)}.grid{grid-template-columns:repeat(4,minmax(0,1fr))}.formgrid{grid-template-columns:repeat(2,1fr)}canvas{height:420px}canvas.sky{height:auto}#map{height:460px}}
  </style>
  <link rel="stylesheet" href="https://unpkg.com/leaflet@1.9.4/dist/leaflet.css">
  <script src="https://unpkg.com/leaflet@1.9.4/dist/leaflet.js"></script>
</head>
<body>
  <header>
    <h1>GPS RTK Tracker</h1>
    <nav><button id="tabTrack" class="active" onclick="tab('track')">Track</button><button id="tabPrecision" onclick="tab('precision')">Precision</button><button id="tabRtk" onclick="tab('rtk')">RTK</button><button id="tabSurvey" onclick="tab('survey')">Survey</button><button id="tabSetup" onclick="tab('setup')">Setup</button><button id="tabDebug" onclick="tab('debug')">Debug</button></nav>
  </header>
  <main>
    <section id="track">
      <div class="grid">
        <div class="card"><div class="label">Fix</div><div id="fix" class="value">--</div></div>
        <div class="card"><div class="label">Sats / HDOP</div><div id="quality" class="value">--</div></div>
        <div class="card"><div class="label">Speed</div><div id="speed" class="value">--</div></div>
        <div class="card"><div class="label">Battery</div><div id="bat" class="value">--</div></div>
        <div class="card wide"><div class="row"><select id="histWindow" onchange="paint()"><option value="0">All retained</option><option value="300">Last 5 min</option><option value="1800">Last 30 min</option></select><button class="smallbtn" onclick="toggleMarks()">Marks</button><button class="smallbtn" onclick="clearHistory()">Clear track/precision</button></div><div id="clearMsgTrack" class="hint"></div></div>
        <div class="card wide"><div id="map"></div></div>
        <div class="card wide"><div class="row"><a id="mapsLink" class="link" target="_blank" rel="noopener">Open in Google Maps</a><button class="smallbtn" onclick="copyCoords()">Copy coordinates</button></div><div id="satRank" class="chips"></div></div>
        <div class="card wide"><div class="label">Position</div><div id="pos" class="value">--</div></div>
      </div>
    </section>
    <section id="precision" class="hide">
      <div class="grid">
        <div class="card"><div class="label">Points</div><div id="pPoints" class="value">--</div></div>
        <div class="card"><div class="label">RMS</div><div id="pRms" class="value">--</div></div>
        <div class="card"><div class="label">CEP50</div><div id="pCep" class="value">--</div></div>
        <div class="card"><div class="label">95% Radius</div><div id="p95" class="value">--</div></div>
        <div class="card"><div class="label">Max Radius</div><div id="pMax" class="value">--</div></div>
        <div class="card"><div class="label">Mean</div><div id="pMean" class="value">--</div></div>
        <div class="card wide"><div class="row"><button class="smallbtn" onclick="precisionView.z*=1.5;paint()">Zoom in</button><button class="smallbtn" onclick="precisionView.z/=1.5;paint()">Zoom out</button><button class="smallbtn" onclick="precisionView={z:1,x:0,y:0};paint()">Reset zoom</button><button class="smallbtn" onclick="clearHistory()">Clear points</button></div><div id="clearMsgPrecision" class="hint">You can also pinch/scroll to zoom and drag to pan the precision plot.</div></div>
        <div class="card wide"><canvas id="precisionPlot" width="720" height="420"></canvas></div>
      </div>
    </section>
    <section id="rtk" class="hide">
      <div class="grid">
        <div class="card"><div class="label">NTRIP State</div><div id="rtkState" class="value">--</div></div>
        <div class="card"><div class="label">RTCM Bytes</div><div id="rtkBytes" class="value">--</div></div>
        <div class="card"><div class="label">Last RTCM</div><div id="rtkLast" class="value">--</div></div>
        <div class="card"><div class="label">Stream Age</div><div id="rtkAge" class="value">--</div></div>
        <div class="card wide"><div class="label">Caster</div><div id="rtkCaster" class="value">--</div></div>
        <div class="card"><div class="label">GGA Sent</div><div id="rtkGga" class="value">--</div></div>
        <div class="card wide"><div class="label">Last GGA To Caster</div><div id="rtkGgaText" class="value">--</div><div class="hint">Raw means the original LG290P GGA is being forwarded. Synthetic means firmware had to build one from parsed coordinates.</div></div>
        <div class="card wide"><div class="label">Correction Diagnosis</div><div id="rtkDiag" class="value">--</div><div class="hint">If the stream is active but RTCM stays at 0 bytes, check mountpoint, account permission, and whether the caster requires a fresh raw GGA.</div></div>
        <div class="card"><div class="label">Socket Available</div><div id="rtkAvail" class="value">--</div></div>
        <div class="card"><div class="label">Usage</div><div id="rtkUsage" class="value">--</div></div>
        <div class="card wide"><div class="label">Last RTCM Sample Hex</div><pre id="rtkHex">--</pre></div>
        <div class="card wide"><div class="label">Fix Mode Time Since Boot</div><div id="fixBars"></div></div>
      </div>
    </section>
    <section id="survey" class="hide">
      <div class="grid">
        <div class="card wide"><div class="row"><input id="markName" placeholder="Point name"><button onclick="clearMarks()">Clear marks</button><button onclick="downloadExport('csv')">Export CSV</button><button onclick="downloadExport('json')">Export JSON</button></div><div class="hint">Marked points are saved on the tracker and included in exports with route and precision samples.</div></div>
        <div class="card wide"><div class="row"><select id="markAvg"><option value="0">Single sample</option><option value="10">Average 10 s</option><option value="30">Average 30 s</option><option value="60">Average 60 s</option></select><button onclick="markPoint()">Save survey point</button><button onclick="downloadExport('geojson')">Export GeoJSON</button><button onclick="downloadExport('kml')">Export KML</button></div><div class="hint">Averaging uses the retained precision samples already collected on the tracker. For serious marks, wait for RTK Float or RTK Fixed and use 30 or 60 seconds.</div></div>
        <div class="card wide"><div class="label">Marked Points</div><table><thead><tr><th>Name</th><th>Fix</th><th>Sats</th><th>RMS</th><th>Lat</th><th>Lon</th></tr></thead><tbody id="markRows"></tbody></table></div>
      </div>
    </section>
    <section id="setup" class="hide">
      <div class="grid">
        <div class="card wide"><div class="label">Setup AP</div><div id="setupState" class="value">--</div><div class="hint">If the tracker cannot join WiFi, it broadcasts GPS-RTK-Setup. Connect your phone to it and open 192.168.4.1.</div></div>
        <div class="card wide"><div class="row"><button onclick="scanWifi(true)">Scan networks</button><select id="wifiScan"></select><button onclick="useSelectedWifi()">Use selected</button></div><div id="scanMsg" class="hint">Scan fills the SSID box. Enter the password for your hotspot or WiFi, then save and reboot. WiFi Direct/printer entries can appear in scans; hidden SSIDs are filtered out.</div></div>
        <div class="card wide"><div class="label">Saved WiFi Networks</div><div class="row"><select id="wifiProfiles"></select><button onclick="selectSavedProfile()">Switch to saved</button><button onclick="forgetSavedProfile()">Forget saved</button></div><div id="profileMsg" class="hint">Use this to switch between home WiFi and phone hotspot without reflashing.</div></div>
        <div class="card wide"><div class="label">WiFi / NTRIP</div><div class="formgrid"><input id="cfgSsid" placeholder="WiFi SSID or hotspot name"><input id="cfgWifiPass" type="password" placeholder="WiFi password, blank keeps saved value"><input id="cfgHost" placeholder="NTRIP caster host or IP"><input id="cfgPort" type="number" placeholder="NTRIP port, usually 2101"><input id="cfgMount" placeholder="Mountpoint, example VRS_RTCM3"><input id="cfgUser" placeholder="NTRIP username"><input id="cfgNtripPass" type="password" placeholder="NTRIP password, blank keeps saved value"></div><div class="hint">WiFi connects the tracker to your hotspot. NTRIP is the correction stream for RTK: caster host/IP, port, mountpoint, user, and password must match your correction provider.</div></div>
        <div class="card wide"><div class="label">Radio</div><div class="formgrid"><select id="cfgRadio"><option value="off">Radio off</option><option value="p2p">P2P LoRa</option><option value="ttn">TTN LoRaWAN</option></select><select id="cfgP2pTx"><option value="0">P2P TX off</option><option value="1">P2P TX on</option></select></div><div class="hint">Radio off is safest while debugging RTK. P2P is direct tracker-to-receiver LoRa and needs P2P TX on. TTN sends low-rate packets to The Things Network after join succeeds.</div></div>
        <div class="card wide"><div class="label">TTN LoRaWAN</div><div class="formgrid"><input id="cfgTtnDev" placeholder="DevEUI hex, 16 chars"><input id="cfgTtnJoin" placeholder="JoinEUI/AppEUI hex, 16 chars"><input id="cfgTtnKey" type="password" placeholder="AppKey hex, 32 chars, blank keeps saved value"><select id="cfgTtnSub"><option value="1">US915 sub-band 1</option><option value="2">US915 sub-band 2</option><option value="3">US915 sub-band 3</option><option value="4">US915 sub-band 4</option><option value="5">US915 sub-band 5</option><option value="6">US915 sub-band 6</option><option value="7">US915 sub-band 7</option><option value="8">US915 sub-band 8</option></select><input id="cfgTtnInterval" type="number" min="300" step="60" placeholder="Breadcrumb interval seconds"><select id="cfgTtnMarks"><option value="1">Send marked points</option><option value="0">Do not send marks</option></select><select id="cfgTtnBread"><option value="1">Send breadcrumbs</option><option value="0">Do not send breadcrumbs</option></select></div><div class="hint">DevEUI identifies this tracker, JoinEUI identifies the TTN application, and AppKey is the private join key. US915 sub-band must match your TTN gateway/channel plan.</div></div>
        <div class="card wide"><button onclick="saveSetup()">Save and reboot</button><div id="setupMsg" class="value">--</div></div>
      </div>
    </section>
    <section id="debug" class="hide">
      <div class="grid">
        <div class="card"><div class="label">WiFi</div><div id="wifi" class="value">--</div></div>
        <div class="card"><div class="label">Heap</div><div id="heap" class="value">--</div></div>
        <div class="card"><div class="label">NTRIP</div><div id="ntrip" class="value">--</div></div>
        <div class="card"><div class="label">LoRa</div><div id="lora" class="value">--</div></div>
        <div class="card wide"><div class="row"><button onclick="downloadExport('csv')">Download CSV</button><button onclick="downloadExport('json')">Download JSON</button><button onclick="clearHistory()">Clear track/precision</button></div><div id="clearMsgDebug" class="hint"></div></div>
        <div class="card wide"><div class="label">Hardware Tests</div><div class="row"><button class="smallbtn" onclick="hwTest('led_red')">LED red</button><button class="smallbtn" onclick="hwTest('led_green')">LED green</button><button class="smallbtn" onclick="hwTest('led_blue')">LED blue</button><button class="smallbtn" onclick="hwTest('led_off')">LED off</button><button class="smallbtn" onclick="hwTest('battery')">Read battery</button><button class="smallbtn" onclick="hwTest('rtk_pin')">Read RTK pin</button><button class="smallbtn" onclick="hwTest('gnss_reset')">GNSS reset</button><button class="smallbtn" onclick="hwTest('radio_test')">Radio test TX</button></div><div id="hwMsg" class="hint">Use these during bench bring-up to verify board pins and radio behavior.</div></div>
        <div class="card wide"><div class="label">Sky View</div><canvas id="skyPlot" class="sky" width="520" height="520"></canvas></div>
        <div class="card wide"><div class="label">Satellites</div><table><thead><tr><th>ID</th><th>El</th><th>Az</th><th>SNR</th><th>Use</th></tr></thead><tbody id="satRows"></tbody></table></div>
        <div class="card wide"><div class="label">Logs</div><pre id="logs">--</pre></div>
        <div class="card wide"><div class="label">Status JSON</div><pre id="raw">--</pre></div>
      </div>
    </section>
  </main>
  <div id="wifiPassModal" class="modal hide">
    <div class="modalbox">
      <div class="label">WiFi Password</div>
      <div id="wifiPassTitle" class="value">--</div>
      <input id="wifiPassPrompt" type="password" placeholder="Network password" style="width:100%;margin-top:10px">
      <div class="row" style="margin-top:10px"><button onclick="closeWifiPass(true)">Use password</button><button onclick="closeWifiPass(false)">Cancel</button></div>
      <div class="hint">This fills the WiFi password box below. Save and reboot when the rest of setup looks right.</div>
    </div>
  </div>
  <script>
    let current='track', lastStatus=null, lastDebug=null, lastSetup=null, refreshBusy=false, debugPoll=0, precisionView={z:1,x:0,y:0}, showMarks=true, setupDirty=false, setupHydrated=false, setupDirtyBound=false, wifiScanNetworks=[], wifiProfiles=[], wifiScanPoll=null, pendingWifiSsid='';
    let map=null, marker=null, routeLine=null, radius50=null, radius95=null, markLayer=null;
    function $(id){return document.getElementById(id)}
    function tab(name){
      current=name;
      ['track','precision','rtk','survey','setup','debug'].forEach(n=>$(n).classList.toggle('hide',n!==name));
      ['Track','Precision','Rtk','Survey','Setup','Debug'].forEach(n=>$('tab'+n).classList.toggle('active',n.toLowerCase()===name));
      if(name==='setup'&&!setupHydrated)loadSetup(true);
      paint();
    }
    function fixClass(s){return s.gnss.fix_valid?(s.gnss.fix_type>=4?'good':'warn'):'bad'}
    function meters(a){return isFinite(a)?(a<1?(a*100).toFixed(0)+' cm':a<10?a.toFixed(2)+' m':a.toFixed(1)+' m'):'--'}
    function fitCanvas(c,square){
      const dpr=Math.max(1,window.devicePixelRatio||1),r=c.getBoundingClientRect();
      const cssW=Math.max(240,Math.floor(r.width)),cssH=square?cssW:Math.max(220,Math.floor(r.height||300));
      const w=Math.floor(cssW*dpr),h=Math.floor(cssH*dpr);
      if(c.width!==w||c.height!==h){c.width=w;c.height=h;}
      return {w,h,dpr};
    }
    function project(points){
      if(!points.length)return [];
      const lat0=points.reduce((a,p)=>a+p.lat,0)/points.length, lon0=points.reduce((a,p)=>a+p.lon,0)/points.length;
      const kLat=111320, kLon=111320*Math.cos(lat0*Math.PI/180);
      return points.map(p=>({x:(p.lon-lon0)*kLon,y:(p.lat-lat0)*kLat,p}));
    }
    function historyPoints(s,kind){
      const pts=(kind==='precision'?(s.precision||[]):(s.route||[]));
      const sel=$('histWindow'),sec=sel?parseInt(sel.value,10):0;
      if(!sec||!s.uptime_ms)return pts;
      const cutoff=s.uptime_ms-sec*1000;
      return pts.filter(p=>p.ms>=cutoff);
    }
    function initMap(){
      if(map||typeof L==='undefined')return;
      const osm=L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:20,attribution:'&copy; OpenStreetMap contributors'});
      const img=L.tileLayer('https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}',{maxZoom:19,attribution:'Tiles &copy; Esri'});
      const vcgi=L.tileLayer('https://maps.vcgi.vermont.gov/arcgis/rest/services/EGC_services/IMG_VCGI_CLR_WM_CACHE/ImageServer/tile/{z}/{y}/{x}',{maxZoom:23,attribution:'Imagery &copy; VCGI'});
      map=L.map('map',{layers:[vcgi],zoomControl:true,maxZoom:23}).setView([44.4759,-73.2121],20);
      L.control.layers({'VT Ortho':vcgi,'Street':osm,'Esri Satellite':img},null,{position:'topright'}).addTo(map);
    }
    function updateMap(s){
      if(typeof L==='undefined')return;
      initMap();
      if(!map||!s.gnss.fix_valid)return;
      const ll=[s.gnss.lat,s.gnss.lon];
      if(!marker){marker=L.circleMarker(ll,{radius:7,color:'#50d890',weight:3,fillOpacity:.8}).addTo(map);}
      marker.setLatLng(ll).bindPopup(s.gnss.fix_label+'<br>'+s.gnss.lat.toFixed(9)+', '+s.gnss.lon.toFixed(9));
      const pts=historyPoints(s,'route').map(p=>[p.lat,p.lon]);
      if(!routeLine){routeLine=L.polyline(pts,{color:'#67b7ff',weight:3}).addTo(map);}else{routeLine.setLatLngs(pts);}
      if(!markLayer)markLayer=L.layerGroup().addTo(map);
      markLayer.clearLayers();
      if(showMarks)(s.marks||[]).forEach(m=>L.marker([m.lat,m.lon]).bindPopup((m.name||'Point')+'<br>'+m.lat.toFixed(9)+', '+m.lon.toFixed(9)).addTo(markLayer));
      const ps=precisionStats(historyPoints(s,'precision'));
      if(ps&&isFinite(ps.meanLat)&&isFinite(ps.meanLon)){
        const center=[ps.meanLat,ps.meanLon];
        if(!radius50){radius50=L.circle(center,{radius:Math.max(ps.cep50,.01),color:'#50d890',weight:2,fill:false}).addTo(map);}else{radius50.setLatLng(center).setRadius(Math.max(ps.cep50,.01));}
        if(!radius95){radius95=L.circle(center,{radius:Math.max(ps.r95,.01),color:'#f2c14e',weight:2,fill:false}).addTo(map);}else{radius95.setLatLng(center).setRadius(Math.max(ps.r95,.01));}
      }else{
        if(radius50){map.removeLayer(radius50);radius50=null;}
        if(radius95){map.removeLayer(radius95);radius95=null;}
      }
      if(!map._gpsCentered){map.setView(ll,21);map._gpsCentered=true;}
    }
    function draw(canvasId, pts, scatter, stats, zoom, view){
      const c=$(canvasId), g=c.getContext('2d'), size=fitCanvas(c,false), w=size.w, h=size.h;
      g.clearRect(0,0,w,h);g.fillStyle='#091018';g.fillRect(0,0,w,h);
      g.strokeStyle='#20313d';g.lineWidth=1;for(let i=1;i<4;i++){g.beginPath();g.moveTo(i*w/4,0);g.lineTo(i*w/4,h);g.moveTo(0,i*h/4);g.lineTo(w,i*h/4);g.stroke();}
      if(!pts.length)return;
      const radialMax=Math.max(...pts.map(p=>Math.hypot(p.x,p.y)));
      const max=scatter&&stats?Math.max(0.02,Math.min(Math.max(radialMax,0.02),Math.max((stats.r95||0)*1.35,(stats.cep50||0)*2,0.02))):Math.max(1,radialMax);
      const scale=Math.min(w,h)*0.44/max*(zoom||1), cx=w/2+((view&&view.x)||0)*size.dpr, cy=h/2+((view&&view.y)||0)*size.dpr;
      if(scatter&&stats){[['#50d890',stats.cep50],['#f2c14e',stats.r95]].forEach(r=>{if(isFinite(r[1])&&r[1]>0){g.strokeStyle=r[0];g.lineWidth=2;g.beginPath();g.arc(cx,cy,r[1]*scale,0,7);g.stroke();}});}
      if(!scatter){g.strokeStyle='#67b7ff';g.lineWidth=3;g.beginPath();pts.forEach((p,i)=>{const x=cx+p.x*scale,y=cy-p.y*scale;i?g.lineTo(x,y):g.moveTo(x,y)});g.stroke();}
      pts.forEach((p,i)=>{g.fillStyle=i===pts.length-1?'#50d890':'#f2c14e';g.beginPath();g.arc(cx+p.x*scale,cy-p.y*scale,scatter?3:4,0,7);g.fill();});
      g.fillStyle='#91a5b4';g.fillText('edge radius '+meters(max/(zoom||1)),10,18);if(scatter&&stats){g.fillText('pinch/scroll zoom  drag pan  green 50%  yellow 95%  zoom '+(zoom||1).toFixed(1)+'x',10,34);}
    }
    function installPlotGestures(id,view,repaint){
      const el=$(id);if(!el)return;const pts=new Map();let lastDist=0;
      const clamp=()=>{view.z=Math.max(.25,Math.min(80,view.z));};
      el.addEventListener('wheel',e=>{e.preventDefault();view.z*=e.deltaY<0?1.22:1/1.22;clamp();repaint();},{passive:false});
      el.addEventListener('pointerdown',e=>{el.setPointerCapture(e.pointerId);pts.set(e.pointerId,{x:e.clientX,y:e.clientY});lastDist=0;});
      el.addEventListener('pointerup',e=>{pts.delete(e.pointerId);lastDist=0;});
      el.addEventListener('pointercancel',e=>{pts.delete(e.pointerId);lastDist=0;});
      el.addEventListener('pointermove',e=>{
        if(!pts.has(e.pointerId))return;
        const prev=pts.get(e.pointerId);pts.set(e.pointerId,{x:e.clientX,y:e.clientY});
        const a=[...pts.values()];
        if(a.length===1){view.x+=e.clientX-prev.x;view.y+=e.clientY-prev.y;repaint();}
        else if(a.length>=2){const d=Math.hypot(a[0].x-a[1].x,a[0].y-a[1].y);if(lastDist>0){view.z*=d/lastDist;clamp();repaint();}lastDist=d;}
      });
    }
    function precisionStats(points){
      const pts=project(points), n=pts.length;if(!n)return null;
      const meanLat=points.reduce((a,p)=>a+p.lat,0)/n, meanLon=points.reduce((a,p)=>a+p.lon,0)/n;
      let sum=0,max=0,rs=[];pts.forEach(p=>{const r=Math.hypot(p.x,p.y);rs.push(r);sum+=r*r;if(r>max)max=r});rs.sort((a,b)=>a-b);
      return {pts,n,meanLat,meanLon,rms:Math.sqrt(sum/n),max,cep50:rs[Math.floor((n-1)*0.50)],r95:rs[Math.floor((n-1)*0.95)]};
    }
    function satKey(s){const t=typeof s==='string'?s:(s.talker||'GN'),prn=typeof s==='string'?0:(s.prn||0);return t==='GP'&&(prn>32||prn>=120)?'SBAS':t;}
    function satMeta(s){
      const k=satKey(s);
      if(k==='SBAS')return {n:'SBAS augmentation',f:'SBAS',c:'#9be564',band:'augmentation'};
      if(k==='GP')return {n:'USA GPS',f:String.fromCodePoint(0x1F1FA,0x1F1F8),c:'#67b7ff',band:'GNSS'};
      if(k==='GL')return {n:'Russia GLONASS',f:String.fromCodePoint(0x1F1F7,0x1F1FA),c:'#ff6b6b',band:'GNSS'};
      if(k==='GA')return {n:'EU Galileo',f:String.fromCodePoint(0x1F1EA,0x1F1FA),c:'#50d890',band:'GNSS'};
      if(k==='GB'||k==='BD')return {n:'China BeiDou',f:String.fromCodePoint(0x1F1E8,0x1F1F3),c:'#f2c14e',band:'GNSS'};
      if(k==='GQ')return {n:'Japan QZSS',f:String.fromCodePoint(0x1F1EF,0x1F1F5),c:'#c792ea',band:'regional'};
      return {n:'Mixed GNSS',f:String.fromCodePoint(0x1F310),c:'#d2dee7',band:'mixed'};
    }
    function satSignalBand(s){
      const sig=s.signal==null?-1:s.signal,k=satKey(s);
      if(sig<0)return 'signal unknown';
      if(k==='GP')return sig===1?'L1 C/A':sig===5?'L2C':sig===6?'L5':'sig '+sig;
      if(k==='GA')return sig===1?'E1':sig===5?'E5a':sig===7?'E5b':sig===8?'E5 AltBOC':'sig '+sig;
      if(k==='GB'||k==='BD')return sig===1?'B1I':sig===3?'B1C':sig===5?'B2a':sig===7?'B2I/B2b':'sig '+sig;
      if(k==='GL')return sig===1?'G1 C/A':sig===3?'G2 C/A':'sig '+sig;
      if(k==='GQ')return sig===1?'L1 C/A':sig===4?'L1S':sig===5?'L2C':sig===6?'L5':'sig '+sig;
      if(k==='SBAS')return 'L1 augmentation';
      return 'sig '+sig;
    }
    function satRanking(sats){
      const m={};sats.forEach(x=>{const k=satKey(x);if(!m[k])m[k]={total:0,used:0,snr:0,snrN:0,high:0,bands:{}};m[k].total++;if(x.used)m[k].used++;if(x.snr>=0){m[k].snr+=x.snr;m[k].snrN++;}if(x.elev>=45)m[k].high++;const b=satSignalBand(x);m[k].bands[b]=(m[k].bands[b]||0)+1;});
      const max=Math.max(1,...Object.keys(m).map(k=>m[k].total)),usedAll=sats.filter(x=>x.used).length;
      return '<div class=chip style="min-width:240px">All satellites: '+usedAll+' used / '+sats.length+' visible<div class=hint>Used means listed by GSA as part of the current solution.</div></div>'+Object.keys(m).sort((a,b)=>m[b].used-m[a].used||m[b].total-m[a].total).map(k=>{const x=satMeta(k),pct=100*m[k].total/max,avg=m[k].snrN?(m[k].snr/m[k].snrN).toFixed(0):'--',bands=Object.keys(m[k].bands).sort((a,b)=>m[k].bands[b]-m[k].bands[a]).join(', ');return '<div class=chip style="min-width:240px">'+x.f+' '+x.n+': '+m[k].used+' used / '+m[k].total+' visible, high '+m[k].high+', avg '+avg+' dB-Hz<div class=bar title="Relative visible count"><span style="width:'+pct+'%;background:'+x.c+'"></span></div><div class=hint>Signals: '+escapeHtml(bands||x.band)+(k==='SBAS'?'. Tracked SBAS may not appear as used in GSA when RTK/NTRIP or GNSS solution selection does not apply it directly.':'')+'</div></div>';}).join('');
    }
    function drawSky(sats){
      const c=$('skyPlot'),g=c.getContext('2d'),size=fitCanvas(c,true),w=size.w,h=size.h,cx=w/2,cy=h/2,r=Math.min(w,h)*.40;
      g.clearRect(0,0,w,h);g.fillStyle='#091018';g.fillRect(0,0,w,h);g.strokeStyle='#20313d';g.lineWidth=1;
      g.font=Math.max(12,Math.floor(w/42))+'px system-ui,-apple-system,Segoe UI,sans-serif';
      [[1,'0 deg'],[.66,'30 deg'],[.33,'60 deg']].forEach(q=>{g.beginPath();g.arc(cx,cy,r*q[0],0,7);g.stroke();g.fillStyle='#91a5b4';g.fillText(q[1],cx+5,cy-r*q[0]+12);});
      g.beginPath();g.moveTo(cx-r,cy);g.lineTo(cx+r,cy);g.moveTo(cx,cy-r);g.lineTo(cx,cy+r);g.stroke();
      g.fillStyle='#91a5b4';g.fillText('N',cx-4,cy-r-8);g.fillText('E',cx+r+6,cy+4);g.fillText('S',cx-4,cy+r+16);g.fillText('W',cx-r-14,cy+4);
      sats.forEach(s=>{if(s.az<0||s.elev<0)return;const rr=r*(90-s.elev)/90,a=(s.az-90)*Math.PI/180,x=cx+Math.cos(a)*rr,y=cy+Math.sin(a)*rr,meta=satMeta(s),dot=Math.max(15,w/34);g.textAlign='center';g.textBaseline='middle';if(s.used){g.strokeStyle='#eef5f9';g.lineWidth=2;g.beginPath();g.arc(x,y,dot*.56,0,7);g.stroke();}g.fillStyle='#091018';g.beginPath();g.arc(x,y,dot*.45,0,7);g.fill();g.font=dot+'px system-ui,-apple-system,Segoe UI,sans-serif';g.fillText(meta.f,x,y);g.textAlign='left';g.textBaseline='alphabetic';g.font=Math.max(11,Math.floor(w/48))+'px system-ui,-apple-system,Segoe UI,sans-serif';g.fillStyle='#d2dee7';g.fillText((s.talker||'')+s.prn,x+dot*.55,y+4);});
    }
    function googleMapsUrl(s){return s&&s.gnss.fix_valid?'https://www.google.com/maps/search/?api=1&query='+s.gnss.lat.toFixed(9)+','+s.gnss.lon.toFixed(9):'#'}
    async function copyCoords(){if(!lastStatus||!lastStatus.gnss.fix_valid)return;const txt=lastStatus.gnss.lat.toFixed(9)+', '+lastStatus.gnss.lon.toFixed(9);try{await navigator.clipboard.writeText(txt);}catch(e){}}
    function afterTabPaint(){if(map)setTimeout(()=>map.invalidateSize(),50);}
    function fmtAge(ms){return ms==null?'never':ms<1000?ms+' ms':(ms/1000).toFixed(0)+' s'}
    function renderRtk(d){
      if(!d)return;
      const n=d.ntrip||{},ft=d.fix_time||{total_ms:0,modes:[]};
      $('rtkState').textContent=n.state||'--';
      $('rtkBytes').textContent=(n.bytes_received||0)+' total / '+(n.stream_bytes||0)+' stream';
      $('rtkLast').textContent=fmtAge(n.last_rtcm_age_ms);
      $('rtkAge').textContent=fmtAge(n.stream_age_ms);
      $('rtkCaster').textContent=(n.host||'(unset)')+':'+(n.port||'')+'/'+(n.mount||'(unset)');
      $('rtkGga').textContent=(n.gga_sent||0)+' sent, last '+fmtAge(n.last_gga_age_ms);
      $('rtkGgaText').textContent=(n.gga_source||'none')+': '+(n.last_gga_preview||'No GGA sent yet');
      $('rtkAvail').textContent=n.socket_available;
      $('rtkUsage').textContent=((n.estimated_data_bytes||0)/1024).toFixed(1)+' KB approx';
      $('rtkHex').textContent=n.last_rtcm_sample_hex||'No RTCM bytes received yet';
      $('rtkDiag').textContent=n.stream_active&&!(n.stream_bytes>0)?'Connected and sending GGA, but no correction bytes have arrived yet. Try another mountpoint or verify VRS access.':(n.stream_active?'Corrections are flowing.':'Not streaming corrections yet.');
      const total=Math.max(ft.total_ms||0,1);
      $('fixBars').innerHTML=(ft.modes||[]).map(m=>{const pct=100*(m.ms||0)/total;return '<div><div class=label>'+m.label+' '+(m.ms/1000).toFixed(0)+'s '+pct.toFixed(1)+'%</div><div class=bar><span style="width:'+pct.toFixed(1)+'%"></span></div></div>';}).join('');
    }
    function renderMarks(s){
      $('markRows').innerHTML=(s.marks||[]).map(m=>'<tr><td>'+escapeHtml(m.name||'Point')+'</td><td>'+m.fix_label+'</td><td>'+m.num_sats+'</td><td>'+meters(m.rms_m||0)+'</td><td>'+m.lat.toFixed(9)+'</td><td>'+m.lon.toFixed(9)+'</td></tr>').join('');
    }
    function escapeHtml(v){return String(v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
    function toggleMarks(){showMarks=!showMarks;paint();}
    async function markPoint(){const name=$('markName').value||('P'+Date.now()),avg=$('markAvg')?$('markAvg').value:'0';await fetch('/api/mark?name='+encodeURIComponent(name)+'&avg_s='+encodeURIComponent(avg),{method:'POST'});$('markName').value='';refresh();}
    async function clearMarks(){await fetch('/api/marks/clear',{method:'POST'});refresh();}
    async function downloadExport(kind){const ext=kind==='geojson'?'geojson':kind==='kml'?'kml':kind==='json'?'json':'csv',url='/api/export.'+ext,name='gps_rtk_history.'+ext;const r=await fetch(url);if(!r.ok)return;const b=await r.blob();const a=document.createElement('a');a.href=URL.createObjectURL(b);a.download=name;document.body.appendChild(a);a.click();setTimeout(()=>{URL.revokeObjectURL(a.href);a.remove();},1000);}
    async function hwTest(action){try{const r=await fetch('/api/hw/test?action='+encodeURIComponent(action),{method:'POST'}),d=await r.json();$('hwMsg').textContent=d.message||JSON.stringify(d);}catch(e){$('hwMsg').textContent='Hardware test failed. Reconnect and try again.';}}
    function bindSetupDirty(){if(setupDirtyBound)return;setupDirtyBound=true;['cfgSsid','cfgWifiPass','cfgHost','cfgPort','cfgMount','cfgUser','cfgNtripPass','cfgRadio','cfgP2pTx','cfgTtnDev','cfgTtnJoin','cfgTtnKey','cfgTtnSub','cfgTtnInterval','cfgTtnMarks','cfgTtnBread'].forEach(id=>{const el=$(id);if(el){el.addEventListener('input',()=>setupDirty=true);el.addEventListener('change',()=>setupDirty=true);}});}
    function wifiDiag(d){const x=d.diag||{};return ' status='+(d.status||'?')+' code='+((d.code_label||d.code)||'')+' mode='+((x.mode_label||x.mode)||'')+' sta='+((x.sta_status_label||x.sta_status)||'')+' ap_clients='+(x.ap_clients??'')+' elapsed='+(x.elapsed_ms??0)+'ms';}
    function chooseWifiNetwork(i){const n=wifiScanNetworks[i]||null;if(!n)return;setupDirty=true;$('cfgSsid').value=n.ssid;$('scanMsg').textContent='Selected: '+n.ssid+(n.secure?' - enter password.':' - open network.')+wifiDiag({status:'selected',diag:{ap_clients:lastSetup&&lastSetup.ap?lastSetup.ap.clients:''}});if(n.secure){pendingWifiSsid=n.ssid;$('wifiPassTitle').textContent=n.ssid;$('wifiPassPrompt').value='';$('wifiPassModal').classList.remove('hide');setTimeout(()=>$('wifiPassPrompt').focus(),80);}else{$('cfgWifiPass').value='';}}
    function closeWifiPass(save){$('wifiPassModal').classList.add('hide');if(save){$('cfgWifiPass').value=$('wifiPassPrompt').value;setupDirty=true;$('scanMsg').textContent='Password filled for '+pendingWifiSsid+'. Review the boxes below, then Save and reboot.';}}
    async function scanWifi(start){try{if(wifiScanPoll)clearTimeout(wifiScanPoll);$('scanMsg').textContent=start?'Starting station-mode scan. The dashboard may pause for a few seconds, but setup AP will not be started while online.':'Checking cached scan results...';const url='/api/wifi/scan'+(start?'?start=1':'');const data=await (await fetch(url)).json();if(data.scanning){$('scanMsg').textContent=(data.message||'Scanning...')+' '+wifiDiag(data);wifiScanPoll=setTimeout(()=>scanWifi(false),1800);return;}wifiScanNetworks=data.networks||[];$('wifiScan').innerHTML=wifiScanNetworks.length?wifiScanNetworks.map((n,i)=>'<option value="'+i+'">'+escapeHtml(n.ssid)+' '+n.rssi+' dBm'+(n.secure?' lock':' open')+(n.ssid.indexOf('DIRECT-')===0?' device/direct':'')+'</option>').join(''):'<option>No named networks cached</option>';$('wifiScan').onchange=()=>{};if(wifiScanNetworks[0]){$('scanMsg').textContent=(data.message||'Scan results loaded. Choose a network, then Use selected.')+' '+wifiDiag(data);}else if(!start&&data.status==='idle'){scanWifi(true);}else{$('scanMsg').textContent=(data.message||'No named networks found. Hidden SSIDs are filtered; type the SSID manually if needed.')+' '+wifiDiag(data);}}catch(e){$('scanMsg').textContent='Scan request failed. Wait a few seconds, keep this page open, and try Scan networks again.';}}
    function useSelectedWifi(){chooseWifiNetwork(parseInt($('wifiScan').value||'0',10));}
    async function loadProfiles(){try{const d=await(await fetch('/api/wifi/profiles')).json();wifiProfiles=d.profiles||[];$('wifiProfiles').innerHTML=wifiProfiles.length?wifiProfiles.map((p,i)=>'<option value="'+i+'">'+(p.selected?'* ':'')+escapeHtml(p.ssid)+'</option>').join(''):'<option>No saved networks</option>';$('profileMsg').textContent=wifiProfiles.length?'* is current. Pick one and Switch to saved to reboot onto that network.':'No saved WiFi profiles yet. Scan or type one below, then save.';}catch(e){$('profileMsg').textContent='Could not load saved WiFi profiles.';}}
    async function selectSavedProfile(){const i=$('wifiProfiles').value;$('profileMsg').textContent='Switching profile. Board will reboot...';try{const r=await fetch('/api/wifi/profile/select?i='+encodeURIComponent(i),{method:'POST'});$('profileMsg').textContent=r.ok?'Profile selected. Rebooting in a moment.':'Profile switch failed.';}catch(e){$('profileMsg').textContent='Profile switch failed. Reconnect and try again.';}}
    async function forgetSavedProfile(){const i=$('wifiProfiles').value;try{const r=await fetch('/api/wifi/profile/forget?i='+encodeURIComponent(i),{method:'POST'});$('profileMsg').textContent=r.ok?'Saved network forgotten.':'Forget failed.';await loadProfiles();}catch(e){$('profileMsg').textContent='Forget failed. Reconnect and try again.';}}
    async function loadSetup(force){try{bindSetupDirty();lastSetup=await (await fetch('/api/setup')).json();const c=lastSetup.config||{};$('setupState').textContent=(lastSetup.ap.active?'AP '+lastSetup.ap.ssid+' '+lastSetup.ap.ip:'AP inactive')+' / STA '+(lastSetup.wifi.connected?lastSetup.wifi.ip:'not connected');if(force||(!setupDirty&&!setupHydrated)){$('cfgSsid').value=c.wifi_ssid||'';$('cfgHost').value=c.ntrip_host||'';$('cfgPort').value=c.ntrip_port||2101;$('cfgMount').value=c.ntrip_mount||'';$('cfgUser').value=c.ntrip_user||'';$('cfgRadio').value=c.radio_mode||'p2p';$('cfgP2pTx').value=c.p2p_tx_enabled?'1':'0';$('cfgTtnDev').value=c.ttn_dev_eui||'';$('cfgTtnJoin').value=c.ttn_join_eui||'';$('cfgTtnSub').value=String(c.ttn_us915_subband||2);$('cfgTtnInterval').value=c.ttn_breadcrumb_interval_s||900;$('cfgTtnMarks').value=c.ttn_send_marked?'1':'0';$('cfgTtnBread').value=c.ttn_send_breadcrumbs?'1':'0';setupHydrated=true;}await loadProfiles();}catch(e){}}
    async function saveSetup(){const q=new URLSearchParams({ssid:$('cfgSsid').value,wifi_pass:$('cfgWifiPass').value,host:$('cfgHost').value,port:$('cfgPort').value,mount:$('cfgMount').value,user:$('cfgUser').value,ntrip_pass:$('cfgNtripPass').value,radio:$('cfgRadio').value,p2p_tx:$('cfgP2pTx').value,ttn_dev:$('cfgTtnDev').value,ttn_join:$('cfgTtnJoin').value,ttn_key:$('cfgTtnKey').value,ttn_sub:$('cfgTtnSub').value,ttn_interval:$('cfgTtnInterval').value,ttn_marks:$('cfgTtnMarks').value,ttn_bread:$('cfgTtnBread').value});$('setupMsg').textContent='Saving...';try{const r=await fetch('/api/setup/save',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:q.toString()});let msg='';try{msg=(await r.json()).error||'';}catch(e){}if(r.ok){setupDirty=false;$('setupMsg').textContent='Saved. Board will reboot in a few seconds.';}else{$('setupMsg').textContent='Save failed: '+r.status+(msg?' '+msg:'');}}catch(e){$('setupMsg').textContent='Save failed. Reconnect to the tracker and try again.';}}
    function paint(){
      const s=lastStatus;if(!s)return;
      $('fix').textContent=s.gnss.fix_valid?s.gnss.fix_label:'NO FIX';$('fix').className='value '+fixClass(s);
      $('quality').textContent=s.gnss.num_sats+' sats / '+s.gnss.hdop.toFixed(2);
      $('speed').textContent=s.gnss.speed_knots.toFixed(2)+' kn / '+s.gnss.course_deg.toFixed(0)+' deg';
      $('pos').textContent=s.gnss.fix_valid?s.gnss.lat.toFixed(9)+', '+s.gnss.lon.toFixed(9)+'  alt '+s.gnss.alt_m.toFixed(2)+' m':'No valid fix';
      $('mapsLink').href=googleMapsUrl(s);
      $('bat').textContent=s.battery.voltage_v.toFixed(2)+' V / '+s.battery.percent+'%';
      $('wifi').textContent=s.wifi.connected?s.wifi.ip+' '+s.wifi.rssi+' dBm':'Disconnected';
      $('raw').textContent=JSON.stringify(s,null,2);
      const precisionPts=historyPoints(s,'precision'), sats=(s.satellites&&s.satellites.items)||[], ps=precisionStats(precisionPts);draw('precisionPlot',project(precisionPts),true,ps,precisionView.z,precisionView);updateMap(s);drawSky(sats);renderMarks(s);$('satRank').innerHTML=satRanking(sats);
      $('pPoints').textContent=ps?ps.n:'0';$('pRms').textContent=ps?meters(ps.rms):'--';$('pCep').textContent=ps?meters(ps.cep50):'--';$('p95').textContent=ps?meters(ps.r95):'--';$('pMax').textContent=ps?meters(ps.max):'--';
      $('pMean').textContent=ps?ps.meanLat.toFixed(9)+', '+ps.meanLon.toFixed(9):'--';
      $('satRows').innerHTML=sats.map(x=>'<tr><td>'+satMeta(x).f+' '+x.talker+x.prn+'</td><td>'+x.elev+'</td><td>'+x.az+'</td><td>'+x.snr+'</td><td>'+(x.used?'Y':'')+'</td></tr><tr><td colspan=5 class=hint>Signal: '+escapeHtml(satSignalBand(x))+'</td></tr>').join('');
      if(lastDebug){$('heap').textContent=lastDebug.free_heap; $('ntrip').textContent=lastDebug.ntrip.stream_active?'active':'inactive'; $('lora').textContent=(lastDebug.radio?lastDebug.radio.mode:'--')+' / '+(lastDebug.ttn?lastDebug.ttn.status:'');}
      renderRtk(lastDebug);
      afterTabPaint();
    }
    async function refresh(){
      if(refreshBusy)return;
      refreshBusy=true;
      try{
        const r=await fetch('/api/status');
        lastStatus=await r.json();
        if((current==='debug'||current==='rtk'||current==='setup')&&++debugPoll>=2){
          debugPoll=0;
          try{
            lastDebug=await (await fetch('/api/debug')).json();
            if(current==='setup')await loadSetup(false);
            if(current==='debug')$('logs').textContent=(await (await fetch('/api/logs')).json()).lines.join('\n');
          }catch(e){}
        }
        paint();
      }catch(e){}finally{refreshBusy=false;}
    }
    async function clearHistory(){await fetch('/api/clear',{method:'POST'});if(lastStatus){lastStatus.route=[];lastStatus.precision=[];}['clearMsgTrack','clearMsgPrecision','clearMsgDebug'].forEach(id=>{const el=$(id);if(el)el.textContent='Track and precision history cleared.';});paint();setTimeout(refresh,250);}
    async function clearRoute(){clearHistory();}
    installPlotGestures('precisionPlot',precisionView,paint);
    setInterval(refresh,1000);refresh();
  </script>
</body>
</html>
)rawliteral";

static double distance_m(double lat1, double lon1, double lat2, double lon2) {
  const double rad = 0.017453292519943295;
  const double earth = 6371000.0;
  double p1 = lat1 * rad;
  double p2 = lat2 * rad;
  double dp = (lat2 - lat1) * rad;
  double dl = (lon2 - lon1) * rad;
  double sdp = sin(dp * 0.5);
  double sdl = sin(dl * 0.5);
  double a = sdp * sdp + cos(p1) * cos(p2) * sdl * sdl;
  return earth * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
}

static void load_survey_marks() {
  Preferences prefs;
  if (!prefs.begin("gpsrtk_marks", true)) return;
  int count = prefs.getInt("count", 0);
  if (count < 0) count = 0;
  if (count > WEB_SURVEY_MAX_MARKS) count = WEB_SURVEY_MAX_MARKS;
  size_t expected = sizeof(SurveyMark) * (size_t)count;
  if (count > 0 && prefs.getBytesLength("marks") == expected) {
    prefs.getBytes("marks", surveyMarks, expected);
    surveyMarkCount = count;
  } else {
    surveyMarkCount = 0;
  }
  prefs.end();
  if (surveyMarkCount > 0) {
    app_log_printf("[SURVEY] Loaded %d saved marks", surveyMarkCount);
  }
}

static void save_survey_marks() {
  Preferences prefs;
  if (!prefs.begin("gpsrtk_marks", false)) return;
  prefs.putInt("count", surveyMarkCount);
  if (surveyMarkCount > 0) {
    prefs.putBytes("marks", surveyMarks, sizeof(SurveyMark) * (size_t)surveyMarkCount);
  } else {
    prefs.remove("marks");
  }
  prefs.end();
}

static void append_point(RoutePoint* points, int& count, int maxPoints,
                         const GnssData& g, unsigned long now) {
  RoutePoint p;
  p.lat = g.lat;
  p.lon = g.lon;
  p.alt = g.alt;
  p.speed_knots = g.speed_knots;
  p.course_deg = g.course_deg;
  p.fixType = g.fixType;
  p.numSats = g.numSats;
  p.ms = now;
  p.distance_m = 0.0;
  if (count > 0) {
    const RoutePoint& prev = points[count - 1];
    p.distance_m = distance_m(prev.lat, prev.lon, p.lat, p.lon);
  }

  if (count < maxPoints) {
    points[count++] = p;
    return;
  }

  memmove(points, points + 1, sizeof(points[0]) * (maxPoints - 1));
  points[maxPoints - 1] = p;
}

static void sample_route() {
  unsigned long now = millis();
  if (now - lastSampleMs < WEB_ROUTE_SAMPLE_MS) return;

  const GnssData& g = gnss_get_data();
  if (!g.fixValid) return;

  append_point(precisionHistory, precisionCount, WEB_PRECISION_MAX_POINTS, g, now);

  if (routeCount > 0) {
    const RoutePoint& prev = route[routeCount - 1];
    if (distance_m(prev.lat, prev.lon, g.lat, g.lon) < WEB_ROUTE_MIN_MOVE_M) {
      lastSampleMs = now;
      return;
    }
  }

  append_point(route, routeCount, WEB_ROUTE_MAX_POINTS, g, now);
  lastSampleMs = now;
}

static int fix_mode_index(const GnssData& g) {
  if (!g.fixValid) return 0;
  int idx = (int)g.fixType;
  if (idx < 0 || idx > 6) return 0;
  return idx;
}

static void update_fix_mode_stats(unsigned long now) {
  if (lastFixModeSampleMs == 0) {
    lastFixModeSampleMs = now;
    return;
  }

  unsigned long delta = now - lastFixModeSampleMs;
  lastFixModeSampleMs = now;
  const GnssData& g = gnss_get_data();
  fixModeMs[fix_mode_index(g)] += delta;
}

static bool append_jsonf(char* out, size_t outSize, size_t& len, const char* fmt, ...) {
  if (len >= outSize) return false;

  va_list args;
  va_start(args, fmt);
  int written = vsnprintf(out + len, outSize - len, fmt, args);
  va_end(args);

  if (written < 0) return false;
  if ((size_t)written >= outSize - len) {
    len = outSize - 1;
    out[len] = '\0';
    return false;
  }

  len += (size_t)written;
  return true;
}

static bool append_json_raw(char* out, size_t outSize, size_t& len, const char* text) {
  size_t textLen = strlen(text);
  if (len + textLen >= outSize) return false;
  memcpy(out + len, text, textLen + 1);
  len += textLen;
  return true;
}

static void ip_to_cstr(char* out, size_t outSize) {
  if (WiFi.status() != WL_CONNECTED) {
    out[0] = '\0';
    return;
  }

  IPAddress ip = WiFi.localIP();
  snprintf(out, outSize, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static void ap_ip_to_cstr(char* out, size_t outSize) {
  IPAddress ip = runtime_setup_ap_ip();
  snprintf(out, outSize, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static int from_hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void url_decode(char* dst, size_t dstSize, const char* src) {
  size_t pos = 0;
  for (size_t i = 0; src != nullptr && src[i] != '\0' && pos + 1 < dstSize; i++) {
    if (src[i] == '+') {
      dst[pos++] = ' ';
    } else if (src[i] == '%' && src[i + 1] != '\0' && src[i + 2] != '\0') {
      int hi = from_hex(src[i + 1]);
      int lo = from_hex(src[i + 2]);
      if (hi >= 0 && lo >= 0) {
        dst[pos++] = (char)((hi << 4) | lo);
        i += 2;
      }
    } else {
      dst[pos++] = src[i];
    }
  }
  dst[pos] = '\0';
}

static bool query_value(const char* query, const char* key, char* out, size_t outSize) {
  out[0] = '\0';
  if (query == nullptr || key == nullptr) return false;

  size_t keyLen = strlen(key);
  const char* p = query;
  while (*p != '\0') {
    if (strncmp(p, key, keyLen) == 0 && p[keyLen] == '=') {
      p += keyLen + 1;
      const char* end = strchr(p, '&');
      char encoded[128];
      size_t len = end == nullptr ? strlen(p) : (size_t)(end - p);
      if (len >= sizeof(encoded)) len = sizeof(encoded) - 1;
      memcpy(encoded, p, len);
      encoded[len] = '\0';
      url_decode(out, outSize, encoded);
      return true;
    }
    p = strchr(p, '&');
    if (p == nullptr) break;
    p++;
  }
  return false;
}

static bool param_value(const char* primary, const char* fallback,
                        const char* key, char* out, size_t outSize) {
  if (query_value(primary, key, out, outSize)) return true;
  return query_value(fallback, key, out, outSize);
}

static bool append_points_json(char* out, size_t outSize, size_t& len,
                               const RoutePoint* points, int count) {
  int outCount = count;
  if (outCount > WEB_STATUS_MAX_POINTS) outCount = WEB_STATUS_MAX_POINTS;

  bool havePoint = false;
  for (int outIndex = 0; outIndex < outCount; outIndex++) {
    int i = outIndex;
    if (count > outCount && outCount > 1) {
      i = (int)(((long long)outIndex * (long long)(count - 1)) / (long long)(outCount - 1));
    }
    char pointJson[256];
    int pointLen = snprintf(pointJson, sizeof(pointJson),
                            "{\"ms\":%lu,\"lat\":%.9f,\"lon\":%.9f,\"alt_m\":%.2f,"
                            "\"speed_knots\":%.2f,\"course_deg\":%.2f,"
                            "\"fix_type\":%d,\"num_sats\":%d,\"distance_m\":%.3f}",
                            points[i].ms,
                            points[i].lat,
                            points[i].lon,
                            points[i].alt,
                            points[i].speed_knots,
                            points[i].course_deg,
                            (int)points[i].fixType,
                            points[i].numSats,
                            points[i].distance_m);
    if (pointLen < 0 || (size_t)pointLen >= sizeof(pointJson)) {
      return false;
    }

    size_t need = (havePoint ? 1 : 0) + (size_t)pointLen + 2;
    if (len + need >= outSize) return false;

    if (havePoint) append_json_raw(out, outSize, len, ",");
    append_json_raw(out, outSize, len, pointJson);
    havePoint = true;
  }

  return true;
}

static bool append_marks_json(char* out, size_t outSize, size_t& len) {
  for (int i = 0; i < surveyMarkCount; i++) {
    const SurveyMark& m = surveyMarks[i];
    char pointJson[256];
    int pointLen = snprintf(pointJson, sizeof(pointJson),
                            "{\"name\":\"%s\",\"ms\":%lu,\"lat\":%.9f,\"lon\":%.9f,"
                            "\"alt_m\":%.2f,\"fix_type\":%d,\"fix_label\":\"%s\","
                            "\"num_sats\":%d,\"sample_count\":%u,"
                            "\"rms_m\":%.3f,\"duration_s\":%u}",
                            m.name,
                            m.ms,
                            m.lat,
                            m.lon,
                            m.alt,
                            (int)m.fixType,
                            gnss_fix_label(m.fixType),
                            m.numSats,
                            (unsigned)m.sampleCount,
                            m.rms_m,
                            (unsigned)m.duration_s);
    if (pointLen < 0 || (size_t)pointLen >= sizeof(pointJson)) return false;
    if (i > 0) append_json_raw(out, outSize, len, ",");
    if (!append_json_raw(out, outSize, len, pointJson)) return false;
  }
  return true;
}

static void build_status_json() {
  const GnssData& g = gnss_get_data();
  bool wifiConnected = WiFi.status() == WL_CONNECTED;
  char ip[16];
  size_t len = 0;

  ip_to_cstr(ip, sizeof(ip));

  bool fixValid = g.fixValid;
  GnssFixType fixType = fixValid ? g.fixType : FIX_NONE;
  const char* fixLabel = fixValid ? gnss_fix_label(g.fixType) : "NO FIX";
  double lat = fixValid ? g.lat : 0.0;
  double lon = fixValid ? g.lon : 0.0;
  float alt = fixValid ? g.alt : 0.0f;
  float hdop = fixValid ? g.hdop : 99.9f;
  int numSats = fixValid ? g.numSats : 0;
  float speedKnots = fixValid ? g.speed_knots : 0.0f;
  float courseDeg = fixValid ? g.course_deg : 0.0f;
  int satelliteCount = gnss_satellite_count();
  int usedSatelliteCount = gnss_used_satellite_count();

  append_jsonf(statusJson, sizeof(statusJson), len,
               "{\"uptime_ms\":%lu,"
               "\"wifi\":{\"connected\":%s,\"ip\":\"%s\",\"rssi\":%d},"
               "\"gnss\":{\"fix_valid\":%s,\"fix_type\":%d,\"fix_label\":\"%s\","
               "\"lat\":%.9f,\"lon\":%.9f,\"alt_m\":%.2f,\"hdop\":%.2f,"
               "\"num_sats\":%d,\"last_fix_ms\":%lu,\"speed_knots\":%.2f,"
               "\"course_deg\":%.2f},"
               "\"battery\":{\"voltage_v\":%.2f,\"percent\":%d,"
               "\"adc_v\":%.3f,\"raw\":%d},"
               "\"satellites\":{\"count\":%d,\"used\":%d,\"items\":[",
               millis(),
               wifiConnected ? "true" : "false",
               ip,
               wifiConnected ? WiFi.RSSI() : 0,
               fixValid ? "true" : "false",
               (int)fixType,
               fixLabel,
               lat,
               lon,
               alt,
               hdop,
               numSats,
               g.lastFixMs,
               speedKnots,
               courseDeg,
               battery_last_voltage(),
               battery_last_percent(),
               battery_last_adc_voltage(),
               battery_last_raw_adc(),
               satelliteCount,
               usedSatelliteCount);

  bool haveSatellite = false;
  for (int i = 0; i < satelliteCount; i++) {
    GnssSatellite sat;
    if (!gnss_get_satellite(i, &sat)) break;

    char satelliteJson[128];
    int satelliteLen = snprintf(satelliteJson, sizeof(satelliteJson),
                                "{\"talker\":\"%s\",\"prn\":%u,\"elev\":%d,"
                                "\"az\":%d,\"snr\":%d,\"signal\":%d,\"used\":%s}",
                                sat.talker,
                                (unsigned)sat.prn,
                                (int)sat.elevation_deg,
                                (int)sat.azimuth_deg,
                                (int)sat.snr_dbhz,
                                (int)sat.signal_id,
                                sat.used_in_fix ? "true" : "false");
    if (satelliteLen < 0 || (size_t)satelliteLen >= sizeof(satelliteJson)) {
      break;
    }

    size_t need = (haveSatellite ? 1 : 0) + (size_t)satelliteLen + 32;
    if (len + need >= sizeof(statusJson)) break;

    if (haveSatellite) append_json_raw(statusJson, sizeof(statusJson), len, ",");
    append_json_raw(statusJson, sizeof(statusJson), len, satelliteJson);
    haveSatellite = true;
  }

  append_json_raw(statusJson, sizeof(statusJson), len, "]},\"route\":[");
  bool ok = append_points_json(statusJson, sizeof(statusJson), len, route, routeCount);
  ok = ok && append_json_raw(statusJson, sizeof(statusJson), len, "],\"precision\":[");
  ok = ok && append_points_json(statusJson, sizeof(statusJson), len, precisionHistory, precisionCount);
  ok = ok && append_json_raw(statusJson, sizeof(statusJson), len, "],\"marks\":[");
  ok = ok && append_marks_json(statusJson, sizeof(statusJson), len);
  ok = ok && append_json_raw(statusJson, sizeof(statusJson), len, "]}");
  if (!ok) {
    strcpy(statusJson, "{\"route\":[]}");
  }
}

static void send_headers(WiFiClient& client, int code, const char* status,
                         const char* contentType, size_t contentLength) {
  client.printf("HTTP/1.1 %d %s\r\n", code, status);
  client.printf("Content-Type: %s\r\n", contentType);
  client.printf("Content-Length: %u\r\n", (unsigned)contentLength);
  client.print("Connection: close\r\nCache-Control: no-store\r\n\r\n");
}

static void send_stream_headers(WiFiClient& client, int code, const char* status,
                                const char* contentType) {
  client.printf("HTTP/1.1 %d %s\r\n", code, status);
  client.printf("Content-Type: %s\r\n", contentType);
  client.print("Connection: close\r\nCache-Control: no-store\r\n\r\n");
}

static void send_attachment_stream_headers(WiFiClient& client, int code, const char* status,
                                           const char* contentType, const char* filename) {
  client.printf("HTTP/1.1 %d %s\r\n", code, status);
  client.printf("Content-Type: %s\r\n", contentType);
  client.printf("Content-Disposition: attachment; filename=\"%s\"\r\n", filename);
  client.print("Connection: close\r\nCache-Control: no-store\r\n\r\n");
}

static void send_text(WiFiClient& client, int code, const char* status,
                      const char* contentType, const char* body) {
  send_headers(client, code, status, contentType, strlen(body));
  client.print(body);
}

static void send_json_string(WiFiClient& client, const char* text) {
  client.print('"');
  if (text == nullptr) {
    client.print('"');
    return;
  }

  for (const char* p = text; *p != '\0'; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') {
      client.print('\\');
      client.write(c);
    } else if (c == '\b') {
      client.print("\\b");
    } else if (c == '\f') {
      client.print("\\f");
    } else if (c == '\n') {
      client.print("\\n");
    } else if (c == '\r') {
      client.print("\\r");
    } else if (c == '\t') {
      client.print("\\t");
    } else if (c < 0x20) {
      client.printf("\\u%04x", (unsigned)c);
    } else {
      client.write(c);
    }
  }
  client.print('"');
}

static bool append_json_string_value(char* out, size_t outSize, size_t& len, const char* text) {
  if (!append_json_raw(out, outSize, len, "\"")) return false;
  if (text != nullptr) {
    for (const char* p = text; *p != '\0'; p++) {
      unsigned char c = (unsigned char)*p;
      if (c == '"' || c == '\\') {
        if (!append_jsonf(out, outSize, len, "\\%c", c)) return false;
      } else if (c == '\n') {
        if (!append_json_raw(out, outSize, len, "\\n")) return false;
      } else if (c == '\r') {
        if (!append_json_raw(out, outSize, len, "\\r")) return false;
      } else if (c == '\t') {
        if (!append_json_raw(out, outSize, len, "\\t")) return false;
      } else if (c < 0x20) {
        if (!append_jsonf(out, outSize, len, "\\u%04x", (unsigned)c)) return false;
      } else {
        if (!append_jsonf(out, outSize, len, "%c", c)) return false;
      }
    }
  }
  return append_json_raw(out, outSize, len, "\"");
}

static void send_root(WiFiClient& client) {
  if (runtime_setup_mode_active()) {
    static const char SETUP_HTML[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>GPS RTK Setup</title><style>
:root{color-scheme:dark;--bg:#0c1116;--panel:#151d24;--line:#2a3945;--muted:#91a5b4;--text:#eef5f9;--ok:#50d890;--warn:#f2c14e;--bad:#ff6b6b;--blue:#67b7ff}
*{box-sizing:border-box}body{font-family:system-ui,-apple-system,Segoe UI,sans-serif;margin:0;background:var(--bg);color:var(--text)}header{padding:14px;border-bottom:1px solid var(--line);background:#0c1116f2;position:sticky;top:0}h1{font-size:1.1rem;margin:0}main{padding:12px;max-width:760px;margin:auto}.grid{display:grid;gap:10px;grid-template-columns:repeat(2,minmax(0,1fr))}.card{border:1px solid var(--line);border-radius:8px;background:var(--panel);padding:12px}.wide{grid-column:1/-1}.label{color:var(--muted);font-size:.76rem;text-transform:uppercase}.value{font-size:1.08rem;margin-top:4px;overflow-wrap:anywhere}.row{display:flex;gap:8px;flex-wrap:wrap}button,input,select{border:1px solid var(--line);border-radius:7px;background:#18222b;color:var(--text);font-weight:700;padding:10px;min-width:0}input,select{width:100%}.form{display:grid;gap:8px}.hint{color:var(--muted);font-size:.88rem;line-height:1.35;margin-top:7px}.good{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}canvas{width:100%;height:280px;background:#091018;border:1px solid var(--line);border-radius:8px;touch-action:none}.sky{aspect-ratio:1/1;height:auto;max-height:420px}pre{white-space:pre-wrap;word-break:break-word;max-height:220px;overflow:auto;margin:0;color:#d2dee7;font-size:.82rem}@media(min-width:720px){.form{grid-template-columns:repeat(2,1fr)}canvas{height:360px}.sky{height:auto}}
</style></head><body><header><h1>GPS RTK Tracker Setup</h1><div class="hint">Offline local page from GPS-RTK-Setup. No internet or map tiles needed.</div></header><main>
<section class="grid">
<div class="card"><div class="label">Fix</div><div id="fix" class="value">--</div></div>
<div class="card"><div class="label">Sats / HDOP</div><div id="quality" class="value">--</div></div>
<div class="card"><div class="label">Position</div><div id="pos" class="value">--</div></div>
<div class="card"><div class="label">Battery</div><div id="bat" class="value">--</div></div>
<div class="card"><div class="label">Precision</div><div id="prec" class="value">--</div></div>
<div class="card"><div class="label">RTK / NTRIP</div><div id="rtk" class="value">--</div></div>
<div class="card wide"><div class="row"><button onclick="copyCoords()">Copy coordinates</button><button onclick="toggleMarks()">Toggle marks</button></div><div id="copyMsg" class="hint"></div></div>
<div class="card wide"><div class="label">Offline Track</div><canvas id="offlineMap" width="680" height="340"></canvas><div class="row" style="margin-top:8px"><button onclick="offlineView.z*=1.5;drawOfflineMap(lastStatus)">Zoom in</button><button onclick="offlineView.z/=1.5;drawOfflineMap(lastStatus)">Zoom out</button><button onclick="offlineView={z:1,x:0,y:0};drawOfflineMap(lastStatus)">Reset view</button></div><div class="hint">Local plot only: no map tiles. Pinch/scroll to zoom and drag to pan the current track, marked points, and precision radius rings.</div></div>
<div class="card wide"><div class="label">Sky View</div><canvas id="sky" class="sky" width="520" height="520"></canvas></div>
<div class="card wide"><div class="label">Survey / Waypoints</div><div class="row"><input id="markName" placeholder="Point name"><select id="markAvg"><option value="0">Single sample</option><option value="10">Average 10 s</option><option value="30">Average 30 s</option><option value="60">Average 60 s</option></select><button onclick="markPoint()">Save point</button></div><div id="markMsg" class="hint"></div><div id="marks" class="hint"></div></div>
<div class="card wide"><div class="label">Saved WiFi Networks</div><div class="row"><select id="profileSelect"></select><button onclick="selectProfile()">Use saved</button><button onclick="forgetProfile()">Forget</button></div><div id="profiles" class="hint">--</div></div>
<div class="card wide"><div class="label">Nearby Networks</div><div class="row"><button onclick="startRescan()">Rescan</button><select id="scan"></select><button onclick="useScan()">Use selected</button></div><div id="scanMsg" class="hint">The tracker scans before starting this AP. Rescan briefly drops GPS-RTK-Setup, then it returns with fresh results.</div></div>
<div class="card wide"><div class="label">WiFi / NTRIP Setup</div><div class="form"><input id="ssid" placeholder="WiFi SSID or hotspot name"><input id="wifiPass" type="password" placeholder="WiFi password, blank keeps saved value"><input id="host" placeholder="NTRIP caster host/IP"><input id="port" type="number" placeholder="NTRIP port"><input id="mount" placeholder="Mountpoint, example VRS_RTCM3"><input id="user" placeholder="NTRIP username"><input id="ntripPass" type="password" placeholder="NTRIP password, blank keeps saved value"></div><div class="row" style="margin-top:10px"><button onclick="save()">Save and reboot</button><button onclick="refreshAll()">Refresh</button></div><div id="msg" class="hint"></div></div>
<div class="card wide"><div class="label">Recent Logs</div><pre id="logs">--</pre></div>
</section></main><script>
const $=id=>document.getElementById(id);let scans=[],profiles=[],lastStatus=null,showMarks=true,offlineView={z:1,x:0,y:0};
function meters(v){return isFinite(v)?(v<1?(v*100).toFixed(0)+' cm':v.toFixed(2)+' m'):'--'}
function fixClass(g){return g.fix_valid?(g.fix_type>=4?'good':'warn'):'bad'}
function esc(v){return String(v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
function project(points){if(!points||!points.length)return [];let la=0,lo=0;points.forEach(p=>{la+=p.lat;lo+=p.lon});la/=points.length;lo/=points.length;const kLat=111320,kLon=111320*Math.cos(la*Math.PI/180);return points.map(p=>({x:(p.lon-lo)*kLon,y:(p.lat-la)*kLat,p}));}
function precisionStats(points){const pts=project(points),n=pts.length;if(!n)return null;let sum=0,max=0;pts.forEach(p=>{const r=Math.hypot(p.x,p.y);sum+=r*r;if(r>max)max=r});return {pts,n,rms:Math.sqrt(sum/n),max};}
function flag(a,b){return String.fromCodePoint(0x1F1E6+a.charCodeAt(0)-65,0x1F1E6+b.charCodeAt(0)-65)}
function satMeta(s){const t=typeof s==='string'?s:(s.talker||'GN'),prn=typeof s==='string'?0:(s.prn||0);if(t==='GP'&&(prn>32||prn>=120))return {n:'SBAS',f:'SBAS',c:'#9be564'};if(t==='GP')return {n:'USA GPS',f:flag('U','S'),c:'#67b7ff'};if(t==='GL')return {n:'Russia GLONASS',f:flag('R','U'),c:'#ff6b6b'};if(t==='GA')return {n:'EU Galileo',f:flag('E','U'),c:'#50d890'};if(t==='GB'||t==='BD')return {n:'China BeiDou',f:flag('C','N'),c:'#f2c14e'};if(t==='GQ')return {n:'Japan QZSS',f:flag('J','P'),c:'#c792ea'};return {n:'Mixed GNSS',f:'GN',c:'#d2dee7'};}
function drawOfflineMap(s){if(!s)return;const c=$('offlineMap'),g=c.getContext('2d'),r=c.getBoundingClientRect(),dpr=Math.max(1,devicePixelRatio||1),w=Math.floor(Math.max(260,r.width)*dpr),h=Math.floor(Math.max(240,r.height||280)*dpr);if(c.width!==w||c.height!==h){c.width=w;c.height=h;}g.fillStyle='#091018';g.fillRect(0,0,w,h);g.strokeStyle='#20313d';for(let i=1;i<4;i++){g.beginPath();g.moveTo(i*w/4,0);g.lineTo(i*w/4,h);g.moveTo(0,i*h/4);g.lineTo(w,i*h/4);g.stroke();}const base=[...(s.route||[]),...(s.precision||[]),...(showMarks?(s.marks||[]):[]),...(s.gnss.fix_valid?[{lat:s.gnss.lat,lon:s.gnss.lon}]:[])],pts=project(base);if(!pts.length)return;const max=Math.max(.05,...pts.map(p=>Math.hypot(p.x,p.y))),scale=Math.min(w,h)*.42/max*offlineView.z,cx=w/2+offlineView.x*dpr,cy=h/2+offlineView.y*dpr;function xy(p){return [cx+p.x*scale,cy-p.y*scale];}const route=project(s.route||[]);g.strokeStyle='#67b7ff';g.lineWidth=3;g.beginPath();route.forEach((p,i)=>{const a=xy(p);i?g.lineTo(a[0],a[1]):g.moveTo(a[0],a[1])});g.stroke();const ps=precisionStats(s.precision||[]);if(ps){g.strokeStyle='#50d890';g.lineWidth=2;g.beginPath();g.arc(cx,cy,ps.rms*scale,0,7);g.stroke();g.strokeStyle='#f2c14e';g.beginPath();g.arc(cx,cy,ps.max*scale,0,7);g.stroke();}if(showMarks)(s.marks||[]).forEach(m=>{const p=project([m,...base]).shift(),a=xy(p);g.fillStyle='#f2c14e';g.beginPath();g.arc(a[0],a[1],7,0,7);g.fill();g.fillText(m.name||'P',a[0]+9,a[1]+4);});if(s.gnss.fix_valid){const p=project([{lat:s.gnss.lat,lon:s.gnss.lon},...base])[0],a=xy(p);g.fillStyle='#50d890';g.beginPath();g.arc(a[0],a[1],8,0,7);g.fill();}g.fillStyle='#91a5b4';g.fillText('edge radius '+meters(max/offlineView.z)+' zoom '+offlineView.z.toFixed(1)+'x',10,18);}
function installPlotGestures(id,view,repaint){const el=$(id);if(!el)return;const pts=new Map();let lastDist=0;const clamp=()=>{view.z=Math.max(.25,Math.min(80,view.z));};el.addEventListener('wheel',e=>{e.preventDefault();view.z*=e.deltaY<0?1.22:1/1.22;clamp();repaint();},{passive:false});el.addEventListener('pointerdown',e=>{el.setPointerCapture(e.pointerId);pts.set(e.pointerId,{x:e.clientX,y:e.clientY});lastDist=0;});el.addEventListener('pointerup',e=>{pts.delete(e.pointerId);lastDist=0;});el.addEventListener('pointercancel',e=>{pts.delete(e.pointerId);lastDist=0;});el.addEventListener('pointermove',e=>{if(!pts.has(e.pointerId))return;const prev=pts.get(e.pointerId);pts.set(e.pointerId,{x:e.clientX,y:e.clientY});const a=[...pts.values()];if(a.length===1){view.x+=e.clientX-prev.x;view.y+=e.clientY-prev.y;repaint();}else if(a.length>=2){const d=Math.hypot(a[0].x-a[1].x,a[0].y-a[1].y);if(lastDist>0){view.z*=d/lastDist;clamp();repaint();}lastDist=d;}});}
function drawSky(sats){const c=$('sky'),g=c.getContext('2d'),rct=c.getBoundingClientRect(),dpr=Math.max(1,devicePixelRatio||1),w=Math.floor(Math.max(260,rct.width)*dpr),h=w;if(c.width!==w||c.height!==h){c.width=w;c.height=h;}const cx=w/2,cy=h/2,r=w*.40;g.fillStyle='#091018';g.fillRect(0,0,w,h);g.strokeStyle='#20313d';[[1,'0'],[.66,'30'],[.33,'60']].forEach(q=>{g.beginPath();g.arc(cx,cy,r*q[0],0,7);g.stroke();g.fillStyle='#91a5b4';g.fillText(q[1]+' deg',cx+5,cy-r*q[0]+12);});g.beginPath();g.moveTo(cx-r,cy);g.lineTo(cx+r,cy);g.moveTo(cx,cy-r);g.lineTo(cx,cy+r);g.stroke();g.fillStyle='#91a5b4';g.fillText('N',cx-4,cy-r-8);g.fillText('E',cx+r+6,cy+4);g.fillText('S',cx-4,cy+r+16);g.fillText('W',cx-r-14,cy+4);(sats||[]).forEach(s=>{if(s.az<0||s.elev<0)return;const rr=r*(90-s.elev)/90,a=(s.az-90)*Math.PI/180,x=cx+Math.cos(a)*rr,y=cy+Math.sin(a)*rr,m=satMeta(s),dot=Math.max(14,w/34);if(s.used){g.strokeStyle='#eef5f9';g.lineWidth=2;g.beginPath();g.arc(x,y,dot*.58,0,7);g.stroke();}g.fillStyle='#091018';g.beginPath();g.arc(x,y,dot*.45,0,7);g.fill();g.font=dot+'px system-ui';g.textAlign='center';g.textBaseline='middle';g.fillStyle='#eef5f9';g.fillText(m.f,x,y);g.textAlign='left';g.textBaseline='alphabetic';g.font='11px system-ui';g.fillText((s.talker||'')+s.prn,x+dot*.55,y+4);});}
function renderMarks(s){$('marks').innerHTML=(s.marks||[]).length?(s.marks||[]).map(m=>esc(m.name||'Point')+': '+m.lat.toFixed(9)+', '+m.lon.toFixed(9)+' '+m.fix_label).join('<br>'):'No saved points yet.';}
async function refreshStatus(){try{const s=await(await fetch('/api/status')).json(),g=s.gnss,ps=precisionStats(s.precision||[]);lastStatus=s;$('fix').textContent=g.fix_valid?g.fix_label:'NO FIX';$('fix').className='value '+fixClass(g);$('quality').textContent=g.num_sats+' sats / '+g.hdop.toFixed(2);$('pos').textContent=g.fix_valid?g.lat.toFixed(9)+', '+g.lon.toFixed(9)+' alt '+g.alt_m.toFixed(2)+' m':'No valid fix yet';$('bat').textContent=s.battery.voltage_v.toFixed(2)+' V / '+s.battery.percent+'%';$('prec').textContent=ps?ps.n+' pts, RMS '+meters(ps.rms)+', max '+meters(ps.max):'No precision samples yet';drawOfflineMap(s);drawSky((s.satellites&&s.satellites.items)||[]);renderMarks(s);}catch(e){}}
async function refreshSetup(){try{const d=await(await fetch('/api/setup')).json(),c=d.config||{};$('ssid').value=$('ssid').value||c.wifi_ssid||'';$('host').value=$('host').value||c.ntrip_host||'';$('port').value=$('port').value||c.ntrip_port||2101;$('mount').value=$('mount').value||c.ntrip_mount||'';$('user').value=$('user').value||c.ntrip_user||'';}catch(e){}}
async function refreshScan(){try{const d=await(await fetch('/api/wifi/scan')).json();scans=d.networks||[];$('scan').innerHTML=scans.length?scans.map((n,i)=>'<option value="'+i+'">'+esc(n.ssid)+' '+n.rssi+' dBm '+(n.secure?'lock':'open')+'</option>').join(''):'<option>No networks cached</option>';$('scanMsg').textContent=(d.message||'Cached scan loaded')+' status='+(d.status||'');if(d.scanning)setTimeout(refreshScan,1500);}catch(e){$('scanMsg').textContent='Could not load cached scan. If AP just dropped, reconnect to GPS-RTK-Setup.';}}
async function refreshProfiles(){try{const d=await(await fetch('/api/wifi/profiles')).json();profiles=d.profiles||[];$('profileSelect').innerHTML=profiles.length?profiles.map((p,i)=>'<option value="'+i+'">'+(p.selected?'* ':'')+esc(p.ssid)+(p.enabled?'':' disabled')+'</option>').join(''):'<option>No saved networks</option>';$('profiles').textContent=profiles.length?'Select one above, then Use saved or Forget. * means currently selected.':'No saved networks yet.';}catch(e){}}
async function refreshDebug(){try{const d=await(await fetch('/api/debug')).json(),n=d.ntrip||{};$('rtk').textContent=(n.state||'--')+' / '+(n.stream_bytes||0)+' RTCM bytes';$('logs').textContent=(await(await fetch('/api/logs')).json()).lines.join('\n');}catch(e){}}
function useScan(){const n=scans[parseInt($('scan').value||'0',10)];if(!n)return;$('ssid').value=n.ssid;$('wifiPass').focus();$('msg').textContent=n.secure?'Enter that network password, then save.':'Open network selected; save when ready.';}
async function startRescan(){$('scanMsg').textContent='Rescanning. GPS-RTK-Setup will disappear briefly; reconnect when it returns.';try{await fetch('/api/wifi/scan?start=1');setTimeout(refreshScan,3000);}catch(e){}}
async function selectProfile(){const i=$('profileSelect').value;await fetch('/api/wifi/profile/select?i='+i,{method:'POST'});$('msg').textContent='Profile selected. Rebooting...';}
async function forgetProfile(){const i=$('profileSelect').value;await fetch('/api/wifi/profile/forget?i='+i,{method:'POST'});refreshProfiles();}
async function copyCoords(){if(!lastStatus||!lastStatus.gnss.fix_valid)return;$('copyMsg').textContent=lastStatus.gnss.lat.toFixed(9)+', '+lastStatus.gnss.lon.toFixed(9);try{await navigator.clipboard.writeText($('copyMsg').textContent);}catch(e){}}
function toggleMarks(){showMarks=!showMarks;if(lastStatus)drawOfflineMap(lastStatus);}
async function markPoint(){const name=$('markName').value||('P'+Date.now()),avg=$('markAvg').value;try{const r=await fetch('/api/mark?name='+encodeURIComponent(name)+'&avg_s='+avg,{method:'POST'});$('markMsg').textContent=r.ok?'Point saved.':'Point save failed; wait for a valid fix.';$('markName').value='';refreshStatus();}catch(e){$('markMsg').textContent='Point save failed.';}}
async function save(){const q=new URLSearchParams({ssid:$('ssid').value,wifi_pass:$('wifiPass').value,host:$('host').value,port:$('port').value,mount:$('mount').value,user:$('user').value,ntrip_pass:$('ntripPass').value});$('msg').textContent='Saving...';try{const r=await fetch('/api/setup/save',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:q.toString()});$('msg').textContent=r.ok?'Saved. Board will reboot in a few seconds.':'Save failed: '+r.status;}catch(e){$('msg').textContent='Save failed. Reconnect to GPS-RTK-Setup and try again.';}}
async function refreshAll(){await refreshStatus();await refreshSetup();await refreshScan();await refreshProfiles();await refreshDebug();}
installPlotGestures('offlineMap',offlineView,()=>drawOfflineMap(lastStatus));setInterval(refreshStatus,1000);setInterval(refreshDebug,4000);refreshAll();
</script></body></html>
)rawliteral";
    size_t setupLen = strlen(SETUP_HTML);
    send_headers(client, 200, "OK", "text/html", setupLen);
    client.write((const uint8_t*)SETUP_HTML, setupLen);
    return;
  }
  size_t len = strlen(DASHBOARD_HTML);
  send_headers(client, 200, "OK", "text/html", len);
  client.write((const uint8_t*)DASHBOARD_HTML, len);
}

static void send_status(WiFiClient& client) {
  build_status_json();
  send_text(client, 200, "OK", "application/json", statusJson);
}

static void start_logs_stream(WiFiClient& client) {
  activeStream = STREAM_LOGS;
  streamIndex = 0;
  streamCount = app_log_count();
  streamLastProgressMs = millis();
  for (uint16_t i = 0; i < streamCount; i++) {
    strncpy(logStreamSnapshot[i], app_log_get(i), WEB_LOG_LINE_LEN - 1);
    logStreamSnapshot[i][WEB_LOG_LINE_LEN - 1] = '\0';
  }
  send_stream_headers(client, 200, "OK", "application/json");
  client.printf("{\"count\":%u,\"lines\":[", (unsigned)streamCount);
}

static void send_debug(WiFiClient& client) {
  const GnssData& g = gnss_get_data();
  bool wifiConnected = WiFi.status() == WL_CONNECTED;
  char ip[16];
  size_t len = 0;
  ip_to_cstr(ip, sizeof(ip));

  unsigned long rtcmAge = ntrip_last_rtcm_age_ms();
  unsigned long streamAge = ntrip_stream_age_ms();
  unsigned long ggaAge = ntrip_last_gga_age_ms();
  unsigned long loraTxAge = lora_p2p_last_tx_age();
  unsigned long fixTotalMs = 0;
  for (int i = 0; i < 7; i++) fixTotalMs += fixModeMs[i];

  append_jsonf(statusJson, sizeof(statusJson), len,
               "{\"uptime_ms\":%lu,\"free_heap\":%u,"
               "\"wifi\":{\"connected\":%s,\"ip\":\"%s\",\"rssi\":%d},"
               "\"gnss\":{\"fix_valid\":%s,\"fix_type\":%d,\"fix_label\":\"%s\","
               "\"num_sats\":%d,\"hdop\":%.2f,\"rtk_stat_pin\":%s},"
               "\"history\":{\"route_points\":%d,\"precision_points\":%d},"
               "\"logs\":{\"count\":%u},"
               "\"ntrip\":{\"state\":\"%s\",\"host\":\"%s\",\"port\":%d,"
               "\"mount\":\"%s\",\"wifi_connected\":%s,\"stream_active\":%s,"
               "\"bytes_received\":%lu,\"stream_bytes\":%lu,"
               "\"socket_available\":%d,\"gga_sent\":%lu,"
               "\"upstream_bytes\":%lu,\"request_bytes\":%lu,"
               "\"gga_bytes\":%lu,\"estimated_data_bytes\":%lu,"
               "\"last_rtcm_sample_hex\":\"%s\","
               "\"last_rtcm_age_ms\":",
               millis(),
               (unsigned)ESP.getFreeHeap(),
               wifiConnected ? "true" : "false",
               ip,
               wifiConnected ? WiFi.RSSI() : 0,
               g.fixValid ? "true" : "false",
               (int)(g.fixValid ? g.fixType : FIX_NONE),
               g.fixValid ? gnss_fix_label(g.fixType) : "NO FIX",
               g.fixValid ? g.numSats : 0,
               g.fixValid ? g.hdop : 99.9f,
               gnss_rtk_stat_pin() ? "true" : "false",
               routeCount,
               precisionCount,
               (unsigned)app_log_count(),
               ntrip_state_label(),
               ntrip_host(),
               ntrip_port(),
               ntrip_mount(),
               ntrip_wifi_connected() ? "true" : "false",
               ntrip_stream_active() ? "true" : "false",
               ntrip_bytes_received(),
               ntrip_current_stream_bytes(),
               ntrip_socket_available(),
               ntrip_gga_sent_count(),
               ntrip_upstream_bytes_sent(),
               ntrip_request_bytes_sent(),
               ntrip_gga_bytes_sent(),
               ntrip_estimated_correction_data_bytes(),
               ntrip_last_rtcm_sample_hex());

  if (rtcmAge == UINT32_MAX) {
    append_json_raw(statusJson, sizeof(statusJson), len, "null");
  } else {
    append_jsonf(statusJson, sizeof(statusJson), len, "%lu", rtcmAge);
  }

  append_json_raw(statusJson, sizeof(statusJson), len, ",\"stream_age_ms\":");
  if (streamAge == UINT32_MAX) {
    append_json_raw(statusJson, sizeof(statusJson), len, "null");
  } else {
    append_jsonf(statusJson, sizeof(statusJson), len, "%lu", streamAge);
  }

  append_json_raw(statusJson, sizeof(statusJson), len, ",\"last_gga_age_ms\":");
  if (ggaAge == UINT32_MAX) {
    append_json_raw(statusJson, sizeof(statusJson), len, "null");
  } else {
    append_jsonf(statusJson, sizeof(statusJson), len, "%lu", ggaAge);
  }

  append_json_raw(statusJson, sizeof(statusJson), len, ",\"gga_source\":");
  append_json_string_value(statusJson, sizeof(statusJson), len, ntrip_last_gga_source());
  append_json_raw(statusJson, sizeof(statusJson), len, ",\"last_gga_preview\":");
  append_json_string_value(statusJson, sizeof(statusJson), len, ntrip_last_gga_preview());

  append_jsonf(statusJson, sizeof(statusJson), len,
               "},\"fix_time\":{\"total_ms\":%lu,\"modes\":[",
               fixTotalMs);

  const char* fixNames[7] = {"No Fix", "3D GPS", "DGPS/SBAS", "PPS", "RTK Fixed", "RTK Float", "PPP/HAS"};
  for (int i = 0; i < 7; i++) {
    if (i > 0) append_json_raw(statusJson, sizeof(statusJson), len, ",");
    append_jsonf(statusJson, sizeof(statusJson), len,
                 "{\"type\":%d,\"label\":\"%s\",\"ms\":%lu}",
                 i,
                 fixNames[i],
                 fixModeMs[i]);
  }

  append_jsonf(statusJson, sizeof(statusJson), len,
               "]},\"radio\":{\"mode\":\"%s\"},"
               "\"lora\":{\"enabled\":%s,\"tx_enabled\":%s,"
               "\"ready\":%s,\"last_tx_age_ms\":",
               runtime_radio_mode_label(),
               ENABLE_LORA_RADIO ? "true" : "false",
               runtime_p2p_tx_enabled() ? "true" : "false",
               lora_p2p_is_ready() ? "true" : "false");

  if (loraTxAge == UINT32_MAX) {
    append_json_raw(statusJson, sizeof(statusJson), len, "null");
  } else {
    append_jsonf(statusJson, sizeof(statusJson), len, "%lu", loraTxAge);
  }

  append_jsonf(statusJson, sizeof(statusJson), len,
               "},\"ttn\":{\"configured\":%s,\"joined\":%s,"
               "\"ready\":%s,\"status\":\"%s\",\"uplinks\":%lu,"
               "\"last_uplink_age_ms\":",
               lora_ttn_is_configured() ? "true" : "false",
               lora_ttn_is_joined() ? "true" : "false",
               lora_ttn_is_ready() ? "true" : "false",
               lora_ttn_status_label(),
               (unsigned long)lora_ttn_uplink_count());

  unsigned long ttnAge = lora_ttn_last_uplink_age_ms();
  if (ttnAge == UINT32_MAX) {
    append_json_raw(statusJson, sizeof(statusJson), len, "null");
  } else {
    append_jsonf(statusJson, sizeof(statusJson), len, "%lu", ttnAge);
  }

  append_jsonf(statusJson, sizeof(statusJson), len,
               ",\"next_allowed_ms\":%lu,\"last_payload_size\":%u}",
               (unsigned long)lora_ttn_next_allowed_age_ms(),
               (unsigned)lora_ttn_last_payload_size());

  if (!append_json_raw(statusJson, sizeof(statusJson), len, "}")) {
    strcpy(statusJson, "{\"error\":\"debug_truncated\"}");
  }

  send_text(client, 200, "OK", "application/json", statusJson);
}

static void start_export_csv_stream(WiFiClient& client) {
  activeStream = STREAM_EXPORT_CSV;
  streamIndex = 0;
  streamCount = (uint16_t)(routeCount + precisionCount + surveyMarkCount);
  streamLastProgressMs = millis();
  send_attachment_stream_headers(client, 200, "OK", "text/csv", "gps_rtk_history.csv");
  client.print("kind,name,ms,lat,lon,alt_m,speed_knots,course_deg,fix_type,num_sats,distance_m,sample_count,rms_m,duration_s\r\n");
}

static void start_export_json_stream(WiFiClient& client) {
  activeStream = STREAM_EXPORT_JSON;
  streamIndex = 0;
  streamCount = (uint16_t)(routeCount + precisionCount + surveyMarkCount);
  streamLastProgressMs = millis();
  send_attachment_stream_headers(client, 200, "OK", "application/json", "gps_rtk_history.json");
  client.printf("{\"count\":%u,\"route_count\":%u,\"precision_count\":%u,\"mark_count\":%u,\"points\":[",
                (unsigned)streamCount,
                (unsigned)routeCount,
                (unsigned)precisionCount,
                (unsigned)surveyMarkCount);
}

static void start_export_geojson_stream(WiFiClient& client) {
  activeStream = STREAM_EXPORT_GEOJSON;
  streamIndex = 0;
  streamCount = (uint16_t)surveyMarkCount;
  streamLastProgressMs = millis();
  send_attachment_stream_headers(client, 200, "OK", "application/geo+json", "gps_rtk_survey_marks.geojson");
  client.print("{\"type\":\"FeatureCollection\",\"features\":[");
}

static void start_export_kml_stream(WiFiClient& client) {
  activeStream = STREAM_EXPORT_KML;
  streamIndex = 0;
  streamCount = (uint16_t)surveyMarkCount;
  streamLastProgressMs = millis();
  send_attachment_stream_headers(client, 200, "OK", "application/vnd.google-earth.kml+xml", "gps_rtk_survey_marks.kml");
  client.print("<?xml version=\"1.0\" encoding=\"UTF-8\"?><kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>GPS RTK Survey Marks</name>");
}

static const RoutePoint* stream_point(uint16_t index, const char** kind) {
  if (index < (uint16_t)routeCount) {
    *kind = "route";
    return &route[index];
  }

  uint16_t precisionIndex = index - (uint16_t)routeCount;
  *kind = "precision";
  if (precisionIndex < (uint16_t)precisionCount) {
    return &precisionHistory[precisionIndex];
  }

  return nullptr;
}

static const SurveyMark* stream_mark(uint16_t index) {
  uint16_t markBase = (uint16_t)(routeCount + precisionCount);
  if (index < markBase) return nullptr;
  uint16_t markIndex = index - markBase;
  if (markIndex < (uint16_t)surveyMarkCount) return &surveyMarks[markIndex];
  return nullptr;
}

static void service_logs_stream(WiFiClient& client) {
  uint16_t sent = 0;
  while (streamIndex < streamCount && sent < WEB_STREAM_RECORDS_PER_PASS) {
    if (client.availableForWrite() < WEB_STREAM_MIN_WRITE_SPACE) break;
    if (streamIndex > 0) client.print(',');
    send_json_string(client, logStreamSnapshot[streamIndex]);
    streamIndex++;
    sent++;
  }
  if (sent > 0) streamLastProgressMs = millis();

  if (streamIndex >= streamCount) {
    client.print("]}");
    close_active_client();
  }
}

static void service_export_csv_stream(WiFiClient& client) {
  uint16_t sent = 0;
  while (streamIndex < streamCount && sent < WEB_STREAM_RECORDS_PER_PASS) {
    if (client.availableForWrite() < WEB_STREAM_MIN_WRITE_SPACE) break;
    const char* kind = "";
    const RoutePoint* p = stream_point(streamIndex, &kind);
    if (p != nullptr) {
      client.printf("%s,,%lu,%.9f,%.9f,%.2f,%.2f,%.2f,%d,%d,%.3f,1,0.000,0\r\n",
                    kind,
                    p->ms,
                    p->lat,
                    p->lon,
                    p->alt,
                    p->speed_knots,
                    p->course_deg,
                    (int)p->fixType,
                    p->numSats,
                    p->distance_m);
    } else {
      const SurveyMark* m = stream_mark(streamIndex);
      if (m == nullptr) break;
      client.printf("mark,%s,%lu,%.9f,%.9f,%.2f,0.00,0.00,%d,%d,0.000,%u,%.3f,%u\r\n",
                    m->name,
                    m->ms,
                    m->lat,
                    m->lon,
                    m->alt,
                    (int)m->fixType,
                    m->numSats,
                    (unsigned)m->sampleCount,
                    m->rms_m,
                    (unsigned)m->duration_s);
    }
    streamIndex++;
    sent++;
  }
  if (sent > 0) streamLastProgressMs = millis();

  if (streamIndex >= streamCount) {
    close_active_client();
  }
}

static void service_export_json_stream(WiFiClient& client) {
  uint16_t sent = 0;
  while (streamIndex < streamCount && sent < WEB_STREAM_RECORDS_PER_PASS) {
    if (client.availableForWrite() < WEB_STREAM_MIN_WRITE_SPACE) break;
    const char* kind = "";
    const RoutePoint* p = stream_point(streamIndex, &kind);
    if (streamIndex > 0) client.print(',');
    if (p != nullptr) {
      client.printf("{\"kind\":\"%s\",\"ms\":%lu,\"lat\":%.9f,\"lon\":%.9f,\"alt_m\":%.2f,"
                    "\"speed_knots\":%.2f,\"course_deg\":%.2f,"
                    "\"fix_type\":%d,\"num_sats\":%d,\"distance_m\":%.3f}",
                    kind,
                    p->ms,
                    p->lat,
                    p->lon,
                    p->alt,
                    p->speed_knots,
                    p->course_deg,
                    (int)p->fixType,
                    p->numSats,
                    p->distance_m);
    } else {
      const SurveyMark* m = stream_mark(streamIndex);
      if (m == nullptr) break;
      client.printf("{\"kind\":\"mark\",\"name\":\"%s\",\"ms\":%lu,\"lat\":%.9f,"
                    "\"lon\":%.9f,\"alt_m\":%.2f,\"fix_type\":%d,\"num_sats\":%d,"
                    "\"sample_count\":%u,\"rms_m\":%.3f,\"duration_s\":%u}",
                    m->name,
                    m->ms,
                    m->lat,
                    m->lon,
                    m->alt,
                    (int)m->fixType,
                    m->numSats,
                    (unsigned)m->sampleCount,
                    m->rms_m,
                    (unsigned)m->duration_s);
    }
    streamIndex++;
    sent++;
  }
  if (sent > 0) streamLastProgressMs = millis();

  if (streamIndex >= streamCount) {
    client.print("]}");
    close_active_client();
  }
}

static void service_export_geojson_stream(WiFiClient& client) {
  uint16_t sent = 0;
  while (streamIndex < streamCount && sent < WEB_STREAM_RECORDS_PER_PASS) {
    if (client.availableForWrite() < WEB_STREAM_MIN_WRITE_SPACE) break;
    const SurveyMark& m = surveyMarks[streamIndex];
    if (streamIndex > 0) client.print(',');
    client.printf("{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[%.9f,%.9f,%.2f]},"
                  "\"properties\":{\"name\":\"%s\",\"fix_type\":%d,\"fix_label\":\"%s\","
                  "\"num_sats\":%d,\"sample_count\":%u,\"rms_m\":%.3f,\"duration_s\":%u,\"ms\":%lu}}",
                  m.lon,
                  m.lat,
                  m.alt,
                  m.name,
                  (int)m.fixType,
                  gnss_fix_label(m.fixType),
                  m.numSats,
                  (unsigned)m.sampleCount,
                  m.rms_m,
                  (unsigned)m.duration_s,
                  m.ms);
    streamIndex++;
    sent++;
  }
  if (sent > 0) streamLastProgressMs = millis();

  if (streamIndex >= streamCount) {
    client.print("]}");
    close_active_client();
  }
}

static void service_export_kml_stream(WiFiClient& client) {
  uint16_t sent = 0;
  while (streamIndex < streamCount && sent < WEB_STREAM_RECORDS_PER_PASS) {
    if (client.availableForWrite() < WEB_STREAM_MIN_WRITE_SPACE) break;
    const SurveyMark& m = surveyMarks[streamIndex];
    client.printf("<Placemark><name>%s</name><description>Fix %s, sats %d, RMS %.3f m, samples %u</description>"
                  "<Point><coordinates>%.9f,%.9f,%.2f</coordinates></Point></Placemark>",
                  m.name,
                  gnss_fix_label(m.fixType),
                  m.numSats,
                  m.rms_m,
                  (unsigned)m.sampleCount,
                  m.lon,
                  m.lat,
                  m.alt);
    streamIndex++;
    sent++;
  }
  if (sent > 0) streamLastProgressMs = millis();

  if (streamIndex >= streamCount) {
    client.print("</Document></kml>");
    close_active_client();
  }
}

static void service_active_stream(WiFiClient& client) {
  switch (activeStream) {
    case STREAM_LOGS:
      service_logs_stream(client);
      break;
    case STREAM_EXPORT_CSV:
      service_export_csv_stream(client);
      break;
    case STREAM_EXPORT_JSON:
      service_export_json_stream(client);
      break;
    case STREAM_EXPORT_GEOJSON:
      service_export_geojson_stream(client);
      break;
    case STREAM_EXPORT_KML:
      service_export_kml_stream(client);
      break;
    case STREAM_NONE:
    default:
      break;
  }
}

static void sanitize_name(char* text) {
  for (char* p = text; *p != '\0'; p++) {
    bool ok = (*p >= 'A' && *p <= 'Z') ||
              (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') ||
              *p == ' ' || *p == '-' || *p == '_';
    if (!ok) *p = '_';
  }
}

static bool average_precision_window(uint16_t seconds, double* lat, double* lon, float* alt,
                                     uint16_t* samples, float* rms) {
  if (lat == nullptr || lon == nullptr || alt == nullptr || samples == nullptr || rms == nullptr) {
    return false;
  }
  *samples = 0;
  *rms = 0.0f;
  if (seconds == 0 || precisionCount == 0) return false;

  unsigned long cutoff = millis() - ((unsigned long)seconds * 1000UL);
  double sumLat = 0.0;
  double sumLon = 0.0;
  double sumAlt = 0.0;
  uint16_t count = 0;
  for (int i = 0; i < precisionCount; i++) {
    if (precisionHistory[i].ms < cutoff) continue;
    sumLat += precisionHistory[i].lat;
    sumLon += precisionHistory[i].lon;
    sumAlt += precisionHistory[i].alt;
    count++;
  }
  if (count == 0) return false;

  *lat = sumLat / count;
  *lon = sumLon / count;
  *alt = (float)(sumAlt / count);
  *samples = count;

  double sumR2 = 0.0;
  for (int i = 0; i < precisionCount; i++) {
    if (precisionHistory[i].ms < cutoff) continue;
    double d = distance_m(*lat, *lon, precisionHistory[i].lat, precisionHistory[i].lon);
    sumR2 += d * d;
  }
  *rms = (float)sqrt(sumR2 / count);
  return true;
}

static void send_setup_status(WiFiClient& client) {
  char staIp[16];
  char apIp[16];
  ip_to_cstr(staIp, sizeof(staIp));
  ap_ip_to_cstr(apIp, sizeof(apIp));

  send_stream_headers(client, 200, "OK", "application/json");
  client.print("{\"wifi\":{\"connected\":");
  client.print(WiFi.status() == WL_CONNECTED ? "true" : "false");
  client.print(",\"ip\":");
  send_json_string(client, staIp);
  client.print("},\"ap\":{\"active\":");
  client.print(runtime_setup_ap_active() ? "true" : "false");
  client.print(",\"ssid\":");
  send_json_string(client, runtime_setup_ap_ssid());
  client.print(",\"ip\":");
  send_json_string(client, apIp);
  client.print(",\"clients\":");
  client.print(runtime_setup_ap_client_count());
  client.print("},\"config\":{\"saved_wifi\":");
  client.print(runtime_config_has_saved_wifi() ? "true" : "false");
  client.print(",\"wifi_ssid\":");
  send_json_string(client, runtime_wifi_ssid());
  client.print(",\"ntrip_host\":");
  send_json_string(client, runtime_ntrip_host());
  client.print(",\"ntrip_port\":");
  client.print(runtime_ntrip_port());
  client.print(",\"ntrip_mount\":");
  send_json_string(client, runtime_ntrip_mount());
  client.print(",\"ntrip_user\":");
  send_json_string(client, runtime_ntrip_user());
  client.print(",\"radio_mode\":");
  send_json_string(client, runtime_radio_mode_label());
  client.print(",\"p2p_tx_enabled\":");
  client.print(runtime_p2p_tx_enabled() ? "true" : "false");
  client.print(",\"ttn_configured\":");
  client.print(runtime_ttn_configured() ? "true" : "false");
  client.print(",\"ttn_dev_eui\":");
  send_json_string(client, runtime_ttn_dev_eui());
  client.print(",\"ttn_join_eui\":");
  send_json_string(client, runtime_ttn_join_eui());
  client.print(",\"ttn_us915_subband\":");
  client.print(runtime_ttn_us915_subband());
  client.print(",\"ttn_breadcrumb_interval_s\":");
  client.print(runtime_ttn_breadcrumb_interval_s());
  client.print(",\"ttn_send_marked\":");
  client.print(runtime_ttn_send_marked_points() ? "true" : "false");
  client.print(",\"ttn_send_breadcrumbs\":");
  client.print(runtime_ttn_send_breadcrumbs() ? "true" : "false");
  client.print("}}");
}

static void send_wifi_scan(WiFiClient& client, const char* query) {
  char startText[4];
  query_value(query, "start", startText, sizeof(startText));
  if (strcmp(startText, "1") == 0) {
    runtime_setup_scan_request();
  }
  runtime_setup_scan_update();

  const char* status = runtime_setup_scan_status();
  bool scanning = runtime_setup_scan_active();
  int code = runtime_setup_scan_code();
  uint8_t count = runtime_setup_scan_count();

  send_stream_headers(client, 200, "OK", "application/json");
  client.print("{\"status\":");
  send_json_string(client, status);
  client.print(",\"scanning\":");
  client.print(scanning ? "true" : "false");
  client.print(",\"message\":");
  send_json_string(client, runtime_setup_scan_message());
  client.print(",\"code\":");
  client.print(code);
  client.print(",\"code_label\":");
  send_json_string(client, runtime_wifi_scan_code_label(code));
  client.print(",\"count\":");
  client.print(count);
  if (strcmp(status, "error") == 0) {
    client.print(",\"error\":");
    send_json_string(client, runtime_setup_scan_message());
  }
  client.print(",\"diag\":{\"mode\":");
  client.print((int)WiFi.getMode());
  client.print(",\"mode_label\":");
  send_json_string(client, runtime_wifi_mode_label((int)WiFi.getMode()));
  client.print(",\"sta_status\":");
  client.print((int)WiFi.status());
  client.print(",\"sta_status_label\":");
  send_json_string(client, runtime_wifi_status_label((int)WiFi.status()));
  client.print(",\"ap_clients\":");
  client.print(runtime_setup_ap_client_count());
  client.print(",\"ap_restarts_for_scan\":true");
  client.print(",\"elapsed_ms\":");
  client.print(runtime_setup_scan_elapsed_ms());
  client.print("}");
  client.print(",\"networks\":[");
  for (uint8_t i = 0; i < count; i++) {
    RuntimeWifiScanNetwork network;
    if (!runtime_setup_scan_get(i, &network)) continue;
    if (i > 0) client.print(',');
    client.print("{\"ssid\":");
    send_json_string(client, network.ssid);
    client.print(",\"rssi\":");
    client.print(network.rssi);
    client.print(",\"secure\":");
    client.print(network.secure ? "true" : "false");
    client.print("}");
  }
  client.print("]}");
}

static void send_wifi_profiles(WiFiClient& client) {
  send_stream_headers(client, 200, "OK", "application/json");
  client.print("{\"selected\":");
  client.print(runtime_wifi_profile_selected());
  client.print(",\"profiles\":[");
  uint8_t count = runtime_wifi_profile_count();
  for (uint8_t i = 0; i < count; i++) {
    RuntimeWifiProfile profile;
    if (!runtime_wifi_profile_get(i, &profile)) continue;
    if (i > 0) client.print(',');
    client.print("{\"index\":");
    client.print(i);
    client.print(",\"ssid\":");
    send_json_string(client, profile.ssid);
    client.print(",\"enabled\":");
    client.print(profile.enabled ? "true" : "false");
    client.print(",\"selected\":");
    client.print(runtime_wifi_profile_selected() == (int)i ? "true" : "false");
    client.print(",\"last_success_ms\":");
    client.print(profile.lastSuccessMs);
    client.print("}");
  }
  client.print("]}");
}

static void send_wifi_profile_select(WiFiClient& client, const char* query) {
  char indexText[8];
  query_value(query, "i", indexText, sizeof(indexText));
  int index = atoi(indexText);
  bool ok = runtime_wifi_profile_select((uint8_t)index);
  if (ok) {
    restartAtMs = millis() + 1200UL;
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"rebooting\":true}");
  } else {
    send_text(client, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"profile_not_found\"}");
  }
}

static void send_wifi_profile_forget(WiFiClient& client, const char* query) {
  char indexText[8];
  query_value(query, "i", indexText, sizeof(indexText));
  int index = atoi(indexText);
  bool ok = runtime_wifi_profile_forget((uint8_t)index);
  send_text(client, ok ? 200 : 400, ok ? "OK" : "Bad Request", "application/json",
            ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"profile_not_found\"}");
}

static RuntimeRadioMode radio_mode_from_query(const char* value) {
  if (strcmp(value, "off") == 0) return RADIO_MODE_OFF;
  if (strcmp(value, "ttn") == 0) return RADIO_MODE_TTN;
  return RADIO_MODE_P2P;
}

static void send_setup_save(WiFiClient& client, const char* query, const char* body) {
  char ssid[33], wifiPass[65], host[65], portText[8], mount[65], user[65], ntripPass[65];
  char radio[8], p2pTxText[4], ttnDev[17], ttnJoin[17], ttnKey[33], ttnSubText[4], ttnIntervalText[12], ttnMarksText[4], ttnBreadText[4];
  param_value(body, query, "ssid", ssid, sizeof(ssid));
  param_value(body, query, "wifi_pass", wifiPass, sizeof(wifiPass));
  param_value(body, query, "host", host, sizeof(host));
  param_value(body, query, "port", portText, sizeof(portText));
  param_value(body, query, "mount", mount, sizeof(mount));
  param_value(body, query, "user", user, sizeof(user));
  param_value(body, query, "ntrip_pass", ntripPass, sizeof(ntripPass));
  param_value(body, query, "radio", radio, sizeof(radio));
  param_value(body, query, "p2p_tx", p2pTxText, sizeof(p2pTxText));
  param_value(body, query, "ttn_dev", ttnDev, sizeof(ttnDev));
  param_value(body, query, "ttn_join", ttnJoin, sizeof(ttnJoin));
  param_value(body, query, "ttn_key", ttnKey, sizeof(ttnKey));
  param_value(body, query, "ttn_sub", ttnSubText, sizeof(ttnSubText));
  param_value(body, query, "ttn_interval", ttnIntervalText, sizeof(ttnIntervalText));
  param_value(body, query, "ttn_marks", ttnMarksText, sizeof(ttnMarksText));
  param_value(body, query, "ttn_bread", ttnBreadText, sizeof(ttnBreadText));
  int port = atoi(portText);
  int ttnSub = atoi(ttnSubText);
  uint32_t ttnInterval = (uint32_t)strtoul(ttnIntervalText, nullptr, 10);
  if (strlen(ssid) > 32) {
    send_text(client, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"ssid_too_long\"}");
    return;
  }
  if (port <= 0 || port > 65535) {
    port = NTRIP_PORT;
  }
  if (strlen(wifiPass) == 0) {
    strncpy(wifiPass, runtime_wifi_pass(), sizeof(wifiPass) - 1);
    wifiPass[sizeof(wifiPass) - 1] = '\0';
  }
  if (strlen(ntripPass) == 0) {
    strncpy(ntripPass, runtime_ntrip_pass(), sizeof(ntripPass) - 1);
    ntripPass[sizeof(ntripPass) - 1] = '\0';
  }
  if (strlen(ttnKey) == 0) {
    strncpy(ttnKey, runtime_ttn_app_key(), sizeof(ttnKey) - 1);
    ttnKey[sizeof(ttnKey) - 1] = '\0';
  }
  RuntimeRadioMode saveRadioMode = strlen(radio) == 0 ? runtime_radio_mode() : radio_mode_from_query(radio);
  bool saveP2pTx = strlen(p2pTxText) == 0 ? runtime_p2p_tx_enabled() : strcmp(p2pTxText, "1") == 0;
  if (strlen(ttnDev) == 0) {
    strncpy(ttnDev, runtime_ttn_dev_eui(), sizeof(ttnDev) - 1);
    ttnDev[sizeof(ttnDev) - 1] = '\0';
  }
  if (strlen(ttnJoin) == 0) {
    strncpy(ttnJoin, runtime_ttn_join_eui(), sizeof(ttnJoin) - 1);
    ttnJoin[sizeof(ttnJoin) - 1] = '\0';
  }
  if (ttnSub <= 0) ttnSub = runtime_ttn_us915_subband();
  if (ttnInterval == 0) ttnInterval = runtime_ttn_breadcrumb_interval_s();
  bool saveTtnMarks = strlen(ttnMarksText) == 0 ? runtime_ttn_send_marked_points() : strcmp(ttnMarksText, "1") == 0;
  bool saveTtnBread = strlen(ttnBreadText) == 0 ? runtime_ttn_send_breadcrumbs() : strcmp(ttnBreadText, "1") == 0;

  bool ok = runtime_config_save_full(ssid,
                                     wifiPass,
                                     host,
                                     port,
                                     mount,
                                     user,
                                     ntripPass,
                                     saveRadioMode,
                                     saveP2pTx,
                                     ttnDev,
                                     ttnJoin,
                                     ttnKey,
                                     ttnSub,
                                     ttnInterval,
                                     saveTtnMarks,
                                     saveTtnBread);
  if (ok) {
    restartAtMs = millis() + 5000UL;
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"rebooting\":true}");
  } else {
    send_text(client, 500, "Save Failed", "application/json", "{\"ok\":false,\"error\":\"preferences_write_failed\"}");
  }
}

static void send_mark(WiFiClient& client, const char* query) {
  const GnssData& g = gnss_get_data();
  if (!g.fixValid) {
    send_text(client, 409, "No Fix", "application/json", "{\"ok\":false,\"error\":\"no_fix\"}");
    return;
  }

  char name[24];
  query_value(query, "name", name, sizeof(name));
  if (strlen(name) == 0) {
    snprintf(name, sizeof(name), "P%02d", surveyMarkCount + 1);
  }
  sanitize_name(name);
  char avgText[8];
  query_value(query, "avg_s", avgText, sizeof(avgText));
  uint16_t avgSeconds = (uint16_t)atoi(avgText);
  if (avgSeconds != 10 && avgSeconds != 30 && avgSeconds != 60) {
    avgSeconds = 0;
  }

  double markLat = g.lat;
  double markLon = g.lon;
  float markAlt = g.alt;
  uint16_t sampleCount = 1;
  float rms = 0.0f;
  if (avgSeconds > 0) {
    if (!average_precision_window(avgSeconds, &markLat, &markLon, &markAlt, &sampleCount, &rms)) {
      send_text(client, 409, "Not Enough Samples", "application/json", "{\"ok\":false,\"error\":\"not_enough_precision_samples\"}");
      return;
    }
  }

  if (surveyMarkCount >= WEB_SURVEY_MAX_MARKS) {
    memmove(surveyMarks, surveyMarks + 1, sizeof(surveyMarks[0]) * (WEB_SURVEY_MAX_MARKS - 1));
    surveyMarkCount = WEB_SURVEY_MAX_MARKS - 1;
  }

  SurveyMark& m = surveyMarks[surveyMarkCount++];
  strncpy(m.name, name, sizeof(m.name) - 1);
  m.name[sizeof(m.name) - 1] = '\0';
  m.lat = markLat;
  m.lon = markLon;
  m.alt = markAlt;
  m.fixType = g.fixType;
  m.numSats = g.numSats;
  m.ms = millis();
  m.sampleCount = sampleCount;
  m.rms_m = rms;
  m.duration_s = avgSeconds;
  save_survey_marks();

  // The mark is saved locally regardless of radio state. The response includes
  // ttn_queued so the dashboard/debug log can distinguish "point saved" from
  // "point also queued for LoRaWAN".
  bool ttnQueued = radio_manager_send_position(m.lat,
                                               m.lon,
                                               m.alt,
                                               (uint8_t)g.fixType,
                                               (uint8_t)battery_percent(),
                                               g.hdop,
                                               (uint8_t)g.numSats,
                                               RADIO_UPLINK_MARK);

  app_log_printf("[SURVEY] Marked %s %.9f, %.9f TTN=%s",
                 m.name,
                 m.lat,
                 m.lon,
                 ttnQueued ? "queued" : "not_queued");
  client.print("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":true,\"ttn_queued\":");
  client.print(ttnQueued ? "true" : "false");
  client.print("}");
}

static void send_clear_marks(WiFiClient& client) {
  surveyMarkCount = 0;
  save_survey_marks();
  app_log_line("[SURVEY] Cleared saved marks");
  send_text(client, 200, "OK", "application/json", "{\"ok\":true}");
}

static void send_clear(WiFiClient& client) {
  web_dashboard_clear();
  send_text(client, 200, "OK", "application/json", "{\"ok\":true}");
}

static void send_hw_test(WiFiClient& client, const char* query) {
  char action[24];
  query_value(query, "action", action, sizeof(action));

  if (strcmp(action, "led_red") == 0) {
    leds_hold_rgb(255, 0, 0, 5000);
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"message\":\"LED red on\"}");
  } else if (strcmp(action, "led_green") == 0) {
    leds_hold_rgb(0, 255, 0, 5000);
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"message\":\"LED green on\"}");
  } else if (strcmp(action, "led_blue") == 0) {
    leds_hold_rgb(0, 0, 255, 5000);
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"message\":\"LED blue on\"}");
  } else if (strcmp(action, "led_off") == 0) {
    leds_hold_rgb(0, 0, 0, 5000);
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"message\":\"LEDs off\"}");
  } else if (strcmp(action, "battery") == 0) {
    float v = battery_read_voltage();
    char body[160];
    snprintf(body, sizeof(body),
             "{\"ok\":true,\"message\":\"Battery %.2f V, %d%% (ADC %.3f V raw %d)\","
             "\"voltage_v\":%.2f,\"percent\":%d,\"adc_v\":%.3f,\"raw\":%d}",
             v, battery_last_percent(), battery_last_adc_voltage(), battery_last_raw_adc(),
             v, battery_last_percent(), battery_last_adc_voltage(), battery_last_raw_adc());
    send_text(client, 200, "OK", "application/json", body);
  } else if (strcmp(action, "rtk_pin") == 0) {
    bool high = gnss_rtk_stat_pin();
    send_text(client, 200, "OK", "application/json",
              high ? "{\"ok\":true,\"message\":\"RTK_STAT pin HIGH\"}" :
                     "{\"ok\":true,\"message\":\"RTK_STAT pin LOW\"}");
  } else if (strcmp(action, "gnss_reset") == 0) {
    gnss_reset();
    send_text(client, 200, "OK", "application/json", "{\"ok\":true,\"message\":\"GNSS reset pulse sent\"}");
  } else if (strcmp(action, "radio_test") == 0) {
    const GnssData& g = gnss_get_data();
    if (!g.fixValid) {
      send_text(client, 409, "No Fix", "application/json", "{\"ok\":false,\"message\":\"Radio test needs a valid GNSS fix first\"}");
      return;
    }
    bool sent = radio_manager_send_position(g.lat, g.lon, g.alt, (uint8_t)g.fixType,
                                            (uint8_t)battery_percent(), g.hdop,
                                            (uint8_t)g.numSats, RADIO_UPLINK_BREADCRUMB);
    send_text(client, sent ? 200 : 409, sent ? "OK" : "Not Sent", "application/json",
              sent ? "{\"ok\":true,\"message\":\"Radio test position queued\"}" :
                     "{\"ok\":false,\"message\":\"Radio test not sent. Check radio mode, P2P TX, TTN join, or radio readiness.\"}");
  } else {
    send_text(client, 400, "Bad Request", "application/json", "{\"ok\":false,\"message\":\"Unknown hardware test\"}");
  }
}

static void close_active_client() {
  activeClient.stop();
  requestLineLen = 0;
  requestLine[0] = '\0';
  requestLineComplete = false;
  headerLine[0] = '\0';
  headerLineLen = 0;
  headersComplete = false;
  requestContentLength = 0;
  requestBody[0] = '\0';
  requestBodyLen = 0;
  requestStartMs = 0;
  lastClientByteMs = 0;
  activeStream = STREAM_NONE;
  streamIndex = 0;
  streamCount = 0;
  streamLastProgressMs = 0;
}

static void dispatch_request() {
  char method[8] = {};
  char path[1900] = {};

  if (sscanf(requestLine, "%7s %1899s", method, path) != 2) {
    send_text(activeClient, 404, "Not Found", "text/plain", "Not found\n");
    close_active_client();
    return;
  }

  char* query = strchr(path, '?');
  if (query != nullptr) {
    *query = '\0';
    query++;
  }

  if (strcmp(method, "GET") == 0 &&
      (strcmp(path, "/") == 0 ||
       strcmp(path, "/setup") == 0 ||
       strcmp(path, "/hotspot-detect.html") == 0 ||
       strcmp(path, "/generate_204") == 0 ||
       strcmp(path, "/fwlink") == 0 ||
       strcmp(path, "/ncsi.txt") == 0 ||
       strcmp(path, "/connecttest.txt") == 0)) {
    send_root(activeClient);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
    send_status(activeClient);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/logs") == 0) {
    start_logs_stream(activeClient);
    return;
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/debug") == 0) {
    send_debug(activeClient);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/setup") == 0) {
    send_setup_status(activeClient);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/wifi/scan") == 0) {
    send_wifi_scan(activeClient, query);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/wifi/profiles") == 0) {
    send_wifi_profiles(activeClient);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/wifi/profile/select") == 0) {
    send_wifi_profile_select(activeClient, query);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/wifi/profile/forget") == 0) {
    send_wifi_profile_forget(activeClient, query);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/export.csv") == 0) {
    start_export_csv_stream(activeClient);
    return;
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/export.json") == 0) {
    start_export_json_stream(activeClient);
    return;
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/export.geojson") == 0) {
    start_export_geojson_stream(activeClient);
    return;
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/export.kml") == 0) {
    start_export_kml_stream(activeClient);
    return;
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/setup/save") == 0) {
    send_setup_save(activeClient, query, requestBody);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/mark") == 0) {
    send_mark(activeClient, query);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/marks/clear") == 0) {
    send_clear_marks(activeClient);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/clear") == 0) {
    send_clear(activeClient);
  } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/hw/test") == 0) {
    send_hw_test(activeClient, query);
  } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/clear") == 0) {
    send_text(activeClient, 405, "Method Not Allowed", "text/plain", "Method not allowed\n");
  } else if (runtime_setup_mode_active() && strcmp(method, "GET") == 0) {
    send_root(activeClient);
  } else {
    send_text(activeClient, 404, "Not Found", "text/plain", "Not found\n");
  }

  close_active_client();
}

static void service_client(unsigned long now) {
  if (activeClient && activeStream != STREAM_NONE) {
    if (!activeClient.connected()) {
      close_active_client();
      return;
    }
    if (now - streamLastProgressMs > WEB_STREAM_TIMEOUT_MS) {
      close_active_client();
      return;
    }
    service_active_stream(activeClient);
    return;
  }

  if (activeClient && runtime_setup_mode_active()) {
    WiFiClient pending = server.available();
    bool requestInProgress = requestLineComplete || headersComplete || requestBodyLen > 0 || activeStream != STREAM_NONE;
    bool staleEmptySocket = requestLineLen == 0 && (now - requestStartMs) > 250UL && !activeClient.available();
    if (pending && !requestInProgress && staleEmptySocket) {
      close_active_client();
      activeClient = pending;
      requestLineLen = 0;
      requestLine[0] = '\0';
      requestLineComplete = false;
      headerLine[0] = '\0';
      headerLineLen = 0;
      headersComplete = false;
      requestContentLength = 0;
      requestBody[0] = '\0';
      requestBodyLen = 0;
      requestStartMs = now;
      lastClientByteMs = now;
    } else if (pending) {
      pending.stop();
    }
  }

  if (activeClient && !activeClient.connected() && !activeClient.available()) {
    close_active_client();
  }

  if (!activeClient) {
    WiFiClient nextClient = server.available();
    if (!nextClient) return;

    activeClient = nextClient;
    requestLineLen = 0;
    requestLine[0] = '\0';
    requestLineComplete = false;
    headerLine[0] = '\0';
    headerLineLen = 0;
    headersComplete = false;
    requestContentLength = 0;
    requestBody[0] = '\0';
    requestBodyLen = 0;
    requestStartMs = now;
    lastClientByteMs = now;
  }

  while (activeClient.available()) {
    int b = activeClient.read();
    if (b < 0) break;
    lastClientByteMs = now;

    if (!requestLineComplete) {
      if (b == '\n') {
        if (requestLineLen > 0 && requestLine[requestLineLen - 1] == '\r') {
          requestLine[--requestLineLen] = '\0';
        }
        requestLineComplete = true;
        headerLineLen = 0;
        continue;
      }

      if (requestLineLen + 1 < sizeof(requestLine)) {
        requestLine[requestLineLen++] = (char)b;
        requestLine[requestLineLen] = '\0';
      } else {
        send_text(activeClient, 414, "URI Too Long", "text/plain", "Request line too long\n");
        close_active_client();
        return;
      }
      continue;
    }

    if (headersComplete) {
      if (requestBodyLen + 1 < sizeof(requestBody)) {
        requestBody[requestBodyLen++] = (char)b;
        requestBody[requestBodyLen] = '\0';
      } else {
        send_text(activeClient, 413, "Payload Too Large", "text/plain", "Request body too large\n");
        close_active_client();
        return;
      }

      if (requestBodyLen >= requestContentLength) {
        dispatch_request();
        return;
      }
      continue;
    }

    if (b == '\n') {
      if (headerLineLen == 0) {
        headersComplete = true;
        if (requestContentLength + 1 >= sizeof(requestBody)) {
          send_text(activeClient, 413, "Payload Too Large", "text/plain", "Request body too large\n");
          close_active_client();
          return;
        }
        if (requestContentLength == 0) {
          dispatch_request();
          return;
        }
        continue;
      }
      headerLine[headerLineLen] = '\0';
      if (strncasecmp(headerLine, "Content-Length:", 15) == 0) {
        const char* value = headerLine + 15;
        while (*value == ' ' || *value == '\t') value++;
        requestContentLength = (size_t)strtoul(value, nullptr, 10);
      }
      headerLineLen = 0;
      headerLine[0] = '\0';
    } else if (b != '\r') {
      if (headerLineLen + 1 < sizeof(headerLine)) {
        headerLine[headerLineLen++] = (char)b;
        headerLine[headerLineLen] = '\0';
      }
    }
  }

  if (requestLineComplete && requestLineLen == 0) {
    send_text(activeClient, 400, "Bad Request", "text/plain", "Bad request\n");
    close_active_client();
    return;
  }

  if (!requestLineComplete && requestLineLen + 1 >= sizeof(requestLine)) {
    send_text(activeClient, 414, "URI Too Long", "text/plain", "Request line too long\n");
    close_active_client();
    return;
  }

  unsigned long timeoutMs = runtime_setup_mode_active() ? 2500UL : WEB_CLIENT_TIMEOUT_MS;
  if ((now - requestStartMs) > timeoutMs ||
      (now - lastClientByteMs) > timeoutMs) {
    close_active_client();
  }
}

static void maybe_start_mdns() {
#if WEB_DASHBOARD_HAS_MDNS
  if (WiFi.status() != WL_CONNECTED) {
    mdnsStarted = false;
    return;
  }
  if (mdnsStarted) return;
  if (MDNS.begin(WEB_DASHBOARD_HOSTNAME)) {
    MDNS.addService("http", "tcp", WEB_DASHBOARD_PORT);
    mdnsStarted = true;
    DEBUG_SERIAL.printf("[WEB] mDNS: http://%s.local/\n", WEB_DASHBOARD_HOSTNAME);
  }
#endif
}

void web_dashboard_init() {
  if (serverStarted) return;

  load_survey_marks();
  server.begin();
  serverStarted = true;
  DEBUG_SERIAL.printf("[WEB] Dashboard listening on port %d\n", WEB_DASHBOARD_PORT);
  maybe_start_mdns();
}

void web_dashboard_update() {
  unsigned long now = millis();
  if (!serverStarted) return;

  if (restartAtMs != 0 && now >= restartAtMs) {
    DEBUG_SERIAL.println("[SETUP] Rebooting to apply saved settings");
    ESP.restart();
  }

  update_fix_mode_stats(now);
  runtime_setup_scan_update();
  runtime_maintain_setup_ap();

  if (activeStream == STREAM_NONE) {
    sample_route();
  }
  if (now - lastServerPollMs < WEB_SERVER_POLL_MS) return;

  lastServerPollMs = now;
  maybe_start_mdns();
  service_client(now);
  runtime_setup_scan_update();
}

void web_dashboard_clear() {
  routeCount = 0;
  precisionCount = 0;
  lastSampleMs = 0;
}

void web_dashboard_clear_history() {
  web_dashboard_clear();
}

#else

void web_dashboard_init() {}
void web_dashboard_update() {}
void web_dashboard_clear() {}
void web_dashboard_clear_history() {}

#endif
