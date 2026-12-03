
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <math.h>

// =====================================================
// 1. KONFIGURASI WIFI
// =====================================================

const char* WIFI_SSID = "Saniii";
const char* WIFI_PASSWORD = "nokomenk";

// =====================================================
// 2. KONFIGURASI SUPABASE
// =====================================================

// Ganti dengan URL project Supabase kamu
const char* SUPABASE_URL =
  "https://ksxtmlavpmzulvzuhltn.supabase.co";

// Gunakan Publishable Key / anon key lama
const char* SUPABASE_KEY =
  "sb_publishable_fkWtrvQDKPjno-fG5zgw5g_Fqfy9HPv";

// ID perangkat
const char* DEVICE_ID = "device01";

// =====================================================
// 3. KONFIGURASI PIN
// =====================================================

// DS18B20
#define ONE_WIRE_BUS 4

// Sensor pH 4502C
#define PH_PIN 34

// HC-SR04
#define TRIG_PIN 32
#define ECHO_PIN 33

// Relay 2 Channel
#define RELAY1_PIN 25
#define RELAY2_PIN 26

// Buzzer
#define BUZZER_PIN 18

// LCD I2C
#define SDA_PIN 21
#define SCL_PIN 22

// =====================================================
// 4. KONFIGURASI RELAY
// =====================================================

const bool RELAY_ACTIVE_LOW = true;

// =====================================================
// 5. KALIBRASI KETINGGIAN AIR
// =====================================================

const float EMPTY_DISTANCE_CM = 30.0;
const float FULL_DISTANCE_CM = 5.0;

// =====================================================
// 6. KALIBRASI SENSOR pH
// =====================================================

const float PH4_VOLTAGE = 2.50;
const float PH7_VOLTAGE = 2.05;

// Sesuaikan berdasarkan kalibrasi aktual.

// =====================================================
// 7. INTERVAL DAN KEAMANAN
// =====================================================

// Maksimal pompa menyala 2 menit
const unsigned long MAX_PUMP_RUNTIME = 120000UL;

// Kirim data sensor setiap 5 detik
const unsigned long TELEMETRY_INTERVAL = 5000UL;

// Periksa perintah pompa setiap 1 detik
const unsigned long CONTROL_INTERVAL = 1000UL;

// Update LCD setiap 2 detik
const unsigned long LCD_INTERVAL = 2000UL;

// Reconnect WiFi setiap 10 detik
const unsigned long WIFI_RECONNECT_INTERVAL = 10000UL;

// Timeout HTTP
const uint16_t HTTP_TIMEOUT = 5000;

// =====================================================
// 8. INISIALISASI KOMPONEN
// =====================================================

OneWire oneWire(ONE_WIRE_BUS);

DallasTemperature ds18b20(&oneWire);

LiquidCrystal_I2C lcd(0x27, 16, 2);

// =====================================================
// 9. VARIABEL GLOBAL
// =====================================================

// Data sensor
float temperature = NAN;
float phVoltage = NAN;
float phValue = NAN;

float distanceCm = NAN;
float waterLevelPercent = NAN;

// Status aktual relay
bool relay1Status = false;
bool relay2Status = false;

// Waktu pompa mulai menyala
unsigned long pump1StartedAt = 0;
unsigned long pump2StartedAt = 0;

// Timer sistem
unsigned long lastTelemetryAt = 0;
unsigned long lastControlAt = 0;
unsigned long lastLCDAt = 0;
unsigned long lastWiFiAttempt = 0;

// Halaman LCD
int lcdPage = 0;

// Status terakhir yang dilaporkan ke Supabase
bool lastReportedRelay1 = false;
bool lastReportedRelay2 = false;
bool pumpStatusInitialized = false;

// =====================================================
// 10. FUNGSI HTTP SUPABASE
// =====================================================

// Membuat URL REST API
String getSupabaseURL(String endpoint) {

  return String(SUPABASE_URL) +
         "/rest/v1/" + endpoint;
}

