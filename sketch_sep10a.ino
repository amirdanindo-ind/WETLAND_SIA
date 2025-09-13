// ====== Blynk Config ======
#define BLYNK_TEMPLATE_ID "TMPL6YWUCkw9L"
#define BLYNK_TEMPLATE_NAME "WETLAND SIA"
#define BLYNK_AUTH_TOKEN "Bnb3KVO_SZtLk-HQhiRHgJzzffFpyKTx"

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ESP32Servo.h>
#include "ThingSpeak.h"
#include <BlynkSimpleEsp32.h>

BlynkTimer blynkTimer;

// ====== WiFi Config ======
const char* ssid     = "ASPURA1 05";
const char* password = "12345678";

// ====== ThingSpeak Config ======
String serverName = "https://api.thingspeak.com/update?api_key=OQJ4QWUTK63BBQRT";

// ====== Timer ======
unsigned long lastTime = 0;
const unsigned long timerDelay = 20000; // >15s required by ThingSpeak

// ====== Pin Definitions ======
// Sensors
#define TDS_PHASE1_CONSTANT 500  // TDS Phase 1 broken → fixed value
#define TDS_PHASE2_PIN 35
#define PH_SENSOR_PIN   34

// Servos
#define SERVO_PHASE1_PIN     21
#define SERVO_PHASE2_PIN     19
#define SERVO_DISPENSER_PIN  15

// LEDs
#define WIFI_LED_PIN        2
#define THINGSPEAK_LED_PIN  4
#define PHASE1_LED_PIN      16  // LED untuk Phase 1
#define PHASE2_LED_PIN      17  // LED untuk Phase 2
#define PHASE3_LED_PIN      5   // LED untuk Phase 3 (Dispenser)

// ====== Blynk Virtual Pins ======
#define BLYNK_PHASE1_LED V0
#define BLYNK_TDS1_VALUE V1
#define BLYNK_PHASE2_LED V2
#define BLYNK_TDS2_VALUE V3
#define BLYNK_PHASE3_LED V4
#define BLYNK_PH_VALUE V5
#define BLYNK_DISPENSER_BUTTON V6
#define BLYNK_LAST_ACTIVATION V7  // For displaying last activation time

// ====== Thresholds ======
#define TDS_THRESHOLD_LOW  300
#define TDS_THRESHOLD_HIGH 800
#define PH_STANDARD  7.0        // pH standard value (neutral)
#define PH_TOLERANCE 0.5        // Allowable deviation from standard

// ====== Dispenser Control ======
#define DISPENSER_COOLDOWN 600000 // 10 minutes cooldown between dispenser activations (600000 ms)
unsigned long lastDispenserTime = 0;
bool dispenserOnCooldown = false;
unsigned long cooldownRemaining = 0;
String lastActivationTime = "Never";

// ====== Servo Objects ======
Servo servoPhase1;
Servo servoPhase2;
Servo servoDispenser;

// ====== Sensor Variables ======
float tdsPhase2Value = 0;
float phValue = 0;

// Connection flags
bool wifiConnected = false;
bool thingspeakConnected = false;
bool blynkConnected = false;

// Phase status flags
bool phase1Active = false;
bool phase2Active = false;
bool phase3Active = false;

// Manual control flags (from Blynk)
bool manualDispenserControl = false;

// Reconnect handling
unsigned long lastReconnectAttempt = 0;
const unsigned long reconnectInterval = 10000;

// Moving average filter for TDS and pH
const int numReadings = 10;
float tdsReadings[numReadings];
float phReadings[numReadings];
int tdsReadIndex = 0;
int phReadIndex = 0;
float tdsTotal = 0;
float phTotal = 0;

// Networking
WiFiClientSecure client;
HTTPClient http;

