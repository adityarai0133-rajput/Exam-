#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <vector>
#include <algorithm>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include "esp_camera.h"

#if __has_include(<driver/i2s_std.h>)
  #include <driver/i2s_std.h>
  #define USE_I2S_STD 1
#elif __has_include(<driver/i2s.h>)
  #include <driver/i2s.h>
  #define USE_I2S_STD 0
#else
  #define USE_I2S_NONE 1
#endif

const char* AP_SSID = "Kyxgo-Offline-Chat";
const char* AP_PASS = "12345678";

// 1.8" TFT (ST7735) Pins
#define TFT_CS    10
#define TFT_DC    8
#define TFT_RST   9
#define TFT_BL    7
#define TFT_SCLK  12
#define TFT_MOSI  11

// ESP32-S3-CAM (OV3660 / OV2640) Pinout
#define PWDN_GPIO_NUM  -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  15
#define SIOD_GPIO_NUM  4
#define SIOC_GPIO_NUM  5
#define Y9_GPIO_NUM    16
#define Y8_GPIO_NUM    17
#define Y7_GPIO_NUM    18
#define Y6_GPIO_NUM    12
#define Y5_GPIO_NUM    10
#define Y4_GPIO_NUM    8
#define Y3_GPIO_NUM    9
#define Y2_GPIO_NUM    11
#define VSYNC_GPIO_NUM 6
#define HREF_GPIO_NUM  7
#define PCLK_GPIO_NUM  13

// INMP441 I2S Mic Pins
#define I2S_MIC_WS     42
#define I2S_MIC_SCK    41
#define I2S_MIC_SD     2
#define I2S_PORT       I2S_NUM_0

enum HwMode { MODE_NONE = 0, MODE_CAM = 1, MODE_TFT = 2 };
volatile HwMode activeMode = MODE_NONE;

Adafruit_ST7735 tft(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);
bool tftReady = false;
bool cameraReady = false;
bool micReady = false;

#if defined(USE_I2S_STD)
static i2s_chan_handle_t rx_chan = NULL;
#endif

DNSServer dnsServer;
WebServer server(80);

struct UserInfo { String id; String name; unsigned long lastSeen; };
struct Msg { String fromId; String fromName; String toId; String text; };

std::vector<UserInfo> users;
std::vector<Msg> messages;
std::vector<String> screenLogs;

String escapeHtml(const String& in) {
  String s = in;
  s.replace("&", "&amp;"); s.replace("<", "&lt;"); s.replace(">", "&gt;"); s.replace("\"", "&quot;");
  return s;
}

String jsonEscape(const String& in) {
  String s = in;
  s.replace("\\", "\\\\"); s.replace("\"", "\\\""); s.replace("\n", "\\n"); s.replace("\r", "");
  return s;
}

void pushScreenLog(const String& line) {
  if (!tftReady || activeMode != MODE_TFT) return;
  String clean = line; clean.replace("\r", ""); clean.replace("\n", " ");
  if (clean.length() > 24) clean = clean.substring(0, 24);
  screenLogs.push_back(clean);
  if (screenLogs.size() > 8) screenLogs.erase(screenLogs.begin());
  tft.fillScreen(ST77XX_BLACK);
  tft.fillRect(0, 0, tft.width(), 16, ST77XX_BLUE);
  tft.setTextColor(ST77XX_WHITE); tft.setCursor(4, 4);
  tft.print("KYXGO | U:" + String((int)users.size()));
  int y = 24;
  for (auto& l : screenLogs) { tft.setCursor(4, y); tft.print(l); y += 12; }
}

void stopCameraSafe() {
  if (cameraReady) {
    esp_camera_deinit();
    cameraReady = false;
    delay(120);
  }
}

void stopTftSafe() {
  if (tftReady) {
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, LOW);
    tftReady = false;
    delay(80);
  }
}

bool startCameraExclusive() {
  stopTftSafe();
  if (cameraReady) {
    activeMode = MODE_CAM;
    return true;
  }

  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM; config.pin_d1 = Y3_GPIO_NUM; config.pin_d2 = Y4_GPIO_NUM; config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM; config.pin_d5 = Y7_GPIO_NUM; config.pin_d6 = Y8_GPIO_NUM; config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM; config.pin_pclk = PCLK_GPIO_NUM; config.pin_vsync = VSYNC_GPIO_NUM; config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM; config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM; config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_QVGA;
  config.jpeg_quality = 14;
  config.fb_count = 1;
  config.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;

  if (esp_camera_init(&config) == ESP_OK) {
    cameraReady = true;
    activeMode = MODE_CAM;
    return true;
  }
  cameraReady = false;
  activeMode = MODE_NONE;
  return false;
}

