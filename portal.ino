#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WiFiUdp.h>
#include <EEPROM.h>
#include <lwip/napt.h>
#include "pages.h"

struct Config { uint32_t magic; char rSsid[33], rPass[65], aSsid[33], aPass[65], admin[33]; } cfg, saved;
const uint32_t MAGIC = 0x53575031;
ESP8266WebServer server(80);
WiFiUDP dnsIn, dnsOut;
IPAddress apIP(192,168,4,1);
IPAddress accepted[16]; int nextSlot = 0;
struct Pending { IPAddress ip; uint16_t port, id; } pend[16]; int pi_ = 0;
uint8_t buf[600];
unsigned long lastTry = 0; bool wasUp = false;

bool isAccepted(IPAddress ip) { for (auto &a : accepted) if (a == ip) return true; return false; }
void accept(IPAddress ip) { if (!isAccepted(ip)) { accepted[nextSlot] = ip; nextSlot = (nextSlot + 1) % 16; } }

void handleDns() {
  int n = dnsIn.parsePacket();
  if (n >= 12 && n <= 512) {
    IPAddress ip = dnsIn.remoteIP(); uint16_t port = dnsIn.remotePort();
    dnsIn.read(buf, n);
    if (isAccepted(ip) && WiFi.status() == WL_CONNECTED) {
      pend[pi_] = { ip, port, (uint16_t)((buf[0] << 8) | buf[1]) };
      buf[0] = 0; buf[1] = pi_; pi_ = (pi_ + 1) % 16;
      dnsOut.beginPacket(WiFi.dnsIP(), 53); dnsOut.write(buf, n); dnsOut.endPacket();
    } else {
      int q = 12; while (q < n && buf[q]) q += buf[q] + 1;
      if (q + 5 <= n) {
        bool isA = buf[q+1] == 0 && buf[q+2] == 1;
        int len = q + 5;
        buf[2] = 0x81; buf[3] = 0x80; buf[6] = 0; buf[7] = isA ? 1 : 0;
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        if (isA) {
          const uint8_t ans[] = {0xC0,0x0C,0,1,0,1,0,0,0,0,0,4,apIP[0],apIP[1],apIP[2],apIP[3]};
          memcpy(buf + len, ans, 16); len += 16;
        }
        dnsIn.beginPacket(ip, port); dnsIn.write(buf, len); dnsIn.endPacket();
      }
    }
  }
  n = dnsOut.parsePacket();
  if (n >= 12) {
    n = dnsOut.read(buf, sizeof(buf));
    if (buf[0] == 0 && buf[1] < 16) {
      Pending p = pend[buf[1]];
      buf[0] = p.id >> 8; buf[1] = p.id & 255;
      dnsIn.beginPacket(p.ip, p.port); dnsIn.write(buf, n); dnsIn.endPacket();
    }
  }
}

String esc(String s) {
  s.replace("&", "&amp;"); s.replace("<", "&lt;"); s.replace(">", "&gt;"); s.replace("\"", "&quot;");
  return s;
}
void begin() { server.setContentLength(CONTENT_LENGTH_UNKNOWN); server.sendHeader("Cache-Control", "no-store"); server.send(200, "text/html; charset=utf-8", ""); }
void done() { server.sendContent(""); }
void portal() { begin(); server.sendContent_P(P1); server.sendContent_P(P2); done(); }

void goLink(const String &url) {
  accept(server.client().remoteIP());
  String h = F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><body style='background:#f4f4ec;color:#0b2a6b;font-family:sans-serif;text-align:center;padding:40px 20px'><h2>ইন্টারনেট চালু হয়েছে</h2>");
  if (url.length()) h += "<p><a style='display:block;background:#0b2a6b;color:#fff;padding:16px;border-radius:12px;text-decoration:none' href='" + url + "'>পেজটি খুলুন</a></p>";
  h += F("<p>ভালোভাবে দেখতে Chrome বা Safari-তে খুলুন।</p>");
  server.send(200, "text/html; charset=utf-8", h);
}

bool auth() {
  if (server.authenticate("admin", cfg.admin)) return true;
  server.requestAuthentication(); return false;
}
void adminPage(const String &msg) {
  int n = WiFi.scanNetworks();
  begin(); server.sendContent_P(A1);
  if (!cfg.rSsid[0]) server.sendContent(F("<option value=''>Network বেছে নিন</option>"));
  for (int i = 0; i < n && i < 15; i++) {
    String s = esc(WiFi.SSID(i));
    server.sendContent("<option value=\"" + s + "\"" + (WiFi.SSID(i) == cfg.rSsid ? " selected" : "") + ">" + s + " (" + WiFi.RSSI(i) + "dB)</option>");
  }
  WiFi.scanDelete();
  server.sendContent_P(A2); server.sendContent(esc(cfg.aSsid)); server.sendContent_P(A3);
  String st = msg + "<br>Router: " + (WiFi.status() == WL_CONNECTED ? "যুক্ত আছে (" + String(WiFi.RSSI()) + "dB)" : String("যুক্ত নেই"));
  server.sendContent(st); server.sendContent_P(A4); done();
}

