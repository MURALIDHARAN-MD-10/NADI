#include <SPI.h>
#include <LoRa.h>
#include <WiFi.h>
#include "Adafruit_MQTT.h"
#include "Adafruit_MQTT_Client.h"

// ===================================================
// LORA PINS
// ===================================================

#define SS    5
#define RST   14
#define DIO0  26

// ===================================================
// WIFI DETAILS
// ===================================================

#define WLAN_SSID       "Redmi Note 13 Pro 5G"
#define WLAN_PASS       "12345678"

// ===================================================
// ADAFRUIT IO DETAILS
// ===================================================

#define AIO_SERVER      "io.adafruit.com"
#define AIO_SERVERPORT  1883

#define IO_USERNAME     "kryptonix2026"
#define IO_KEY          "aio_QUkA65QWfBbc6MR0eKQ5GRYjTnWC"

// ===================================================
// MQTT SETUP
// ===================================================

WiFiClient client;
Adafruit_MQTT_Client mqtt(&client, AIO_SERVER, AIO_SERVERPORT, IO_USERNAME, IO_KEY);

// ===================================================
// ADAFRUIT IO FEEDS
// ===================================================

Adafruit_MQTT_Publish riskScoreFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/ai-risk-score");

Adafruit_MQTT_Publish riskLevelFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/ai-risk-level");

Adafruit_MQTT_Publish priorityFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/ai-priority");

Adafruit_MQTT_Publish alertMessageFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/ai-alert-messages");

Adafruit_MQTT_Publish decisionReasonFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/ai-decision-reason");

Adafruit_MQTT_Publish locationFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/nadi-location/csv");

Adafruit_MQTT_Publish bpmFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/nadi-bpm");

Adafruit_MQTT_Publish waterFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/nadi-water");

Adafruit_MQTT_Publish statusFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/nadi-status");

// Reusing flood-data feed as Watch & Victim Details
Adafruit_MQTT_Publish watchDetailsFeed =
  Adafruit_MQTT_Publish(&mqtt, IO_USERNAME "/feeds/flood-data");

// ===================================================
// UPLOAD TIMING
// ===================================================

unsigned long lastCloudUpload = 0;

// Keep 30000 to avoid Adafruit throttle warning
const unsigned long cloudInterval = 30000;

// Rolling decision reason page
int decisionPage = 0;

// ===================================================
// RECEIVED WATCH DATA VARIABLES
// ===================================================

int selectedWatchID = 0;
int selectedPacketNo = 0;

String selectedLat = "0.000000";
String selectedLon = "0.000000";
String selectedSat = "0";
String selectedGpsMode = "0";

String selectedWaterRaw = "0";
String selectedWaterStatus = "0";
String selectedBpmValue = "0";
String selectedHumanStatus = "0";

int selectedWaterPercent = 0;
int selectedRiskScore = 0;

int selectedRSSI = 0;
float selectedSNR = 0;

bool dataReceived = false;

// ===================================================
// DASHBOARD TEXT VARIABLES
// ===================================================

String selectedRiskLevel = "SAFE MONITORING";
String selectedPriorityText = "P0 - SAFE";
String selectedAlertMessage = "EN: Waiting for Rescue Watch data. | TA: Rescue Watch data காத்திருக்கிறது.";
String selectedWatchDetails = "Waiting for rescue watch data.";

// ===================================================
// FUNCTION DECLARATIONS
// ===================================================

void MQTT_connect();
void decodePacket(String data, int rssi, float snr);
void sendACK(int id, int pkt);
void uploadSelectedWatchData();

int calculateRiskScore(int waterStatus, int bpm, int humanStatus, int gpsLive);
String getRiskLevel(int score);
String getPriorityText(int score, int waterStatus, int humanStatus, int bpm);
String getAlertMessage(int score, int watchID);
String getPersonDetails(int watchID);
String getWaterText(int waterStatus);
String getHumanText(int humanStatus);
String getGpsText(int gpsMode);
int convertWaterRawToPercent(int raw);
String getRollingDecisionReason();