// Menambahkan header HTTP
void addSupabaseHeaders(HTTPClient &http) {

  http.addHeader("apikey", SUPABASE_KEY);

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "Accept",
    "application/json"
  );
}

// =====================================================
// 11. KIRIM DATA SENSOR KE SUPABASE
// =====================================================

void publishTelemetry() {

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi terputus, data tidak dikirim");
    return;
  }

  WiFiClientSecure client;

  // Untuk pengujian prototipe.
  // Produksi sebaiknya menggunakan CA Certificate.
  client.setInsecure();

  HTTPClient http;

  String url = getSupabaseURL("sensor_data");

  if (!http.begin(client, url)) {
    Serial.println("Gagal memulai koneksi HTTP");
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);

  addSupabaseHeaders(http);

  http.addHeader(
    "Prefer",
    "return=minimal"
  );

  // Membuat JSON
  JsonDocument doc;

  doc["device_id"] = DEVICE_ID;

  if (isnan(temperature)) {
    doc["temperature"] = nullptr;
  } else {
    doc["temperature"] = temperature;
  }

  if (isnan(phValue)) {
    doc["ph"] = nullptr;
  } else {
    doc["ph"] = phValue;
  }

  if (isnan(phVoltage)) {
    doc["ph_voltage"] = nullptr;
  } else {
    doc["ph_voltage"] = phVoltage;
  }

  if (isnan(distanceCm)) {
    doc["distance_cm"] = nullptr;
  } else {
    doc["distance_cm"] = distanceCm;
  }

  if (isnan(waterLevelPercent)) {
    doc["water_level_percent"] = nullptr;
  } else {
    doc["water_level_percent"] =
      waterLevelPercent;
  }

  doc["relay1"] = relay1Status;
  doc["relay2"] = relay2Status;

  String payload;

  serializeJson(doc, payload);

  Serial.println();
  Serial.println("Mengirim data ke Supabase...");

  int httpCode = http.POST(payload);

  if (httpCode >= 200 && httpCode < 300) {

    Serial.println("SUPABASE: DATA BERHASIL");

    Serial.println(payload);

  } else {

    Serial.print("SUPABASE ERROR: ");
    Serial.println(httpCode);

    if (httpCode > 0) {
      Serial.println(http.getString());
    }
  }

  http.end();
}

// =====================================================
// 12. MEMBACA PERINTAH POMPA DARI SUPABASE
// =====================================================

void pollPumpCommands() {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;

  client.setInsecure();

  HTTPClient http;

  String endpoint =
    "pump_control?device_id=eq." +
    String(DEVICE_ID) +
    "&select=relay1_command,relay2_command";

  String url = getSupabaseURL(endpoint);

  if (!http.begin(client, url)) {
    Serial.println("Gagal memulai HTTP kontrol");
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);

  addSupabaseHeaders(http);

  int httpCode = http.GET();

  if (httpCode == 200) {

    String response = http.getString();

    JsonDocument doc;

    DeserializationError error =
      deserializeJson(doc, response);

    if (error) {

      Serial.print("JSON ERROR: ");
      Serial.println(error.c_str());

      http.end();
      return;
    }

    JsonArray rows = doc.as<JsonArray>();

    if (rows.size() > 0) {

      bool command1 =
        rows[0]["relay1_command"].as<bool>();

      bool command2 =
        rows[0]["relay2_command"].as<bool>();

      Serial.println();
      Serial.println("======= PUMP COMMAND =======");

      Serial.print("Relay 1 Command: ");
      Serial.println(command1 ? "ON" : "OFF");

      Serial.print("Relay 2 Command: ");
      Serial.println(command2 ? "ON" : "OFF");

      // Kedua pompa tidak boleh ON bersamaan
      if (command1 && command2) {

        Serial.println("PERINGATAN: KONFLIK POMPA");

        allPumpOff();

        setPumpCommandsInSupabase(
          false,
          false
        );

      } else {

        // Kontrol pompa penguras
        if (command1) {
          relay1On();
        } else {
          relay1Off();
        }

        // Kontrol pompa pengisi
        if (command2) {
          relay2On();
        } else {
          relay2Off();
        }
      }

      Serial.println("============================");
    }

  } else {

    Serial.print("GAGAL MEMBACA COMMAND: ");
    Serial.println(httpCode);

    if (httpCode > 0) {
      Serial.println(http.getString());
    }
  }

  http.end();
}

