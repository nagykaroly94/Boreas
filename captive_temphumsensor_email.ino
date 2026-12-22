#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <DHT.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <base64.h>

// ===== BEALLITASOK =====
const char* AP_SSID    = "IoT-Setup";
const char* ADMIN_USER = "admin";

#define RESET_PIN 2
const unsigned long RESET_HOLD = 5000;   // ennyi ideig kell nyomni (ms)

#define DHTPIN 3
#define DHTTYPE DHT11
#define TEMP_CORRECTION -2.5

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1

const unsigned long MEASURE_INTERVAL = 2500;
const unsigned long RETRY_INTERVAL   = 30000;

// ===== OBJEKTUMOK ES ALLAPOT =====
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
DHT dht(DHTPIN, DHTTYPE);
WebServer server(80);
DNSServer dns;
Preferences prefs;

String cfgSsid, cfgPass, webhookUrl, formToken;
String adminPass;   // az elso beallitaskor adod meg (AP jelszo is)
bool apMode = false;

enum { SEND_TEAMS, SEND_SMTP, SEND_OAUTH };
enum { PROV_GOOGLE, PROV_MICROSOFT };
int sendMode, provider, smtpPort;
String smtpHost, mailUser, mailPass, mailTo, clientId, clientSecret, tenantId, refreshToken;

const int ALARM_COUNT = 3;
enum { HIGH_TEMP, LOW_TEMP, HIGH_HUM };
bool alarms[ALARM_COUNT] = {false, false, false};
bool alertPending = false;
unsigned long lastSendTry = 0;

// hatterben futo Teams kuldes; a kuldes a meres masolatabol dolgozik
volatile bool sending = false;
volatile bool sendDone = false;
volatile bool sendOk = false;
bool sendAlarms[ALARM_COUNT];
float sendTemp, sendHum;

float temperature = NAN;
float humidity = NAN;
unsigned long lastMeasurement = 0;

