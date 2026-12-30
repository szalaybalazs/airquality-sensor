#include <Arduino.h>
#include <Wire.h>
#include <PubSubClient.h>
#include <math.h>
#include <SensirionI2cSen66.h>

#if defined(ESP8266)
  #include <ESP8266WiFi.h>
  #include <ESP8266WebServer.h>
  ESP8266WebServer server(80);
  const int SDA_PIN = 4;  // NodeMCU D2
  const int SCL_PIN = 5;  // NodeMCU D1
#else
  #include <WiFi.h>
  #include <WebServer.h>
  WebServer server(80);
  const int SDA_PIN = 21;
  const int SCL_PIN = 22;
#endif

#include "index_html.h"
#include "credentials.h"

const char* HOSTNAME = "SEN66-sensor-1";

// Slow on purpose for the weak internal pull-ups. Use 100000 with external 10k.
const uint32_t I2C_HZ = 20000;
const uint32_t READ_INTERVAL_MS = 1000;
const uint32_t SENSOR_RETRY_MS = 5000;
const uint32_t MQTT_RETRY_MS = 15000;
const uint32_t MQTT_SETTLE_MS = 1500;
const uint32_t SLEEP_MIN_INTERVAL_S = 120;
const uint32_t STAY_AWAKE_AFTER_POWER_ON_MS = 120000;
const uint32_t GIVE_UP_AFTER_WAKE_MS = 45000;

SensirionI2cSen66 sensor;
WiFiClient mqttSocket;
PubSubClient mqtt(mqttSocket);
String deviceId;
String stateTopic;
String statusTopic;
String settingsTopic;
String commandPrefix;
uint32_t lastMqttAttempt = 0;
uint32_t mqttConnectedAt = 0;
uint32_t lastPublish = 0;
bool mqttWasConnected = false;
bool published = false;
bool discoveryPending = true;
bool settingsPending = true;

// Changed from Home Assistant. The broker keeps the values across restarts.
struct Settings {
  uint32_t intervalS = 10;
  bool sleep = false;
  float tempOffset = 0;
  uint32_t altitudeM = 0;
};
Settings settings;
bool sensorSettingsPending = false;
bool wokeFromSleep = false;

struct Reading {
  float pm1 = NAN, pm25 = NAN, pm4 = NAN, pm10 = NAN;
  float rh = NAN, temp = NAN, voc = NAN, nox = NAN, co2 = NAN;
};

Reading latest;
uint32_t sampleCount = 0;
String sensorError = "starting";
bool sensorRunning = false;
uint8_t failedReads = 0;
uint32_t lastRead = 0;
uint32_t lastStartAttempt = 0;

bool check(int16_t err, const char* step) {
  if (err == 0) return true;
  char msg[64];
  errorToString(err, msg, sizeof msg);
  sensorError = String(step) + ": " + msg;
  Serial.println("Sensor error, " + sensorError);
  return false;
}

void startSensor() {
  lastStartAttempt = millis();
  sensorRunning = false;
  if (!check(sensor.deviceReset(), "reset")) return;
  delay(1200);
  if (!check(sensor.startContinuousMeasurement(), "start")) return;
  delay(1100);
  sensorRunning = true;
  sensorSettingsPending = true;
  failedReads = 0;
  lastRead = millis();
}

// Both can be changed while measuring, unlike the sensor's own altitude setting.
bool applySensorSettings() {
  int16_t offset = lroundf(settings.tempOffset * 200);
  uint16_t pressure = lroundf(1013.25f * powf(1 - 2.25577e-5f * settings.altitudeM, 5.25588f));
  return check(sensor.setTemperatureOffsetParameters(offset, 0, 0, 0), "temperature offset") &&
         check(sensor.setAmbientPressure(pressure), "pressure");
}

// The sensor sends 0xFFFF / 0x7FFF while a value is not ready yet.
float fromU16(uint16_t raw, float scale) { return raw == 0xFFFF ? NAN : raw / scale; }
float fromI16(int16_t raw, float scale) { return raw == 0x7FFF ? NAN : raw / scale; }