// ====== Setup ======
void setup() {
  Serial.begin(115200);

  // Initialize filter arrays
  for (int i = 0; i < numReadings; i++) {
    tdsReadings[i] = 0;
    phReadings[i] = 0;
  }
  tdsTotal = 0;
  phTotal = 0;

  // LEDs
  pinMode(WIFI_LED_PIN, OUTPUT);
  pinMode(THINGSPEAK_LED_PIN, OUTPUT);
  pinMode(PHASE1_LED_PIN, OUTPUT);
  pinMode(PHASE2_LED_PIN, OUTPUT);
  pinMode(PHASE3_LED_PIN, OUTPUT);
  
  // Turn off all LEDs initially
  digitalWrite(WIFI_LED_PIN, LOW);
  digitalWrite(THINGSPEAK_LED_PIN, LOW);
  digitalWrite(PHASE1_LED_PIN, LOW);
  digitalWrite(PHASE2_LED_PIN, LOW);
  digitalWrite(PHASE3_LED_PIN, LOW);

  // Servos
  servoPhase1.attach(SERVO_PHASE1_PIN, 500, 2400);
  servoPhase2.attach(SERVO_PHASE2_PIN, 500, 2400);
  servoDispenser.attach(SERVO_DISPENSER_PIN, 500, 2400);

  servoPhase1.write(0);
  servoPhase2.write(0);
  servoDispenser.write(0);

  // WiFi
  WiFi.setSleep(false);
  client.setInsecure();   // allow HTTPS without certificate
  connectToWiFi();

  // Initialize Blynk
  Blynk.config(BLYNK_AUTH_TOKEN);
  blynkTimer.setInterval(2000L, sendDataToBlynk); // Send data to Blynk every 2 seconds

  Serial.println("\n=== Sistem Wetland SIA Dimulai ===");
  Serial.println("Catatan: TDS Phase 1 rusak (nilai konstan = 500 ppm)");
  Serial.print("pH Standar: "); Serial.print(PH_STANDARD);
  Serial.print(" | Toleransi: ±"); Serial.println(PH_TOLERANCE);
  Serial.println("Dispenser cooldown: 10 menit");
}

// ====== Loop ======
void loop() {
  checkWiFiConnection();
  Blynk.run();  // Run Blynk
  blynkTimer.run(); // Run Blynk timer
  
  readSensors();

  // Debug output
  Serial.print("TDS1 (konstan): "); Serial.print(TDS_PHASE1_CONSTANT);
  Serial.print(" ppm | TDS2: "); Serial.print(tdsPhase2Value);
  Serial.print(" ppm | pH: "); Serial.println(phValue);

  displayConnectionStatus();

  // Control logic - automatic for Phase 1 and 2
  controlPhase1();
  if (tdsPhase2Value > TDS_THRESHOLD_LOW) activatePhase2();
  else deactivatePhase2();

  // Check if dispenser is on cooldown
  if (dispenserOnCooldown) {
    cooldownRemaining = DISPENSER_COOLDOWN - (millis() - lastDispenserTime);
    
    if (cooldownRemaining <= 0) {
      dispenserOnCooldown = false;
      Serial.println("Dispenser cooldown finished");
      Blynk.virtualWrite(BLYNK_DISPENSER_BUTTON, 0); // Reset button state
    } else {
      // Display cooldown status every 30 seconds
      if (millis() % 30000 < 100) {
        int minutes = cooldownRemaining / 60000;
        int seconds = (cooldownRemaining % 60000) / 1000;
        Serial.print("Dispenser cooldown: ");
        Serial.print(minutes);
        Serial.print("m ");
        Serial.print(seconds);
        Serial.println("s remaining");
      }
    }
  }

  // Dispenser control - manual OR pH-based automatic
  if (manualDispenserControl && !dispenserOnCooldown) {
    // Manual control from Blynk
    activateDispenser();
    manualDispenserControl = false; // Reset after activation
  } else if (!dispenserOnCooldown && (phValue < (PH_STANDARD - PH_TOLERANCE) || phValue > (PH_STANDARD + PH_TOLERANCE))) {
    // Automatic pH-based control
    Serial.print("pH out of range ("); 
    Serial.print(PH_STANDARD - PH_TOLERANCE);
    Serial.print(" - ");
    Serial.print(PH_STANDARD + PH_TOLERANCE);
    Serial.print("): ");
    Serial.println(phValue);
    activateDispenser();
  }

  // Update LED indicators
  updateLEDs();

  // Send to ThingSpeak
  if (millis() - lastTime >= timerDelay) {
    sendToThingSpeak();
    lastTime = millis();
  }

  delay(2000);
}

