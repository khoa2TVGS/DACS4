/*
 * ╔══════════════════════════════════════════════════════════════════╗
 * ║     TRẠM THỜI TIẾT ESP32 - OLED 128x64 SSD1306 (I2C)          ║
 * ║     Proof-of-Concept: API → Display                            ║
 * ║     Đồ án Cơ sở 3 - CE                                        ║
 * ╚══════════════════════════════════════════════════════════════════╝
 * 
 * Phần cứng:
 *   - ESP32-32D N4 (hoặc DevKit tương đương)
 *   - OLED 0.96" 128x64 SSD1306/SSD1315 (I2C: SDA=GPIO21, SCL=GPIO22)
 * 
 * Chức năng:
 *   - Kết nối WiFi
 *   - Gọi Open-Meteo API (miễn phí, không cần key) lấy dữ liệu thời tiết
 *   - Hiển thị: Nhiệt độ, Độ ẩm, Tốc độ gió, Mô tả thời tiết
 *   - Tự động cập nhật mỗi 15 phút
 *   - Đồng bộ thời gian NTP để hiển thị giờ cập nhật
 * 
 * Thư viện cần cài (Arduino Library Manager):
 *   1. Adafruit GFX Library       (by Adafruit)
 *   2. Adafruit SSD1306           (by Adafruit)  
 *   3. ArduinoJson                (by Benoit Blanchon)
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "time.h"

// ===================== CẤU HÌNH NGƯỜI DÙNG =====================
// Thay đổi các giá trị này cho phù hợp với bạn

// --- WiFi ---
const char* WIFI_SSID     = "YOUR_WIFI_SSID";      // ← ĐIỀN SSID WIFI
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";  // ← ĐIỀN MẬT KHẨU WIFI

// --- Vị trí (tọa độ GPS) ---
// Mặc định: Hà Nội, Việt Nam
const float LATITUDE      = 21.0285;   // Vĩ độ
const float LONGITUDE     = 105.8542;  // Kinh độ
const char* CITY_NAME     = "Ha Noi";  // Tên thành phố hiển thị

// --- Chu kỳ cập nhật (ms) ---
const unsigned long UPDATE_INTERVAL = 15 * 60 * 1000; // 15 phút

// --- NTP Server ---
const char* NTP_SERVER    = "pool.ntp.org";
const long   GMT_OFFSET   = 7 * 3600;  // GMT+7 (Việt Nam)
const int    DAYLIGHT_SAVE = 0;

// ===================== PINOUT OLED I2C =====================
#define OLED_SDA      21
#define OLED_SCL      22
#define OLED_ADDR     0x3C      // Địa chỉ I2C mặc định của SSD1306
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1        // Không dùng chân Reset riêng

// ===================== KHAI BÁO ĐỐI TƯỢNG =====================
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// ===================== BIẾN TOÀN CỤC =====================
float    outdoorTemp    = 0.0;    // Nhiệt độ ngoài trời (°C)
float    outdoorHum     = 0.0;    // Độ ẩm ngoài trời (%)
float    windSpeed      = 0.0;    // Tốc độ gió (m/s)
int      weatherCode    = 0;      // Mã thời tiết WMO
String   weatherDesc    = "";     // Mô tả thời tiết (tiếng Việt)
String   lastUpdateTime = "--:--"; // Giờ cập nhật cuối
bool     dataValid      = false;  // Cờ dữ liệu hợp lệ

unsigned long lastUpdateMillis = 0;
int wifiRetryCount = 0;

// ===================== PROTOTYPE HÀM =====================
bool    connectWiFi();
bool    fetchWeatherData_OpenMeteo();
String  getWeatherDescription(int wmoCode);
String  getWindDirectionIcon(float speed);
void    syncNTPTime();
void    drawSplashScreen();
void    drawWeatherScreen();
void    drawErrorScreen(String message);
void    drawWiFiConnectingScreen();

// ===================== IMPLEMENTATION =====================

// -----------------------------------------------------------
// Kết nối WiFi (có timeout & retry)
// -----------------------------------------------------------
bool connectWiFi() {
  Serial.print("[WiFi] Dang ket noi: " + String(WIFI_SSID));
  
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  int attempt = 0;
  while (WiFi.status() != WL_CONNECTED && attempt < 30) {
    delay(500);
    Serial.print(".");
    attempt++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WiFi] Da ket noi! IP: " + WiFi.localIP().toString());
    Serial.println("[WiFi] RSSI: " + String(WiFi.RSSI()) + " dBm");
    wifiRetryCount = 0;
    return true;
  } else {
    Serial.println("\n[WiFi] That bai!");
    wifiRetryCount++;
    return false;
  }
}

// -----------------------------------------------------------
// Đồng bộ thời gian NTP
// -----------------------------------------------------------
void syncNTPTime() {
  configTime(GMT_OFFSET, DAYLIGHT_SAVE, NTP_SERVER, "time.nist.gov");
  
  struct tm timeinfo;
  int retry = 0;
  while (!getLocalTime(&timeinfo) && retry < 10) {
    delay(500);
    retry++;
    Serial.print("N");
  }
  
  if (retry < 10) {
    char buffer[6];
    strftime(buffer, sizeof(buffer), "%H:%M", &timeinfo);
    lastUpdateTime = String(buffer);
    Serial.println("[NTP] Gio hien tai: " + lastUpdateTime);
  } else {
    lastUpdateTime = "--:--";
    Serial.println("[NTP] Dong bo that bai!");
  }
}

// -----------------------------------------------------------
// Gọi API Open-Meteo (MIỄN PHÍ - KHÔNG CẦN API KEY)
// Trả về JSON chứa dữ liệu thời tiết hiện tại
// -----------------------------------------------------------
bool fetchWeatherData_OpenMeteo() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[API] Khong co WiFi!");
    return false;
  }
  
  // Xây dựng URL với tham số
  // current= chứa các biến cần lấy: temperature_2m, relative_humidity_2m, 
  //          weather_code, wind_speed_10m
  String url = "http://api.open-meteo.com/v1/forecast";
  url += "?latitude="  + String(LATITUDE, 4);
  url += "&longitude=" + String(LONGITUDE, 4);
  url += "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m";
  url += "&timezone=Asia/Bangkok";  // GMT+7
  // Không cần forecast, chỉ lấy current để tiết kiệm băng thông
  
  Serial.println("[API] URL: " + url);
  
  HTTPClient http;
  http.begin(url);
  http.setConnectTimeout(10000);  // 10s timeout
  http.setTimeout(10000);
  
  int httpCode = http.GET();
  
  if (httpCode != 200) {
    Serial.println("[API] Loi HTTP: " + String(httpCode));
    http.end();
    return false;
  }
  
  String payload = http.getString();
  http.end();
  
  Serial.println("[API] Payload length: " + String(payload.length()) + " bytes");
  
  // Parse JSON
  // Doc: https://arduinojson.org/v7/assistant/ 
  // Sử dụng JsonDocument (StaticJsonDocument hoặc DynamicJsonDocument)
  JsonDocument doc;  // Tự động chọn static/dynamic
  DeserializationError error = deserializeJson(doc, payload);
  
  if (error) {
    Serial.print("[API] JSON parse error: ");
    Serial.println(error.c_str());
    return false;
  }
  
  // Trích xuất dữ liệu từ JSON
  // Cấu trúc response:
  // {
  //   "current": {
  //     "temperature_2m": 28.5,
  //     "relative_humidity_2m": 72,
  //     "weather_code": 1,
  //     "wind_speed_10m": 3.2,
  //     "time": "2024-01-15T14:30"
  //   }
  // }
  
  JsonObject current = doc["current"];
  if (current.isNull()) {
    Serial.println("[API] Khong co du lieu 'current'!");
    return false;
  }
  
  outdoorTemp = current["temperature_2m"] | 0.0;
  outdoorHum  = current["relative_humidity_2m"] | 0.0;
  weatherCode = current["weather_code"] | -1;
  windSpeed   = current["wind_speed_10m"] | 0.0;
  
  weatherDesc = getWeatherDescription(weatherCode);
  
  Serial.println("[API] Nhiet do: " + String(outdoorTemp, 1) + "°C");
  Serial.println("[API] Do am:    " + String(outdoorHum, 0) + "%");
  Serial.println("[API] Gio:      " + String(windSpeed, 1) + " m/s");
  Serial.println("[API] Thoi tiet: " + weatherDesc + " (code: " + String(weatherCode) + ")");
  
  dataValid = true;
  return true;
}

// -----------------------------------------------------------
// Chuyển mã thời tiết WMO → Mô tả tiếng Việt
// Tham khảo: https://www.nodc.noaa.gov/archive/arc0021/0002199/1.1/data/0-data/HTML/WMO-CODE/WMO4677.HTM
// -----------------------------------------------------------
String getWeatherDescription(int wmoCode) {
  switch (wmoCode) {
    case 0:  return "Troi quang";           // Clear sky
    case 1:  return "It may";               // Mainly clear
    case 2:  return "May thay doi";         // Partly cloudy
    case 3:  return "Nhieu may";            // Overcast
    case 45:                                 // Fog
    case 48: return "Suong mu";             // Depositing rime fog
    case 51:                                 // Drizzle: Light
    case 53:                                 // Drizzle: Moderate
    case 55: return "Mua phun";             // Drizzle: Dense
    case 56:                                 // Freezing Drizzle: Light
    case 57: return "Mua phun bang";        // Freezing Drizzle: Dense
    case 61: return "Mua nho";              // Rain: Slight
    case 63: return "Mua vua";              // Rain: Moderate
    case 65: return "Mua to";               // Rain: Heavy
    case 66:                                 // Freezing Rain: Light
    case 67: return "Mua bang";             // Freezing Rain: Heavy
    case 71: return "Tuyet nho";            // Snow fall: Slight
    case 73: return "Tuyet vua";            // Snow fall: Moderate
    case 75: return "Tuyet day";            // Snow fall: Heavy
    case 77: return "Hat tuyet";            // Snow grains
    case 80: return "Mua rao nho";          // Rain showers: Slight
    case 81: return "Mua rao vua";          // Rain showers: Moderate
    case 82: return "Mua rao to";           // Rain showers: Violent
    case 85: return "Tuyet roi nho";        // Snow showers: Slight
    case 86: return "Tuyet roi to";         // Snow showers: Heavy
    case 95: return "Dong";                 // Thunderstorm
    case 96:                                 // Thunderstorm with slight hail
    case 99: return "Dong mua da";          // Thunderstorm with heavy hail
    default: return "Khong ro";
  }
}

// -----------------------------------------------------------
// Icon hướng gió (nếu có dữ liệu gió)
// -----------------------------------------------------------
String getWindDirectionIcon(float speed) {
  if (speed < 0.3) return "--";  // Lặng gió
  // Có thể mở rộng với dữ liệu wind_direction nếu API hỗ trợ
  return "";
}

// ===================== MÀN HÌNH HIỂN THỊ =====================

// -----------------------------------------------------------
// Màn hình Splash (khởi động)
// -----------------------------------------------------------
void drawSplashScreen() {
  display.clearDisplay();
  
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  
  // Tiêu đề
  display.setCursor(10, 5);
  display.println("TRAM THOI TIET");
  
  display.drawLine(5, 16, 122, 16, SSD1306_WHITE);
  
  display.setCursor(20, 25);
  display.println("ESP32 + SSD1306");
  
  display.setCursor(15, 40);
  display.println("Do an Co so 3 - CE");
  
  display.setCursor(30, 55);
  display.println("Dang khoi dong...");
  
  display.display();
}

// -----------------------------------------------------------
// Màn hình đang kết nối WiFi
// -----------------------------------------------------------
void drawWiFiConnectingScreen() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  
  display.setCursor(30, 15);
  display.println("Dang ket noi");
  display.setCursor(35, 27);
  display.println("WiFi...");
  
  // Vẽ icon WiFi đơn giản
  // 3 vòng cung
  display.drawCircle(64, 52, 5, SSD1306_WHITE);
  
  display.display();
}

// -----------------------------------------------------------
// Màn hình lỗi
// -----------------------------------------------------------
void drawErrorScreen(String message) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  
  // Icon lỗi (X)
  display.setCursor(55, 10);
  display.println("LOI!");
  
  display.drawLine(10, 24, 118, 24, SSD1306_WHITE);
  
  display.setCursor(5, 30);
  display.println(message);
  
  display.setCursor(5, 45);
  display.println("Kiem tra:");
  display.setCursor(5, 55);
  display.println("-WiFi/API/Day noi");
  
  display.display();
}

// -----------------------------------------------------------
// MÀN HÌNH CHÍNH - Hiển thị dữ liệu thời tiết
// Layout:
//   +--------------------------------+
//   | HA NOI          [HH:MM]        |  Row 0
//   | Troi quang                     |  Row 1  
//   +--------------------------------+
//   |   ##.#°C                       |  Row 2-3 (text size 2)
//   +--------------------------------+
//   | Do am: ##%   Gio: #.#m/s      |  Row 4
//   +--------------------------------+
//   | WiFi: RSSI dBm  Pin: 100%     |  Row 5 (optional)
//   +--------------------------------+
// -----------------------------------------------------------
void drawWeatherScreen() {
  if (!dataValid) {
    drawErrorScreen("Chua co du lieu!");
    return;
  }
  
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  
  // ---------- Hàng 1: Tên TP + Giờ cập nhật ----------
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(CITY_NAME);
  
  // Giờ cập nhật (căn phải)
  String timeStr = lastUpdateTime;
  int timeW = timeStr.length() * 6;  // Mỗi ký tự size 1 ~ 6px
  display.setCursor(128 - timeW, 0);
  display.print(timeStr);
  
  // ---------- Hàng 2: Mô tả thời tiết ----------
  display.setCursor(0, 10);
  display.print(weatherDesc);
  
  // Đường kẻ ngang
  display.drawLine(0, 20, 127, 20, SSD1306_WHITE);
  
  // ---------- Hàng 3-4: Nhiệt độ (chữ to) ----------
  display.setTextSize(2);  // Mỗi ký tự 12x16 px
  String tempStr = String(outdoorTemp, 1);
  
  // Căn giữa nhiệt độ
  int tempW = (tempStr.length() + 1) * 12;  // +1 cho ký tự °
  int tempX = (128 - tempW) / 2;
  
  display.setCursor(tempX, 25);
  display.print(tempStr);
  display.setTextSize(1);
  display.setCursor(tempX + tempStr.length() * 12, 25);
  display.print("o");
  display.setTextSize(2);
  display.setCursor(tempX + tempStr.length() * 12 + 6, 25);
  display.print("C");
  
  // ---------- Hàng 5: Độ ẩm + Gió ----------
  display.setTextSize(1);
  int y5 = 48;
  
  // Độ ẩm (trái)
  display.setCursor(2, y5);
  display.print("Do am:");
  display.setCursor(46, y5);
  display.print(String(outdoorHum, 0));
  display.print("%");
  
  // Tốc độ gió (phải)
  display.setCursor(78, y5);
  display.print("Gio:");
  display.setCursor(102, y5);
  display.print(String(windSpeed, 1));
  
  // ---------- Hàng 6: Status bar (WiFi + RSSI) ----------
  int y6 = 57;
  display.drawLine(0, y6 - 1, 127, y6 - 1, SSD1306_WHITE);
  
  // WiFi RSSI
  int rssi = WiFi.RSSI();
  display.setCursor(2, y6);
  display.print("WiFi:");
  
  // Vẽ thanh tín hiệu đơn giản dựa trên RSSI
  int bars = 0;
  if (rssi > -55) bars = 4;
  else if (rssi > -65) bars = 3;
  else if (rssi > -75) bars = 2;
  else if (rssi > -85) bars = 1;
  else bars = 0;
  
  display.print(bars);
  display.print("/4");
  
  // Thông báo phải
  display.setCursor(100, y6);
  display.print("15ph");
  
  display.display();
  
  Serial.println("[Display] Da cap nhat man hinh OLED");
}

// ===================== SETUP =====================
void setup() {
  // Khởi tạo Serial (debug)
  Serial.begin(115200);
  delay(1000);
  Serial.println();
  Serial.println(F("╔══════════════════════════════════════╗"));
  Serial.println(F("║  TRAM THOI TIET ESP32 + OLED TEST   ║"));
  Serial.println(F("║  Do an Co so 3 - CE                 ║"));
  Serial.println(F("╚══════════════════════════════════════╝"));
  Serial.println();
  
  // Khởi tạo I2C cho OLED
  Wire.begin(OLED_SDA, OLED_SCL);
  Serial.println("[Init] I2C khoi tao: SDA=" + String(OLED_SDA) + " SCL=" + String(OLED_SCL));
  
  // Khởi tạo OLED
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println(F("[Init] LOI: Khong tim thay OLED SSD1306!"));
    Serial.println(F("[Init] Kiem tra day noi I2C & dia chi (0x3C/0x3D)"));
    // Vẫn tiếp tục chạy (debug qua Serial)
  } else {
    Serial.println(F("[Init] OLED SSD1306 OK!"));
    
    // Hiển thị màn hình splash
    display.clearDisplay();
    drawSplashScreen();
    delay(1500);
  }
  
  // Kết nối WiFi
  drawWiFiConnectingScreen();
  if (!connectWiFi()) {
    Serial.println(F("[WiFi] Thu ket noi lai lan 2..."));
    delay(2000);
    if (!connectWiFi()) {
      drawErrorScreen("Loi ket noi WiFi!");
      Serial.println(F("[WiFi] KHONG THE KET NOI. Dung chuong trinh."));
      return;
    }
  }
  
  // Đồng bộ thời gian NTP
  Serial.print(F("[NTP] Dang dong bo thoi gian... "));
  syncNTPTime();
  
  // Lấy dữ liệu thời tiết lần đầu
  Serial.println(F("[Main] Dang lay du lieu thoi tiet..."));
  if (fetchWeatherData_OpenMeteo()) {
    drawWeatherScreen();
    Serial.println(F("[Main] Khoi tao thanh cong!"));
  } else {
    drawErrorScreen("Loi lay du lieu!");
    Serial.println(F("[Main] LOI lay du lieu API!"));
  }
  
  lastUpdateMillis = millis();
  
  // In thông tin bộ nhớ
  Serial.println("[Main] Heap free: " + String(ESP.getFreeHeap()) + " bytes");
  Serial.println("[Main] SDK version: " + String(ESP.getSdkVersion()));
  Serial.println("[Main] Chip: " + String(ESP.getChipModel()) + " Rev " + String(ESP.getChipRevision()));
  Serial.println("[Main] CPU Freq: " + String(ESP.getCpuFreqMHz()) + " MHz");
}

// ===================== LOOP =====================
void loop() {
  unsigned long now = millis();
  
  // Kiểm tra và duy trì kết nối WiFi
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[Loop] Mat ket noi WiFi. Thu ket noi lai...");
    if (connectWiFi()) {
      syncNTPTime();
      if (fetchWeatherData_OpenMeteo()) {
        drawWeatherScreen();
      }
    }
  }
  
  // Cập nhật dữ liệu thời tiết theo chu kỳ
  if (now - lastUpdateMillis >= UPDATE_INTERVAL) {
    Serial.println("[Loop] Den chu ky cap nhat...");
    
    syncNTPTime();  // Cập nhật lại giờ
    
    if (fetchWeatherData_OpenMeteo()) {
      drawWeatherScreen();
    } else {
      Serial.println("[Loop] Cap nhat that bai, giu du lieu cu.");
      // Vẫn hiển thị dữ liệu cũ nếu có
      if (dataValid) {
        // Chỉ cập nhật thời gian lên màn hình
        drawWeatherScreen();
      }
    }
    
    lastUpdateMillis = now;
  }
  
  // Không dùng delay dài để giữ CPU responsive
  // Có thể thêm xử lý nút nhấn refresh thủ công ở đây
  delay(5000);  // Kiểm tra mỗi 5 giây
}

// ===================== HẾT =====================