// =====================================================
// 13. UPDATE PERINTAH POMPA DI SUPABASE
// =====================================================

void setPumpCommandsInSupabase(
  bool command1,
  bool command2
) {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;

  client.setInsecure();

  HTTPClient http;

  String endpoint =
    "pump_control?device_id=eq." +
    String(DEVICE_ID);

  String url = getSupabaseURL(endpoint);

  if (!http.begin(client, url)) {
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);

  addSupabaseHeaders(http);

  http.addHeader("Prefer", "return=minimal");

  JsonDocument doc;

  doc["relay1_command"] = command1;
  doc["relay2_command"] = command2;

  doc["updated_at"] = "now()";

  String payload;

  serializeJson(doc, payload);

  int httpCode = http.PATCH(payload);

  if (httpCode >= 200 && httpCode < 300) {
    Serial.println("COMMAND SUPABASE UPDATED");
  } else {
    Serial.print("UPDATE COMMAND ERROR: ");
    Serial.println(httpCode);
  }

  http.end();
}

// =====================================================
// 14. UPDATE STATUS AKTUAL RELAY KE SUPABASE
// =====================================================

void updatePumpStatusToSupabase(bool force = false) {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  if (!force &&
      pumpStatusInitialized &&
      lastReportedRelay1 == relay1Status &&
      lastReportedRelay2 == relay2Status) {

    return;
  }

  WiFiClientSecure client;

  client.setInsecure();

  HTTPClient http;

  String endpoint =
    "pump_control?device_id=eq." +
    String(DEVICE_ID);

  String url = getSupabaseURL(endpoint);

  if (!http.begin(client, url)) {
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);

  addSupabaseHeaders(http);

  http.addHeader("Prefer", "return=minimal");

  JsonDocument doc;

  doc["relay1_status"] = relay1Status;
  doc["relay2_status"] = relay2Status;

  String payload;

  serializeJson(doc, payload);

  int httpCode = http.PATCH(payload);

  if (httpCode >= 200 && httpCode < 300) {

    lastReportedRelay1 = relay1Status;
    lastReportedRelay2 = relay2Status;

    pumpStatusInitialized = true;

    Serial.println("STATUS POMPA UPDATED");

  } else {

    Serial.print("PUMP STATUS ERROR: ");
    Serial.println(httpCode);
  }

  http.end();
}

// =====================================================
// 15. FUNGSI RELAY
// =====================================================

void controlRelay(int pin, bool state) {

  if (RELAY_ACTIVE_LOW) {

    digitalWrite(pin, state ? LOW : HIGH);

  } else {

    digitalWrite(pin, state ? HIGH : LOW);
  }
}

// =====================================================
// 16. SEMUA POMPA OFF
// =====================================================

void allPumpOff() {

  relay1Status = false;
  relay2Status = false;

  controlRelay(RELAY1_PIN, false);
  controlRelay(RELAY2_PIN, false);

  Serial.println("SEMUA POMPA OFF");
}

// =====================================================
// 17. POMPA PENGURAS
// =====================================================

void relay1On() {

  // Interlock
  if (relay2Status) {

    Serial.println("RELAY 2 MASIH ON!");

    return;
  }

  if (!relay1Status) {

    relay1Status = true;

    pump1StartedAt = millis();

    controlRelay(RELAY1_PIN, true);

    beep();
  }

  Serial.println("POMPA PENGURAS ON");
}

void relay1Off() {

  relay1Status = false;

  controlRelay(RELAY1_PIN, false);

  Serial.println("POMPA PENGURAS OFF");
}

// =====================================================
// 18. POMPA PENGISI
// =====================================================

