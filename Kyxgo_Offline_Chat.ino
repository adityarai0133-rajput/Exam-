#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <vector>
#include <algorithm>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>

// Wi-Fi AP Configuration
const char* AP_SSID = "Kyxgo-Offline-Chat";
const char* AP_PASS = "12345678";

// OceanLabz ESP32-S3 1.8" TFT (ST7735) Pins
#define TFT_CS    10
#define TFT_DC    8
#define TFT_RST   9
#define TFT_BL    7
#define TFT_SCLK  12
#define TFT_MOSI  11

Adafruit_ST7735 tft(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);
bool tftReady = false;

DNSServer dnsServer;
WebServer server(80);

struct UserInfo {
  String id;
  String name;
  unsigned long lastSeen;
};

struct Msg {
  String fromId;
  String fromName;
  String toId; // "ALL" or specific user id
  String text;
};

std::vector<UserInfo> users;
std::vector<Msg> messages;
std::vector<String> screenLogs;

String escapeHtml(const String& in) {
  String s = in;
  s.replace("&", "&amp;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  s.replace("\"", "&quot;");
  return s;
}

String jsonEscape(const String& in) {
  String s = in;
  s.replace("\\", "\\\\");
  s.replace("\"", "\\\"");
  s.replace("\n", "\\n");
  s.replace("\r", "");
  return s;
}

// Fail-Safe Screen Logger
void redrawScreenLogs() {
  if (!tftReady) return;
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextWrap(true);
  tft.setTextSize(1);

  tft.fillRect(0, 0, tft.width(), 16, ST77XX_BLUE);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(4, 4);
  tft.print("KYXGO AP | Users: ");
  tft.print((int)users.size());

  tft.setTextColor(ST77XX_GREEN);
  tft.setCursor(4, 20);
  tft.print("http://192.168.4.1");

  tft.setTextColor(ST77XX_WHITE);
  int y = 34;
  for (size_t i = 0; i < screenLogs.size(); i++) {
    if (y > tft.height() - 10) break;
    tft.setCursor(4, y);
    tft.print(screenLogs[i]);
    y += 12;
  }
}

void pushScreenLog(const String& line) {
  if (!tftReady) return;
  String clean = line;
  clean.replace("\r", "");
  clean.replace("\n", " ");
  if (clean.length() > 24) clean = clean.substring(0, 24);
  screenLogs.push_back(clean);
  if (screenLogs.size() > 8) screenLogs.erase(screenLogs.begin());
  redrawScreenLogs();
}

void initDisplaySafe() {
  #if defined(TFT_BL) && TFT_BL >= 0
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);
  #endif

  SPI.begin(TFT_SCLK, -1, TFT_MOSI, TFT_CS);
  tft.initR(INITR_BLACKTAB);
  tft.setRotation(1);
  tftReady = true;

  pushScreenLog("Boot OK (Charger)");
  pushScreenLog("WiFi: Kyxgo-Offline");
}

int findUser(const String& id) {
  for (size_t i = 0; i < users.size(); i++) {
    if (users[i].id == id) return (int)i;
  }
  return -1;
}

void touchUser(const String& id, const String& name) {
  unsigned long now = millis();
  int idx = findUser(id);
  bool isNew = false;
  if (idx >= 0) {
    users[idx].lastSeen = now;
    if (name.length() > 0 && users[idx].name != name) {
      users[idx].name = name;
      pushScreenLog("User: " + name);
    }
  } else {
    String clean = name.length() > 0 ? name : ("Dev-" + id.substring(id.length() > 4 ? id.length() - 4 : 0));
    users.push_back({id, clean, now});
    isNew = true;
  }
  if (isNew) {
    pushScreenLog("Joined: " + users.back().name);
  }
}

