// M5Cardputer ADV: Wi-Fi scan -> select network -> WPS PIN connect -> info pages
// Keys during scan list:   , = up      / = down      Enter = select / rescan if empty
// Keys on info pages:      , = prev page   / = next page   Enter = action on page
// NOTE: UI text is kept in English on purpose -- the default M5GFX font has
// no Cyrillic glyphs, so Russian text silently disappears from the screen.
#include <M5Cardputer.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include "esp_wps.h"
#include "esp_wifi.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"

// ---------- state machine ----------
enum AppState { ST_SCAN, ST_WPS, ST_INFO };
AppState state = ST_SCAN;

// ---------- scan/select state ----------
#define MAX_NETS 30
String netSsid[MAX_NETS];
int netRssi[MAX_NETS];
int netCount = 0;
int selIndex = 0;

// ---------- wps state ----------
static volatile bool wpsOk = false, wpsFail = false, pinReady = false;
static char wpsPin[9] = "";
static esp_wps_config_t wpsCfg;
String chosenSsid = "";

// ---------- info page state ----------
String secStr = "?";
String speedStr = "press Enter";
String devices[40];
int devCount = -1;
bool showPass = false;
int page = 0;
const int PAGES = 6;

void drawScanList();
void drawWpsWaiting();
void drawPage();

// ---------------------------------------------------------------------
void onEvent(arduino_event_id_t ev, arduino_event_info_t info) {
  switch (ev) {
    case ARDUINO_EVENT_WPS_ER_PIN:
      snprintf(wpsPin, sizeof(wpsPin), "%.8s", (const char*)info.wps_er_pin.pin_code);
      pinReady = true;
      break;
    case ARDUINO_EVENT_WPS_ER_SUCCESS: wpsOk = true; break;
    case ARDUINO_EVENT_WPS_ER_FAILED:
    case ARDUINO_EVENT_WPS_ER_TIMEOUT: wpsFail = true; break;
    default: break;
  }
}

const char* encName(wifi_auth_mode_t t) {
  switch (t) {
    case WIFI_AUTH_OPEN: return "Open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Enterprise";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    default: return "Other";
  }
}

void line(const String& s, uint16_t c = WHITE) {
  M5Cardputer.Display.setTextColor(c);
  M5Cardputer.Display.println(s);
}

void header(const char* t) {
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setCursor(0, 0);
  M5Cardputer.Display.setTextSize(1.3);
  line(t, CYAN);
}

// ---------------------------------------------------------------------
// Step 1: scan networks
// ---------------------------------------------------------------------
void doScan() {
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setCursor(0, 0);
  M5Cardputer.Display.setTextSize(1.3);
  line("Scanning WiFi...", YELLOW);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true, true);
  delay(100);
  int n = WiFi.scanNetworks();
  netCount = 0;
  for (int i = 0; i < n && netCount < MAX_NETS; i++) {
    if (WiFi.SSID(i).length() == 0) continue;
    netSsid[netCount] = WiFi.SSID(i);
    netRssi[netCount] = WiFi.RSSI(i);
    netCount++;
  }
  WiFi.scanDelete();
  selIndex = 0;
  drawScanList();
}

void drawScanList() {
  header("Select network");
  M5Cardputer.Display.setTextSize(1);
  if (netCount == 0) {
    line("No networks found.", RED);
    line("Press Enter to rescan.", DARKGREY);
    return;
  }
  int first = 0;
  int visible = 9;
  if (selIndex >= visible) first = selIndex - visible + 1;
  for (int i = first; i < netCount && i < first + visible; i++) {
    String prefix = (i == selIndex) ? "> " : "  ";
    line(prefix + netSsid[i] + "  (" + String(netRssi[i]) + "dBm)",
         i == selIndex ? GREEN : WHITE);
  }
  M5Cardputer.Display.setTextColor(DARKGREY);
  M5Cardputer.Display.println("Up/Down , / .  Enter=select");
}

// ---------------------------------------------------------------------
// Step 2: start WPS for the chosen network
// ---------------------------------------------------------------------
void startWps() {
  WiFi.onEvent(onEvent);
  wpsOk = false;
  wpsFail = false;
  pinReady = false;
  memset(&wpsCfg, 0, sizeof(wpsCfg));
  wpsCfg.wps_type = WPS_TYPE_PIN;
  strcpy(wpsCfg.factory_info.manufacturer, "M5Stack");
  strcpy(wpsCfg.factory_info.model_number, "Cardputer");
  strcpy(wpsCfg.factory_info.model_name, "CardputerADV");
  strcpy(wpsCfg.factory_info.device_name, "Cardputer");
  esp_wifi_wps_enable(&wpsCfg);
  esp_wifi_wps_start();
}