void relay2On() {

  // Interlock
  if (relay1Status) {

    Serial.println("RELAY 1 MASIH ON!");

    return;
  }

  if (!relay2Status) {

    relay2Status = true;

    pump2StartedAt = millis();

    controlRelay(RELAY2_PIN, true);

    beep();
  }

  Serial.println("POMPA PENGISI ON");
}

void relay2Off() {

  relay2Status = false;

  controlRelay(RELAY2_PIN, false);

  Serial.println("POMPA PENGISI OFF");
}

// =====================================================
// 19. BUZZER
// =====================================================

void beep() {

  digitalWrite(BUZZER_PIN, HIGH);

  delay(100);

  digitalWrite(BUZZER_PIN, LOW);
}

// =====================================================
// 20. MEMBACA SUHU DS18B20
// =====================================================

void readTemperature() {

  ds18b20.requestTemperatures();

  float value =
    ds18b20.getTempCByIndex(0);

  if (value == DEVICE_DISCONNECTED_C ||
      value < -55 || value > 125) {

    temperature = NAN;

    Serial.println("ERROR DS18B20");

  } else {

    temperature = value;
  }
}

// =====================================================
// 21. MEMBACA SENSOR pH 4502C
// =====================================================

void readPH() {

  const int samples = 20;

  uint32_t totalADC = 0;

  for (int i = 0; i < samples; i++) {

    totalADC += analogRead(PH_PIN);

    delay(5);
  }

  float raw =
    totalADC / (float)samples;

  phVoltage =
    raw * (3.3 / 4095.0);

  float slope =
    (7.0 - 4.0) /
    (PH7_VOLTAGE - PH4_VOLTAGE);

  float result =
    4.0 +
    (phVoltage - PH4_VOLTAGE) * slope;

  if (result >= 0 && result <= 14) {

    phValue = result;

  } else {

    phValue = NAN;
  }
}

// =====================================================
// 22. MEMBACA SENSOR HC-SR04
// =====================================================

float readDistanceCm() {

  digitalWrite(TRIG_PIN, LOW);

  delayMicroseconds(2);

  digitalWrite(TRIG_PIN, HIGH);

  delayMicroseconds(10);

  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration =
    pulseIn(ECHO_PIN, HIGH, 30000UL);

  if (duration == 0) {
    return NAN;
  }

  float distance =
    duration * 0.0343 / 2.0;

  if (distance < 2 || distance > 400) {
    return NAN;
  }

  return distance;
}

// =====================================================
// 23. MENGHITUNG KETINGGIAN AIR
// =====================================================

void readWaterLevel() {

  distanceCm = readDistanceCm();

  if (isnan(distanceCm)) {

    waterLevelPercent = NAN;

    return;
  }

  float percentage =
    ((EMPTY_DISTANCE_CM - distanceCm) /
    (EMPTY_DISTANCE_CM - FULL_DISTANCE_CM))
    * 100.0;

  waterLevelPercent = constrain(
    percentage,
    0.0,
    100.0
  );
}

// =====================================================
// 24. MEMBACA SELURUH SENSOR
// =====================================================

void readAllSensors() {

  readTemperature();

  readPH();

  readWaterLevel();
}

// =====================================================
// 25. KEAMANAN POMPA
// =====================================================

void checkPumpSafety() {

  unsigned long now = millis();

  if (relay1Status &&
      now - pump1StartedAt >= MAX_PUMP_RUNTIME) {

    Serial.println("SAFETY: POMPA 1 TIMEOUT");

    relay1Off();

    setPumpCommandsInSupabase(
      false,
      false
    );
  }

  if (relay2Status &&
      now - pump2StartedAt >= MAX_PUMP_RUNTIME) {

    Serial.println("SAFETY: POMPA 2 TIMEOUT");

    relay2Off();

    setPumpCommandsInSupabase(
      false,
      false
    );
  }
}

// =====================================================
// 26. INDIKATOR WIFI LCD
// =====================================================