// ===================================================
// SETUP
// ===================================================

void setup() {
  Serial.begin(115200);
  delay(2000);

  Serial.println();
  Serial.println("======================================");
  Serial.println("   NADI-∞ RESCUELINK RX CONTROL UNIT");
  Serial.println("======================================");

  // ---------------- WIFI ----------------

  Serial.print("Connecting to WiFi: ");
  Serial.println(WLAN_SSID);

  WiFi.begin(WLAN_SSID, WLAN_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("✅ WiFi Connected");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());

  // ---------------- LORA ----------------

  Serial.println("Initializing LoRa Receiver...");

  LoRa.setPins(SS, RST, DIO0);

  if (!LoRa.begin(433E6)) {
    Serial.println("❌ LoRa RX FAIL");
    Serial.println("Check LoRa wiring, power supply, antenna, and frequency.");
    while (1);
  }

  Serial.println("✅ LoRa RX READY at 433 MHz");

  // ---------------- MQTT ----------------

  MQTT_connect();

  Serial.println("✅ RX IOT GATEWAY READY");
}

// ===================================================
// LOOP
// ===================================================

void loop() {

  MQTT_connect();

  int packetSize = LoRa.parsePacket();

  if (packetSize) {

    String data = "";

    while (LoRa.available()) {
      char c = (char)LoRa.read();

      if (c >= 32 && c <= 126) {
        data += c;
      }
    }

    data.trim();

    Serial.println();
    Serial.println("📡 LoRa Packet Received:");
    Serial.println(data);

    if (!data.startsWith("DATA,")) {
      Serial.println("⚠️ Invalid packet ignored.");
      return;
    }

    int rssi = LoRa.packetRssi();
    float snr = LoRa.packetSnr();

    decodePacket(data, rssi, snr);
  }

  if (millis() - lastCloudUpload >= cloudInterval) {
    uploadSelectedWatchData();
    lastCloudUpload = millis();
  }
}

// ===================================================
// DECODE LORA PACKET
// Packet Format:
// DATA,WatchID,PacketNo,Lat,Lon,Sat,GPSMode,WaterRaw,WaterStatus,BPM,HumanStatus
// ===================================================