void readSensor() {
  uint16_t pm1, pm25, pm4, pm10, co2;
  int16_t rh, temp, voc, nox;
  sampleCount++;

  if (sensorSettingsPending && applySensorSettings()) sensorSettingsPending = false;

  if (!check(sensor.readMeasuredValuesAsIntegers(pm1, pm25, pm4, pm10, rh, temp, voc, nox, co2), "read")) {
    latest = Reading();
    if (++failedReads >= 5) sensorRunning = false;
    return;
  }

  failedReads = 0;
  sensorError = "";
  latest.pm1 = fromU16(pm1, 10);
  latest.pm25 = fromU16(pm25, 10);
  latest.pm4 = fromU16(pm4, 10);
  latest.pm10 = fromU16(pm10, 10);
  latest.rh = fromI16(rh, 100);
  latest.temp = fromI16(temp, 200);
  latest.voc = fromI16(voc, 10);
  latest.nox = fromI16(nox, 10);
  latest.co2 = fromU16(co2, 1);

  Serial.print("http://");
  Serial.print(WiFi.localIP());
  Serial.printf("  PM2.5 %.1f  PM10 %.1f  RH %.1f  T %.2f  VOC %.0f  NOx %.0f  CO2 %.0f\n",
                latest.pm25, latest.pm10, latest.rh, latest.temp, latest.voc, latest.nox, latest.co2);
}

String jsonNumber(float v, int decimals) {
  return isnan(v) ? String("null") : String(v, decimals);
}

String readingsJson() {
  String json;
  json.reserve(256);
  json = "{\"n\":" + String(sampleCount);
  json += ",\"error\":\"" + sensorError + "\"";
  json += ",\"pm1\":" + jsonNumber(latest.pm1, 1);
  json += ",\"pm25\":" + jsonNumber(latest.pm25, 1);
  json += ",\"pm4\":" + jsonNumber(latest.pm4, 1);
  json += ",\"pm10\":" + jsonNumber(latest.pm10, 1);
  json += ",\"rh\":" + jsonNumber(latest.rh, 2);
  json += ",\"temp\":" + jsonNumber(latest.temp, 2);
  json += ",\"voc\":" + jsonNumber(latest.voc, 1);
  json += ",\"nox\":" + jsonNumber(latest.nox, 1);
  json += ",\"co2\":" + jsonNumber(latest.co2, 0);
  json += "}";
  return json;
}

void handleData() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", readingsJson());
}

struct Entity {
  const char* key;
  const char* name;
  const char* unit;
  const char* deviceClass;
  uint8_t decimals;
};

const Entity ENTITIES[] = {
  {"pm1", "PM1", "µg/m³", "pm1", 1},
  {"pm25", "PM2.5", "µg/m³", "pm25", 1},
  {"pm4", "PM4", "µg/m³", "", 1},
  {"pm10", "PM10", "µg/m³", "pm10", 1},
  {"co2", "CO2", "ppm", "carbon_dioxide", 0},
  {"temp", "Temperature", "°C", "temperature", 1},
  {"rh", "Humidity", "%", "humidity", 1},
  {"voc", "VOC index", "", "", 0},
  {"nox", "NOx index", "", "", 0},
};

String jsonField(const char* key, const String& value) {
  return ",\"" + String(key) + "\":\"" + value + "\"";
}

void publishEntity(const char* component, const char* key, const char* name, const String& extra) {
  String json;
  json.reserve(900);
  json = "{\"name\":\"" + String(name) + "\"";
  json += jsonField("unique_id", deviceId + "_" + key);
  json += jsonField("availability_topic", statusTopic);
  json += extra;
  json += ",\"device\":{\"identifiers\":[\"" + deviceId + "\"]";
  json += jsonField("name", HOSTNAME);
  json += jsonField("manufacturer", "Sensirion");
  json += jsonField("model", "SEN66");
  json += jsonField("configuration_url", "http://" + WiFi.localIP().toString());
  json += "}}";

  String topic = "homeassistant/" + String(component) + "/" + deviceId + "/" + key + "/config";
  if (!mqtt.publish(topic.c_str(), json.c_str(), true)) Serial.println("MQTT discovery failed for " + topic);
}

// "retain" makes the broker hold a change until the board wakes up.
void publishSetting(const char* component, const char* key, const char* name, const String& extra) {
  String json = jsonField("state_topic", settingsTopic);
  json += jsonField("command_topic", commandPrefix + key);
  json += jsonField("value_template", "{{ value_json." + String(key) + " }}");
  json += jsonField("entity_category", "config");
  json += ",\"retain\":true";
  publishEntity(component, key, name, json + extra);
}