void updateWiFiIndicator() {

  lcd.setCursor(13, 1);

  if (WiFi.status() == WL_CONNECTED) {

    lcd.print("W+");

  } else {

    lcd.print("W-");
  }
}

// =====================================================
// 27. LCD MONITORING
// =====================================================

void updateLCD() {

  lcd.clear();

  if (lcdPage == 0) {

    // HALAMAN SUHU DAN pH

    lcd.setCursor(0, 0);

    lcd.print("Suhu: ");

    if (isnan(temperature)) {

      lcd.print("--");

    } else {

      lcd.print(temperature, 1);
    }

    lcd.print((char)223);
    lcd.print("C");

    lcd.setCursor(0, 1);

    lcd.print("pH: ");

    if (isnan(phValue)) {

      lcd.print("--");

    } else {

      lcd.print(phValue, 2);
    }

  } else {

    // HALAMAN POMPA DAN AIR

    lcd.setCursor(0, 0);

    lcd.print("R1:");

    lcd.print(relay1Status ? "ON " : "OFF");

    lcd.print(" R2:");

    lcd.print(relay2Status ? "ON" : "OFF");

    lcd.setCursor(0, 1);

    lcd.print("Air: ");

    if (isnan(waterLevelPercent)) {

      lcd.print("--");

    } else {

      lcd.print((int)waterLevelPercent);

      lcd.print("%");
    }
  }

  // STATUS WIFI
  updateWiFiIndicator();
}

// =====================================================
// 28. SERIAL MONITOR
// =====================================================

void printSensorData() {

  Serial.println();

  Serial.println("======= FISHCARE DATA =======");

  // WIFI

  Serial.print("WiFi: ");

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println("CONNECTED");

    Serial.print("IP Address: ");

    Serial.println(WiFi.localIP());

    Serial.print("RSSI: ");

    Serial.print(WiFi.RSSI());

    Serial.println(" dBm");

  } else {

    Serial.println("DISCONNECTED");
  }

  // SUPABASE

  Serial.println("Backend: SUPABASE REST API");

  // SUHU

  Serial.print("Suhu: ");

  if (isnan(temperature)) {

    Serial.println("ERROR");

  } else {

    Serial.print(temperature);

    Serial.println(" C");
  }

  // pH

  Serial.print("pH: ");

  if (isnan(phValue)) {

    Serial.println("ERROR");

  } else {

    Serial.println(phValue);
  }

  // TEGANGAN pH

  Serial.print("Tegangan pH: ");

  Serial.print(phVoltage);

  Serial.println(" V");

  // JARAK

  Serial.print("Jarak: ");

  if (isnan(distanceCm)) {

    Serial.println("ERROR");

  } else {

    Serial.print(distanceCm);

    Serial.println(" cm");
  }

  // AIR

  Serial.print("Ketinggian Air: ");

  if (isnan(waterLevelPercent)) {

    Serial.println("ERROR");

  } else {

    Serial.print(waterLevelPercent);

    Serial.println("%");
  }

  // RELAY

  Serial.print("Relay 1: ");

  Serial.println(relay1Status ? "ON" : "OFF");

  Serial.print("Relay 2: ");

  Serial.println(relay2Status ? "ON" : "OFF");

  Serial.println("=============================");
}

// =====================================================
// 29. SERIAL COMMAND
// =====================================================

void readSerialCommand() {

  if (!Serial.available()) {
    return;
  }

  String command =
    Serial.readStringUntil('\n');

  command.trim();

  command.toUpperCase();

  if (command == "1ON") {

    relay1On();

  } else if (command == "1OFF") {

    relay1Off();

  } else if (command == "2ON") {

    relay2On();

  } else if (command == "2OFF") {

    relay2Off();

  } else if (command == "ALLOFF") {

    allPumpOff();

    setPumpCommandsInSupabase(
      false,
      false
    );

  } else if (command == "STATUS") {

    printSensorData();

  } else {

    Serial.println("PERINTAH TIDAK DIKENAL");
  }
}