// ====== Blynk Functions ======
// Send sensor data to Blynk
void sendDataToBlynk() {
  if (Blynk.connected()) {
    // Update LED status
    Blynk.virtualWrite(BLYNK_PHASE1_LED, phase1Active ? 1 : 0);
    Blynk.virtualWrite(BLYNK_PHASE2_LED, phase2Active ? 1 : 0);
    Blynk.virtualWrite(BLYNK_PHASE3_LED, phase3Active ? 1 : 0);
    
    // Update sensor values
    Blynk.virtualWrite(BLYNK_TDS1_VALUE, TDS_PHASE1_CONSTANT);
    Blynk.virtualWrite(BLYNK_TDS2_VALUE, tdsPhase2Value);
    Blynk.virtualWrite(BLYNK_PH_VALUE, phValue);
    
    // Update last activation time
    Blynk.virtualWrite(BLYNK_LAST_ACTIVATION, lastActivationTime);
    
    // Update dispenser cooldown status
    if (dispenserOnCooldown) {
      int minutes = cooldownRemaining / 60000;
      int seconds = (cooldownRemaining % 60000) / 1000;
      String cooldownStr = String(minutes) + "m " + String(seconds) + "s";
      Blynk.virtualWrite(BLYNK_DISPENSER_BUTTON, cooldownStr);
    } else {
      Blynk.virtualWrite(BLYNK_DISPENSER_BUTTON, "Ready");
    }
  }
}

// Blynk write function for Dispenser control
BLYNK_WRITE(BLYNK_DISPENSER_BUTTON) {
  int value = param.asInt();
  if (value == 1 && !dispenserOnCooldown) {
    manualDispenserControl = true;
    Serial.println("Dispenser Manual Control: ACTIVATED");
  } else if (dispenserOnCooldown) {
    Serial.println("Dispenser is on cooldown, please wait");
  }
}

// Blynk connection status
BLYNK_CONNECTED() {
  blynkConnected = true;
  Serial.println("Blynk Connected");
}

BLYNK_DISCONNECTED() {
  blynkConnected = false;
  Serial.println("Blynk Disconnected");
}

// ====== WiFi ======
void connectToWiFi() {
  Serial.print("Menghubungkan ke WiFi: "); Serial.println(ssid);
  WiFi.begin(ssid, password);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
    digitalWrite(WIFI_LED_PIN, !digitalRead(WIFI_LED_PIN));
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nTerhubung ke WiFi");
    Serial.print("IP: "); Serial.println(WiFi.localIP());
    wifiConnected = true;
    digitalWrite(WIFI_LED_PIN, HIGH);
    
    // Try to reconnect Blynk after WiFi connection
    Blynk.connect();
  } else {
    Serial.println("\nGagal terhubung WiFi");
    wifiConnected = false;
    digitalWrite(WIFI_LED_PIN, LOW);
  }
}

void checkWiFiConnection() {
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiConnected) {
      Serial.println("Koneksi WiFi terputus!");
      wifiConnected = false;
      digitalWrite(WIFI_LED_PIN, LOW);
      digitalWrite(THINGSPEAK_LED_PIN, LOW);
    }
    if (millis() - lastReconnectAttempt >= reconnectInterval) {
      lastReconnectAttempt = millis();
      Serial.println("Mencoba reconnect WiFi...");
      connectToWiFi();
    }
  } else if (!wifiConnected) {
    wifiConnected = true;
    digitalWrite(WIFI_LED_PIN, HIGH);
    Serial.println("WiFi tersambung kembali");
    
    // Try to reconnect Blynk after WiFi reconnection
    Blynk.connect();
  }
}

// ====== ThingSpeak ======
void sendToThingSpeak() {
  if (WiFi.status() == WL_CONNECTED) {
    String serverPath = serverName + "&field1=" + String(TDS_PHASE1_CONSTANT) +
                        "&field2=" + String(tdsPhase2Value) +
                        "&field3=" + String(phValue);

    http.begin(client, serverPath);
    int httpResponseCode = http.GET();

    if (httpResponseCode > 0) {
      Serial.print("HTTP Response: "); Serial.println(httpResponseCode);
      thingspeakConnected = true;
      digitalWrite(THINGSPEAK_LED_PIN, HIGH);
    } else {
      Serial.print("Error code: "); Serial.println(httpResponseCode);
      thingspeakConnected = false;
      digitalWrite(THINGSPEAK_LED_PIN, LOW);
    }
    http.end();
  } else {
    Serial.println("WiFi Disconnected, gagal kirim ThingSpeak");
    thingspeakConnected = false;
    digitalWrite(THINGSPEAK_LED_PIN, LOW);
  }
}

// ====== Display ======
void displayConnectionStatus() {
  Serial.print("Status Koneksi: ");
  Serial.print(wifiConnected ? "WiFi ✓" : "WiFi ✗");
  Serial.print(" | ");
  Serial.print(thingspeakConnected ? "ThingSpeak ✓" : "ThingSpeak ✗");
  Serial.print(" | ");
  Serial.println(blynkConnected ? "Blynk ✓" : "Blynk ✗");
}

