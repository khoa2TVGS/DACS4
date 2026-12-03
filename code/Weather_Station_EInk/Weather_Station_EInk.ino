/*
 * Desktop Weather Station — ESP32 + E-Ink 2.9" + BME280
 *
 * HW: ESP32-WROOM-32D, E-Ink 2.9" WeAct (SSD1680), BME280 (I2C 0x76),
 *     Button GPIO33, Buzzer GPIO14, Green/Red LED GPIO12/13,
 *     ADC GPIO34 (100k/100k voltage divider for battery sensing).
 * Power: Li-Po → TP4056 → SW1 → MT3608 5V → ESP32 VIN → AMS1117 → 3.3V
 * Libs: GxEPD2, Adafruit GFX, Adafruit BME280, ArduinoJson
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <GxEPD2_BW.h>
#include <Adafruit_BME280.h>
#include "time.h"
#include "esp_sleep.h"
#include "soc/rtc_cntl_reg.h"
#include "driver/rtc_io.h"

// -------------------- CONFIG --------------------
const char*  WIFI_SSID   = "WiFi_Name";
const char*  WIFI_PASS   = "Password";
const float  LAT         = 16.0544;
const float  LON         = 108.2022;
const char*  CITY        = "Da Nang";
const uint64_t SLEEP_MIN = 15;
const uint64_t SLEEP_US  = SLEEP_MIN * 60 * 1000000ULL;
const char*  NTP_SRV     = "pool.ntp.org";
const long   TZ_OFFSET   = 7 * 3600;
const int    TZ_DST      = 0;
const uint8_t WIFI_CONNECT_ATTEMPTS = 24;   // 24 * 250ms = max ~6s
const uint16_t WIFI_CONNECT_DELAY_MS = 250;
const uint8_t NTP_SYNC_ATTEMPTS = 8;        // 8 * 250ms = max ~2s
const uint16_t NTP_SYNC_DELAY_MS = 250;

// -------------------- INFLUXDB CLOUD --------------------
// Fill in InfluxDB Cloud information. Leave as placeholders if not using a dashboard.
const char* INFLUXDB_URL    = "https://eu-central-1-1.aws.cloud2.influxdata.com";
const char* INFLUXDB_BUCKET = "weather_station";
const char* INFLUXDB_TOKEN  = "vs5huVBLMJHwdu_T1wik9DwFMhkiUJyK7wP7EpCblCshZAfruU9-Rc8MN0a6MT4O9Fj2Wd_ZABAJNzoi4yo2vQ==";
const char* INFLUXDB_ORG    = "72796a24d91ea09c";  // Leave empty for InfluxDB Cloud Serverless if org is not needed.

const char* DEVICE_ID       = "weather_station_01";
const char* DEVICE_LOCATION = "da_nang";

// -------------------- PINS --------------------
#define EPD_MOSI    23
#define EPD_SCLK    18
#define EPD_CS       5
#define EPD_DC      17
#define EPD_RST     16
#define EPD_BUSY     4
#define I2C_SDA     21
#define I2C_SCL     22                                                                                                                   
#define BME_ADDR   0x76
#define BTN_WAKE    33
#define BUZZER      14
#define LED_G       12
#define LED_R       13
#define BAT_ADC     34

// -------------------- OBJECTS --------------------
GxEPD2_BW<GxEPD2_290_BS, GxEPD2_290_BS::HEIGHT> epd(
  GxEPD2_290_BS(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));
Adafruit_BME280 bme;

// -------------------- DATA --------------------
float  oTemp, oHum, windSpd, feelTemp, rain, clouds;
int    wCode = -1, wDir = -1;
String wDesc = "Loading...", timeStr = "--:--", dateStr;
float  iTemp, iHum, iPress;
int    batPct = 100, rssi;
bool   dataOK, btnWake;

RTC_DATA_ATTR int   bootCnt, _wCode = -1, _wDir = -1;
RTC_DATA_ATTR float _oT, _oH, _wind, _feel, _rain, _clouds;
RTC_DATA_ATTR float _iT, _iH, _iP;
RTC_DATA_ATTR bool  _ok;

// -------------------- PROTOS --------------------
bool   wifiConnect();
void   ntpSync();
bool   apiFetch();
bool   sensorRead();
bool   sendToInfluxDB();
void   showWeather();
void   drawUI();
String weatherText(int code);
int    batteryRead();
void   beepOK(), beepErr(), led(bool g, bool r);
bool   wakeReason();
void   statusScreen(const char* l1, const char* l2 = "");
void   deepSleep();
String escapeInfluxTag(String s);
void   appendFloatField(String& fields, const char* name, float value, uint8_t decimals);
void   appendIntField(String& fields, const char* name, long value);
void   appendBoolField(String& fields, const char* name, bool value);
bool   influxConfigured();

// ===================== SETUP =====================
void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);  // Disable BOD — prevents reset during E-Ink refresh

  Serial.begin(115200);
  delay(300);
  Serial.println(F("\n=== ESP32+EINK WEATHER STATION ==="));
  bootCnt++;
  Serial.printf("[Boot] #%d\n", bootCnt);

  btnWake = wakeReason();
  if (btnWake) { Serial.println("[Wake] BUTTON"); beepOK(); }
  else          Serial.println("[Wake] TIMER");

  // Init
  Wire.begin(I2C_SDA, I2C_SCL);
  if (bme.begin(BME_ADDR, &Wire)) {
    bme.setSampling(Adafruit_BME280::MODE_FORCED,
      Adafruit_BME280::SAMPLING_X1, Adafruit_BME280::SAMPLING_X1,
      Adafruit_BME280::SAMPLING_X1, Adafruit_BME280::FILTER_OFF);
  }
  SPI.begin(EPD_SCLK, -1, EPD_MOSI, EPD_CS);
  epd.init(115200);
  epd.setRotation(1);

  pinMode(BUZZER, OUTPUT); digitalWrite(BUZZER, LOW);
  pinMode(LED_G, OUTPUT);  digitalWrite(LED_G, LOW);
  pinMode(LED_R, OUTPUT);  digitalWrite(LED_R, LOW);
  gpio_hold_dis((gpio_num_t)LED_G);  // Release hold from deep sleep first
  gpio_hold_dis((gpio_num_t)LED_R);

  pinMode(BTN_WAKE, INPUT_PULLUP);
  rtc_gpio_pullup_en((gpio_num_t)BTN_WAKE);
  rtc_gpio_pulldown_dis((gpio_num_t)BTN_WAKE);

  bool firstBoot = (bootCnt == 1);

  // Phase 1: WiFi + NTP
  if (firstBoot) {
    led(false, true);
    statusScreen("Connecting WiFi + NTP...", WIFI_SSID);
  } else {
    statusScreen("Updating...", "");
  }
  if (!wifiConnect()) {
    statusScreen("WIFI ERROR", "Check router");
    epd.powerOff(); beepErr(); deepSleep(); return;
  }
  if (firstBoot) led(false, false);
  ntpSync();

  // Phase 2: API + Sensor (Verbose for first boot, silent for subsequent boots)
  if (firstBoot) {
    led(false, true);
    statusScreen("Calling API...", "Fetching weather data");
  }
  sensorRead();
  if (apiFetch()) {
    dataOK = true;
    _oT = oTemp;  _oH = oHum;  _wCode = wCode;  _wind = windSpd;
    _feel = feelTemp;  _rain = rain;  _clouds = clouds;  _wDir = wDir;
    _iT = iTemp;  _iH = iHum;  _iP = iPress;
    _ok = true;
  } else if (_ok) {
    oTemp = _oT;  oHum = _oH;  wCode = _wCode;  windSpd = _wind;
    feelTemp = _feel;  rain = _rain;  clouds = _clouds;  wDir = _wDir;
    iTemp = _iT;  iHum = _iH;  iPress = _iP;
    dataOK = true;
  }
  if (firstBoot) led(false, false);

  // Phase 3: Display
  batPct = batteryRead();
  rssi = WiFi.RSSI();
  wDesc = weatherText(wCode);

  showWeather();

  bool influxOK = sendToInfluxDB();
  Serial.println(influxOK ? "[InfluxDB] Send Success" : "[InfluxDB] Skipped/Send Failed");

  led(true, false); delay(300); led(false, false);

  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  epd.powerOff();
  delay(500);

  deepSleep();
}

void loop() {}  // not used

// ===================== WIFI + NTP =====================
bool wifiConnect() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  for (int i = 0; i < WIFI_CONNECT_ATTEMPTS && WiFi.status() != WL_CONNECTED; i++) {
    delay(WIFI_CONNECT_DELAY_MS);
    Serial.print('.');
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? "\n[WiFi] OK" : "\n[WiFi] FAIL");
  return WiFi.status() == WL_CONNECTED;
}

void ntpSync() {
  configTime(TZ_OFFSET, TZ_DST, NTP_SRV, "time.nist.gov");
  struct tm t;
  for (int r = 0; r < NTP_SYNC_ATTEMPTS && !getLocalTime(&t); r++) delay(NTP_SYNC_DELAY_MS);
  if (getLocalTime(&t)) {
    char b[6]; strftime(b, sizeof(b), "%H:%M", &t); timeStr = b;
    const char* dow[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    char d[16]; sprintf(d, "%s %d-%d-%d", dow[t.tm_wday], t.tm_mday, t.tm_mon+1, t.tm_year+1900);
    dateStr = d;
  } else { timeStr = "--:--"; dateStr = ""; }
}

// ===================== API + SENSOR =====================
bool apiFetch() {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  String u = "http://api.open-meteo.com/v1/forecast?";
  u += "latitude=" + String(LAT,4) + "&longitude=" + String(LON,4);
  u += "&current=temperature_2m,relative_humidity_2m,apparent_temperature,";
  u += "precipitation,cloud_cover,wind_speed_10m,wind_direction_10m,weather_code";
  u += "&timezone=Asia/Bangkok";
  http.begin(u); http.setConnectTimeout(8000); http.setTimeout(8000);
  if (http.GET() != 200) { http.end(); return false; }
  JsonDocument d;
  if (deserializeJson(d, http.getString())) { http.end(); return false; }
  http.end();
  JsonObject c = d["current"]; if (c.isNull()) return false;
  oTemp   = c["temperature_2m"]        | oTemp;
  oHum    = c["relative_humidity_2m"]  | oHum;
  feelTemp = c["apparent_temperature"] | feelTemp;
  rain    = c["precipitation"]         | rain;
  clouds  = c["cloud_cover"]           | clouds;
  wCode   = c["weather_code"]          | wCode;
  windSpd = c["wind_speed_10m"]        | windSpd;
  wDir    = c["wind_direction_10m"]    | wDir;
  return true;
}

bool sensorRead() {
  bme.takeForcedMeasurement();
  iTemp  = bme.readTemperature();
  iHum   = bme.readHumidity();
  iPress = bme.readPressure() / 100.0F;
  return !(isnan(iTemp) || iTemp < -40 || iTemp > 85 ||
           isnan(iHum)  || iHum < 0    || iHum > 100);
}

// ===================== HELPERS =====================
String weatherText(int code) {
  switch (code) {
    case 0:  return "Clear sky";       case 1:  return "Mainly clear";
    case 2:  return "Partly cloudy";   case 3:  return "Overcast";
    case 45: case 48: return "Foggy";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Slight rain";     case 63: return "Moderate rain";
    case 65: return "Heavy rain";      case 66: case 67: return "Freezing rain";
    case 71: case 73: case 75: case 77: return "Snow fall";
    case 80: case 81: case 82: return "Rain showers";
    case 85: case 86: return "Snow showers";
    case 95: case 96: case 99: return "Thunderstorm";
    default: return "Unknown";
  }
}

int batteryRead() {
  float v = analogRead(BAT_ADC) * 6.6F / 4095.0F;
  int p = (int)((v - 3.2F) * 100.0F);
  if (p > 100) p = 100; if (p < 0) p = 0;
  return p;
}

bool influxConfigured() {
  return strlen(INFLUXDB_URL) > 8 &&
         strstr(INFLUXDB_URL, "YOUR_") == nullptr &&
         strlen(INFLUXDB_TOKEN) > 8 &&
         strstr(INFLUXDB_TOKEN, "YOUR_") == nullptr;
}

String escapeInfluxTag(String s) {
  s.replace("\\", "\\\\");
  s.replace(" ", "\\ ");
  s.replace(",", "\\,");
  s.replace("=", "\\=");
  return s;
}

void appendFloatField(String& fields, const char* name, float value, uint8_t decimals) {
  if (isnan(value) || isinf(value)) return;
  if (fields.length() > 0) fields += ",";
  fields += name;
  fields += "=";
  fields += String((double)value, (unsigned int)decimals);
}

void appendIntField(String& fields, const char* name, long value) {
  if (fields.length() > 0) fields += ",";
  fields += name;
  fields += "=";
  fields += String(value);
  fields += "i";
}

void appendBoolField(String& fields, const char* name, bool value) {
  if (fields.length() > 0) fields += ",";
  fields += name;
  fields += "=";
  fields += value ? "true" : "false";
}

bool sendToInfluxDB() {
  if (!influxConfigured()) {
    Serial.println("[InfluxDB] URL/Token not configured, skipping");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[InfluxDB] WiFi not connected");
    return false;
  }

  String url = String(INFLUXDB_URL) + "/api/v2/write?bucket=" + INFLUXDB_BUCKET + "&precision=s";
  if (strlen(INFLUXDB_ORG) > 0) {
    url += "&org=";
    url += INFLUXDB_ORG;
  }

  String tags = "weather_station";
  tags += ",device=" + escapeInfluxTag(DEVICE_ID);
  tags += ",location=" + escapeInfluxTag(DEVICE_LOCATION);

  String fields;
  appendFloatField(fields, "outdoor_temp", oTemp, 2);
  appendFloatField(fields, "outdoor_humidity", oHum, 1);
  appendFloatField(fields, "apparent_temp", feelTemp, 2);
  appendFloatField(fields, "rain_mm", rain, 2);
  appendFloatField(fields, "cloud_cover", clouds, 1);
  appendFloatField(fields, "wind_speed", windSpd, 2);
  appendIntField(fields, "wind_direction", wDir);
  appendIntField(fields, "weather_code", wCode);
  appendFloatField(fields, "indoor_temp", iTemp, 2);
  appendFloatField(fields, "indoor_humidity", iHum, 1);
  appendFloatField(fields, "pressure_hpa", iPress, 2);
  appendIntField(fields, "battery_pct", batPct);
  appendIntField(fields, "wifi_rssi", rssi);
  appendIntField(fields, "boot_count", bootCnt);
  appendBoolField(fields, "wake_button", btnWake);
  appendBoolField(fields, "data_ok", dataOK);

  if (fields.length() == 0) {
    Serial.println("[InfluxDB] No valid fields to send");
    return false;
  }

  String payload = tags + " " + fields;
  time_t now = time(nullptr);
  if (now > 1700000000) {
    payload += " ";
    payload += String((uint32_t)now);
  }

  WiFiClientSecure client;
  client.setInsecure();  // Demo: skip CA validation. Use root CA for production.

  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.println("[InfluxDB] http.begin() failed");
    return false;
  }
  http.setConnectTimeout(5000);
  http.setTimeout(3000);
  http.setReuse(false);
  http.addHeader("Authorization", String("Token ") + INFLUXDB_TOKEN);
  http.addHeader("Content-Type", "text/plain; charset=utf-8");
  http.addHeader("Connection", "close");

  Serial.println("[InfluxDB] Payload:");
  Serial.println(payload);

  int code = http.POST((uint8_t*)payload.c_str(), payload.length());
  Serial.printf("[InfluxDB] HTTP %d\n", code);

  // InfluxDB success usually returns 204 No Content.
  // Avoid calling getString() on success to prevent potential ESP32 timeouts.
  if (code < 200 || code >= 300) {
    String resp = http.getString();
    if (resp.length() > 0) Serial.println(resp);
  }

  http.end();
  return code >= 200 && code < 300;
}

bool wakeReason()   { return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0; }
void beepOK()       { tone(BUZZER, 2000, 100); delay(150); tone(BUZZER, 2500, 100); delay(150); noTone(BUZZER); }
void beepErr()      { for (int i = 0; i < 3; i++) { tone(BUZZER, 500, 150); delay(250); } noTone(BUZZER); }
void led(bool g, bool r) { digitalWrite(LED_G, g); digitalWrite(LED_R, r); }

// ===================== SLEEP =====================
void deepSleep() {
  Serial.printf("[Sleep] %llu minutes...\n", SLEEP_MIN);
  Serial.flush();
  esp_sleep_enable_timer_wakeup(SLEEP_US);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BTN_WAKE, 0);
  gpio_hold_en((gpio_num_t)LED_G);
  gpio_hold_en((gpio_num_t)LED_R);
  gpio_deep_sleep_hold_en();
  delay(50);
  esp_deep_sleep_start();
}

// ===================== DISPLAY =====================
void statusScreen(const char* l1, const char* l2) {
  epd.setFullWindow(); epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE); epd.setTextColor(GxEPD_BLACK);
    epd.setTextSize(2);
    int16_t x1, y1; uint16_t w, h;
    epd.getTextBounds(l1, 0, 0, &x1, &y1, &w, &h);
    int cx = (296 - w) / 2; if (cx < 5) cx = 5;
    epd.setCursor(cx, 50); epd.print(l1);
    if (l2 && strlen(l2) > 0) {
      epd.setTextSize(1);
      epd.getTextBounds(l2, 0, 0, &x1, &y1, &w, &h);
      cx = (296 - w) / 2; if (cx < 5) cx = 5;
      epd.setCursor(cx, 75); epd.print(l2);
    }
    epd.drawRect(0, 0, 296, 128, GxEPD_BLACK);
  } while (epd.nextPage());
}

void showWeather() {
  epd.setFullWindow(); epd.firstPage();
  do { epd.fillScreen(GxEPD_WHITE); drawUI(); yield(); } while (epd.nextPage());
}

void drawUI() {
  epd.setTextColor(GxEPD_BLACK); epd.setTextWrap(false);

  // ---- Header ----
  epd.setTextSize(2); epd.setCursor(5, 5); epd.print(CITY);

  epd.setTextSize(1);
  int cEnd = 5 + strlen(CITY) * 12, rEdge = 245;
  int dCtr = cEnd + (rEdge - cEnd) / 2;
  int dSt  = dCtr - (dateStr.length() * 6) / 2;
  if (dSt < cEnd + 5) dSt = cEnd + 5;
  if (dateStr.length()) { epd.setCursor(dSt, 8); epd.print(dateStr); }
  epd.setCursor(245, 8); epd.printf("Bat:%d%%", batPct);

  epd.setCursor(5, 22); epd.print(wDesc);
  int bars = 0;
  if (rssi > -55) bars=4; else if (rssi > -65) bars=3;
  else if (rssi > -75) bars=2; else if (rssi > -85) bars=1;
  epd.setCursor(245, 22); epd.print("WiFi");
  for (int i = 0; i < bars; i++) epd.print("|");

  epd.drawLine(0, 31, 296, 31, GxEPD_BLACK);

  // ---- Left: outdoor temp ----
  epd.setTextSize(1); epd.setCursor(5, 33); epd.print("Outdoor:");
  epd.setCursor(175, 33); epd.print("Indoor:");

  epd.setTextSize(3);
  String ot = String(oTemp, 1);
  int otw = ot.length() * 18 + 16 + 18, otx = (168 - otw) / 2;
  if (otx < 3) otx = 3;
  epd.setCursor(otx, 42); epd.print(ot);
  epd.setTextSize(2); epd.setCursor(otx + ot.length() * 18 + 2, 45); epd.print("o");
  epd.setTextSize(3); epd.setCursor(otx + ot.length() * 18 + 16, 42); epd.print("C");

  epd.setTextSize(1);
  epd.setCursor(5, 68);  epd.printf("Feels:%.1foC", feelTemp);
  epd.setCursor(5, 78);  epd.printf("Humidity:%.0f%%", oHum);

  epd.drawLine(168, 32, 168, 98, GxEPD_BLACK);

  // ---- Right: indoor ----
  epd.setTextSize(2);
  String it = String(iTemp, 1);
  int itc = 172 + (124 - (it.length() * 12 + 6 + 12)) / 2;
  if (itc < 172) itc = 172;
  epd.setCursor(itc, 49); epd.print(it);
  epd.setTextSize(1); epd.setCursor(itc + it.length() * 12 + 2, 51); epd.print("o");
  epd.setTextSize(2); epd.setCursor(itc + it.length() * 12 + 8, 49); epd.print("C");

  epd.setTextSize(1);
  epd.setCursor(175, 74); epd.printf("Humidity:%.0f%%", iHum);
  epd.setCursor(175, 84); epd.printf("Pressure:%.1fhPa", iPress);

  epd.drawLine(0, 98, 296, 98, GxEPD_BLACK);

  // ---- Footer ----
  epd.setTextSize(1);
  epd.setCursor(5, 102);   epd.printf("Rain:%.1fmm", rain);
  epd.setCursor(80, 102);  epd.printf("Clouds:%.0f%%", clouds);
  epd.setCursor(155, 102); epd.printf("Wind:%.1fm/s", windSpd);
  epd.setCursor(225, 102);
  epd.print("Dir:");
  if (wDir >= 0) {
    const char* dir[] = {"N","NE","E","SE","S","SW","W","NW"};
    epd.print(dir[((int)((wDir + 22.5) / 45.0)) % 8]);
  } else epd.print("--");

  epd.setCursor(5, 116);
  epd.printf("[%s]", timeStr.c_str());
  epd.setCursor(240, 116);
  epd.print(btnWake ? "MANUAL" : "AUTO");

  epd.drawRect(0, 0, 296, 128, GxEPD_BLACK);
}