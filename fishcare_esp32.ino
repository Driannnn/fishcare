#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <math.h>

// =====================================================
// 1. KONFIGURASI WIFI
// =====================================================

const char* WIFI_SSID = "Saniii";
const char* WIFI_PASSWORD = "nokomenk";

// =====================================================
// 2. KONFIGURASI SUPABASE
// =====================================================

const char* SUPABASE_URL =
  "https://ksxtmlavpmzulvzuhltn.supabase.co";

const char* SUPABASE_KEY =
  "sb_publishable_fkWtrvQDKPjno-fG5zgw5g_Fqfy9HPv";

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

// Buzzer (active buzzer, bunyi saat suhu/pH di luar batas normal)
#define BUZZER_PIN 18

// LCD I2C
#define SDA_PIN 21
#define SCL_PIN 22

// =====================================================
// 4. KONFIGURASI RELAY
// =====================================================

const bool RELAY_ACTIVE_LOW = true;

// Buzzer aktif HIGH (kebanyakan modul buzzer biasa). Ubah ke true jika modulmu active-low.
const bool BUZZER_ACTIVE_LOW = false;

// false = buzzer AKTIF (active, bunyi hanya dengan diberi tegangan)
// true  = buzzer PASIF (passive, butuh sinyal bergetar; kalau cuma "tek" saat diberi tegangan, ini jenisnya)
const bool BUZZER_PASSIVE = false;

// =====================================================
// 5. KALIBRASI KETINGGIAN AIR (JARAK TOTAL 20 CM)
// =====================================================

// Jarak dari sensor HC-SR04 ke dasar akuarium saat air kosong (0%)
const float EMPTY_DISTANCE_CM = 20.0;

// Jarak dari sensor HC-SR04 ke permukaan air saat penuh (100%)
const float FULL_DISTANCE_CM = 4.0;

// =====================================================
// 6. KALIBRASI SENSOR pH (AUTO-NOL + 2 TITIK)
// =====================================================

// Rumus: pH = ph1 + (V - v1) * phSlope
// v1/ph1 : titik 1 (otomatis diisi saat menyala: cairan normal = pH 7.00)
// phSlope: kemiringan, diatur lewat KAL2 (disimpan permanen)
float v1      = 2.200;
float ph1     = 7.00;
float phSlope = -5.70;       // pH per Volt (harus NEGATIF untuk 4502C)

const float SLOPE_MIN_ABS   = 3.0;
const float SLOPE_MAX_ABS   = 10.0;
const float ADC_MIN_V       = 0.15;
const float ADC_MAX_V       = 3.05;
const float SETTLE_RANGE_V  = 0.008;   // stabil jika selisih bacaan < 8 mV
const float SMOOTH_ALPHA    = 0.30;    // 0..1, makin kecil makin halus

// Auto-nol saat menyala
bool autoZeroDone = false;
unsigned long autoStartMs = 0;
const int ZERO_WIN = 10;                          // jumlah bacaan berurutan yang dicek
const unsigned long ZERO_TIMEOUT_MS = 180000UL;   // 3 menit, lalu dikunci apa adanya
float zeroWin[ZERO_WIN];
int zeroCount = 0;
int zeroIdx = 0;

float phSmooth = NAN;
float phRaw = NAN;

Preferences prefs;

// =====================================================
// 7. BATAS NORMAL PARAMETER AIR
// =====================================================

const float TEMP_MIN = 25.0;
const float TEMP_MAX = 30.0;

const float PH_MIN = 6.5;
const float PH_MAX = 8.0;

// Hysteresis: alarm baru berhenti jika nilai sudah kembali masuk batas dengan margin ini
// (supaya buzzer tidak nyala-mati terus saat nilai tepat di batas)
const float TEMP_HYST = 0.2;
const float PH_HYST = 0.1;

// Pola bunyi buzzer saat alarm
const unsigned long BEEP_ON_MS = 300;
const unsigned long BEEP_OFF_MS = 700;

// =====================================================
// 8. INTERVAL DAN KEAMANAN
// =====================================================

const unsigned long MAX_PUMP_RUNTIME = 120000UL;
const unsigned long TELEMETRY_INTERVAL = 5000UL;
const unsigned long CONTROL_INTERVAL = 1000UL;
const unsigned long LCD_INTERVAL = 2000UL;
const unsigned long PH_INTERVAL = 1000UL;
const unsigned long WIFI_RECONNECT_INTERVAL = 10000UL;
const uint16_t HTTP_TIMEOUT = 5000;
const unsigned long BUZZER_POLL_INTERVAL = 2000UL;   // cek tombol mute dari website

// =====================================================
// 9. INISIALISASI KOMPONEN
// =====================================================

OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature ds18b20(&oneWire);
LiquidCrystal_I2C lcd(0x27, 16, 2);

// =====================================================
// 10. VARIABEL GLOBAL
// =====================================================