// ====== Sensor Reading dengan Moving Average ======
void readSensors() {
  // Baca TDS Phase 2
  int analogValueTDS = analogRead(TDS_PHASE2_PIN);
  float voltageTDS = analogValueTDS * (3.3 / 4095.0);
  float newTDSValue = (voltageTDS * 1000.0) * 2.0; // contoh rumus → kalibrasi sendiri

  // Baca pH
  int analogValuePH = analogRead(PH_SENSOR_PIN);
  float voltagePH = analogValuePH * (3.3 / 4095.0);
  // Konversi voltage ke nilai pH (rumus ini perlu dikalibrasi)
  float newPHValue = 14.0 - ((voltagePH - 0.4) * 3.5); // contoh rumus → kalibrasi sendiri

  // Moving average filter untuk TDS
  tdsTotal = tdsTotal - tdsReadings[tdsReadIndex] + newTDSValue;
  tdsReadings[tdsReadIndex] = newTDSValue;
  tdsPhase2Value = tdsTotal / numReadings;
  tdsReadIndex = (tdsReadIndex + 1) % numReadings;

  // Moving average filter untuk pH
  phTotal = phTotal - phReadings[phReadIndex] + newPHValue;
  phReadings[phReadIndex] = newPHValue;
  phValue = phTotal / numReadings;
  phReadIndex = (phReadIndex + 1) % numReadings;
}

// ====== Control Logic ======
void controlPhase1() {
  if (tdsPhase2Value > TDS_THRESHOLD_LOW) activatePhase1();
  else deactivatePhase1();
}

void activatePhase1() {
  if (!phase1Active) {
    Serial.println("Mengaktifkan Phase 1 (Servo D21)");
    servoPhase1.write(90);
    phase1Active = true;
  }
}

void deactivatePhase1() {
  if (phase1Active) {
    Serial.println("Menonaktifkan Phase 1 (Servo D21)");
    servoPhase1.write(0);
    phase1Active = false;
  }
}

void activatePhase2() {
  if (!phase2Active) {
    Serial.println("Mengaktifkan Phase 2 (Servo D19)");
    servoPhase2.write(90);
    phase2Active = true;
  }
}

void deactivatePhase2() {
  if (phase2Active) {
    Serial.println("Menonaktifkan Phase 2 (Servo D19)");
    servoPhase2.write(0);
    phase2Active = false;
  }
}

void activateDispenser() {
  if (!phase3Active && !dispenserOnCooldown) {
    Serial.println("Mengaktifkan Dispenser Bubuk (Servo D15)");
    phase3Active = true;
    
    // Single activation - one full cycle
    for (int pos = 0; pos <= 45; pos++) {
      servoDispenser.write(pos);
      delay(15);
    }
    delay(1000);
    for (int pos = 45; pos >= 0; pos--) {
      servoDispenser.write(pos);
      delay(15);
    }
    
    Serial.println("Dispenser nonaktif");
    phase3Active = false;
    
    // Set cooldown and record activation time
    lastDispenserTime = millis();
    dispenserOnCooldown = true;
    
    // Record the activation time
    unsigned long currentTime = millis();
    unsigned long hours = (currentTime / 3600000) % 24;
    unsigned long minutes = (currentTime / 60000) % 60;
    lastActivationTime = String(hours) + ":" + (minutes < 10 ? "0" : "") + String(minutes);
    
    Serial.println("Dispenser cooldown started (10 menit)");
    Serial.print("Last activation: ");
    Serial.println(lastActivationTime);
  }
}

void deactivateDispenser() {
  if (phase3Active) {
    phase3Active = false;
  }
}

// ====== LED Control ======
void updateLEDs() {
  // Update Phase 1 LED
  digitalWrite(PHASE1_LED_PIN, phase1Active ? HIGH : LOW);
  
  // Update Phase 2 LED
  digitalWrite(PHASE2_LED_PIN, phase2Active ? HIGH : LOW);
  
  // Update Phase 3 LED (Dispenser) - blink during cooldown
  if (dispenserOnCooldown) {
    // Blink LED during cooldown
    digitalWrite(PHASE3_LED_PIN, (millis() / 500) % 2);
  } else {
    // Solid when active, off when idle
    digitalWrite(PHASE3_LED_PIN, phase3Active ? HIGH : LOW);
  }
}