// WhatsApp-Style Offline Web UI
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>Kyxgo Offline Chat</title>
<style>
  :root{--bg:#0b141a;--panel:#111b21;--me:#005c4b;--them:#202c33;--line:#222e35;--accent:#00a884;--txt:#e9edef;--mut:#8696a0}
  *{box-sizing:border-box;margin:0;padding:0;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
  body{background:var(--bg);color:var(--txt);height:100dvh;display:flex;flex-direction:column;overflow:hidden}
  header{background:var(--panel);padding:12px 14px;display:flex;align-items:center;justify-content:space-between;border-bottom:1px solid var(--line)}
  .title{font-weight:700;font-size:16px;color:#00a884}.sub{font-size:12px;color:var(--mut)}
  .btn{background:var(--accent);color:#06211a;border:none;border-radius:8px;padding:7px 12px;font-weight:700;cursor:pointer;font-size:13px}
  .wrap{display:flex;flex:1;min-height:0}
  .sidebar{width:35%;min-width:125px;max-width:250px;background:var(--panel);border-right:1px solid var(--line);overflow-y:auto}
  .item{padding:12px 10px;border-bottom:1px solid var(--line);cursor:pointer;display:flex;flex-direction:column;gap:3px;transition:0.15s}
  .item.active{background:#2a3942;border-left:3px solid var(--accent)}
  .item b{font-size:14px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.item small{color:var(--mut);font-size:11px}
  .chat-area{flex:1;display:flex;flex-direction:column;min-width:0;background:#0b141a}
  .msgs{flex:1;overflow-y:auto;padding:12px;display:flex;flex-direction:column;gap:8px}
  .bub{max-width:82%;padding:8px 12px;border-radius:10px;font-size:14px;line-height:1.35;word-wrap:break-word;box-shadow:0 1px 1px rgba(0,0,0,0.3)}
  .me{align-self:flex-end;background:var(--me);border-top-right-radius:2px}
  .them{align-self:flex-start;background:var(--them);border-top-left-radius:2px}
  .who{font-size:11px;color:#53bdeb;margin-bottom:2px;font-weight:600}
  form{display:flex;gap:8px;padding:10px;background:var(--panel);border-top:1px solid var(--line)}
  input{flex:1;background:#2a3942;color:var(--txt);border:none;border-radius:20px;padding:10px 15px;outline:none;font-size:14px}
  .send{background:var(--accent);color:#06211a;border:none;border-radius:50%;width:42px;height:42px;font-weight:900;cursor:pointer;font-size:16px;display:flex;align-items:center;justify-content:center}
  #nameModal{position:fixed;inset:0;background:rgba(0,0,0,.85);display:flex;align-items:center;justify-content:center;padding:16px;z-index:99}
  .card{background:var(--panel);padding:20px;border-radius:14px;width:100%;max-width:340px;display:flex;flex-direction:column;gap:12px;border:1px solid var(--line)}
</style>
</head>
<body>
<header>
  <div>
    <div class="title" id="peerTitle">Group Chat (All)</div>
    <div class="sub" id="meLabel">Offline AP • 192.168.4.1</div>
  </div>
  <button class="btn" onclick="openName()">Edit Name</button>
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
<div id="nameModal" style="display:none">
  <div class="card">
    <h3 style="color:#e9edef">Apna Naam Daalein</h3>
    <small class="sub">Doosre devices ko aapka yehi naam dikhega (jaise: Papa, Aadi)</small>
    <input id="nameInput" placeholder="Naam likhein..." maxlength="18">
    <button class="btn" style="padding:10px" onclick="saveName()">Chat Join Karein</button>
  </div>
</div>
<script>
let myId = localStorage.getItem('kx_id');
if (!myId) { myId = 'u_' + Math.random().toString(36).slice(2, 10); localStorage.setItem('kx_id', myId); }
let myName = localStorage.getItem('kx_name') || '';
let activePeer = 'ALL';

function openName(){
  document.getElementById('nameInput').value = myName;
  document.getElementById('nameModal').style.display = 'flex';
}
async function saveName(){
  const v = document.getElementById('nameInput').value.trim();
  if (!v) return;
  myName = v;
  localStorage.setItem('kx_name', myName);
  document.getElementById('nameModal').style.display = 'none';
  await fetch('/register', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body:`id=${encodeURIComponent(myId)}&name=${encodeURIComponent(myName)}`});
  poll();
}
function selectPeer(id, title){
  activePeer = id;
  document.getElementById('peerTitle').textContent = title;
  poll();
}
async function sendMsg(e){
  e.preventDefault();
  if (!myName) { openName(); return; }
  const inp = document.getElementById('msgInput');
  const txt = inp.value.trim();
  if (!txt) return;
  inp.value = '';
  await fetch('/send', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body:`fromId=${encodeURIComponent(myId)}&fromName=${encodeURIComponent(myName)}&toId=${encodeURIComponent(activePeer)}&text=${encodeURIComponent(txt)}`});
  poll();
}
async function poll(){
  try{
    const r = await fetch(`/state?id=${encodeURIComponent(myId)}&name=${encodeURIComponent(myName)}`);
    const d = await r.json();
    document.getElementById('meLabel').textContent = (myName ? myName : 'Guest') + ' • Online';

    let uHtml = `<div class="item ${activePeer==='ALL'?'active':''}" onclick="selectPeer('ALL','Group Chat (All)')"><b>🌐 Group Chat</b><small>Sabke saath baat karein</small></div>`;
    for (const u of d.users){
      if (u.id === myId) continue;
      const tag = u.name;
      uHtml += `<div class="item ${activePeer===u.id?'active':''}" onclick="selectPeer('${u.id}','${tag.replace(/'/g,"\\'")}')"><b>👤 ${u.name}</b><small>Tap for Direct Chat</small></div>`;
    }
    document.getElementById('usersList').innerHTML = uHtml;

    const box = document.getElementById('msgs');
    const isAtBottom = box.scrollHeight - box.scrollTop <= box.clientHeight + 50;
    const filtered = d.messages.filter(m => {
      if (activePeer === 'ALL') return m.toId === 'ALL';
      return (m.fromId === myId && m.toId === activePeer) || (m.fromId === activePeer && m.toId === myId);
    });
    box.innerHTML = filtered.map(m => {
      const mine = m.fromId === myId;
      return `<div class="bub ${mine?'me':'them'}">${!mine?`<div class="who">${m.fromName}</div>`:''}${m.text}</div>`;
    }).join('');
    if (isAtBottom) box.scrollTop = box.scrollHeight;
  }catch(_){}
}
if (!myName) openName();
setInterval(poll, 1000);
poll();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

// Captive Portal Auto-Redirect Handler
void handleCaptiveRedirect() {
  server.sendHeader("Location", "http://192.168.4.1/", true);
  server.send(302, "text/plain", "");
}

void handleRegister() {
  String id = server.arg("id");
  String name = server.arg("name");
  if (id.length() > 0) touchUser(id, name);
  server.send(200, "text/plain", "OK");
}

void handleSend() {
  String fromId = server.arg("fromId");
  String fromName = server.arg("fromName");
  String toId = server.arg("toId");
  String text = server.arg("text");
  if (fromId.length() == 0 || text.length() == 0) {
    server.send(400, "text/plain", "BAD");
    return;
  }
  if (toId.length() == 0) toId = "ALL";
  touchUser(fromId, fromName);
  int idx = findUser(fromId);
  String actualName = (idx >= 0) ? users[idx].name : fromName;

  if (messages.size() > 100) messages.erase(messages.begin());
  messages.push_back({fromId, escapeHtml(actualName), toId, escapeHtml(text)});
  pushScreenLog(actualName + ": " + text);
  server.send(200, "text/plain", "OK");
}

void handleState() {
  String id = server.arg("id");
  String name = server.arg("name");
  if (id.length() > 0) touchUser(id, name);

  unsigned long now = millis();
  size_t beforeCount = users.size();
  users.erase(
    std::remove_if(users.begin(), users.end(), [now](const UserInfo& u){ return now - u.lastSeen > 45000; }),
    users.end()
  );
  if (users.size() != beforeCount) redrawScreenLogs();

  String json = "{\"ip\":\"192.168.4.1\",\"users\":[";
  for (size_t i = 0; i < users.size(); i++) {
    if (i) json += ",";
    json += "{\"id\":\"" + jsonEscape(users[i].id) + "\",\"name\":\"" + jsonEscape(users[i].name) + "\"}";
  }
  json += "],\"messages\":[";
  for (size_t i = 0; i < messages.size(); i++) {
    if (i) json += ",";
    json += "{\"fromId\":\"" + jsonEscape(messages[i].fromId) + "\","
            "\"fromName\":\"" + jsonEscape(messages[i].fromName) + "\","
            "\"toId\":\"" + jsonEscape(messages[i].toId) + "\","
            "\"text\":\"" + jsonEscape(messages[i].text) + "\"}";
  }
  json += "]}";
  server.send(200, "application/json", json);
}

void setup() {
  // Start Wi-Fi AP immediately on power-up (no Serial wait!)
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  delay(150);

  // Redirect all DNS queries to ESP32 IP
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", WiFi.softAPIP());

  // Main & API Routes
  server.on("/", handleRoot);
  server.on("/register", HTTP_POST, handleRegister);
  server.on("/send", HTTP_POST, handleSend);
  server.on("/state", HTTP_GET, handleState);

  // Android / iOS / Windows Captive Portal Triggers
  server.on("/generate_204", handleCaptiveRedirect);
  server.on("/gen_204", handleCaptiveRedirect);
  server.on("/hotspot-detect.html", handleCaptiveRedirect);
  server.on("/canonical.html", handleCaptiveRedirect);
  server.on("/connecttest.txt", handleCaptiveRedirect);
  server.onNotFound(handleCaptiveRedirect);

  server.begin();

  // Initialize TFT screen safely after network is already live
  initDisplaySafe();
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
}