float temperature = NAN;
float phVoltage = NAN;
float phValue = NAN;

float distanceCm = NAN;
float waterLevelPercent = NAN;

bool relay1Status = false;
bool relay2Status = false;

unsigned long pump1StartedAt = 0;
unsigned long pump2StartedAt = 0;

unsigned long lastTelemetryAt = 0;
unsigned long lastControlAt = 0;
unsigned long lastLCDAt = 0;
unsigned long lastPHAt = 0;
unsigned long lastWiFiAttempt = 0;

int lcdPage = 0;

// Status alarm: -1 = di bawah batas, 0 = normal, 1 = di atas batas
volatile int tempStatus = 0;
volatile int phStatus = 0;
volatile bool buzzerMuted = false;   // MUTE: diam sampai kondisi kembali normal

unsigned long lastBuzzerPollAt = 0;
int lastReportedTempStatus = 99;
int lastReportedPhStatus = 99;
bool lastReportedMuted = false;
bool buzzerStatusInitialized = false;

bool lastReportedRelay1 = false;
bool lastReportedRelay2 = false;
bool pumpStatusInitialized = false;

// =====================================================
// 11. FUNGSI HTTP SUPABASE
// =====================================================

String getSupabaseURL(String endpoint) {
  return String(SUPABASE_URL) + "/rest/v1/" + endpoint;
}

void addSupabaseHeaders(HTTPClient &http) {
  http.addHeader("apikey", SUPABASE_KEY);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Accept", "application/json");
}

// =====================================================
// 12. KIRIM DATA SENSOR KE SUPABASE
// =====================================================

void publishTelemetry() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi terputus, data tidak dikirim");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = getSupabaseURL("sensor_data");

  if (!http.begin(client, url)) {
    Serial.println("Gagal memulai koneksi HTTP");
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);
  addSupabaseHeaders(http);
  http.addHeader("Prefer", "return=minimal");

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
    doc["water_level_percent"] = waterLevelPercent;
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
// 13. MEMBACA PERINTAH POMPA DARI SUPABASE
// =====================================================

