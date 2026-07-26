#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// LED pins
constexpr uint8_t LED_KUNING_PIN = 16;
constexpr uint8_t LED_MERAH_PIN = 17;
constexpr uint8_t LED_HIJAU_PIN = 4;
constexpr uint8_t LED_WIFI_PIN = 2;

// LCD I2C pins
constexpr uint8_t LCD_SDA_PIN = 21;
constexpr uint8_t LCD_SCL_PIN = 22;
constexpr uint8_t LCD_ADDRESS = 0x27;

// MAX6675 Type-K sensor pins (configurable)
constexpr uint8_t MAX6675_SCK_PIN = 18;
constexpr uint8_t MAX6675_CS_PIN = 5;
constexpr uint8_t MAX6675_SO_PIN = 19;

// Wi-Fi and API configuration
const char* WIFI_SSID = "nubia A36";
const char* WIFI_PASSWORD = "123456789";
const char* API_HOST = "art-calamitean-milton.ngrok-free.dev";
const char* API_PATH = "/api/v1/iot/data";
const char* API_URL = "https://backend-dev-v1.bisaagri.com/api/v1/iot/data";
const char* DEVICE_SECRET = "bedbd72399e6a69eff11adbf26ec2c725ea0d14cf3c34d64f3807922dafd0748";

constexpr float TARGET_TEMPERATURE_C = 300.0f;
constexpr float TEMPERATURE_MARGIN_C = 20.0f;

LiquidCrystal_I2C lcd(LCD_ADDRESS, 16, 2);

// Mengatur status LED.
void setLedState(uint8_t pin, bool on) {
  digitalWrite(pin, on ? HIGH : LOW);
}

const char* getTemperatureStatus(float temperatureC) {
  if (isnan(temperatureC)) {
    return "ERROR";
  }
  if (temperatureC < TARGET_TEMPERATURE_C - TEMPERATURE_MARGIN_C) {
    return "AMAN";
  }
  if (temperatureC <= TARGET_TEMPERATURE_C + TEMPERATURE_MARGIN_C) {
    return "WASPAD";
  }
  return "BAHAYA";
}

void updateLedStatus(float temperatureC) {
  const char* status = getTemperatureStatus(temperatureC);
  setLedState(LED_HIJAU_PIN, strcmp(status, "AMAN") == 0);
  setLedState(LED_KUNING_PIN, strcmp(status, "WASPAD") == 0);
  setLedState(LED_MERAH_PIN, strcmp(status, "BAHAYA") == 0 || strcmp(status, "ERROR") == 0);
}

void updateWifiStatusLed() {
  setLedState(LED_WIFI_PIN, WiFi.status() == WL_CONNECTED);
}

// Menampilkan suhu di LCD.
void displayTemperature(float temperatureC, const char* status) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Suhu: ");
  lcd.print(temperatureC, 1);
  lcd.print(" C");
  lcd.setCursor(0, 1);
  lcd.print(status);
}

// Menghubungkan ESP32 ke Wi-Fi.
void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Menghubungkan Wi-Fi ke SSID: ");
  Serial.println(WIFI_SSID);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    if (millis() - start > 20000) {
      Serial.println();
      Serial.println("Gagal terhubung ke Wi-Fi dalam 20 detik.");
      return;
    }
  }

  Serial.println();
  Serial.print("Terhubung ke Wi-Fi. IP: ");
  Serial.println(WiFi.localIP());
  updateWifiStatusLed();
}

// Membaca suhu dari MAX6675 Type-K.
float readTemperatureC() {
  uint16_t data = 0;

  digitalWrite(MAX6675_CS_PIN, LOW);
  delay(1);

  for (int i = 11; i >= 0; --i) {
    digitalWrite(MAX6675_SCK_PIN, HIGH);
    delayMicroseconds(1);
    data |= (digitalRead(MAX6675_SO_PIN) << i);
    digitalWrite(MAX6675_SCK_PIN, LOW);
    delayMicroseconds(1);
  }

  digitalWrite(MAX6675_SCK_PIN, HIGH);
  delayMicroseconds(1);
  digitalWrite(MAX6675_SCK_PIN, LOW);
  digitalWrite(MAX6675_CS_PIN, HIGH);

  if (data & 0x4) {
    return NAN;
  }

  data = data >> 3;
  return data * 0.25f;
}

bool testInternet() {
  WiFiClientSecure client;
  client.setInsecure();
  Serial.print("Cek koneksi internet... ");
  if (!client.connect("www.google.com", 443)) {
    Serial.println("Gagal");
    Serial.println("Internet tidak bisa diakses dari ESP");
    return false;
  }
  Serial.println("Berhasil");
  Serial.println("Internet bisa diakses dari ESP");
  client.stop();
  return true;
}