// =====================================================
// 30. KONEKSI WIFI
// =====================================================

void maintainWiFi() {

  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  if (millis() - lastWiFiAttempt >=
      WIFI_RECONNECT_INTERVAL) {

    lastWiFiAttempt = millis();

    Serial.println("Menghubungkan WiFi...");

    WiFi.disconnect();

    WiFi.begin(
      WIFI_SSID,
      WIFI_PASSWORD
    );
  }
}

// =====================================================
// 31. SETUP
// =====================================================

void setup() {

  Serial.begin(115200);

  Serial.setTimeout(50);

  // RELAY

  pinMode(RELAY1_PIN, OUTPUT);

  pinMode(RELAY2_PIN, OUTPUT);

  controlRelay(RELAY1_PIN, false);

  controlRelay(RELAY2_PIN, false);

  relay1Status = false;

  relay2Status = false;

  // BUZZER

  pinMode(BUZZER_PIN, OUTPUT);

  digitalWrite(BUZZER_PIN, LOW);

  // HC-SR04

  pinMode(TRIG_PIN, OUTPUT);

  pinMode(ECHO_PIN, INPUT);

  digitalWrite(TRIG_PIN, LOW);

  // ADC

  analogReadResolution(12);

  analogSetPinAttenuation(
    PH_PIN,
    ADC_11db
  );

  // DS18B20

  ds18b20.begin();

  ds18b20.setResolution(10);

  // LCD

  Wire.begin(SDA_PIN, SCL_PIN);

  lcd.init();

  lcd.backlight();

  lcd.setCursor(0, 0);

  lcd.print("FISHCARE SYSTEM");

  lcd.setCursor(0, 1);

  lcd.print("Initializing...");

  // WIFI

  WiFi.mode(WIFI_STA);

  WiFi.setAutoReconnect(true);

  WiFi.begin(
    WIFI_SSID,
    WIFI_PASSWORD
  );

  lastWiFiAttempt = millis();

  Serial.println();

  Serial.println("================================");

  Serial.println("       FISHCARE SYSTEM");

  Serial.println("================================");

  Serial.println("Device ID: device01");

  Serial.println("Backend: Supabase");

  Serial.println("Protocol: HTTP REST API");

  Serial.println("WiFi: Saniii");

  Serial.println("Relay 1: GPIO25");

  Serial.println("Relay 2: GPIO26");

  Serial.println("Telemetry: 5 Seconds");

  Serial.println("Control: 1 Second");

  Serial.println("System Ready!");

  delay(1500);

  lcd.clear();
}

// =====================================================
// 32. LOOP UTAMA
// =====================================================

void loop() {

  unsigned long now = millis();

  // --------------------------------
  // 1. WIFI RECONNECT
  // --------------------------------

  maintainWiFi();

  // --------------------------------
  // 2. SERIAL COMMAND
  // --------------------------------

  readSerialCommand();

  // --------------------------------
  // 3. KEAMANAN POMPA
  // --------------------------------

  checkPumpSafety();

  // --------------------------------
  // 4. MONITORING SENSOR
  // --------------------------------

  if (now - lastTelemetryAt >=
      TELEMETRY_INTERVAL) {

    lastTelemetryAt = now;

    readAllSensors();

    printSensorData();

    if (WiFi.status() == WL_CONNECTED) {

      publishTelemetry();
    }
  }

  // --------------------------------
  // 5. KONTROL POMPA DARI SUPABASE
  // --------------------------------

  if (now - lastControlAt >=
      CONTROL_INTERVAL) {

    lastControlAt = now;

    if (WiFi.status() == WL_CONNECTED) {

      pollPumpCommands();

      updatePumpStatusToSupabase();
    }
  }

  // --------------------------------
  // 6. UPDATE LCD
  // --------------------------------

  if (now - lastLCDAt >= LCD_INTERVAL) {

    lastLCDAt = now;

    updateLCD();

    lcdPage++;

    if (lcdPage > 1) {

      lcdPage = 0;
    }
  }
}