void publishDiscovery() {
  for (const Entity& e : ENTITIES) {
    String json = jsonField("state_topic", stateTopic);
    json += jsonField("value_template", "{{ value_json." + String(e.key) + " }}");
    json += jsonField("state_class", "measurement");
    json += ",\"suggested_display_precision\":" + String(e.decimals);
    json += ",\"expire_after\":" + String(settings.intervalS * 2 + 60);
    if (e.unit[0]) json += jsonField("unit_of_measurement", e.unit);
    if (e.deviceClass[0]) json += jsonField("device_class", e.deviceClass);
    else json += jsonField("icon", "mdi:air-filter");
    publishEntity("sensor", e.key, e.name, json);
  }

  publishSetting("number", "interval", "Update interval",
                 ",\"min\":1,\"max\":3600,\"step\":1,\"mode\":\"box\",\"unit_of_measurement\":\"s\",\"icon\":\"mdi:timer-outline\"");
  publishSetting("number", "temp_offset", "Temperature offset",
                 ",\"min\":-10,\"max\":10,\"step\":0.1,\"mode\":\"box\",\"unit_of_measurement\":\"°C\",\"icon\":\"mdi:thermometer-plus\"");
  publishSetting("number", "altitude", "Altitude",
                 ",\"min\":0,\"max\":3000,\"step\":1,\"mode\":\"box\",\"unit_of_measurement\":\"m\",\"icon\":\"mdi:image-filter-hdr\"");
#if defined(ESP8266)
  publishSetting("switch", "sleep", "Deep sleep", ",\"icon\":\"mdi:power-sleep\"");
#endif
}

void publishSettings() {
  String json = "{\"interval\":" + String(settings.intervalS);
  json += ",\"temp_offset\":" + String(settings.tempOffset, 1);
  json += ",\"altitude\":" + String(settings.altitudeM);
  json += ",\"sleep\":\"" + String(settings.sleep ? "ON" : "OFF") + "\"}";
  mqtt.publish(settingsTopic.c_str(), json.c_str(), true);
}

void onMqttMessage(char* topic, uint8_t* payload, unsigned int length) {
  char text[16];
  if (length == 0 || length >= sizeof text) return;
  memcpy(text, payload, length);
  text[length] = '\0';

  String key = String(topic).substring(commandPrefix.length());
  Settings before = settings;

  if (key == "sleep") {
#if defined(ESP8266)
    if (!strcmp(text, "ON")) settings.sleep = true;
    if (!strcmp(text, "OFF")) settings.sleep = false;
#endif
  } else {
    char* end;
    float value = strtod(text, &end);
    if (end == text || *end != '\0' || !isfinite(value)) return;
    if (key == "interval") settings.intervalS = lroundf(constrain(value, 1.0f, 3600.0f));
    if (key == "temp_offset") settings.tempOffset = constrain(value, -10.0f, 10.0f);
    if (key == "altitude") settings.altitudeM = lroundf(constrain(value, 0.0f, 3000.0f));
  }

  settingsPending = true;
  if (settings.intervalS != before.intervalS) discoveryPending = true;
  if (settings.tempOffset != before.tempOffset || settings.altitudeM != before.altitudeM) sensorSettingsPending = true;
  Serial.printf("Setting %s = %s\n", key.c_str(), text);
}

void setupMqtt() {
  deviceId = HOSTNAME;
  deviceId.toLowerCase();
  deviceId.replace("-", "_");
  stateTopic = deviceId + "/state";
  statusTopic = deviceId + "/status";
  settingsTopic = deviceId + "/settings";
  commandPrefix = deviceId + "/set/";
  mqtt.setServer(mqtt_host, mqtt_port);
  mqtt.setCallback(onMqttMessage);
  mqtt.setBufferSize(1024);
  mqtt.setSocketTimeout(3);
#if defined(ESP8266)
  mqttSocket.setTimeout(2000);
#endif
  lastMqttAttempt = millis() - MQTT_RETRY_MS;
}

void handleMqtt() {
  if (mqtt_host[0] == '\0' || WiFi.status() != WL_CONNECTED) return;

  if (!mqtt.connected()) {
    if (mqttWasConnected) {
      mqttWasConnected = false;
      Serial.println("MQTT connection lost");
    }
    if (millis() - lastMqttAttempt < MQTT_RETRY_MS) return;
    const char* user = mqtt_user[0] ? mqtt_user : nullptr;
    const char* pass = mqtt_user[0] ? mqtt_password : nullptr;
    bool connected = mqtt.connect(HOSTNAME, user, pass, statusTopic.c_str(), 0, true, "offline");
    lastMqttAttempt = millis();
    if (!connected) {
      Serial.printf("MQTT connection failed, code %d\n", mqtt.state());
      return;
    }
    Serial.println("MQTT connected");
    mqttWasConnected = true;
    mqttConnectedAt = millis();
    mqtt.publish(statusTopic.c_str(), "online", true);
    mqtt.subscribe((commandPrefix + "+").c_str());
    if (!wokeFromSleep) discoveryPending = settingsPending = true;
    published = false;
  }

  mqtt.loop();
  if (millis() - mqttConnectedAt < MQTT_SETTLE_MS) return;

  if (discoveryPending) {
    discoveryPending = false;
    publishDiscovery();
  }
  if (settingsPending) {
    settingsPending = false;
    publishSettings();
  }

  bool due = !published || millis() - lastPublish >= settings.intervalS * 1000;
  bool ready = sampleCount > 0 && (!wokeFromSleep || sensorError == "");
  if (due && ready && mqtt.publish(stateTopic.c_str(), readingsJson().c_str(), true)) {
    lastPublish = millis();
    published = true;
  }
}

