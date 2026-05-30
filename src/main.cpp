#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiManager.h>          // tzapu/WiFiManager
#include <HTTPClient.h>
#include <ArduinoJson.h>          // bblanchon/ArduinoJson
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ===== Device Driver Classes (include/) =====
#include "DevIsoInput.h"     // DevIsoInput        - Isolated digital input
#include "DevSwitch.h"       // DevSwitch          - Push button / switch
#include "DevRelay.h"        // DevRelay, DevRelayWithTimer - Relay output
#include "DevPZEM.h"         // DevPZEM            - PZEM-016 AC power monitor (Modbus)
#include "DevXYMDSensor.h"   // DevXYMDSensor      - XY-MD0x temp/humidity (Modbus)

// ===== Pin configuration (อ้างอิงจาก blueprint.md) =====
// Switches (active low, มี external pull-up 10k บนบอร์ด)
#define PIN_SW1   34   // SW1 -> GPIO34  (input-only, ใช้ external pull-up) + ปุ่ม reset WiFi
#define PIN_SW2   35   // SW2 -> GPIO35  (input-only, ใช้ external pull-up)
#define PIN_SW3   32   // SW3 -> GPIO32

// Relay outputs (ทั้งหมด active low)
#define PIN_RELAY1   17   // Relay1 -> GPIO17
#define PIN_RELAY2   16   // Relay2 -> GPIO16
#define PIN_RELAY3   4    // Relay3 -> GPIO4

// OLED I2C (SSD1306 128x64)
#define OLED_SDA      21
#define OLED_SCL      22
#define OLED_WIDTH    128
#define OLED_HEIGHT   64
#define OLED_ADDR     0x3C   // ที่อยู่ I2C ทั่วไปของ SSD1306 (บางจอเป็น 0x3D)
#define OLED_RESET    -1     // ไม่มีขา reset แยก

// WiFi config
#define WIFI_AP_NAME      "ESP32-LEVEL2"   // ชื่อ AP เมื่อเข้าโหมดตั้งค่า
#define WIFI_RESET_HOLD   5000             // กด SW1 ค้าง 5 วินาทีเพื่อ reset

// ===== OpenWeatherMap (จังหวัดลำปาง) =====
// *** ใส่ API key ของคุณที่นี่ (สมัครฟรีที่ https://openweathermap.org/api) ***
#define OWM_API_KEY   "1bef650d2c6ea7a91f58252948c2d325"
#define OWM_LAT       "18.2888"            // ลำปาง
#define OWM_LON       "99.4908"
#define OWM_CITY      "Lampang"
#define WEATHER_INTERVAL  600000UL         // อ่านค่าทุก 10 นาที
#define SCREEN_ROTATE     5000UL           // สลับหน้าจอทุก 5 วินาที

// ===== Device objects =====
// สวิตช์ active low → ส่ง activeHigh = false
DevSwitch sw1(PIN_SW1, false /* activeLow */, 50);
DevSwitch sw2(PIN_SW2, false /* activeLow */, 50);
DevSwitch sw3(PIN_SW3, false /* activeLow */, 50);

// รีเลย์ active low
DevRelay relay1(PIN_RELAY1, true /* activeLow */);
DevRelay relay2(PIN_RELAY2, true /* activeLow */);
DevRelay relay3(PIN_RELAY3, true /* activeLow */);

// จับคู่ switch -> relay เพื่อวนลูปจัดการได้สั้น ๆ
DevSwitch* const switches[] = { &sw1, &sw2, &sw3 };
DevRelay*  const relays[]   = { &relay1, &relay2, &relay3 };
const uint8_t PAIR_COUNT = sizeof(switches) / sizeof(switches[0]);

// OLED display object
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, OLED_RESET);
bool oledReady = false;

// WiFiManager
WiFiManager wm;

// ===== Weather data =====
struct WeatherData {
  float    temp;     // อุณหภูมิ (°C)
  int      hum;      // ความชื้น (%)
  float    pm25;     // PM2.5 (µg/m³)
  int      aqi;      // AQI ตามมาตรฐาน OWM (1-5)
  int      pop;      // โอกาสฝนตก (%)
  bool     valid;    // ข้อมูลล่าสุดใช้ได้หรือไม่
} weather = {0, 0, 0, 0, 0, false};

// แปลงค่า AQI (1-5) ของ OWM เป็นข้อความ
const char* aqiText(int aqi) {
  switch (aqi) {
    case 1: return "Good";
    case 2: return "Fair";
    case 3: return "Moderate";
    case 4: return "Poor";
    case 5: return "V.Poor";
    default: return "-";
  }
}

// ===== OLED helpers =====
// แสดงข้อความหลายบรรทัด (ใช้ตอน boot / สถานะต่าง ๆ)
void oledMessage(const String& l1, const String& l2 = "", const String& l3 = "") {
  if (!oledReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);  display.println(l1);
  display.setCursor(0, 16); display.println(l2);
  display.setCursor(0, 32); display.println(l3);
  display.display();
}