void startAP() {
  WiFi.softAPConfig(apIP, apIP, IPAddress(255,255,255,0));
  WiFi.softAP(cfg.aSsid, strlen(cfg.aPass) >= 8 ? cfg.aPass : nullptr);
}
void connectRouter() { lastTry = millis(); if (cfg.rSsid[0]) WiFi.begin(cfg.rSsid, cfg.rPass); }
void persist() { if (server.hasArg("keep")) { EEPROM.put(0, saved); EEPROM.commit(); } }
void put(char *d, size_t n, const String &v) { strlcpy(d, v.c_str(), n); }

void setup() {
  EEPROM.begin(sizeof(Config)); EEPROM.get(0, cfg);
  if (cfg.magic != MAGIC) {
    memset(&cfg, 0, sizeof(cfg)); cfg.magic = MAGIC;
    strcpy(cfg.aSsid, "Siddiq WebSoft Free WiFi"); strcpy(cfg.admin, "siddiq1234");
  }
  saved = cfg;
  WiFi.persistent(false); WiFi.mode(WIFI_AP_STA);
  startAP(); connectRouter();
  if (ip_napt_init(512, 10) == ERR_OK) ip_napt_enable_no(SOFTAP_IF, 1);
  dnsIn.begin(53); dnsOut.begin(5353);

  server.on("/", [] { portal(); });
  server.on("/go", [] {
    const char *u[] = { "https://siddiq-websoft.netlify.app/", "https://www.facebook.com/share/1FMuyzKRbc/",
      "https://www.instagram.com/siddiqwebsoft?dmpr=YTAxNDVnNDdpdjA1", "https://share.google/Ry74nPw5zPAFLGTqc" };
    int i = server.arg("n").toInt();
    goLink(server.hasArg("n") && i >= 0 && i < 4 ? u[i] : "");
  });
  server.on("/admin", HTTP_GET, [] { if (auth()) adminPage(""); });
  server.on("/sta", HTTP_POST, [] {
    if (!auth()) return;
    String s = server.arg("s"), p = server.arg("p");
    if (!s.length()) return adminPage("Network বেছে নিন");
    if (!p.length() && s == cfg.rSsid) p = cfg.rPass;
    put(cfg.rSsid, 33, s); put(cfg.rPass, 65, p);
    put(saved.rSsid, 33, s); put(saved.rPass, 65, p); persist();
    adminPage("Connect করা হচ্ছে, ২০ সেকেন্ড পর refresh করুন");
    delay(500); WiFi.disconnect(); connectRouter();
  });
  server.on("/ap", HTTP_POST, [] {
    if (!auth()) return;
    String s = server.arg("s"), p = server.arg("p");
    if (!s.length() || (p.length() && p.length() < 8)) return adminPage("নাম দিন; password দিলে কমপক্ষে ৮ অক্ষর");
    put(cfg.aSsid, 33, s); put(cfg.aPass, 65, p);
    put(saved.aSsid, 33, s); put(saved.aPass, 65, p); persist();
    server.send(200, "text/plain; charset=utf-8", "Save হয়েছে। নতুন Wi-Fi-তে connect করুন।");
    delay(1000); startAP();
  });
  server.on("/pw", HTTP_POST, [] {
    if (!auth()) return;
    String p = server.arg("p");
    if (p.length() < 8) return adminPage("কমপক্ষে ৮ অক্ষর দিন");
    put(cfg.admin, 33, p); put(saved.admin, 33, p); EEPROM.put(0, saved); EEPROM.commit();
    adminPage("Password বদলেছে");
  });
  server.on("/reboot", HTTP_POST, [] {
    if (!auth()) return;
    server.send(200, "text/plain", "Rebooting..."); delay(500); ESP.restart();
  });
  server.onNotFound([] {
    String path = server.uri();
    if (isAccepted(server.client().remoteIP())) {
      if (path.endsWith("204")) return server.send(204, "text/plain", "");
      if (path == "/hotspot-detect.html") return server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
    }
    server.sendHeader("Location", "http://" + apIP.toString() + "/");
    server.send(302, "text/plain", "");
  });
  server.begin();
}

void loop() {
  server.handleClient(); handleDns();
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wasUp && WiFi.localIP()[2] == apIP[2] && WiFi.localIP()[0] == 192) { apIP = IPAddress(192,168,10,1); startAP(); }
  wasUp = up;
  // ভুল password বা router বন্ধ থাকলে কিছুক্ষণ পরপর চেষ্টা, যাতে AP স্থির থাকে
  if (!up && cfg.rSsid[0]) {
    if (millis() - lastTry > 60000) connectRouter();
    else if (millis() - lastTry > 20000 && WiFi.status() != WL_IDLE_STATUS) WiFi.disconnect();
  }
}