void decodePacket(String d, int rssi, float snr) {

  int index[10];
  int start = 0;

  for (int k = 0; k < 10; k++) {
    index[k] = d.indexOf(',', start);

    if (index[k] == -1) {
      Serial.println("❌ Packet format error");
      return;
    }

    start = index[k] + 1;
  }

  int watchID = d.substring(index[0] + 1, index[1]).toInt();
  int packetNo = d.substring(index[1] + 1, index[2]).toInt();

  String lat = d.substring(index[2] + 1, index[3]);
  String lon = d.substring(index[3] + 1, index[4]);
  String sat = d.substring(index[4] + 1, index[5]);
  String gpsMode = d.substring(index[5] + 1, index[6]);

  String waterRaw = d.substring(index[6] + 1, index[7]);
  String waterStatus = d.substring(index[7] + 1, index[8]);
  String bpmValue = d.substring(index[8] + 1, index[9]);
  String humanStatus = d.substring(index[9] + 1);

  int waterRawInt = waterRaw.toInt();
  int waterStatusInt = waterStatus.toInt();
  int bpmInt = bpmValue.toInt();
  int humanStatusInt = humanStatus.toInt();
  int gpsLive = gpsMode.toInt();

  int waterPercent = convertWaterRawToPercent(waterRawInt);

  selectedRiskScore = calculateRiskScore(waterStatusInt, bpmInt, humanStatusInt, gpsLive);

  selectedWatchID = watchID;
  selectedPacketNo = packetNo;

  selectedLat = lat;
  selectedLon = lon;
  selectedSat = sat;
  selectedGpsMode = gpsMode;

  selectedWaterRaw = waterRaw;
  selectedWaterStatus = waterStatus;
  selectedBpmValue = bpmValue;
  selectedHumanStatus = humanStatus;

  selectedWaterPercent = waterPercent;

  selectedRSSI = rssi;
  selectedSNR = snr;

  selectedRiskLevel = getRiskLevel(selectedRiskScore);
  selectedPriorityText = getPriorityText(selectedRiskScore, waterStatusInt, humanStatusInt, bpmInt);
  selectedAlertMessage = getAlertMessage(selectedRiskScore, selectedWatchID);

  String personDetails = getPersonDetails(selectedWatchID);
  String waterText = getWaterText(waterStatusInt);
  String humanText = getHumanText(humanStatusInt);
  String gpsText = getGpsText(gpsLive);

  selectedWatchDetails =
    "⌚ Watch ID:" + String(selectedWatchID) +
    " | " + personDetails +
    " | ❤️ BPM:" + selectedBpmValue +
    " | 🌊 Water:" + String(selectedWaterPercent) + "%" +
    " | 📍 GPS:" + gpsText +
    " | RSSI:" + String(selectedRSSI) +
    " | SNR:" + String(selectedSNR, 1);

  dataReceived = true;

  sendACK(watchID, packetNo);

  Serial.println("---------- DECODED WATCH DATA ----------");

  Serial.print("Watch ID: ");
  Serial.println(selectedWatchID);

  Serial.print("Packet No: ");
  Serial.println(selectedPacketNo);

  Serial.print("Latitude: ");
  Serial.println(selectedLat);

  Serial.print("Longitude: ");
  Serial.println(selectedLon);

  Serial.print("Satellites: ");
  Serial.println(selectedSat);

  Serial.print("GPS Mode: ");
  Serial.println(gpsText);

  Serial.print("Water Raw: ");
  Serial.println(selectedWaterRaw);

  Serial.print("Water Level: ");
  Serial.print(selectedWaterPercent);
  Serial.println("%");

  Serial.print("Water Status: ");
  Serial.println(waterText);

  Serial.print("BPM: ");
  Serial.println(selectedBpmValue);

  Serial.print("Human Status: ");
  Serial.println(humanText);

  Serial.print("Risk Score: ");
  Serial.println(selectedRiskScore);

  Serial.print("Mission Status: ");
  Serial.println(selectedRiskLevel);

  Serial.print("Priority: ");
  Serial.println(selectedPriorityText);

  Serial.print("RSSI: ");
  Serial.println(selectedRSSI);

  Serial.print("SNR: ");
  Serial.println(selectedSNR);

  Serial.println("----------------------------------------");
}

// ===================================================
// SEND ACK TO WATCH TX
// ===================================================

void sendACK(int id, int pkt) {

  delay(50);

  LoRa.beginPacket();
  LoRa.print("ACK,");
  LoRa.print(id);
  LoRa.print(",");
  LoRa.print(pkt);
  LoRa.endPacket();

  Serial.println("✅ ACK Sent");
}

// ===================================================
// RISK SCORE CALCULATION
// ===================================================

int calculateRiskScore(int waterStatus, int bpm, int humanStatus, int gpsLive) {

  int score = 0;

  if (humanStatus == 2) {
    score += 50;
  }
  else if (humanStatus == 1) {
    score += 30;
  }

  if (waterStatus == 2) {
    score += 30;
  }
  else if (waterStatus == 1) {
    score += 15;
  }

  if (bpm > 120 || (bpm < 50 && bpm != 0)) {
    score += 15;
  }

  if (gpsLive == 1) {
    score += 5;
  }

  if (score > 100) {
    score = 100;
  }

  return score;
}

// ===================================================
// DASHBOARD TEXT FUNCTIONS
// ===================================================