// แสดงนับถอยหลัง reset WiFi
void oledCountdown(int secondsLeft) {
  if (!oledReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Release to cancel");
  display.setCursor(0, 12);
  display.println("WiFi RESET in:");
  display.setTextSize(3);
  display.setCursor(54, 32);
  display.println(secondsLeft);
  display.display();
}

// หน้าจอ 1: สถานะรีเลย์ + IP
void drawRelayScreen() {
  if (!oledReady) return;
  display.clearDisplay();

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  if (WiFi.status() == WL_CONNECTED) {
    display.print("IP:");
    display.println(WiFi.localIP().toString());
  } else {
    display.println("WiFi: disconnected");
  }
  display.drawLine(0, 10, OLED_WIDTH - 1, 10, SSD1306_WHITE);

  display.setTextSize(2);
  for (uint8_t i = 0; i < PAIR_COUNT; i++) {
    int y = 14 + i * 16;
    display.setCursor(0, y);
    display.printf("R%d:%s", i + 1, relays[i]->getState() ? "ON " : "OFF");
  }
  display.display();
}

// หน้าจอ 2: ข้อมูลสภาพอากาศลำปาง
void drawWeatherScreen() {
  if (!oledReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(OWM_CITY);
  display.println(" Weather");
  display.drawLine(0, 10, OLED_WIDTH - 1, 10, SSD1306_WHITE);

  if (!weather.valid) {
    display.setCursor(0, 16);
    display.println("No data...");
    display.setCursor(0, 28);
    display.println("(check WiFi/API key)");
    display.display();
    return;
  }

  display.setCursor(0, 14);
  display.printf("T:%.1fC  H:%d%%", weather.temp, weather.hum);
  display.setCursor(0, 26);
  display.printf("PM2.5: %.0f ug", weather.pm25);
  display.setCursor(0, 38);
  display.printf("AQI: %d %s", weather.aqi, aqiText(weather.aqi));
  display.setCursor(0, 50);
  display.printf("Rain: %d%%", weather.pop);
  display.display();
}

// ===== WiFi =====
// callback เมื่อ WiFiManager เข้าโหมด config portal (AP)
void onConfigPortal(WiFiManager* mgr) {
  Serial.println("[WiFi] Config portal started");
  oledMessage("WiFi Setup Mode", "AP: " WIFI_AP_NAME, "IP: 192.168.4.1");
}

// ตรวจ SW1 ตอน boot: ถ้ากดค้างครบ 5 วินาที -> reset ค่า WiFi
void checkWifiResetButton() {
  sw1.update();
  if (!sw1.isPressed()) return;   // ไม่ได้กดค้างตอนเปิดเครื่อง

  Serial.println("[WiFi] SW1 held at boot -> counting down to reset...");
  unsigned long start = millis();
  int lastShown = -1;

  while (sw1.isPressed()) {
    sw1.update();
    unsigned long held = millis() - start;
    int remaining = (int)((WIFI_RESET_HOLD - held) / 1000) + 1;
    if (remaining > 5) remaining = 5;

    if (remaining != lastShown) {
      lastShown = remaining;
      oledCountdown(remaining);
      Serial.printf("  reset in %d...\n", remaining);
    }

    if (held >= WIFI_RESET_HOLD) {
      Serial.println("[WiFi] Settings reset! Restarting...");
      oledMessage("WiFi settings", "ERASED!", "Restarting...");
      wm.resetSettings();
      delay(1500);
      ESP.restart();
    }
  }

  Serial.println("[WiFi] Reset cancelled (released early)");
  oledMessage("Reset cancelled");
  delay(800);
}

// ===== OpenWeatherMap =====
// ดึง JSON จาก URL -> deserialize ลง doc (มี filter เลือกเฉพาะ field ที่ต้องการได้)
bool httpGetJson(const String& url, JsonDocument& doc, JsonDocument* filter = nullptr) {
  HTTPClient http;
  http.begin(url);
  http.setTimeout(8000);
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("[OWM] HTTP %d for %s\n", code, url.c_str());
    http.end();
    return false;
  }
  DeserializationError err;
  if (filter) {
    err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(*filter));
  } else {
    err = deserializeJson(doc, http.getStream());
  }
  http.end();
  if (err) {
    Serial.printf("[OWM] JSON error: %s\n", err.c_str());
    return false;
  }
  return true;
}

