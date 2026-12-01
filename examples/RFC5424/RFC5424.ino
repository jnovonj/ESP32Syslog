#include <Arduino.h>
#include <WiFi.h>
#include <ESP32Syslog.h>
#include <time.h>

// --- Configuration ---
// Replace with your network credentials (or define via build_flags)
#ifndef WIFI_SSID
  #define WIFI_SSID "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASS
  #define WIFI_PASS "YOUR_WIFI_PASSWORD"
#endif

// IP Address of your Syslog server
IPAddress syslogServer(192, 168, 1, 100);

// Syslog port (default 514)
const uint16_t SYSLOG_PORT = 514;

// Device and application names for the logs
const char* DEVICE_HOSTNAME = "ESP32Syslog";
const char* APP_NAME = "MyApp";

// NTP Server configuration for accurate ISO 8601 timestamps (Recommended for RFC 5424)
const char* NTP_SERVER = "pool.ntp.org";
const long  GMT_OFFSET_SEC = 0;
const int   DAYLIGHT_OFFSET_SEC = 0;

// Create an instance of the library.
ESP32Syslog syslog;

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- ESP32Syslog RFC 5424 Example ---");

  // 1. Connect to WiFi
  Serial.printf("Connecting to %s ", WIFI_SSID);
  WiFi.mode(WIFI_MODE_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected.");
  Serial.printf("IP Address: %s\n", WiFi.localIP().toString().c_str());

  // 2. Synchronize Time via NTP
  configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);
  Serial.print("Synchronizing time...");
  struct tm timeinfo;
  while (!getLocalTime(&timeinfo)) {
    Serial.print(".");
    delay(100);
  }
  Serial.println("\nTime synchronized!");

  // 3. Syslog Initialization
  // Note: SYSLOG_PROTO_RFC5424 is available when SYSLOG_ENABLE_RFC5424 != 0 (default).
  syslog.begin(syslogServer, SYSLOG_PORT, DEVICE_HOSTNAME, APP_NAME, SYSLOG_PROTO_RFC5424);

  // Optional: Mirror logs to Serial (or any Stream); pass nullptr to disable.
  syslog.setSerial(&Serial);

  // 4. Optional RFC 5424 metadata
  syslog.setProcId("101");
  syslog.setSequenceEnabled(true);
  syslog.setStructuredData("[hw@32473 chip=\"ESP32-S3\" rev=\"1\"]");

  // 5. Send initial log
  SYSLOG_I("SETUP", "Initialization complete.");
}

void loop() {
  static uint32_t lastLogTime = 0;
  const uint32_t logInterval = 10000;
  uint32_t currentTime = millis();

  if (currentTime - lastLogTime >= logInterval) {
    lastLogTime = currentTime;
    uint32_t freeRam = ESP.getFreeHeap();
    char sdBuffer[128];
    snprintf(sdBuffer, sizeof(sdBuffer), "[hw@32473 ram=\"%u\" uptime=\"%lu\"]",
             static_cast<unsigned int>(freeRam), static_cast<unsigned long>(currentTime));
    syslog.setStructuredData(sdBuffer);
    SYSLOG_I("LOOP", "Uptime: %lu ms", static_cast<unsigned long>(currentTime));
  }

  // CRUCIAL: Keep calling processBuffer() in loop() to drain offline logs without blocking.
  syslog.processBuffer(1);
}