String getRiskLevel(int score) {

  if (score <= 30) {
    return "SAFE MONITORING";
  }
  else if (score <= 60) {
    return "WATCH WARNING";
  }
  else if (score <= 80) {
    return "HUMAN EMERGENCY";
  }
  else {
    return "CRITICAL RESCUE MODE";
  }
}

String getPriorityText(int score, int waterStatus, int humanStatus, int bpm) {

  if (humanStatus == 2 || score > 80) {
    return "P4 - IMMEDIATE RESCUE";
  }

  if (bpm > 120 || (bpm < 50 && bpm != 0)) {
    return "P3 - HUMAN RESCUE REQUIRED";
  }

  if (waterStatus >= 1 && score <= 60) {
    return "P2 - WATER CONTACT ALERT";
  }

  if (score <= 30) {
    return "P0 - SAFE";
  }

  return "P1 - WATCH WARNING";
}

String getAlertMessage(int score, int watchID) {

  if (score <= 30) {
    return "EN: Rescue Watch ID " + String(watchID) +
           " is in safe monitoring mode. | TA: Rescue Watch ID " +
           String(watchID) + " பாதுகாப்பான கண்காணிப்பு நிலையில் உள்ளது.";
  }
  else if (score <= 60) {
    return "EN: Warning from Rescue Watch ID " + String(watchID) +
           ". Monitor victim condition and live location. | TA: Rescue Watch ID " +
           String(watchID) + " இலிருந்து எச்சரிக்கை. நபரின் நிலை மற்றும் GPS இடத்தை கண்காணிக்கவும்.";
  }
  else if (score <= 80) {
    return "EN: Emergency from Rescue Watch ID " + String(watchID) +
           ". Rescue support may be required. | TA: Rescue Watch ID " +
           String(watchID) + " இலிருந்து அவசர எச்சரிக்கை. மீட்பு உதவி தேவைப்படலாம்.";
  }
  else {
    return "EN: Critical rescue alert from Rescue Watch ID " + String(watchID) +
           ". Move rescue team to live GPS location immediately. | TA: Rescue Watch ID " +
           String(watchID) + " இலிருந்து மிக அவசர எச்சரிக்கை. மீட்பு குழு உடனே GPS இடத்திற்கு செல்ல வேண்டும்.";
  }
}

String getPersonDetails(int watchID) {

  if (watchID == 1) {
    return "👤 Person: Person A | 📞 Phone: 98765xxxxx | 📍 Area: Zone A";
  }
  else if (watchID == 2) {
    return "👤 Person: Person B | 📞 Phone: 98765xxxxx | 📍 Area: Zone B";
  }
  else if (watchID == 3) {
    return "👤 Person: Person C | 📞 Phone: 98765xxxxx | 📍 Area: Zone C";
  }
  else {
    return "👤 Person: Unknown | 📞 Phone: N/A | 📍 Area: Unknown";
  }
}

String getWaterText(int waterStatus) {

  if (waterStatus == 0) {
    return "Dry/Safe";
  }
  else if (waterStatus == 1) {
    return "Water Detected";
  }
  else if (waterStatus == 2) {
    return "Danger";
  }
  else {
    return "Unknown";
  }
}

String getHumanText(int humanStatus) {

  if (humanStatus == 0) {
    return "Normal";
  }
  else if (humanStatus == 1) {
    return "Warning";
  }
  else if (humanStatus == 2) {
    return "Emergency";
  }
  else {
    return "Unknown";
  }
}

String getGpsText(int gpsMode) {

  if (gpsMode == 1) {
    return "LIVE";
  }
  else {
    return "LKP";
  }
}

// ===================================================
// WATER RAW TO PERCENTAGE
// ===================================================

int convertWaterRawToPercent(int raw) {

  raw = constrain(raw, 0, 4095);

  int percent = map(raw, 0, 4095, 0, 100);

  percent = constrain(percent, 0, 100);

  return percent;
}

// ===================================================
// ROLLING DECISION REASON TEXT
// ===================================================