void drawWpsWaiting() {
  header("WPS PIN");
  M5Cardputer.Display.setTextSize(1);
  line("Network: " + chosenSsid);
  line("Starting WPS...");
}

void drawWpsPin() {
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setCursor(0, 0);
  M5Cardputer.Display.setTextSize(1.3);
  line("Enter this PIN on", YELLOW);
  line("your router's WPS page:");
  M5Cardputer.Display.setTextSize(3);
  line(wpsPin, GREEN);
  M5Cardputer.Display.setTextSize(1.2);
  line("Waiting for connection...", DARKGREY);
}

void drawWpsFailed() {
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setCursor(0, 0);
  M5Cardputer.Display.setTextSize(1.3);
  line("WPS failed / timeout", RED);
  line("Press Enter to try again");
}

// ---------------------------------------------------------------------
// Step 3: info pages (after connected)
// ---------------------------------------------------------------------
void scanSecurity() {
  secStr = "?";
  int n = WiFi.scanNetworks();
  String my = WiFi.SSID();
  for (int i = 0; i < n; i++)
    if (WiFi.SSID(i) == my) { secStr = encName(WiFi.encryptionType(i)); break; }
  WiFi.scanDelete();
}

void speedTest() {
  speedStr = "testing...";
  drawPage();
  HTTPClient http;
  http.begin("http://speed.cloudflare.com/__down?bytes=4000000");
  http.setTimeout(10000);
  uint32_t t0 = millis();
  int code = http.GET();
  if (code != 200) { speedStr = "HTTP error " + String(code); http.end(); return; }
  WiFiClient* s = http.getStreamPtr();
  size_t total = 0;
  uint8_t buf[1024];
  while (http.connected() && millis() - t0 < 15000) {
    int a = s->available();
    if (a > 0) total += s->readBytes(buf, min(a, (int)sizeof(buf)));
    else if (total >= 4000000) break;
    else delay(1);
  }
  float sec = (millis() - t0) / 1000.0f;
  http.end();
  if (sec <= 0 || total == 0) { speedStr = "no data"; return; }
  speedStr = String(total * 8.0f / sec / 1e6f, 1) + " Mbps";
}

void scanDevices() {
  devCount = 0;
  IPAddress ip = WiFi.localIP(), mask = WiFi.subnetMask();
  uint32_t base = (uint32_t)ip & (uint32_t)mask;
  WiFiUDP udp;
  udp.begin(0);
  for (int h = 1; h < 255; h++) {
    IPAddress b(base);
    IPAddress t(b[0], b[1], b[2], h);
    udp.beginPacket(t, 9);
    udp.write((uint8_t)0);
    udp.endPacket();
    delay(8);
  }
  delay(500);
  struct netif* nif = netif_default;
  for (int h = 1; h < 255 && devCount < 40; h++) {
    ip4_addr_t a;
    IPAddress b(base);
    IP4_ADDR(&a, b[0], b[1], b[2], h);
    struct eth_addr* mac = nullptr;
    const ip4_addr_t* rip = nullptr;
    if (etharp_find_addr(nif, &a, &mac, &rip) >= 0 && mac) {
      char m[18];
      snprintf(m, sizeof(m), "%02X:%02X:%02X:%02X:%02X:%02X", mac->addr[0], mac->addr[1],
               mac->addr[2], mac->addr[3], mac->addr[4], mac->addr[5]);
      devices[devCount++] = "." + String(h) + " " + m;
    }
  }
  udp.stop();
}

