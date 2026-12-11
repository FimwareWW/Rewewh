// M5Cardputer ADV: WPS PIN подключение + информация о Wi-Fi
// Клавиши: , = назад   / = вперёд   Enter = действие на странице
#include <M5Cardputer.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include "esp_wps.h"
#include "esp_wifi.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"

void drawPage();
static volatile bool wpsOk = false, wpsFail = false, pinReady = false;
static char wpsPin[9] = "";
static esp_wps_config_t wpsCfg;

String secStr = "?";
String speedStr = "нажми Enter";
String devices[40];
int devCount = -1;
bool showPass = false;
int page = 0;
const int PAGES = 5;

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
    case WIFI_AUTH_OPEN: return "Открытая";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Enterprise";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    default: return "Другая";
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
  line(String(t) + "  [" + String(page + 1) + "/" + String(PAGES) + "]", CYAN);
}

void startWps() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  WiFi.onEvent(onEvent);
  memset(&wpsCfg, 0, sizeof(wpsCfg));
  wpsCfg.wps_type = WPS_TYPE_PIN;
  strcpy(wpsCfg.factory_info.manufacturer, "M5Stack");
  strcpy(wpsCfg.factory_info.model_number, "Cardputer");
  strcpy(wpsCfg.factory_info.model_name, "CardputerADV");
  strcpy(wpsCfg.factory_info.device_name, "Cardputer");
  esp_wifi_wps_enable(&wpsCfg);
  esp_wifi_wps_start();   // FIX: в новых версиях esp-idf/arduino-esp32 функция без аргументов
}

void scanSecurity() {
  secStr = "?";
  int n = WiFi.scanNetworks();
  String my = WiFi.SSID();
  for (int i = 0; i < n; i++)
    if (WiFi.SSID(i) == my) { secStr = encName(WiFi.encryptionType(i)); break; }
  WiFi.scanDelete();
}

void speedTest() {
  speedStr = "тест...";
  drawPage();
  HTTPClient http;
  http.begin("http://speed.cloudflare.com/__down?bytes=4000000");
  http.setTimeout(10000);
  uint32_t t0 = millis();
  int code = http.GET();
  if (code != 200) { speedStr = "ошибка HTTP " + String(code); http.end(); return; }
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
  if (sec <= 0 || total == 0) { speedStr = "нет данных"; return; }
  speedStr = String(total * 8.0f / sec / 1e6f, 1) + " Мбит/с";
}

void scanDevices() {
  devCount = 0;
  IPAddress ip = WiFi.localIP(), mask = WiFi.subnetMask();
  uint32_t base = (uint32_t)ip & (uint32_t)mask;       // little-endian представление
  uint32_t hostBits = ~(uint32_t)mask;
  WiFiUDP udp;
  udp.begin(0);
  // 1) шлём UDP по всем адресам /24, чтобы вызвать ARP
  for (int h = 1; h < 255; h++) {
    IPAddress b(base);
    IPAddress t(b[0], b[1], b[2], h);
    udp.beginPacket(t, 9);
    udp.write((uint8_t)0);
    udp.endPacket();
    delay(8);
  }
  delay(500);
  // 2) читаем ARP-таблицу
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
  (void)hostBits;
}

void drawPage() {
  M5Cardputer.Display.setTextSize(1);
  switch (page) {
    case 0:
      header("Сеть");
      M5Cardputer.Display.setTextSize(1);
      line("SSID: " + WiFi.SSID());
      line("Защита: " + secStr);
      line("BSSID: " + WiFi.BSSIDstr());
      line("Канал: " + String(WiFi.channel()));
      line("Сигнал: " + String(WiFi.RSSI()) + " дБм");
      line("Статус: " + String(WiFi.status() == WL_CONNECTED ? "подключено" : "нет связи"));
      break;
    case 1:
      header("IP-адреса");
      M5Cardputer.Display.setTextSize(1);
      line("IP: " + WiFi.localIP().toString());
      line("Маска: " + WiFi.subnetMask().toString());
      line("Шлюз: " + WiFi.gatewayIP().toString());
      line("DNS: " + WiFi.dnsIP().toString());
      line("MAC: " + WiFi.macAddress());
      break;
    case 2:
      header("Пароль");
      M5Cardputer.Display.setTextSize(1);
      line("SSID: " + WiFi.SSID());
      line(showPass ? ("Пароль: " + WiFi.psk()) : String("Пароль: ******** (Enter)"));
      break;
    case 3:
      header("Скорость");
      M5Cardputer.Display.setTextSize(1);
      line("Загрузка: " + speedStr);
      line("(Enter = запустить тест)", DARKGREY);
      break;
    case 4:
      header("Устройства");
      M5Cardputer.Display.setTextSize(1);
      if (devCount < 0) line("Enter = сканировать", DARKGREY);
      else {
        line("Найдено: " + String(devCount), GREEN);
        for (int i = 0; i < devCount && i < 12; i++) line(devices[i]);
      }
      break;
  }
}

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(0);   // FIX: в новых версиях M5GFX нумерация сдвинулась на 1;
                                         // старое "1" (нормальная ориентация с клавиатурой снизу) теперь "0"
  M5Cardputer.Display.fillScreen(BLACK);
  M5Cardputer.Display.setTextSize(1.3);

  M5Cardputer.Display.setCursor(0, 0);
  line("WPS PIN", CYAN);
  line("Запускаю WPS...");
  startWps();

  uint32_t t0 = millis();
  bool shown = false;
  while (!wpsOk && !wpsFail && millis() - t0 < 130000) {
    if (pinReady && !shown) {
      shown = true;
      M5Cardputer.Display.fillScreen(BLACK);
      M5Cardputer.Display.setCursor(0, 0);
      M5Cardputer.Display.setTextSize(1.3);
      line("Введи этот PIN в роутере", YELLOW);
      line("(WPS -> PIN клиента):");
      M5Cardputer.Display.setTextSize(3);
      line(wpsPin, GREEN);
      M5Cardputer.Display.setTextSize(1.3);
      line("Жду подключения...", DARKGREY);
    }
    delay(100);
  }
  if (!wpsOk) {
    M5Cardputer.Display.fillScreen(BLACK);
    M5Cardputer.Display.setCursor(0, 0);
    line("WPS не удался / таймаут", RED);
    line("Перезагрузи устройство");
    while (true) delay(1000);
  }

  esp_wifi_wps_disable();
  delay(100);
  WiFi.begin();
  t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(200);
  if (WiFi.status() != WL_CONNECTED) {
    M5Cardputer.Display.fillScreen(BLACK);
    M5Cardputer.Display.setCursor(0, 0);
    line("Не удалось подключиться", RED);
    while (true) delay(1000);
  }
  scanSecurity();
  drawPage();
}

void loop() {
  M5Cardputer.update();
  if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
    auto st = M5Cardputer.Keyboard.keysState();
    bool redraw = true;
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
        line("Сканирую сеть...", YELLOW);
        scanDevices();
      }
    }
    if (redraw) drawPage();
  }
  delay(20);
}
