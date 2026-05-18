
#include <TinyGPSPlus.h>
#include <SPI.h>
#include <LoRa.h>

TinyGPSPlus gps;
#define gpsSerial Serial2

// ---------------- SENSOR PINS ----------------
#define WATER_SENSOR_PIN 34
#define PULSE_SENSOR_PIN 35

// ---------------- LORA PINS ----------------
#define SS   5
#define RST  14
#define DIO0 26

// Change this ID for each watch
int WATCH_ID = 1;

// ---------------- TIMING ----------------
unsigned long lastSendTime = 0;
unsigned long lastPrintTime = 0;
unsigned long interval = 5000;

int packetNo = 0;

// ---------------- GPS LAST KNOWN POSITION ----------------
float lastLat = 0.0;
float lastLon = 0.0;

// ---------------- LIVE BPM VARIABLES ----------------
int pulseRaw = 0;
int liveBPM = 0;
int smoothBPM = 0;

bool beatDetected = false;
unsigned long lastBeatTime = 0;
unsigned long lastValidBeatTime = 0;

int signalMin = 4095;
int signalMax = 0;
int threshold = 2200;

unsigned long lastThresholdUpdate = 0;

// ---------------- FUNCTION DECLARATIONS ----------------
void detectBPM(int sensorValue);
void sendWithACK(int waterRaw, int waterStatus, int bpmValue, int systemStatus);
void sendPacket(int waterRaw, int waterStatus, int bpmValue, int systemStatus);
bool waitACK();

void setup() {
  Serial.begin(115200);
  delay(2000);

  // GPS CODE - DO NOT CHANGE
  gpsSerial.begin(115200, SERIAL_8N1, 16, 17);

  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  LoRa.setPins(SS, RST, DIO0);

  if (!LoRa.begin(433E6)) {
    Serial.println("❌ LoRa TX FAIL");
    while (1);
  }

  Serial.println("✅ WATCH TX READY");
}

void loop() {

  // ---------------- GPS READING ----------------
  while (gpsSerial.available()) {
    gps.encode(gpsSerial.read());
  }

  if (gps.location.isValid()) {
    lastLat = gps.location.lat();
    lastLon = gps.location.lng();
  }

  // ---------------- SENSOR READING ----------------
  int waterRaw = analogRead(WATER_SENSOR_PIN);
  pulseRaw = analogRead(PULSE_SENSOR_PIN);

  detectBPM(pulseRaw);

  // ---------------- WATER LEVEL PERCENTAGE ----------------
  int waterPercent = map(waterRaw, 0, 4095, 0, 100);
  waterPercent = constrain(waterPercent, 0, 100);

  // Water Status:
  // 0 = Safe
  // 1 = Water Detected
  // 2 = Danger
  int waterStatus = 0;

  if (waterPercent < 30) {
    waterStatus = 0;
  }
  else if (waterPercent < 70) {
    waterStatus = 1;
  }
  else {
    waterStatus = 2;
  }

  // Human Status:
  // 0 = Normal
  // 1 = Warning
  // 2 = Emergency
  int systemStatus = 0;

  if (waterStatus == 2 && smoothBPM > 120) {
    systemStatus = 2;
  }
  else if (waterStatus >= 1 || smoothBPM > 120 || smoothBPM < 50) {
    systemStatus = 1;
  }
  else {
    systemStatus = 0;
  }

  // ---------------- ADAPTIVE SENDING INTERVAL ----------------
  if (systemStatus == 2) interval = 1000;
  else if (waterStatus == 2) interval = 2000;
  else if (waterStatus == 1) interval = 3000;
  else interval = 5000;

  // ---------------- SEND LORA PACKET ----------------
  if (millis() - lastSendTime > interval) {
    packetNo++;
    sendWithACK(waterRaw, waterStatus, smoothBPM, systemStatus);
    lastSendTime = millis();
  }

  // ---------------- SERIAL MONITOR OUTPUT ----------------
  if (millis() - lastPrintTime > 3000) {
    Serial.println("---------- WATCH TX ----------");

    Serial.print("Watch ID: ");
    Serial.println(WATCH_ID);

    Serial.print("GPS: ");
    Serial.println(gps.location.isValid() ? "LIVE" : "LKP");

    Serial.print("Lat: ");
    Serial.println(lastLat, 6);

    Serial.print("Lon: ");
    Serial.println(lastLon, 6);

    Serial.print("Pulse Raw: ");
    Serial.println(pulseRaw);

    Serial.print("Live BPM: ");
    Serial.print(smoothBPM);
    Serial.println(" BPM");

    Serial.print("Threshold: ");
    Serial.println(threshold);

    Serial.print("Water Raw: ");
    Serial.println(waterRaw);

    Serial.print("Water Level: ");
    Serial.print(waterPercent);
    Serial.println("%");

    Serial.print("Water Status: ");
    Serial.println(waterStatus);

    Serial.print("Human Status: ");
    Serial.println(systemStatus);

    Serial.print("Packet No: ");
    Serial.println(packetNo);

    Serial.println("------------------------------");

    lastPrintTime = millis();
  }
}