void drawPage() {
  M5Cardputer.Display.setTextSize(1);
  switch (page) {
    case 0:
      header(("Network  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1);
      line("SSID: " + WiFi.SSID());
      line("Security: " + secStr);
      line("BSSID: " + WiFi.BSSIDstr());
      line("Channel: " + String(WiFi.channel()));
      line("Signal: " + String(WiFi.RSSI()) + " dBm");
      line("Status: " + String(WiFi.status() == WL_CONNECTED ? "connected" : "no link"));
      break;
    case 1:
      header(("IP info  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1);
      line("IP: " + WiFi.localIP().toString());
      line("Mask: " + WiFi.subnetMask().toString());
      line("Gateway: " + WiFi.gatewayIP().toString());
      line("DNS: " + WiFi.dnsIP().toString());
      line("MAC: " + WiFi.macAddress());
      break;
    case 2:
      header(("Password  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1);
      line("SSID: " + WiFi.SSID());
      line(showPass ? ("Password: " + WiFi.psk()) : String("Password: ******** (Enter)"));
      break;
    case 3:
      header(("Speed test  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1);
      line("Download: " + speedStr);
      line("(Enter = run test)", DARKGREY);
      break;
    case 4:
      header(("Devices  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1);
      if (devCount < 0) line("Enter = scan network", DARKGREY);
      else {
        line("Found: " + String(devCount), GREEN);
        for (int i = 0; i < devCount && i < 12; i++) line(devices[i]);
      }
      break;
    case 5: {
      header(("IMU  [" + String(page + 1) + "/" + String(PAGES) + "]").c_str());
      M5Cardputer.Display.setTextSize(1.3);
      if (!M5.Imu.isEnabled()) { line("IMU not found", RED); break; }
      M5.Imu.update();
      auto v = M5.Imu.getImuData();
      line("AX: " + String(v.accel.x, 1));
      line("AY: " + String(v.accel.y, 1));
      line("AZ: " + String(v.accel.z, 1));
      line("GX: " + String(v.gyro.x, 1));
      line("GY: " + String(v.gyro.y, 1));
      line("GZ: " + String(v.gyro.z, 1));
      break;
    }
  }
}

// ---------------------------------------------------------------------
void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(0);
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setTextSize(1.3);

  state = ST_SCAN;
  doScan();
}

void loop() {
  M5Cardputer.update();

  if (state == ST_SCAN) {
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
      auto st = M5Cardputer.Keyboard.keysState();
      for (char c : st.word) {
        if (c == '/' && netCount > 0) selIndex = (selIndex + 1) % netCount;
        else if (c == ',' && netCount > 0) selIndex = (selIndex + netCount - 1) % netCount;
      }
      if (st.enter) {
        if (netCount == 0) {
          doScan();
        } else {
          chosenSsid = netSsid[selIndex];
          state = ST_WPS;
          drawWpsWaiting();
          startWps();
        }
      } else {
        drawScanList();
      }
    }
    return;
  }

  if (state == ST_WPS) {
    static bool shownPin = false;
    if (pinReady && !shownPin) {
      shownPin = true;
      drawWpsPin();
    }
    if (wpsOk) {
      esp_wifi_wps_disable();
      delay(100);
      WiFi.begin();
      uint32_t t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(200);
      if (WiFi.status() == WL_CONNECTED) {
        scanSecurity();
        page = 0;
        state = ST_INFO;
        drawPage();
      } else {
        M5Cardputer.Display.fillScreen(BLACK);
        M5Cardputer.Display.setCursor(0, 0);
        M5Cardputer.Display.setTextSize(1.3);
        line("Could not connect", RED);
        line("Press Enter to retry");
        state = ST_WPS;
        wpsOk = false;
        wpsFail = true;
      }
    } else if (wpsFail) {
      drawWpsFailed();
      if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
        auto st = M5Cardputer.Keyboard.keysState();
        if (st.enter) {
          wpsFail = false;
          shownPin = false;
          state = ST_SCAN;
          doScan();
        }
      }
    }
    return;
  }

  if (state == ST_INFO) {
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
      auto st = M5Cardputer.Keyboard.keysState();
      for (char c : st.word) {
        if (c == '/') page = (page + 1) % PAGES;
        else if (c == ',') page = (page + PAGES - 1) % PAGES;
      }
      if (st.enter) {
        if (page == 2) showPass = !showPass;
        else if (page == 3) speedTest();
        else if (page == 4) {
          M5Cardputer.Display.fillScreen(BLACK);
          M5Cardputer.Display.setCursor(0, 0);
          line("Scanning network...", YELLOW);
          scanDevices();
        }
      }
      drawPage();
    } else if (page == 5) drawPage();  // live IMU
    delay(page == 5 ? 150 : 20);
  }
}