String getRollingDecisionReason() {

  String rollingText = "";

  if (decisionPage == 0) {

    rollingText =
      "🧠 Watch ID:" + String(selectedWatchID) +
      " | 👤 Person A | 📞 98765xxxxx | 📍 Zone A";
  }

  else if (decisionPage == 1) {

    rollingText =
      "❤️ BPM:" + selectedBpmValue +
      " | 🌊 Water:" + String(selectedWaterPercent) + "%" +
      " | Water:" + getWaterText(selectedWaterStatus.toInt()) +
      " | 🧍 Human:" + getHumanText(selectedHumanStatus.toInt()) +
      " | 📍 GPS:" + getGpsText(selectedGpsMode.toInt());
  }

  else {

    rollingText =
      "✅ Reason: Risk calculated using BPM + water contact + GPS + human safety | 🆘 Action: " +
      selectedPriorityText;
  }

  decisionPage++;

  if (decisionPage > 2) {
    decisionPage = 0;
  }

  return rollingText;
}

// ===================================================
// UPLOAD DATA TO ADAFRUIT IO
// ===================================================

void uploadSelectedWatchData() {

  if (!mqtt.connected()) {
    Serial.println("⚠️ MQTT not connected. Upload skipped.");
    return;
  }

  if (!dataReceived) {
    Serial.println("⚠️ No Rescue Watch data received yet. Upload skipped.");
    return;
  }

  Serial.println();
  Serial.println("☁️ Uploading Rescue Watch Data to Adafruit IO...");

  String gpsCSV = "1," + selectedLat + "," + selectedLon + ",0";

  String rollingDecisionReason = getRollingDecisionReason();

  Serial.print("GPS CSV: ");
  Serial.println(gpsCSV);

  Serial.print("Risk Score: ");
  Serial.println(selectedRiskScore);

  Serial.print("Mission Status: ");
  Serial.println(selectedRiskLevel);

  Serial.print("Priority: ");
  Serial.println(selectedPriorityText);

  Serial.print("Rolling Decision Reason: ");
  Serial.println(rollingDecisionReason);

  bool ok1 = riskScoreFeed.publish((int32_t)selectedRiskScore);
  bool ok2 = riskLevelFeed.publish(selectedRiskLevel.c_str());
  bool ok3 = priorityFeed.publish(selectedPriorityText.c_str());
  bool ok4 = alertMessageFeed.publish(selectedAlertMessage.c_str());

  // Rolling Decision Reason
  bool ok5 = decisionReasonFeed.publish(rollingDecisionReason.c_str());

  bool ok6 = locationFeed.publish(gpsCSV.c_str());
  bool ok7 = bpmFeed.publish((int32_t)selectedBpmValue.toInt());
  bool ok8 = waterFeed.publish((int32_t)selectedWaterStatus.toInt());
  bool ok9 = statusFeed.publish((int32_t)selectedHumanStatus.toInt());
  bool ok10 = watchDetailsFeed.publish(selectedWatchDetails.c_str());

  if (ok1 && ok2 && ok3 && ok4 && ok5 && ok6 && ok7 && ok8 && ok9 && ok10) {
    Serial.println("✅ Rescue Watch Data Uploaded Successfully");
  } else {
    Serial.println("❌ Some Rescue Watch Data Upload Failed");
  }

  Serial.println("----------------------------------------");
}

// ===================================================
// MQTT CONNECTION
// ===================================================

void MQTT_connect() {

  if (mqtt.connected()) {
    return;
  }

  Serial.print("Connecting to Adafruit IO MQTT... ");

  int8_t ret;

  while ((ret = mqtt.connect()) != 0) {
    Serial.println(mqtt.connectErrorString(ret));
    Serial.println("Retrying MQTT in 5 seconds...");
    mqtt.disconnect();
    delay(5000);
  }

  Serial.println("✅ MQTT Connected");
}