bool startTftExclusive() {
  stopCameraSafe();
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  tft.initR(INITR_BLACKTAB);
  tft.setRotation(1);
  tft.fillScreen(ST77XX_BLACK);
  tftReady = true;
  activeMode = MODE_TFT;
  pushScreenLog("TFT MODE ACTIVE");
  return true;
}

void setHwMode(const String& m) {
  if (m == "cam") {
    startCameraExclusive();
  } else if (m == "tft") {
    startTftExclusive();
  } else {
    stopCameraSafe();
    stopTftSafe();
    activeMode = MODE_NONE;
  }
}

void initMicSafe() {
#if defined(USE_I2S_STD)
  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
  if (i2s_new_channel(&chan_cfg, NULL, &rx_chan) != ESP_OK) {
    micReady = false;
    return;
  }
  i2s_std_config_t std_cfg = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = (gpio_num_t)I2S_MIC_SCK,
      .ws = (gpio_num_t)I2S_MIC_WS,
      .dout = I2S_GPIO_UNUSED,
      .din = (gpio_num_t)I2S_MIC_SD,
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };
  if (i2s_channel_init_std_mode(rx_chan, &std_cfg) == ESP_OK &&
      i2s_channel_enable(rx_chan) == ESP_OK) {
    micReady = true;
  } else {
    micReady = false;
  }
#elif defined(USE_I2S_NONE)
  micReady = false;
#else
  i2s_config_t i2s_config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate = 16000, .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT, .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1, .dma_buf_count = 4, .dma_buf_len = 512,
    .use_apll = false, .tx_desc_auto_clear = false, .fixed_mclk = 0
  };
  i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_MIC_SCK, .ws_io_num = I2S_MIC_WS,
    .data_out_num = -1, .data_in_num = I2S_MIC_SD
  };
  if (i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL) == ESP_OK &&
      i2s_set_pin(I2S_PORT, &pin_config) == ESP_OK) {
    micReady = true;
  }
#endif
}

int findUser(const String& id) {
  for (size_t i = 0; i < users.size(); i++) if (users[i].id == id) return (int)i;
  return -1;
}