#if defined(ESP8266)
// Survives deep sleep, but not a power cut.
struct SleepMemory {
  uint32_t magic;
  uint32_t intervalS;
  float tempOffset;
  uint32_t altitudeM;
  uint32_t sensorRunning;
  uint32_t magicInverted;
};
const uint32_t SLEEP_MAGIC = 0x5E66A001;

bool restoreAfterSleep() {
  if (ESP.getResetInfoPtr()->reason != REASON_DEEP_SLEEP_AWAKE) return false;
  SleepMemory m;
  if (!ESP.rtcUserMemoryRead(0, (uint32_t*)&m, sizeof m)) return false;
  if (m.magic != SLEEP_MAGIC || m.magicInverted != ~SLEEP_MAGIC) return false;
  settings.sleep = true;
  settings.intervalS = m.intervalS;
  settings.tempOffset = m.tempOffset;
  settings.altitudeM = m.altitudeM;
  sensorRunning = m.sensorRunning;
  discoveryPending = settingsPending = false;
  return true;
}

void goToSleep(uint32_t seconds) {
  SleepMemory m = {SLEEP_MAGIC, settings.intervalS, settings.tempOffset, settings.altitudeM,
                   sensorRunning && !sensorSettingsPending, ~SLEEP_MAGIC};
  ESP.rtcUserMemoryWrite(0, (uint32_t*)&m, sizeof m);
  Serial.printf("Sleeping for %u s\n", (unsigned)seconds);
  Serial.flush();
  mqtt.disconnect();
  delay(100);
  ESP.deepSleep(seconds * 1000000ULL);
}

void handleSleep() {
  if (!settings.sleep || settings.intervalS < SLEEP_MIN_INTERVAL_S) return;
  if (!wokeFromSleep && millis() < STAY_AWAKE_AFTER_POWER_ON_MS) return;

  if (published && mqtt.connected() && !settingsPending && !discoveryPending && !sensorSettingsPending) {
    uint32_t sincePublish = (millis() - lastPublish) / 1000;
    if (sincePublish + 30 < settings.intervalS) goToSleep(settings.intervalS - sincePublish);
  } else if (wokeFromSleep && millis() > GIVE_UP_AFTER_WAKE_MS) {
    goToSleep(settings.intervalS);
  }
}
#endif

void setup() {
  Serial.begin(115200);
  Serial.println("\n\nSEN66 web server");
#if defined(ESP8266)
  wokeFromSleep = restoreAfterSleep();
#endif

#if defined(ESP8266)
  WiFi.mode(WIFI_STA);
  WiFi.hostname(HOSTNAME);
#else
  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
#endif
  WiFi.begin(ssid, password);
  Serial.print("Connecting to Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
#if defined(ESP8266)
    if (wokeFromSleep && millis() > GIVE_UP_AFTER_WAKE_MS) goToSleep(settings.intervalS);
#endif
  }
  Serial.print("\nOpen http://");
  Serial.println(WiFi.localIP());

  server.on("/", []() { server.send_P(200, "text/html", INDEX_HTML); });
  server.on("/data", handleData);
  server.onNotFound([]() { server.send(404, "text/plain", "Not found"); });
  server.begin();

  setupMqtt();

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(I2C_HZ);
#if defined(ESP8266)
  Wire.setClockStretchLimit(200000);
#endif
  sensor.begin(Wire, SEN66_I2C_ADDR_6B);
  if (sensorRunning) lastRead = millis() - READ_INTERVAL_MS;
  else startSensor();
}

void loop() {
  server.handleClient();
  handleMqtt();

  if (sensorRunning) {
    if (millis() - lastRead >= READ_INTERVAL_MS) {
      lastRead += READ_INTERVAL_MS;
      if (millis() - lastRead >= READ_INTERVAL_MS) lastRead = millis();
      readSensor();
    }
  } else if (millis() - lastStartAttempt >= SENSOR_RETRY_MS) {
    startSensor();
  }
#if defined(ESP8266)
  handleSleep();
#endif
  delay(1);
}