// ===== KOZOS STILUS =====
const char STYLE[] PROGMEM = R"rawliteral(<style>
* { box-sizing: border-box; }
body { margin: 0; padding: 20px; background: #101827; color: white; font-family: Arial, sans-serif; }
.container { max-width: 500px; margin: 30px auto; }
h1 { font-size: 27px; margin-bottom: 5px; }
.subtitle { color: #94a3b8; margin-bottom: 30px; }
.cards { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; }
.card { background: #23364f; border-radius: 16px; padding: 20px 12px; }
.label { color: #cbd5e1; font-size: 14px; }
.value { font-size: 38px; font-weight: bold; margin-top: 15px; }
.temp { color: #fbbf24; }
.hum { color: #38bdf8; }
.status { background: #23364f; padding: 16px; border-radius: 12px; margin-top: 15px; color: #4ade80; }
.footer { color: #94a3b8; font-size: 12px; margin-top: 20px; }
a { color: #38bdf8; }
form { background: #23364f; border-radius: 16px; padding: 20px; }
input, select, button { width: 100%; padding: 12px; margin: 6px 0 16px; border-radius: 8px; border: 1px solid #475569; background: #101827; color: white; font-size: 16px; }
button { background: #38bdf8; border: 0; color: #101827; font-weight: bold; }
.error { color: #f87171; }
</style>)rawliteral";

// ===== FOOLDAL =====
const char webpage[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="hu">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>IOT Kerekes</title>
%STYLE%
</head>
<body>
<div class="container">
<h1>Boreas</h1>
<div class="subtitle">Environmental Monitor</div>
<div class="cards">
  <div class="card">
    <div class="label">🌡️ Hőmérséklet</div>
    <div class="value temp" id="temp">-- °C</div>
  </div>
  <div class="card">
    <div class="label">💧 Páratartalom</div>
    <div class="value hum" id="hum">-- %</div>
  </div>
</div>
<div class="status" id="status">Kapcsolódás...</div>
<div class="footer">
  Utolsó frissítés: <span id="time">--</span><br><br>
  ESP32-C3 | DHT11 | <a href="/config">Beállítások</a>
</div>
</div>
<script>
async function updateData() {
  const status = document.getElementById('status');
  try {
    const response = await fetch('/data');
    if (!response.ok) throw new Error('HTTP error');
    const data = await response.json();
    if (data.valid) {
      document.getElementById('temp').innerText = data.temperature.toFixed(1) + ' °C';
      document.getElementById('hum').innerText = data.humidity.toFixed(0) + ' %';
      status.innerText = '● Wi-Fi csatlakoztatva | Szenzor OK';
      document.getElementById('time').innerText = new Date().toLocaleTimeString('hu-HU');
    } else {
      status.innerText = 'Szenzorhiba!';
    }
  } catch (error) {
    status.innerText = 'Kapcsolat megszakadt!';
  }
}
updateData();
setInterval(updateData, 5000);
</script>
</body>
</html>
)rawliteral";

// ===== SEGEDFUGGVENYEK =====
String htmlEscape(String s) {
  s.replace("&", "&amp;");
  s.replace("\"", "&quot;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  s.replace("'", "&#39;");
  return s;
}

void showText(const String& text) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 10);
  display.println(text);
  display.display();
}

String pageStart() {
  String page = F("<!DOCTYPE html><html lang='hu'><head><meta charset='UTF-8'>"
    "<meta name='viewport' content='width=device-width, initial-scale=1'><title>IOT Kerekes</title>");
  page += FPSTR(STYLE);
  page += F("</head><body><div class='container'><h1>Boreas</h1>"
    "<div class='subtitle'>Environmental Monitor</div>");
  return page;
}

// rendszeruzenet a fooldal stilusaval
String messagePage(const String& text, bool error) {
  String page = pageStart() + "<div class='status" + (error ? " error'>" : "'>") + text + "</div>";
  if (error) page += F("<p><a href='/config'>Vissza a beállításokhoz</a></p>");
  return page + "</div></body></html>";
}

void sendMessage(int code, const String& text, bool error = true) {
  server.send(code, "text/html; charset=utf-8", messagePage(text, error));
}

// ===== WIFI =====
void connectWiFi() {
  prefs.begin("cfg", false);
  cfgSsid    = prefs.getString("ssid", "");
  cfgPass    = prefs.getString("pass", "");
  webhookUrl = prefs.getString("hook", "");
  adminPass  = prefs.getString("admin", "");
  sendMode     = prefs.getInt("mode", SEND_TEAMS);
  provider     = prefs.getInt("prov", PROV_GOOGLE);
  smtpHost     = prefs.getString("host", "smtp.gmail.com");
  smtpPort     = prefs.getInt("port", 465);
  mailUser     = prefs.getString("user", "");
  mailPass     = prefs.getString("spass", "");
  mailTo       = prefs.getString("to", "");
  clientId     = prefs.getString("cid", "");
  clientSecret = prefs.getString("csec", "");
  tenantId     = prefs.getString("tenant", "common");
  refreshToken = prefs.getString("rtok", "");

  if (cfgSsid.length()) {
    showText("Wi-Fi csatlakozas...");
    WiFi.mode(WIFI_STA);
    WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
      delay(500);
      Serial.print(".");
    }
  }

  if (WiFi.status() == WL_CONNECTED) {
    String ip = WiFi.localIP().toString();
    Serial.println("\nIP cim: " + ip);
    showText("IP cim:\n" + ip);
  } else {
    apMode = true;
    WiFi.mode(WIFI_AP);
    // jelszo nelkul csak addig, amig nincs admin jelszo
    if (adminPass.length()) WiFi.softAP(AP_SSID, adminPass.c_str());
    else WiFi.softAP(AP_SSID);
    dns.start(53, "*", WiFi.softAPIP());
    String ip = WiFi.softAPIP().toString();
    Serial.println("\nBeallito mod: " + ip);
    showText("Beallito mod\nWi-Fi: " + String(AP_SSID) + "\n" + ip);
  }
  delay(5000);
}

// ===== WEBSZERVER =====
void redirectToConfig() {
  server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/config");
  server.sendHeader("Cache-Control", "no-store");
  server.send(302, "text/plain", "");
}

// Beallito modban a halozat jelszava vedi az oldalt, mert a telefonok
// captive ablaka sokszor nem tudja megjeleniteni a bejelentkezest.
bool allowed() {
  if (apMode || adminPass.length() == 0 ||
      server.authenticate(ADMIN_USER, adminPass.c_str())) return true;
  server.requestAuthentication(BASIC_AUTH, "IoT", messagePage("Bejelentkezés szükséges.", true));
  return false;
}

void handleRoot() {
  if (apMode) {
    redirectToConfig();
    return;
  }
  String page = FPSTR(webpage);
  page.replace("%STYLE%", String(FPSTR(STYLE)));
  server.send(200, "text/html; charset=utf-8", page);
}

void handleData() {
  String json = "{";
  if (!isnan(temperature) && !isnan(humidity)) {
    json += "\"valid\":true,";
    json += "\"temperature\":" + String(temperature, 1) + ",";
    json += "\"humidity\":" + String(humidity, 1);
  } else {
    json += "\"valid\":false";
  }
  json += "}";
  server.send(200, "application/json", json);
}

String field(const String& label, const char* name, const String& value,
             const char* type = "text") {
  return label + "<input type='" + type + "' name='" + name +
         "' value='" + htmlEscape(value) + "'>";
}

String option(int value, int selected, const char* label) {
  return "<option value='" + String(value) + "'" +
         (value == selected ? " selected>" : ">") + label + "</option>";
}

void handleConfig() {
  if (!allowed()) return;
  const String keep = " (üresen: nem változik)";

  String page = pageStart() + F("<h2>Beállítások</h2><form method='post' action='/save'>");
  page += "<input type='hidden' name='token' value='" + formToken + "'>";
  page += "Wi-Fi név<input name='ssid' maxlength='32' required value='" + htmlEscape(cfgSsid) + "'>";
  page += field("Wi-Fi jelszó" + keep, "pass", "", "password");

  page += "Értesítés módja<select name='mode' id='mode'>" + option(SEND_TEAMS, sendMode, "Teams") +
          option(SEND_SMTP, sendMode, "E-mail (SMTP)") + option(SEND_OAUTH, sendMode, "E-mail (OAuth)") + "</select>";

  page += "<div id='teams'>" + field("Webhook URL" + keep, "hook", "", "url") + "</div>";

  page += "<div id='mail'>" + field("Feladó e-mail cím", "user", mailUser, "email") +
          field("Címzett e-mail cím", "to", mailTo, "email") + "</div>";

  page += "<div id='smtp'>" + field("SMTP szerver", "host", smtpHost) +
          field("Port (SSL/TLS)", "port", String(smtpPort), "number") +
          field("SMTP / alkalmazásjelszó" + keep, "spass", "", "password") + "</div>";

  page += "<div id='oauth'>Szolgáltató<select name='prov' id='prov'>" +
          option(PROV_GOOGLE, provider, "Google") + option(PROV_MICROSOFT, provider, "Microsoft") + "</select>" +
          field("Client ID", "cid", clientId) +
          "<div id='google'>" + field("Client secret" + keep, "csec", "", "password") + "</div>" +
          "<div id='ms'>" + field("Tenant ID", "tenant", tenantId) + "</div>" +
          field("Refresh token" + keep, "rtok", "", "password") + "</div>";

  bool first = adminPass.length() == 0;
  page += first ? "Admin jelszó megadása (8–63 karakter)" : "Új admin jelszó (üresen: nem változik)";
  page += "<input type='password' name='admin' minlength='8' maxlength='63'";
  if (first) page += " required";
  page += F(">Admin jelszó még egyszer<input type='password' name='admin2' maxlength='63'>"
    "<button>Mentés és újraindítás</button></form></div>"
    "<script>const $=i=>document.getElementById(i);"
    "function show(){const m=$('mode').value,p=$('prov').value;"
    "const v={teams:m=='0',mail:m!='0',smtp:m=='1',oauth:m=='2',google:p=='0',ms:p=='1'};"
    "for(const k in v)$(k).style.display=v[k]?'block':'none'}"
    "$('mode').onchange=$('prov').onchange=show;show()</script></body></html>");
  server.send(200, "text/html; charset=utf-8", page);
}

void saveText(const char* arg, const char* key) {
  String v = server.arg(arg);
  v.trim();
  prefs.putString(key, v);
}

void saveSecret(const char* arg, const char* key) {
  if (server.arg(arg).length()) saveText(arg, key);
}

void handleSave() {
  if (!allowed()) return;

  if (server.arg("token") != formToken || server.arg("ssid").length() == 0) {
    sendMessage(400, "Hibás kérés, töltsd újra az oldalt.");
    return;
  }
  String newAdmin = server.arg("admin");
  bool required = adminPass.length() == 0 || newAdmin.length() > 0;
  if (required && (newAdmin.length() < 8 || newAdmin.length() > 63 ||
                   newAdmin != server.arg("admin2"))) {
    sendMessage(400, "Az admin jelszó 8-63 karakter legyen, és a két mező egyezzen.");
    return;
  }
  if (newAdmin.length()) prefs.putString("admin", newAdmin);
  prefs.putString("ssid", server.arg("ssid"));
  if (server.arg("pass").length()) prefs.putString("pass", server.arg("pass"));
  prefs.putInt("mode", server.arg("mode").toInt());
  prefs.putInt("prov", server.arg("prov").toInt());
  prefs.putInt("port", server.arg("port").toInt());
  saveText("host", "host");
  saveText("user", "user");
  saveText("to", "to");
  saveText("cid", "cid");
  saveText("tenant", "tenant");
  saveSecret("hook", "hook");
  saveSecret("spass", "spass");
  saveSecret("csec", "csec");
  saveSecret("rtok", "rtok");

  sendMessage(200, "Mentve. Az eszköz újraindul.", false);
  delay(1000);
  ESP.restart();
}

void handleNotFound() {
  if (apMode) redirectToConfig();
  else sendMessage(404, "Nincs ilyen oldal.");
}

// ===== OLED =====
void updateOLED() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  if (isnan(temperature) || isnan(humidity)) {
    display.setTextSize(1);
    display.setCursor(25, 30);
    display.print("SENSOR ERROR!");
  } else {
    display.setTextSize(5);
    display.setCursor(5, 5);
    display.print(temperature, 0);

    int x = display.getCursorX() + 16;
    display.drawCircle(x + 3, 12, 3, SSD1306_WHITE);   // fokjel
    display.setCursor(x + 10, 5);
    display.print("C");

    display.setTextSize(2);
    display.setCursor(70, 50);
    display.print(humidity, 0);
    display.print(" %");
  }

  display.display();
}

// ===== TEAMS =====
bool sendTeamsAlert() {
  if (WiFi.status() != WL_CONNECTED || webhookUrl.length() == 0) {
    Serial.println("Teams: nincs WiFi vagy webhook URL!");
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient https;

  if (!https.begin(client, webhookUrl)) {
    Serial.println("Teams kapcsolat sikertelen!");
    return false;
  }
  https.setConnectTimeout(10000);
  https.setTimeout(15000);
  https.addHeader("Content-Type", "application/json");

  bool anyTemp = sendAlarms[HIGH_TEMP] || sendAlarms[LOW_TEMP];
  String title;
  if (anyTemp && sendAlarms[HIGH_HUM]) title = "HŐMÉRSÉKLET ÉS PÁRATARTALOM RIASZTÁS";
  else if (sendAlarms[HIGH_TEMP])      title = "MAGAS HŐMÉRSÉKLET";
  else if (sendAlarms[LOW_TEMP])       title = "ALACSONY HŐMÉRSÉKLET";
  else                             title = "MAGAS PÁRATARTALOM";

  String tempStatus = "NORMÁLIS";
  if (sendAlarms[HIGH_TEMP])     tempStatus = "MAGAS - RIASZTÁS";
  else if (sendAlarms[LOW_TEMP]) tempStatus = "ALACSONY - RIASZTÁS";

  String humStatus = sendAlarms[HIGH_HUM] ? "MAGAS - RIASZTÁS" : "NORMÁLIS";

  String payload = F("{\"type\":\"message\",\"attachments\":[{"
    "\"contentType\":\"application/vnd.microsoft.card.adaptive\",\"contentUrl\":null,"
    "\"content\":{\"$schema\":\"http://adaptivecards.io/schemas/adaptive-card.json\","
    "\"type\":\"AdaptiveCard\",\"version\":\"1.2\",\"body\":[");
  payload += "{\"type\":\"TextBlock\",\"text\":\"" + title + "\",";
  payload += F("\"weight\":\"Bolder\",\"size\":\"Large\",\"color\":\"Attention\",\"wrap\":true},");
  payload += F("{\"type\":\"FactSet\",\"facts\":[");
  payload += "{\"title\":\"Hőmérséklet:\",\"value\":\"" + String(sendTemp, 1) + " C - " + tempStatus + "\"},";
  payload += "{\"title\":\"Páratartalom:\",\"value\":\"" + String(sendHum, 1) + " % - " + humStatus + "\"}";
  payload += "]}]}}]}";

  int httpCode = https.POST(payload);
  bool ok = httpCode >= 200 && httpCode < 300;

  Serial.print("Teams valasz: ");
  Serial.println(httpCode);
  if (!ok) Serial.println(https.getString());

  https.end();
  return ok;
}

// ===== E-MAIL =====
String urlEncode(const String& s) {
  String out;
  char buf[4];
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
    else { snprintf(buf, sizeof(buf), "%%%02X", c); out += buf; }
  }
  return out;
}

String jsonValue(const String& json, const String& key) {
  int p = json.indexOf("\"" + key + "\"");
  if (p < 0) return "";
  p = json.indexOf(':', p);
  int a = json.indexOf('"', p + 1);
  int b = json.indexOf('"', a + 1);
  return (p < 0 || a < 0 || b < 0) ? String("") : json.substring(a + 1, b);
}

// refresh tokenbol access token
String getAccessToken() {
  bool google = provider == PROV_GOOGLE;
  String url = google ? String("https://oauth2.googleapis.com/token")
                      : "https://login.microsoftonline.com/" + tenantId + "/oauth2/v2.0/token";
  String body = "grant_type=refresh_token&client_id=" + urlEncode(clientId) +
                "&refresh_token=" + urlEncode(refreshToken);
  if (google) body += "&client_secret=" + urlEncode(clientSecret);
  else body += "&scope=" + urlEncode("https://graph.microsoft.com/Mail.Send offline_access");

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient https;
  if (!https.begin(client, url)) return "";
  https.setTimeout(15000);
  https.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = https.POST(body);
  String response = https.getString();
  https.end();

  if (code != 200) {
    Serial.printf("OAuth hiba %d: %s\n", code, response.c_str());
    return "";
  }
  // a Microsoft uj refresh tokent is ad, ezt el kell menteni
  String newRefresh = jsonValue(response, "refresh_token");
  if (newRefresh.length() && newRefresh != refreshToken) {
    refreshToken = newRefresh;
    prefs.putString("rtok", refreshToken);
  }
  return jsonValue(response, "access_token");
}

// egy SMTP parancs, visszaadja a valaszkodot (0 = hiba)
int smtpCmd(WiFiClientSecure& client, const String& cmd) {
  if (cmd.length()) client.print(cmd + "\r\n");
  unsigned long start = millis();
  while (millis() - start < 15000) {
    if (client.available()) {
      String line = client.readStringUntil('\n');
      if (line.length() >= 4 && line[3] == ' ') {
        int code = line.toInt();
        if (code >= 400) Serial.println("SMTP: " + line);
        return code;
      }
    } else {
      if (!client.connected()) break;
      delay(10);
    }
  }
  return 0;
}

bool sendSmtp(const String& subject, const String& body, const String& accessToken) {
  bool oauth = accessToken.length() > 0;
  String host = oauth ? String("smtp.gmail.com") : smtpHost;
  int port = oauth ? 465 : smtpPort;

  WiFiClientSecure client;
  client.setInsecure();
  if (!client.connect(host.c_str(), port)) return false;
  if (smtpCmd(client, "") != 220) return false;
  if (smtpCmd(client, "EHLO esp32") != 250) return false;

  if (oauth) {
    String auth = "user=" + mailUser + "\x01" + "auth=Bearer " + accessToken + "\x01\x01";
    if (smtpCmd(client, "AUTH XOAUTH2 " + base64::encode(auth)) != 235) return false;
  } else {
    if (smtpCmd(client, "AUTH LOGIN") != 334) return false;
    if (smtpCmd(client, base64::encode(mailUser)) != 334) return false;
    if (smtpCmd(client, base64::encode(mailPass)) != 235) return false;
  }

  if (smtpCmd(client, "MAIL FROM:<" + mailUser + ">") != 250) return false;
  if (smtpCmd(client, "RCPT TO:<" + mailTo + ">") != 250) return false;
  if (smtpCmd(client, "DATA") != 354) return false;

  String msg = "From: <" + mailUser + ">\r\nTo: <" + mailTo + ">\r\n";
  msg += "Subject: =?UTF-8?B?" + base64::encode(subject) + "?=\r\n";
  msg += "MIME-Version: 1.0\r\nContent-Type: text/html; charset=UTF-8\r\n";
  msg += "Content-Transfer-Encoding: 8bit\r\n\r\n" + body + "\r\n.";
  bool ok = smtpCmd(client, msg) == 250;
  smtpCmd(client, "QUIT");
  client.stop();
  return ok;
}

bool sendGraph(const String& subject, String body, const String& accessToken) {
  body.replace("\r\n", "\\n");
  String payload = "{\"message\":{\"subject\":\"" + subject +
    "\",\"body\":{\"contentType\":\"HTML\",\"content\":\"" + body +
    "\"},\"toRecipients\":[{\"emailAddress\":{\"address\":\"" + mailTo + "\"}}]}}";

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient https;
  if (!https.begin(client, "https://graph.microsoft.com/v1.0/me/sendMail")) return false;
  https.setTimeout(15000);
  https.addHeader("Authorization", "Bearer " + accessToken);
  https.addHeader("Content-Type", "application/json");
  int code = https.POST(payload);
  if (code != 202) Serial.printf("Graph hiba %d: %s\n", code, https.getString().c_str());
  https.end();
  return code == 202;
}

String mailCard(const char* label, const String& value, const char* color, const char* status) {
  String c = F("<div style='background:#23364f;border-radius:16px;padding:20px;margin-bottom:12px'>\r\n");
  c += "<div style='color:#cbd5e1;font-size:14px'>" + String(label) + "</div>\r\n";
  c += "<div style='color:" + String(color) + ";font-size:36px;font-weight:bold'>" + value + "</div>\r\n";
  c += "<div style='color:#ffffff'>" + String(status) + "</div></div>\r\n";
  return c;
}

String mailHtml() {
  const char* tempStatus = sendAlarms[HIGH_TEMP] ? "MAGAS - RIASZTÁS"
                         : sendAlarms[LOW_TEMP] ? "ALACSONY - RIASZTÁS" : "Normális";
  const char* humStatus = sendAlarms[HIGH_HUM] ? "MAGAS - RIASZTÁS" : "Normális";

  String html = F("<html><body style='margin:0;background:#101827;font-family:Arial,sans-serif'>\r\n"
    "<div style='max-width:500px;margin:0 auto;padding:20px;background:#101827'>\r\n"
    "<h1 style='color:#ffffff;margin-bottom:4px'>Boreas</h1>\r\n"
    "<div style='color:#f87171;font-weight:bold;margin-bottom:20px'>Környezeti riasztás</div>\r\n");
  html += mailCard("Hőmérséklet", String(sendTemp, 1) + " °C", "#fbbf24", tempStatus);
  html += mailCard("Páratartalom", String(sendHum, 1) + " %", "#38bdf8", humStatus);
  html += F("<div style='color:#94a3b8;font-size:12px'>ESP32-C3 | DHT11</div>\r\n</div></body></html>");
  return html;
}

bool sendMail() {
  String subject = "IoT riasztás";
  String body = mailHtml();

  if (sendMode == SEND_SMTP) return sendSmtp(subject, body, "");

  String accessToken = getAccessToken();
  if (accessToken.length() == 0) return false;
  return provider == PROV_GOOGLE ? sendSmtp(subject, body, accessToken)
                                 : sendGraph(subject, body, accessToken);
}

bool sendAlert() {
  if (WiFi.status() != WL_CONNECTED) return false;
  bool ok = sendMode == SEND_TEAMS ? sendTeamsAlert() : sendMail();
  Serial.println(ok ? "Ertesites elkuldve" : "Ertesites sikertelen");
  return ok;
}

void teamsTask(void* param) {
  sendOk = sendAlert();   // visszateresig minden helyi objektum felszabadul
  sendDone = true;
  vTaskDelete(NULL);
}

void startTeamsSend() {
  for (int i = 0; i < ALARM_COUNT; i++) sendAlarms[i] = alarms[i];
  sendTemp = temperature;
  sendHum = humidity;
  sending = true;
  alertPending = false;
  if (xTaskCreate(teamsTask, "alert", 12288, NULL, 1, NULL) != pdPASS) {
    sending = false;
    alertPending = true;
  }
}

void checkTeamsResult() {
  if (!sendDone) return;
  sendDone = false;
  sending = false;
  if (!sendOk && (alarms[HIGH_TEMP] || alarms[LOW_TEMP] || alarms[HIGH_HUM])) {
    alertPending = true;
    lastSendTry = millis();   // 30 mp mulva ujra
  }
}

// ===== MERES ES RIASZTAS =====
void measure() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    temperature = NAN;
    humidity = NAN;
    Serial.println("DHT11 olvasasi hiba!");
    return;
  }

  temperature = t + TEMP_CORRECTION;
  humidity = h;
  Serial.printf("Homerseklet: %.1f C | Paratartalom: %.1f %%\n", temperature, humidity);

  bool previous[ALARM_COUNT];
  for (int i = 0; i < ALARM_COUNT; i++) previous[i] = alarms[i];

  // hiszterezis
  if (temperature >= 30.0)      alarms[HIGH_TEMP] = true;
  else if (temperature <= 29.0) alarms[HIGH_TEMP] = false;

  if (temperature <= 15.0)      alarms[LOW_TEMP] = true;
  else if (temperature >= 16.0) alarms[LOW_TEMP] = false;

  if (humidity > 56.0)          alarms[HIGH_HUM] = true;
  else if (humidity <= 53.0)    alarms[HIGH_HUM] = false;

  bool anyAlarm = false;
  for (int i = 0; i < ALARM_COUNT; i++) {
    if (alarms[i]) anyAlarm = true;
    if (alarms[i] && !previous[i]) {
      alertPending = true;
      lastSendTry = millis() - RETRY_INTERVAL;   // azonnal kuldje
    }
  }
  if (!anyAlarm) alertPending = false;
}

void checkResetButton() {
  if (digitalRead(RESET_PIN) == HIGH) return;   // nincs lenyomva
  delay(50);                                    // pergesmentesites
  if (digitalRead(RESET_PIN) == HIGH) return;

  unsigned long start = millis();
  int lastShown = -1;

  while (digitalRead(RESET_PIN) == LOW) {
    unsigned long held = millis() - start;

    if (held >= RESET_HOLD) {
      prefs.clear();
      showText("Beallitasok torolve!\n\nEngedd el a gombot.");
      while (digitalRead(RESET_PIN) == LOW) delay(10);
      ESP.restart();
    }

    int remaining = (RESET_HOLD - held + 999) / 1000;
    if (remaining != lastShown) {
      lastShown = remaining;
      showText("Visszaallitas: " + String(remaining) + " mp\n\nElengedve megszakad.");
    }
    delay(10);
  }

  updateOLED();   // megszakitva, vissza a mert ertekekhez
}

// ===== SETUP / LOOP =====
void setup() {
  Serial.begin(115200);

  Wire.begin(8, 9);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED hiba!");
    while (true) delay(1000);
  }

  dht.begin();
  pinMode(RESET_PIN, INPUT_PULLUP);
  connectWiFi();

  formToken = String(esp_random(), HEX);
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/config", HTTP_GET, handleConfig);
  server.on("/save", HTTP_POST, handleSave);
  server.onNotFound(handleNotFound);
  server.begin();

  measure();
  lastMeasurement = millis();
  updateOLED();
}

void loop() {
  checkResetButton();
  server.handleClient();

  if (apMode) {
    dns.processNextRequest();
    // aramszunet utan a router lassabban indulhat: 5 perc mulva ujraprobaljuk
    if (cfgSsid.length() && millis() > 300000 && WiFi.softAPgetStationNum() == 0) {
      ESP.restart();
    }
  }

  if (millis() - lastMeasurement >= MEASURE_INTERVAL) {
    lastMeasurement = millis();
    measure();
    updateOLED();
  }

  checkTeamsResult();

  // sikertelen kuldes eseten 30 mp mulva ujra
  if (alertPending && !sending && !apMode && !isnan(temperature) &&
      millis() - lastSendTry >= RETRY_INTERVAL) {
    lastSendTry = millis();
    startTeamsSend();
  }
}