// ---------------- LIVE BPM DETECTION ----------------
void detectBPM(int sensorValue) {

  unsigned long now = millis();

  if (sensorValue < signalMin) signalMin = sensorValue;
  if (sensorValue > signalMax) signalMax = sensorValue;

  // Update threshold every 2 seconds
  if (now - lastThresholdUpdate >= 2000) {

    int signalRange = signalMax - signalMin;

    if (signalRange > 80) {
      threshold = signalMin + (signalRange * 60 / 100);
    }

    signalMin = 4095;
    signalMax = 0;
    lastThresholdUpdate = now;
  }

  // Beat detected when signal crosses threshold
  if (sensorValue > threshold && !beatDetected) {

    beatDetected = true;

    unsigned long beatInterval = now - lastBeatTime;

    // Valid human BPM range:
    // 300 ms  = 200 BPM
    // 1500 ms = 40 BPM
    if (beatInterval > 300 && beatInterval < 1500) {

      liveBPM = 60000 / beatInterval;

      if (liveBPM >= 40 && liveBPM <= 180) {

        if (smoothBPM == 0) {
          smoothBPM = liveBPM;
        } else {
          smoothBPM = (smoothBPM * 4 + liveBPM) / 5;
        }

        lastValidBeatTime = now;
      }
    }

    lastBeatTime = now;
  }

  // Reset beat detection
  if (sensorValue < threshold - 30) {
    beatDetected = false;
  }

  // If no valid beat for 6 seconds
  if (now - lastValidBeatTime > 6000) {
    smoothBPM = 0;
  }
}

// ---------------- SEND WITH ACK ----------------
void sendWithACK(int waterRaw, int waterStatus, int bpmValue, int systemStatus) {

  for (int i = 0; i < 3; i++) {

    sendPacket(waterRaw, waterStatus, bpmValue, systemStatus);

    if (waitACK()) {
      Serial.println("✅ ACK OK");
      return;
    }

    Serial.println("Retry...");
  }

  Serial.println("⚠️ ACK not received after 3 attempts");
}

// ---------------- SEND PACKET ----------------
void sendPacket(int waterRaw, int waterStatus, int bpmValue, int systemStatus) {

  float lat = gps.location.isValid() ? gps.location.lat() : lastLat;
  float lon = gps.location.isValid() ? gps.location.lng() : lastLon;
  int sat = gps.satellites.isValid() ? gps.satellites.value() : 0;
  int gpsMode = gps.location.isValid() ? 1 : 0;

  LoRa.beginPacket();

  // FORMAT:
  // DATA,ID,PACKET,LAT,LON,SAT,GPSMODE,WATERRAW,WATERSTATUS,BPM,HUMANSTATUS
  LoRa.print("DATA,");
  LoRa.print(WATCH_ID); LoRa.print(",");
  LoRa.print(packetNo); LoRa.print(",");
  LoRa.print(lat, 6); LoRa.print(",");
  LoRa.print(lon, 6); LoRa.print(",");
  LoRa.print(sat); LoRa.print(",");
  LoRa.print(gpsMode); LoRa.print(",");
  LoRa.print(waterRaw); LoRa.print(",");
  LoRa.print(waterStatus); LoRa.print(",");
  LoRa.print(bpmValue); LoRa.print(",");
  LoRa.print(systemStatus);

  LoRa.endPacket();

  Serial.println("📤 SENT");
}

// ---------------- WAIT FOR ACK ----------------
bool waitACK() {

  unsigned long t = millis();

  while (millis() - t < 1500) {

    int size = LoRa.parsePacket();

    if (size) {
      String ack = "";

      while (LoRa.available()) {
        ack += (char)LoRa.read();
      }

      ack.trim();

      if (ack == "ACK," + String(WATCH_ID) + "," + String(packetNo)) {
        return true;
      }
    }
  }

  return false;
}