// อ่านค่าอากาศทั้งหมดจาก OWM (current + air pollution + forecast)
bool fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (String(OWM_API_KEY) == "1bef650d2c6ea7a91f58252948c2d325") {
    Serial.println("[OWM] กรุณาตั้งค่า OWM_API_KEY ก่อน");
    return false;
  }

  const String base = "http://api.openweathermap.org/data/2.5/";
  const String loc  = "lat=" OWM_LAT "&lon=" OWM_LON "&appid=" OWM_API_KEY;
  bool ok = true;

  // 1) Current weather -> temp, humidity
  {
    JsonDocument doc, filter;
    filter["main"]["temp"] = true;
    filter["main"]["humidity"] = true;
    if (httpGetJson(base + "weather?" + loc + "&units=metric", doc, &filter)) {
      weather.temp = doc["main"]["temp"] | 0.0f;
      weather.hum  = doc["main"]["humidity"] | 0;
    } else ok = false;
  }

  // 2) Air pollution -> PM2.5, AQI
  {
    JsonDocument doc;
    if (httpGetJson(base + "air_pollution?" + loc, doc)) {
      JsonObject first = doc["list"][0];
      weather.aqi  = first["main"]["aqi"] | 0;
      weather.pm25 = first["components"]["pm2_5"] | 0.0f;
    } else ok = false;
  }

  // 3) Forecast -> โอกาสฝนตก (pop ของช่วงถัดไป)
  {
    JsonDocument doc, filter;
    filter["list"][0]["pop"] = true;   // เลือกเฉพาะ pop ของรายการแรก (ลดหน่วยความจำ)
    if (httpGetJson(base + "forecast?" + loc + "&units=metric", doc, &filter)) {
      float pop = doc["list"][0]["pop"] | 0.0f;   // 0..1
      weather.pop = (int)(pop * 100.0f + 0.5f);
    } else ok = false;
  }

  weather.valid = ok;
  if (ok) {
    Serial.printf("[OWM] %s  T=%.1fC H=%d%% PM2.5=%.0f AQI=%d(%s) Rain=%d%%\n",
                  OWM_CITY, weather.temp, weather.hum, weather.pm25,
                  weather.aqi, aqiText(weather.aqi), weather.pop);
  }
  return ok;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== ESP32 LEVEL2 - WiFi + Relay + OLED + Weather ===");

  // เริ่มต้นสวิตช์และรีเลย์ทั้งหมด
  for (uint8_t i = 0; i < PAIR_COUNT; i++) {
    switches[i]->begin();
    relays[i]->begin();   // เริ่มต้นที่สถานะ OFF
  }

  // เริ่มต้น OLED ผ่าน I2C
  Wire.begin(OLED_SDA, OLED_SCL);
  if (display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    oledReady = true;
    oledMessage("ESP32 LEVEL2", "Booting...");
    Serial.println("OLED initialized.");
  } else {
    Serial.println("OLED init FAILED (check wiring / address 0x3C/0x3D)");
  }

  // ตรวจปุ่ม reset WiFi (กด SW1 ค้าง 5 วินาที ตอน boot)
  checkWifiResetButton();

  // เชื่อมต่อ WiFi ด้วย WiFiManager
  WiFi.mode(WIFI_STA);
  wm.setAPCallback(onConfigPortal);
  wm.setConfigPortalTimeout(180);
  oledMessage("Connecting WiFi", "Please wait...");

  bool ok = wm.autoConnect(WIFI_AP_NAME);
  if (ok) {
    Serial.print("[WiFi] Connected. IP: ");
    Serial.println(WiFi.localIP());
    oledMessage("WiFi connected!", "IP:", WiFi.localIP().toString());
    delay(1500);
    fetchWeather();   // ดึงข้อมูลอากาศครั้งแรก
  } else {
    Serial.println("[WiFi] Failed/timeout - running offline");
    oledMessage("WiFi failed", "Running offline");
    delay(1500);
  }

  drawRelayScreen();

  Serial.println("Setup complete.");
  Serial.println("SW1->Relay1, SW2->Relay2, SW3->Relay3 (กดเพื่อสลับ ON/OFF)");
}

void loop() {
  static unsigned long lastWeather = 0;
  static unsigned long lastRotate  = 0;
  static uint8_t       screen      = 0;   // 0=relay, 1=weather
  bool changed = false;

  // อัปเดตสวิตช์ทุกตัวทุกรอบ loop (non-blocking + debounce ภายใน class)
  for (uint8_t i = 0; i < PAIR_COUNT; i++) {
    switches[i]->update();
    if (switches[i]->wasPressed()) {
      relays[i]->toggle();
      changed = true;
      Serial.printf("[SW%d] pressed -> Relay%d = %s\n",
                    i + 1, i + 1, relays[i]->getState() ? "ON" : "OFF");
    }
  }

  // อ่านค่าอากาศทุก 10 นาที (non-blocking timer)
  if (millis() - lastWeather >= WEATHER_INTERVAL) {
    lastWeather = millis();
    fetchWeather();
  }

  // สลับหน้าจออัตโนมัติทุก 5 วินาที
  bool redraw = false;
  if (millis() - lastRotate >= SCREEN_ROTATE) {
    lastRotate = millis();
    screen = (screen + 1) % 2;
    redraw = true;
  }

  // ถ้ากดสวิตช์ ให้สลับไปหน้ารีเลย์ทันทีเพื่อเห็นผล
  if (changed) {
    screen = 0;
    redraw = true;
  }

  if (redraw) {
    if (screen == 0) drawRelayScreen();
    else             drawWeatherScreen();
  }
}