bool testNgrokConnection() {
  const char* host = "art-calamitean-milton.ngrok-free.dev";
  IPAddress ip;
  Serial.print("Resolving ngrok host... ");
  if (!WiFi.hostByName(host, ip)) {
    Serial.println("Gagal");
    Serial.println("DNS ngrok gagal, periksa koneksi atau server ngrok");
    return false;
  }
  Serial.print("OK, ngrok IP = ");
  Serial.println(ip);

  WiFiClient tcpClient;
  Serial.print("Mencoba koneksi TCP ke ngrok host... ");
  if (!tcpClient.connect(host, 443)) {
    Serial.println("Gagal");
    Serial.println("TCP ke nama host ngrok gagal, coba menggunakan IP langsung");
  } else {
    Serial.println("Berhasil");
    tcpClient.stop();
    return true;
  }

  Serial.print("Mencoba koneksi TCP ke ngrok IP... ");
  if (!tcpClient.connect(ip, 443)) {
    Serial.println("Gagal");
    Serial.println("TCP ke IP ngrok gagal, kemungkinan jaringan/hotspot memblokir port 443 ke ngrok");
    tcpClient.stop();
    return false;
  }
  Serial.println("Berhasil");
  tcpClient.stop();
  return true;
}

// Mengirim data suhu ke endpoint ingest menggunakan X-Device-Token.
bool sendTemperatureToServer(float temperatureC) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Tidak terhubung Wi-Fi, tidak mengirim data.");
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  Serial.print("Membuka HTTPS ke server API... ");
  if (!http.begin(client, API_HOST, 443, API_PATH, true)) {
    Serial.println("Gagal");
    Serial.println("HTTPClient gagal memulai koneksi HTTPS.");
    client.stop();
    return false;
  }
  Serial.println("Berhasil");

  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Token", DEVICE_SECRET);

  StaticJsonDocument<128> doc;
  doc["temp"] = temperatureC;

  String payload;
  serializeJson(doc, payload);

  int httpResponseCode = http.POST(payload);
  String responseBody = http.getString();
  bool success = (httpResponseCode >= 200 && httpResponseCode < 300);

  Serial.print("JSON payload: ");
  Serial.println(payload);
  Serial.print("Endpoint: ");
  Serial.println(API_URL);
  Serial.print("HTTP response code: ");
  Serial.println(httpResponseCode);
  Serial.print("HTTP response body: ");
  Serial.println(responseBody);

  if (success) {
    Serial.print("Data terkirim. Kode HTTP: ");
    Serial.println(httpResponseCode);
  } else {
    Serial.print("Gagal mengirim data. Kode HTTP: ");
    if (httpResponseCode > 0) {
      Serial.println(httpResponseCode);
    } else {
      Serial.println("Tidak ada respon HTTP");
    }
    Serial.print("HTTP error: ");
    Serial.println(http.errorToString(httpResponseCode));
  }

  http.end();
  return success;
}

// Fungsi setup: inisialisasi pin, LCD, sensor, dan koneksi Wi-Fi.
void setup() {
  Serial.begin(115200, SERIAL_8N1);
  while (!Serial) {
    delay(10);
  }
  delay(1000);
  Serial.println("=== Serial Monitor Aktif @ 115200 8N1 ===");

  pinMode(LED_KUNING_PIN, OUTPUT);
  pinMode(LED_MERAH_PIN, OUTPUT);
  pinMode(LED_HIJAU_PIN, OUTPUT);
  pinMode(LED_WIFI_PIN, OUTPUT);

  pinMode(MAX6675_SCK_PIN, OUTPUT);
  pinMode(MAX6675_CS_PIN, OUTPUT);
  pinMode(MAX6675_SO_PIN, INPUT);

  digitalWrite(MAX6675_CS_PIN, HIGH);

  Wire.begin(LCD_SDA_PIN, LCD_SCL_PIN);
  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("IoT Controller");
  lcd.setCursor(0, 1);
  lcd.print("Memulai...");

  connectWiFi();

  Serial.println("LED, LCD, dan sensor siap.");
}

// Fungsi loop: baca suhu, tampilkan di LCD, kirim ke server, dan tunjukkan status LED.
void loop() {
  static unsigned long lastSend = 0;
  const unsigned long sendIntervalMs = 30000;

  float temperatureC = readTemperatureC();
  const char* status = getTemperatureStatus(temperatureC);

  if (!isnan(temperatureC)) {
    displayTemperature(temperatureC, status);
    Serial.print("Suhu terukur: ");
    Serial.print(temperatureC);
    Serial.print(" C, status=");
    Serial.println(status);
  } else {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Sensor error");
    lcd.setCursor(0, 1);
    lcd.print("Periksa sensor");
    Serial.println("Sensor MAX6675 tidak terbaca.");
  }

  updateWifiStatusLed();
  updateLedStatus(temperatureC);

  if (millis() - lastSend >= sendIntervalMs) {
    lastSend = millis();

    if (!isnan(temperatureC)) {
      if (testInternet() && testNgrokConnection()) {
        bool uploaded = sendTemperatureToServer(temperatureC);
        if (uploaded) {
          Serial.print("Data berhasil dikirim ke server. status=");
          Serial.println(status);
        } else {
          Serial.print("Gagal mengirim data ke server. status=");
          Serial.println(status);
        }
      } else {
        Serial.println("Lewati pengiriman karena koneksi ngrok tidak tersedia.");
      }
    } else {
      Serial.println("Tidak ada pengiriman karena sensor error.");
    }
  }

  delay(1000);
}