void touchUser(const String& id, const String& name) {
  unsigned long now = millis();
  int idx = findUser(id);
  if (idx >= 0) { users[idx].lastSeen = now; if (name.length() > 0) users[idx].name = name; }
  else users.push_back({id, name.length() ? name : ("Dev-" + id.substring(0, 4)), now});
}

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>Kyxgo Offline Chat</title>
<style>
  :root{--bg:#0b141a;--panel:#111b21;--me:#005c4b;--them:#202c33;--line:#222e35;--accent:#00a884;--txt:#e9edef;--mut:#8696a0}
  *{box-sizing:border-box;margin:0;padding:0;font-family:system-ui,-apple-system,sans-serif}
  body{background:var(--bg);color:var(--txt);height:100dvh;display:flex;flex-direction:column;overflow:hidden}
  header{background:var(--panel);padding:10px 12px;display:flex;align-items:center;justify-content:space-between;border-bottom:1px solid var(--line);gap:8px;flex-wrap:wrap}
  .title{font-weight:700;font-size:15px;color:#00a884}.sub{font-size:11px;color:var(--mut)}
  .hdr-btns{display:flex;gap:6px;flex-wrap:wrap}
  .btn{background:var(--accent);color:#06211a;border:none;border-radius:8px;padding:6px 10px;font-weight:700;cursor:pointer;font-size:12px}
  .btn.alt{background:#2a3942;color:#e9edef}
  .btn.live{background:#e53935;color:#fff}
  .wrap{display:flex;flex:1;min-height:0}
  .sidebar{width:34%;min-width:115px;max-width:240px;background:var(--panel);border-right:1px solid var(--line);overflow-y:auto}
  .item{padding:11px 9px;border-bottom:1px solid var(--line);cursor:pointer;display:flex;flex-direction:column;gap:2px}
  .item.active{background:#2a3942;border-left:3px solid var(--accent)}
  .item b{font-size:13px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.item small{color:var(--mut);font-size:10px}
  .chat-area{flex:1;display:flex;flex-direction:column;min-width:0}
  .msgs{flex:1;overflow-y:auto;padding:12px;display:flex;flex-direction:column;gap:8px}
  .bub{max-width:84%;padding:8px 12px;border-radius:10px;font-size:14px;word-wrap:break-word}
  .me{align-self:flex-end;background:var(--me)}.them{align-self:flex-start;background:var(--them)}
  .who{font-size:11px;color:#53bdeb;margin-bottom:2px;font-weight:600}
  form{display:flex;gap:8px;padding:9px;background:var(--panel);border-top:1px solid var(--line)}
  input{flex:1;background:#2a3942;color:var(--txt);border:none;border-radius:20px;padding:9px 14px;outline:none;font-size:14px}
  .send{background:var(--accent);color:#06211a;border:none;border-radius:50%;width:40px;height:40px;font-weight:900;cursor:pointer}
  .modal{position:fixed;inset:0;background:rgba(0,0,0,.85);display:none;align-items:center;justify-content:center;padding:16px;z-index:99}
  .card{background:var(--panel);padding:16px;border-radius:14px;width:100%;max-width:380px;display:flex;flex-direction:column;gap:10px;border:1px solid var(--line);text-align:center}
  #camImg{width:100%;border-radius:10px;background:#000;min-height:180px;object-fit:contain}
</style>
</head>
<body>
<header>
  <div style="min-width:0">
    <div class="title" id="peerTitle">Group Chat (All)</div>
    <div class="sub" id="statusLine">Mode: NONE • Mic: ...</div>
  </div>
  <div class="hdr-btns">
    <button class="btn alt" id="camBtn" onclick="selectMode('cam')">📷 Cam Only</button>
    <button class="btn alt" id="tftBtn" onclick="selectMode('tft')">🖥️ TFT Only</button>
    <button class="btn alt" id="offBtn" onclick="selectMode('none')">⏹ Off</button>
    <button class="btn alt" id="micBtn" onclick="toggleMic()">🎤 Mic</button>
    <button class="btn" onclick="openName()">Name</button>
  </div>
</header>
<div class="wrap">
  <div class="sidebar" id="usersList"></div>
  <div class="chat-area">
    <div class="msgs" id="msgs"></div>
    <form onsubmit="sendMsg(event)">
      <input id="msgInput" placeholder="Message..." autocomplete="off">
      <button class="send" type="submit">➤</button>
    </form>
  </div>
</div>

<div class="modal" id="camModal">
  <div class="card">
    <div style="display:flex;justify-content:space-between;align-items:center">
      <b>📷 Server Live Camera (Exclusive)</b>
      <button class="btn alt" onclick="selectMode('none')">Close</button>
    </div>
    <img id="camImg" alt="Camera loading..." />
    <small class="sub" id="camStatus">Switching to CAM...</small>
  </div>
</div>

<div class="modal" id="nameModal">
  <div class="card">
    <h3>Apna Naam Daalein</h3>
    <input id="nameInput" placeholder="Naam likhein..." maxlength="18">
    <button class="btn" style="padding:10px" onclick="saveName()">Join Chat</button>
  </div>
</div>

<script>
let myId = localStorage.getItem('kx_id') || ('u_' + Math.random().toString(36).slice(2, 10));
localStorage.setItem('kx_id', myId);
let myName = localStorage.getItem('kx_name') || '';
let activePeer = 'ALL';
let currentMode = 'none';
let camTimer = null, micActive = false, micTimer = null, audioCtx = null;

function openName(){ document.getElementById('nameInput').value = myName; document.getElementById('nameModal').style.display = 'flex'; }
async function saveName(){
  const v = document.getElementById('nameInput').value.trim(); if (!v) return;
  myName = v; localStorage.setItem('kx_name', myName);
  document.getElementById('nameModal').style.display = 'none';
  await fetch('/register', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body:`id=${encodeURIComponent(myId)}&name=${encodeURIComponent(myName)}`});
  poll();
}
function selectPeer(id, title){ activePeer = id; document.getElementById('peerTitle').textContent = title; poll(); }
async function sendMsg(e){
  e.preventDefault(); if (!myName) { openName(); return; }
  const inp = document.getElementById('msgInput'); const txt = inp.value.trim(); if (!txt) return;
  inp.value = '';
  await fetch('/send', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body:`fromId=${encodeURIComponent(myId)}&fromName=${encodeURIComponent(myName)}&toId=${encodeURIComponent(activePeer)}&text=${encodeURIComponent(txt)}`});
  poll();
}

function stopCamLoop(){
  if (camTimer) { clearInterval(camTimer); camTimer = null; }
  document.getElementById('camModal').style.display = 'none';
}

async function selectMode(mode){
  stopCamLoop();
  const r = await fetch('/mode?set=' + encodeURIComponent(mode), {method:'POST'});
  const d = await r.json();
  currentMode = d.mode || 'none';
  updateModeButtons();
  if (currentMode === 'cam') {
    document.getElementById('camModal').style.display = 'flex';
    const img = document.getElementById('camImg');
    const st = document.getElementById('camStatus');
    const loadFrame = () => {
      const next = new Image();
      next.onload = () => { img.src = next.src; st.textContent = 'Live • CAM Exclusive'; };
      next.onerror = () => { st.textContent = 'Camera offline or pin mismatch!'; };
      next.src = '/cam?t=' + Date.now();
    };
    loadFrame();
    camTimer = setInterval(loadFrame, 450);
  }
  poll();
}

function updateModeButtons(){
  document.getElementById('camBtn').classList.toggle('live', currentMode === 'cam');
  document.getElementById('tftBtn').classList.toggle('live', currentMode === 'tft');
  document.getElementById('offBtn').classList.toggle('live', currentMode === 'none');
}

function toggleMic(){
  const btn = document.getElementById('micBtn');
  if (micActive) { micActive = false; clearInterval(micTimer); micTimer = null; btn.classList.remove('live'); btn.textContent = '🎤 Mic'; return; }
  if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)({sampleRate: 16000});
  audioCtx.resume(); micActive = true; btn.classList.add('live'); btn.textContent = '🔊 Live';
  let nextTime = audioCtx.currentTime;
  micTimer = setInterval(async () => {
    if (!micActive) return;
    try {
      const r = await fetch('/mic?t=' + Date.now()); if (!r.ok) return;
      const buf = await r.arrayBuffer(); if (buf.byteLength < 4) return;
      const pcm16 = new Int16Array(buf);
      const audioBuf = audioCtx.createBuffer(1, pcm16.length, 16000);
      const ch = audioBuf.getChannelData(0);
      for (let i = 0; i < pcm16.length; i++) ch[i] = pcm16[i] / 32768.0;
      const src = audioCtx.createBufferSource(); src.buffer = audioBuf; src.connect(audioCtx.destination);
      const now = audioCtx.currentTime; if (nextTime < now) nextTime = now;
      src.start(nextTime); nextTime += audioBuf.duration;
    } catch(_){}
  }, 220);
}

async function poll(){
  try{
    const r = await fetch(`/state?id=${encodeURIComponent(myId)}&name=${encodeURIComponent(myName)}`);
    const d = await r.json();
    currentMode = d.mode || 'none';
    updateModeButtons();
    document.getElementById('statusLine').textContent = `Mode: ${currentMode.toUpperCase()} • Mic: ${d.mic ? 'OK' : 'Off'}`;

    let uHtml = `<div class="item ${activePeer==='ALL'?'active':''}" onclick="selectPeer('ALL','Group Chat (All)')"><b>🌐 Group Chat</b><small>All users</small></div>`;
    for (const u of d.users){
      if (u.id === myId) continue;
      uHtml += `<div class="item ${activePeer===u.id?'active':''}" onclick="selectPeer('${u.id}','${u.name.replace(/'/g,"\\'")}')"><b>👤 ${u.name}</b><small>Direct</small></div>`;
    }
    document.getElementById('usersList').innerHTML = uHtml;

    const box = document.getElementById('msgs');
    const atBottom = box.scrollHeight - box.scrollTop <= box.clientHeight + 50;
    const filtered = d.messages.filter(m => activePeer==='ALL' ? m.toId==='ALL' :
      ((m.fromId===myId && m.toId===activePeer) || (m.fromId===activePeer && m.toId===myId)));
    box.innerHTML = filtered.map(m =>
      `<div class="bub ${m.fromId===myId?'me':'them'}">${m.fromId!==myId?`<div class="who">${m.fromName}</div>`:''}${m.text}</div>`
    ).join('');
    if (atBottom) box.scrollTop = box.scrollHeight;
  }catch(_){}
}
if (!myName) openName();
setInterval(poll, 1200);
poll();
</script>
</body>
</html>
)rawliteral";

void handleRoot() { server.send_P(200, "text/html", INDEX_HTML); }
void handleCaptive() { server.sendHeader("Location", "http://192.168.4.1/", true); server.send(302, "text/plain", ""); }

void handleMode() {
  String m = server.arg("set");
  setHwMode(m);
  String modeStr = (activeMode == MODE_CAM) ? "cam" : (activeMode == MODE_TFT) ? "tft" : "none";
  server.send(200, "application/json",
    "{\"mode\":\"" + modeStr + "\",\"cam\":" + String(cameraReady ? "true" : "false") +
    ",\"tft\":" + String(tftReady ? "true" : "false") + "}");
}

void handleCam() {
  if (activeMode != MODE_CAM || !cameraReady) { server.send(503, "text/plain", "CAM_NOT_ACTIVE"); return; }
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) { server.send(500, "text/plain", "FB_FAIL"); return; }
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "image/jpeg", (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

void handleMic() {
  if (!micReady) { server.send(503, "text/plain", "MIC_OFF"); return; }
  static int16_t sampleBuf[1024];
  size_t bytesRead = 0;
#if defined(USE_I2S_STD)
  i2s_channel_read(rx_chan, sampleBuf, sizeof(sampleBuf), &bytesRead, 30);
#else
  i2s_read(I2S_PORT, sampleBuf, sizeof(sampleBuf), &bytesRead, 30 / portTICK_PERIOD_MS);
#endif
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "application/octet-stream", (const char*)sampleBuf, bytesRead);
}

void handleRegister() {
  String id = server.arg("id"), name = server.arg("name");
  if (id.length()) touchUser(id, name);
  server.send(200, "text/plain", "OK");
}

void handleSend() {
  String fId = server.arg("fromId"), fName = server.arg("fromName"), toId = server.arg("toId"), txt = server.arg("text");
  if (!fId.length() || !txt.length()) { server.send(400, "text/plain", "BAD"); return; }
  if (!toId.length()) toId = "ALL";
  touchUser(fId, fName);
  if (messages.size() > 80) messages.erase(messages.begin());
  messages.push_back({fId, escapeHtml(fName), toId, escapeHtml(txt)});
  if (activeMode == MODE_TFT) pushScreenLog(fName + ": " + txt);
  server.send(200, "text/plain", "OK");
}

void handleState() {
  String id = server.arg("id"), name = server.arg("name");
  if (id.length()) touchUser(id, name);
  unsigned long now = millis();
  users.erase(std::remove_if(users.begin(), users.end(), [now](const UserInfo& u){ return now - u.lastSeen > 45000; }), users.end());
  String modeStr = (activeMode == MODE_CAM) ? "cam" : (activeMode == MODE_TFT) ? "tft" : "none";

  String json = "{\"mode\":\"" + modeStr + "\",\"cam\":" + String(cameraReady ? "true" : "false") +
                ",\"tft\":" + String(tftReady ? "true" : "false") + ",\"mic\":" + String(micReady ? "true" : "false") + ",\"users\":[";
  for (size_t i = 0; i < users.size(); i++) {
    if (i) json += ",";
    json += "{\"id\":\"" + jsonEscape(users[i].id) + "\",\"name\":\"" + jsonEscape(users[i].name) + "\"}";
  }
  json += "],\"messages\":[";
  for (size_t i = 0; i < messages.size(); i++) {
    if (i) json += ",";
    json += "{\"fromId\":\"" + jsonEscape(messages[i].fromId) + "\",\"fromName\":\"" + jsonEscape(messages[i].fromName) +
            "\",\"toId\":\"" + jsonEscape(messages[i].toId) + "\",\"text\":\"" + jsonEscape(messages[i].text) + "\"}";
  }
  json += "]}";
  server.send(200, "application/json", json);
}

void setup() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  delay(150);
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/mode", HTTP_POST, handleMode);
  server.on("/cam", HTTP_GET, handleCam);
  server.on("/mic", HTTP_GET, handleMic);
  server.on("/register", HTTP_POST, handleRegister);
  server.on("/send", HTTP_POST, handleSend);
  server.on("/state", HTTP_GET, handleState);
  server.on("/generate_204", handleCaptive);
  server.on("/gen_204", handleCaptive);
  server.on("/hotspot-detect.html", handleCaptive);
  server.onNotFound(handleCaptive);
  server.begin();

  initMicSafe();
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
}