void pollPumpCommands() {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String endpoint = "pump_control?device_id=eq." + String(DEVICE_ID) + "&select=relay1_command,relay2_command";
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
    DeserializationError error = deserializeJson(doc, response);

    if (error) {
      Serial.print("JSON ERROR: ");
      Serial.println(error.c_str());
      http.end();
      return;
    }

    JsonArray rows = doc.as<JsonArray>();

    if (rows.size() > 0) {
      bool command1 = rows[0]["relay1_command"].as<bool>();
      bool command2 = rows[0]["relay2_command"].as<bool>();

      Serial.println();
      Serial.println("======= PUMP COMMAND =======");
      Serial.print("Relay 1 Command: ");
      Serial.println(command1 ? "ON" : "OFF");
      Serial.print("Relay 2 Command: ");
      Serial.println(command2 ? "ON" : "OFF");

      if (command1 && command2) {
        Serial.println("PERINGATAN: KONFLIK POMPA");
        allPumpOff();
        setPumpCommandsInSupabase(false, false);
      } else {
        if (command1) {
          relay1On();
        } else {
          relay1Off();
        }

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
// 14. UPDATE PERINTAH POMPA DI SUPABASE
// =====================================================

void setPumpCommandsInSupabase(bool command1, bool command2) {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String endpoint = "pump_control?device_id=eq." + String(DEVICE_ID);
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
// 15. UPDATE STATUS AKTUAL RELAY KE SUPABASE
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
  String endpoint = "pump_control?device_id=eq." + String(DEVICE_ID);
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
// 15B. KONTROL BUZZER DARI WEBSITE (SUPABASE: tabel buzzer_control)
// =====================================================

bool isAlarmActive() {
  return (tempStatus != 0 || phStatus != 0);
}

// Tulis mute_command ke Supabase (dipakai untuk mereset tombol setelah alarm selesai)
void setBuzzerMuteInSupabase(bool mute) {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = getSupabaseURL("buzzer_control?device_id=eq." + String(DEVICE_ID));

  if (!http.begin(client, url)) {
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);
  addSupabaseHeaders(http);
  http.addHeader("Prefer", "return=minimal");

  JsonDocument doc;
  doc["mute_command"] = mute;

  String payload;
  serializeJson(doc, payload);

  int httpCode = http.PATCH(payload);

  if (httpCode >= 200 && httpCode < 300) {
    Serial.println(mute ? "BUZZER MUTE_COMMAND = TRUE" : "BUZZER MUTE_COMMAND = FALSE");
  } else {
    Serial.print("BUZZER COMMAND ERROR: ");
    Serial.println(httpCode);
  }

  http.end();
}

// Kirim status alarm ke website (hanya jika berubah)
void updateBuzzerStatusToSupabase(bool force = false) {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  int t = tempStatus;
  int p = phStatus;
  bool m = buzzerMuted;

  if (!force &&
      buzzerStatusInitialized &&
      lastReportedTempStatus == t &&
      lastReportedPhStatus == p &&
      lastReportedMuted == m) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = getSupabaseURL("buzzer_control?device_id=eq." + String(DEVICE_ID));

  if (!http.begin(client, url)) {
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);
  addSupabaseHeaders(http);
  http.addHeader("Prefer", "return=minimal");

  JsonDocument doc;
  doc["alarm_active"] = (t != 0 || p != 0);
  doc["temp_status"] = t;
  doc["ph_status"] = p;
  doc["buzzer_muted"] = m;

  String payload;
  serializeJson(doc, payload);

  int httpCode = http.PATCH(payload);

  if (httpCode >= 200 && httpCode < 300) {
    lastReportedTempStatus = t;
    lastReportedPhStatus = p;
    lastReportedMuted = m;
    buzzerStatusInitialized = true;
    Serial.println("STATUS BUZZER UPDATED");
  } else {
    Serial.print("BUZZER STATUS ERROR: ");
    Serial.println(httpCode);
  }

  http.end();
}

// Baca tombol mute dari website
void pollBuzzerCommand() {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = getSupabaseURL("buzzer_control?device_id=eq." + String(DEVICE_ID) + "&select=mute_command");

  if (!http.begin(client, url)) {
    return;
  }

  http.setTimeout(HTTP_TIMEOUT);
  addSupabaseHeaders(http);

  int httpCode = http.GET();

  if (httpCode == 200) {
    String response = http.getString();
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, response);

    if (!error) {
      JsonArray rows = doc.as<JsonArray>();
      if (rows.size() > 0) {
        bool muteCommand = rows[0]["mute_command"].as<bool>();

        if (!isAlarmActive()) {
          // Tidak ada alarm: mute tidak berlaku, reset tombol di website
          buzzerMuted = false;
          if (muteCommand) {
            http.end();
            setBuzzerMuteInSupabase(false);
            return;
          }
        } else {
          if (muteCommand != buzzerMuted) {
            Serial.println(muteCommand ? "WEBSITE: BUZZER DIMATIKAN" : "WEBSITE: BUZZER DIAKTIFKAN LAGI");
          }
          buzzerMuted = muteCommand;
        }
      }
    }
  } else {
    Serial.print("GAGAL MEMBACA COMMAND BUZZER: ");
    Serial.println(httpCode);
    if (httpCode > 0) {
      Serial.println(http.getString());
    }
  }

  http.end();
}

// =====================================================
// 16. FUNGSI RELAY
// =====================================================

void controlRelay(int pin, bool state) {
  if (RELAY_ACTIVE_LOW) {
    digitalWrite(pin, state ? LOW : HIGH);
  } else {
    digitalWrite(pin, state ? HIGH : LOW);
  }
}

// =====================================================
// 17. SEMUA POMPA OFF
// =====================================================

void allPumpOff() {
  relay1Status = false;
  relay2Status = false;
  controlRelay(RELAY1_PIN, false);
  controlRelay(RELAY2_PIN, false);
  Serial.println("SEMUA POMPA OFF");
}

// =====================================================
// 18. POMPA PENGURAS (RELAY 1)
// =====================================================

void relay1On() {
  if (relay2Status) {
    Serial.println("RELAY 2 MASIH ON!");
    return;
  }

  if (!relay1Status) {
    relay1Status = true;
    pump1StartedAt = millis();
    controlRelay(RELAY1_PIN, true);
  }

  Serial.println("POMPA PENGURAS ON");
}

void relay1Off() {
  relay1Status = false;
  controlRelay(RELAY1_PIN, false);
  Serial.println("POMPA PENGURAS OFF");
}

// =====================================================
// 19. POMPA PENGISI (RELAY 2)
// =====================================================

void relay2On() {
  if (relay1Status) {
    Serial.println("RELAY 1 MASIH ON!");
    return;
  }

  if (!relay2Status) {
    relay2Status = true;
    pump2StartedAt = millis();
    controlRelay(RELAY2_PIN, true);
  }

  Serial.println("POMPA PENGISI ON");
}

void relay2Off() {
  relay2Status = false;
  controlRelay(RELAY2_PIN, false);
  Serial.println("POMPA PENGISI OFF");
}

// =====================================================
// 20. CEK STATUS NORMAL SUHU & pH
// =====================================================

bool isTemperatureAbnormal() {
  return tempStatus != 0;
}

bool isPHAbnormal() {
  return phStatus != 0;
}

// Hitung status alarm (dengan hysteresis). Nilai NAN = tidak ada alarm.
void updateAlarmState() {
  if (isnan(temperature)) {
    tempStatus = 0;
  } else if (temperature > TEMP_MAX) {
    tempStatus = 1;
  } else if (temperature < TEMP_MIN) {
    tempStatus = -1;
  } else if (tempStatus == 1 && temperature > TEMP_MAX - TEMP_HYST) {
    // masih dalam zona hysteresis, tahan status
  } else if (tempStatus == -1 && temperature < TEMP_MIN + TEMP_HYST) {
    // masih dalam zona hysteresis, tahan status
  } else {
    tempStatus = 0;
  }

  if (isnan(phValue)) {
    phStatus = 0;
  } else if (phValue > PH_MAX) {
    phStatus = 1;
  } else if (phValue < PH_MIN) {
    phStatus = -1;
  } else if (phStatus == 1 && phValue > PH_MAX - PH_HYST) {
    // tahan
  } else if (phStatus == -1 && phValue < PH_MIN + PH_HYST) {
    // tahan
  } else {
    phStatus = 0;
  }
}

// =====================================================
// 20B. BUZZER
// =====================================================

void setBuzzer(bool on) {
  if (BUZZER_ACTIVE_LOW) {
    digitalWrite(BUZZER_PIN, on ? LOW : HIGH);
  } else {
    digitalWrite(BUZZER_PIN, on ? HIGH : LOW);
  }
}

// Bunyi selama ms milidetik (mendukung buzzer aktif maupun pasif)
void beepFor(unsigned long ms) {
  if (BUZZER_PASSIVE) {
    unsigned long start = millis();
    while (millis() - start < ms) {   // gelombang kotak ~2 kHz
      setBuzzer(true);
      delayMicroseconds(250);
      setBuzzer(false);
      delayMicroseconds(250);
    }
  } else {
    setBuzzer(true);
    vTaskDelay(pdMS_TO_TICKS(ms));
    setBuzzer(false);
  }
}

// Berjalan di task terpisah supaya pola bunyi tidak terganggu proses HTTP/sensor
void buzzerTask(void *parameter) {
  for (;;) {
    bool alarm = (tempStatus != 0 || phStatus != 0);

    if (!alarm) {
      buzzerMuted = false;   // kondisi normal lagi, MUTE dilepas otomatis
    }

    if (alarm && !buzzerMuted) {
      beepFor(BEEP_ON_MS);
      vTaskDelay(pdMS_TO_TICKS(BEEP_OFF_MS));
    } else {
      setBuzzer(false);
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}

// =====================================================
// 21. MEMBACA SUHU DS18B20
// =====================================================

void readTemperature() {
  ds18b20.requestTemperatures();
  float value = ds18b20.getTempCByIndex(0);

  if (value == DEVICE_DISCONNECTED_C || value < -55 || value > 125) {
    temperature = NAN;
    Serial.println("ERROR DS18B20");
  } else {
    temperature = value;
  }
}

// =====================================================
// 22. SENSOR pH 4502C: PEMBACAAN, AUTO-NOL, KALIBRASI
// =====================================================

// --- Pembacaan tegangan (filter median-trim, 30 sampel) ---
float readStablePHVoltage() {
  const int samples = 30;
  int readings[samples];

  for (int i = 0; i < samples; i++) {
    readings[i] = analogReadMilliVolts(PH_PIN);
    delay(5);
  }

  for (int i = 0; i < samples - 1; i++) {
    for (int j = i + 1; j < samples; j++) {
      if (readings[i] > readings[j]) {
        int temp = readings[i];
        readings[i] = readings[j];
        readings[j] = temp;
      }
    }
  }

  long sum = 0;
  for (int i = 5; i < 25; i++) {
    sum += readings[i];
  }

  return (sum / 20.0) / 1000.0;
}

// Ambil beberapa bacaan berurutan, pastikan stabil sebelum dikunci
bool readSettledPH(float &out) {
  const int n = 8;
  float mn = 99, mx = -99, sum = 0;
  for (int i = 0; i < n; i++) {
    float v = readStablePHVoltage();
    if (v < mn) mn = v;
    if (v > mx) mx = v;
    sum += v;
  }
  out = sum / n;
  return (mx - mn) < SETTLE_RANGE_V;
}

// --- Penyimpanan kalibrasi (slope & titik 1 hasil KAL1) ---
void savePHCal() {
  prefs.begin("phcal2", false);
  prefs.putFloat("v1", v1);
  prefs.putFloat("ph1", ph1);
  prefs.putFloat("slope", phSlope);
  prefs.end();
}

// Hanya slope yang dipakai saat boot; titik 1 selalu dari auto-nol
void loadPHCal() {
  prefs.begin("phcal2", true);
  phSlope = prefs.getFloat("slope", phSlope);
  prefs.end();
}

void resetPHCal() {
  prefs.begin("phcal2", false);
  prefs.clear();
  prefs.end();
  phSlope = -5.70;
}

// --- Auto-nol: cairan normal saat menyala dianggap pH 7.00 ---
void startAutoZero() {
  autoZeroDone = false;
  autoStartMs = millis();
  zeroCount = 0;
  zeroIdx = 0;
  phSmooth = NAN;
}

void runAutoZero(float voltage) {
  zeroWin[zeroIdx] = voltage;
  zeroIdx = (zeroIdx + 1) % ZERO_WIN;
  if (zeroCount < ZERO_WIN) zeroCount++;
  if (zeroCount < ZERO_WIN) return;

  if (voltage < ADC_MIN_V || voltage > 3.0) return;   // belum ada sinyal wajar

  float mn = zeroWin[0], mx = zeroWin[0], sum = 0;
  for (int i = 0; i < ZERO_WIN; i++) {
    if (zeroWin[i] < mn) mn = zeroWin[i];
    if (zeroWin[i] > mx) mx = zeroWin[i];
    sum += zeroWin[i];
  }

  bool stable  = (mx - mn) < SETTLE_RANGE_V;
  bool timeout = (millis() - autoStartMs) > ZERO_TIMEOUT_MS;

  if (stable || timeout) {
    v1 = sum / ZERO_WIN;
    ph1 = 7.00;
    autoZeroDone = true;
    phSmooth = NAN;
    Serial.print(">>> [AUTO] Cairan normal dikunci sebagai pH 7.00 di ");
    Serial.print(v1, 3);
    Serial.println(" V");
    if (!stable) Serial.println(">>> [INFO] Tegangan belum benar-benar stabil saat dikunci. Ketik NOL untuk mengulang.");
  }
}

// --- Kalibrasi manual 2 titik ---
void doKal1(float ph) {
  if (ph < 0 || ph > 14) { Serial.println(">>> [GAGAL] pH harus 0-14."); return; }
  float v;
  if (!readSettledPH(v)) {
    Serial.println(">>> [GAGAL] Tegangan belum stabil. Tunggu 1-2 menit, jangan goyang probe, ulangi.");
    return;
  }
  if (v < ADC_MIN_V || v > 3.0) {
    Serial.println(">>> [GAGAL] Tegangan di luar range ADC (0.15-3.0 V).");
    return;
  }
  v1 = v;
  ph1 = ph;
  savePHCal();
  autoZeroDone = true;
  phSmooth = NAN;
  Serial.print(">>> [OK] Titik 1: "); Serial.print(v1, 3);
  Serial.print(" V = pH "); Serial.println(ph1, 2);
  if (v1 < 1.0) Serial.println(">>> [INFO] Tegangan rendah, rentang pH basa terbatas (maks ~pH 9.5).");
  Serial.println(">>> Lanjut: bilas probe, celup larutan basa, ketik KAL2 <pH>.");
}

void doKal2(float ph) {
  if (ph < 0 || ph > 14) { Serial.println(">>> [GAGAL] pH harus 0-14."); return; }
  if (!autoZeroDone) {
    Serial.println(">>> [GAGAL] Auto-nol belum selesai. Celup probe di cairan normal dulu.");
    return;
  }
  float v;
  if (!readSettledPH(v)) {
    Serial.println(">>> [GAGAL] Tegangan belum stabil. Tunggu 1-2 menit, jangan goyang probe, ulangi.");
    return;
  }
  if (v < 0.12) {
    Serial.println(">>> [GAGAL] Tegangan terlalu dekat dasar ADC (<0.12 V). Naikkan lewat trimpot lalu ulangi.");
    return;
  }

  float dv = v - v1;
  float dph = ph - ph1;

  if (fabs(dph) < 1.0) {
    Serial.println(">>> [GAGAL] Selisih pH kedua titik terlalu kecil (<1). Pakai larutan yang jelas berbeda.");
    return;
  }
  if (fabs(dv) < 0.02) {
    Serial.println(">>> [GAGAL] Tegangan hampir tidak berubah dari titik 1. Cek probe/BNC.");
    Serial.print(">>> Sekarang: "); Serial.print(v, 3);
    Serial.print(" V, Titik 1: "); Serial.print(v1, 3); Serial.println(" V");
    return;
  }

  float newSlope = dph / dv;
  if (newSlope > 0) {
    Serial.println(">>> [GAGAL] Arah salah: pH naik harus membuat tegangan TURUN. Cek urutan larutan.");
    return;
  }
  if (fabs(newSlope) < SLOPE_MIN_ABS || fabs(newSlope) > SLOPE_MAX_ABS) {
    Serial.print(">>> [GAGAL] Slope tidak wajar: "); Serial.println(newSlope, 2);
    Serial.println(">>> Wajarnya -3 s/d -10. Cek nilai pH yang diketik dan kestabilan probe.");
    return;
  }

  phSlope = newSlope;
  savePHCal();
  phSmooth = NAN;
  Serial.print(">>> [OK] Titik 2: "); Serial.print(v, 3);
  Serial.print(" V = pH "); Serial.println(ph, 2);
  Serial.print(">>> Slope baru: "); Serial.println(phSlope, 2);
}

float argOrDefault(const String &cmd, int prefixLen, float def) {
  String a = cmd.substring(prefixLen);
  a.trim();
  return a.length() > 0 ? a.toFloat() : def;
}

// Return true jika perintah itu milik sensor pH
bool handlePHCommand(const String &cmd) {
  if (cmd.startsWith("KAL1"))                { doKal1(argOrDefault(cmd, 4, 7.0)); return true; }
  if (cmd.startsWith("KAL2"))                { doKal2(argOrDefault(cmd, 4, 9.18)); return true; }
  if (cmd == "KALIBRASI" || cmd == "KALIBRASI7") { doKal1(7.0); return true; }
  if (cmd.startsWith("KALIBRASI_BASA"))      { doKal2(argOrDefault(cmd, 14, 9.5)); return true; }
  if (cmd == "NOL") {
    startAutoZero();
    Serial.println(">>> Auto-nol diulang. Celup probe di cairan normal dan tunggu.");
    return true;
  }
  if (cmd == "PHRESET") {
    resetPHCal();
    startAutoZero();
    Serial.println(">>> [OK] Kalibrasi pH di-reset ke default. Auto-nol dimulai.");
    return true;
  }
  if (cmd == "PHSTATUS") {
    Serial.print(">>> Titik1: "); Serial.print(v1, 3);
    Serial.print(" V = pH "); Serial.print(ph1, 2);
    Serial.print(" | Slope: "); Serial.print(phSlope, 2);
    Serial.print(" | Auto-nol: "); Serial.println(autoZeroDone ? "SELESAI" : "MENUNGGU");
    return true;
  }
  return false;
}

// --- Pembacaan utama pH (dipanggil tiap PH_INTERVAL) ---
void readPH() {
  phVoltage = readStablePHVoltage();

  if (!autoZeroDone) {
    runAutoZero(phVoltage);
    if (!autoZeroDone) {          // masih menunggu cairan normal stabil
      phRaw = NAN;
      phValue = NAN;
      return;
    }
  }

  phRaw = ph1 + ((phVoltage - v1) * phSlope);
  float clamped = constrain(phRaw, 0.0, 14.0);

  if (isnan(phSmooth)) {
    phSmooth = clamped;
  } else {
    phSmooth = SMOOTH_ALPHA * clamped + (1.0 - SMOOTH_ALPHA) * phSmooth;
  }

  phValue = phSmooth;
}

// =====================================================
// 23. MEMBACA SENSOR HC-SR04 (DENGAN FILTER STABIL)
// =====================================================

float singleDistanceRead() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000UL);
  if (duration == 0) return NAN;

  float distance = duration * 0.0343 / 2.0;
  if (distance < 2.0 || distance > 400.0) return NAN;

  return distance;
}

float readDistanceCm() {
  const int samples = 7;
  float validReadings[samples];
  int validCount = 0;

  for (int i = 0; i < samples; i++) {
    float d = singleDistanceRead();
    if (!isnan(d)) {
      validReadings[validCount++] = d;
    }
    delay(15);
  }

  if (validCount == 0) return NAN;

  // Urutkan sampel dari terkecil ke terbesar
  for (int i = 0; i < validCount - 1; i++) {
    for (int j = i + 1; j < validCount; j++) {
      if (validReadings[i] > validReadings[j]) {
        float temp = validReadings[i];
        validReadings[i] = validReadings[j];
        validReadings[j] = temp;
      }
    }
  }

  // Ambil nilai tengah (median) untuk membuang pantulan dinding kaca
  return validReadings[validCount / 2];
}

// =====================================================
// 24. MENGHITUNG KETINGGIAN AIR
// =====================================================

void readWaterLevel() {
  distanceCm = readDistanceCm();

  if (isnan(distanceCm)) {
    waterLevelPercent = NAN;
    return;
  }

  float percentage =
    ((EMPTY_DISTANCE_CM - distanceCm) /
    (EMPTY_DISTANCE_CM - FULL_DISTANCE_CM)) * 100.0;

  waterLevelPercent = constrain(percentage, 0.0, 100.0);
}

// =====================================================
// 25. MEMBACA SENSOR (pH dibaca terpisah tiap PH_INTERVAL)
// =====================================================

void readAllSensors() {
  readTemperature();
  readWaterLevel();
}

// =====================================================
// 26. KEAMANAN POMPA
// =====================================================

void checkPumpSafety() {
  unsigned long now = millis();

  if (relay1Status && now - pump1StartedAt >= MAX_PUMP_RUNTIME) {
    Serial.println("SAFETY: POMPA 1 TIMEOUT");
    relay1Off();
    setPumpCommandsInSupabase(false, false);
  }

  if (relay2Status && now - pump2StartedAt >= MAX_PUMP_RUNTIME) {
    Serial.println("SAFETY: POMPA 2 TIMEOUT");
    relay2Off();
    setPumpCommandsInSupabase(false, false);
  }
}

// =====================================================
// 27. INDIKATOR WIFI LCD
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
// 28. LCD MONITORING
// =====================================================

void showWarningPage(int which) {
  lcd.setCursor(0, 0);
  if (which == 2) {
    lcd.print("PERINGATAN SUHU ");
    lcd.setCursor(0, 1);
    lcd.print(tempStatus == 1 ? "Terlalu Panas   " : "Terlalu Dingin  ");
  } else {
    lcd.print("PERINGATAN pH   ");
    lcd.setCursor(0, 1);
    lcd.print(phStatus == 1 ? "Terlalu Tinggi  " : "Terlalu Rendah  ");
  }
}

void updateLCD() {
  // Susun urutan halaman: 0 = suhu/pH, 1 = pompa/air, 2 = peringatan suhu, 3 = peringatan pH
  // Saat ada peringatan, halamannya disisipkan sebelum tiap halaman data.
  int pages[8];
  int n = 0;
  for (int d = 0; d < 2; d++) {
    if (tempStatus != 0) pages[n++] = 2;
    if (phStatus != 0)   pages[n++] = 3;
    pages[n++] = d;
  }

  if (lcdPage >= n) lcdPage = 0;
  int page = pages[lcdPage];

  lcd.clear();

  if (page == 2 || page == 3) {
    showWarningPage(page);
    return;   // tanpa indikator WiFi agar teks peringatan penuh
  }

  if (page == 0) {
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
    if (isTemperatureAbnormal()) {
      lcd.print("!");
    }

    lcd.setCursor(0, 1);
    lcd.print("pH: ");
    if (!autoZeroDone) {
      lcd.print("Tunggu..");
    } else if (isnan(phValue)) {
      lcd.print("--");
    } else {
      lcd.print(phValue, 2);
    }
    if (isPHAbnormal()) {
      lcd.print("!");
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

  updateWiFiIndicator();
}

// =====================================================
// 29. SERIAL MONITOR
// =====================================================

void printSensorData() {
  Serial.println();
  Serial.println("======= FISHCARE DATA =======");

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

  Serial.println("Backend: SUPABASE REST API");

  Serial.print("Suhu: ");
  if (isnan(temperature)) {
    Serial.println("ERROR");
  } else {
    Serial.print(temperature);
    Serial.print(" C");
    Serial.println(tempStatus == 1 ? " [TERLALU PANAS]" : (tempStatus == -1 ? " [TERLALU DINGIN]" : " [NORMAL]"));
  }

  Serial.print("pH: ");
  if (!autoZeroDone) {
    Serial.println("MENUNGGU AUTO-NOL (celup probe di cairan normal)");
  } else if (isnan(phValue)) {
    Serial.println("ERROR");
  } else {
    Serial.print(phValue, 2);
    Serial.print(" (raw ");
    Serial.print(phRaw, 2);
    Serial.print(")");
    Serial.println(phStatus == 1 ? " [pH TERLALU TINGGI]" : (phStatus == -1 ? " [pH TERLALU RENDAH]" : " [NORMAL]"));
  }

  Serial.print("Tegangan pH: ");
  Serial.print(phVoltage, 3);
  Serial.print(" V (Titik1: ");
  Serial.print(v1, 3);
  Serial.print(" V = pH ");
  Serial.print(ph1, 2);
  Serial.print(" | Slope: ");
  Serial.print(phSlope, 2);
  Serial.println(")");

  Serial.print("Jarak: ");
  if (isnan(distanceCm)) {
    Serial.println("ERROR");
  } else {
    Serial.print(distanceCm);
    Serial.println(" cm");
  }

  Serial.print("Ketinggian Air: ");
  if (isnan(waterLevelPercent)) {
    Serial.println("ERROR");
  } else {
    Serial.print(waterLevelPercent);
    Serial.println("%");
  }

  Serial.print("Relay 1: ");
  Serial.println(relay1Status ? "ON" : "OFF");

  Serial.print("Relay 2: ");
  Serial.println(relay2Status ? "ON" : "OFF");

  Serial.println("=============================");
}

// =====================================================
// 30. SERIAL COMMAND
// =====================================================

void readSerialCommand() {
  if (!Serial.available()) {
    return;
  }

  String command = Serial.readStringUntil('\n');
  command.trim();
  command.toUpperCase();

  if (command.length() == 0) {
    return;
  }

  // Perintah sensor pH (KAL1, KAL2, NOL, PHSTATUS, PHRESET, dll)
  if (handlePHCommand(command)) {
    return;
  }

  if (command == "BUZZERTEST") {
    Serial.println("TES BUZZER: 3x bunyi (GPIO18)...");
    for (int i = 0; i < 3; i++) {
      beepFor(400);
      delay(300);
    }
    Serial.println("TES BUZZER SELESAI. Jika tidak ada suara, cek kabel/jenis buzzer.");
    return;
  }

  if (command == "MUTE") {
    buzzerMuted = true;
    Serial.println("BUZZER DIMATIKAN SEMENTARA (aktif lagi jika alarm muncul kembali)");
    setBuzzerMuteInSupabase(true);
    return;
  }

  if (command == "UNMUTE") {
    buzzerMuted = false;
    Serial.println("BUZZER DIAKTIFKAN LAGI");
    setBuzzerMuteInSupabase(false);
    return;
  }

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
    setPumpCommandsInSupabase(false, false);
  } else if (command == "STATUS") {
    printSensorData();
  } else {
    Serial.println("PERINTAH TIDAK DIKENAL");
  }
}

// =====================================================
// 31. KONEKSI WIFI
// =====================================================

void maintainWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  if (millis() - lastWiFiAttempt >= WIFI_RECONNECT_INTERVAL) {
    lastWiFiAttempt = millis();
    Serial.println("Menghubungkan WiFi...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

// =====================================================
// 32. SETUP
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
  setBuzzer(false);
  beepFor(150);             // bip pendek tanda buzzer terpasang benar
  xTaskCreate(buzzerTask, "buzzerTask", 2048, NULL, 1, NULL);

  // HC-SR04
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  // ADC pH
  analogReadResolution(12);
  pinMode(PH_PIN, INPUT);
  analogSetPinAttenuation(PH_PIN, ADC_11db);

  // Kalibrasi pH tersimpan (slope) + mulai auto-nol
  loadPHCal();
  startAutoZero();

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
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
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
  Serial.println("Buzzer: GPIO18 (bunyi jika suhu/pH di luar batas)");
  Serial.println("Buzzer: MUTE/UNMUTE via Serial atau tombol website (tabel buzzer_control)");
  Serial.println("Buzzer: BUZZERTEST untuk tes bunyi");
  Serial.println("Telemetry: 5 Seconds");
  Serial.println("Control: 1 Second");
  Serial.println("Batas Normal: Suhu 25-30 C | pH 6.5-8.0");
  Serial.println("--- Sensor pH ---");
  Serial.println("Celup probe di cairan NORMAL saat menyala: otomatis jadi pH 7.00");
  Serial.println("KAL1 <pH>  : set titik 1 manual | KAL2 <pH> : set titik basa (simpan slope)");
  Serial.println("NOL        : ulangi auto-nol    | PHSTATUS   : lihat kalibrasi");
  Serial.println("PHRESET    : reset kalibrasi pH | STATUS     : data semua sensor");
  Serial.print("Slope tersimpan: ");
  Serial.println(phSlope, 2);
  Serial.println("System Ready!");

  delay(1500);
  lcd.clear();
}

// =====================================================
// 33. LOOP UTAMA
// =====================================================

void loop() {
  unsigned long now = millis();

  // 0. STATUS ALARM (suhu & pH) untuk buzzer dan LCD
  updateAlarmState();

  // 1. WIFI RECONNECT
  maintainWiFi();

  // 2. SERIAL COMMAND
  readSerialCommand();

  // 3. KEAMANAN POMPA
  checkPumpSafety();

  // 4. PEMBACAAN pH (tiap 1 detik, termasuk proses auto-nol)
  if (now - lastPHAt >= PH_INTERVAL) {
    lastPHAt = now;
    readPH();

    if (!autoZeroDone) {
      Serial.print("[AUTO-NOL] Menunggu stabil... Volt: ");
      Serial.print(phVoltage, 3);
      Serial.println(" V");
    }
  }

  // 5. MONITORING SENSOR + KIRIM TELEMETRI
  if (now - lastTelemetryAt >= TELEMETRY_INTERVAL) {
    lastTelemetryAt = now;
    readAllSensors();
    printSensorData();

    if (WiFi.status() == WL_CONNECTED) {
      publishTelemetry();
    }
  }

  // 6. KONTROL POMPA DARI SUPABASE
  if (now - lastControlAt >= CONTROL_INTERVAL) {
    lastControlAt = now;

    if (WiFi.status() == WL_CONNECTED) {
      pollPumpCommands();
      updatePumpStatusToSupabase();
    }
  }

  // 6B. STATUS & TOMBOL MUTE BUZZER (WEBSITE)
  if (now - lastBuzzerPollAt >= BUZZER_POLL_INTERVAL) {
    lastBuzzerPollAt = now;

    if (WiFi.status() == WL_CONNECTED) {
      updateBuzzerStatusToSupabase();
      pollBuzzerCommand();
    }
  }

  // 7. UPDATE LCD
  if (now - lastLCDAt >= LCD_INTERVAL) {
    lastLCDAt = now;
    updateLCD();

    lcdPage++;
  }
}