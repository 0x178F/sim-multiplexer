#include <Arduino.h>
#include <ETH.h>
#include <LittleFS.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>

#include "config.h"
#include "rs485_master.h"
#include "async_cmd.h"
#include "web_server.h"
#include "net_config.h"

IPAddress cfgIp(192, 168, 0, 20);
IPAddress cfgGw(192, 168, 0, 1);
IPAddress cfgSub(255, 255, 255, 0);
IPAddress cfgDns1(8, 8, 8, 8);
IPAddress cfgDns2(8, 8, 4, 4);

void onEthEvent(WiFiEvent_t event) {
  switch (event) {
    case ARDUINO_EVENT_ETH_START:
      Serial.println("[ETH] Started");
      ETH.setHostname("sim800c-master");
      break;
    case ARDUINO_EVENT_ETH_CONNECTED:
      Serial.println("[ETH] Connected");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      Serial.print("[ETH] IP: ");
      Serial.println(ETH.localIP());
      Serial.print("[ETH] MAC: ");
      Serial.println(ETH.macAddress());
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      Serial.println("[ETH] Disconnected");
      break;
    case ARDUINO_EVENT_ETH_STOP:
      Serial.println("[ETH] Stopped");
      break;
    default:
      break;
  }
}

/* Leaves dst untouched, and says so, when the stored value is not an address. */
static void applyIpField(IPAddress& dst, const char* value, const char* name) {
  uint8_t o[4];
  if (parseIpv4(value, o)) {
    dst = IPAddress(o[0], o[1], o[2], o[3]);
  } else {
    Serial.printf("[NET] %s is not an IPv4 address, keeping %s\n",
                  name, dst.toString().c_str());
  }
}

static void loadNetworkConfig() {
  File f = LittleFS.open("/config/network.json", "r");
  if (!f) {
    Serial.println("[NET] No config file, using defaults");
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, f)) {
    Serial.println("[NET] Config parse error, using defaults");
    f.close();
    return;
  }
  f.close();

  /* Each field is taken only if it parses whole. A rejected field keeps the
     compiled-in default instead of blending with it. */
  /* An absent key is left alone rather than defaulted here. Spelling the
     defaults again would give "no dns configured" two answers: the compiled-in
     ones when there is no config file, and whatever was written here when there
     is one without dns keys. */
  if (doc["ip"].is<const char*>())     applyIpField(cfgIp,   doc["ip"],     "ip");
  if (doc["gw"].is<const char*>())     applyIpField(cfgGw,   doc["gw"],     "gw");
  if (doc["subnet"].is<const char*>()) applyIpField(cfgSub,  doc["subnet"], "subnet");
  if (doc["dns1"].is<const char*>())   applyIpField(cfgDns1, doc["dns1"],   "dns1");
  if (doc["dns2"].is<const char*>())   applyIpField(cfgDns2, doc["dns2"],   "dns2");

  Serial.printf("[NET] Config loaded: %s\n", cfgIp.toString().c_str());
}

void setup() {

  pinMode(RS485_DE_PIN, OUTPUT);
  digitalWrite(RS485_DE_PIN, LOW);

  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== SIM800C ESP32 Master ===");

  if (!LittleFS.begin(true)) {
    Serial.println("[FS] LittleFS mount failed");
  } else {
    Serial.println("[FS] LittleFS mounted");
  }

  loadNetworkConfig();

  WiFi.onEvent(onEthEvent);
  ETH.begin(ETH_ADDR, ETH_POWER_PIN, ETH_MDC_PIN, ETH_MDIO_PIN, ETH_TYPE, ETH_CLK_MODE);
  ETH.config(cfgIp, cfgGw, cfgSub, cfgDns1, cfgDns2);

  rs485Init();
  asyncCmdInit();

  slaveManagerInit();

  slaveScan();

  webServerInit();

  ArduinoOTA.setHostname("sim800c-master");
  ArduinoOTA.onStart([]() { Serial.println("[OTA] Updating..."); });
  ArduinoOTA.onEnd([]() { Serial.println("[OTA] Done, rebooting"); });
  ArduinoOTA.onError([](ota_error_t e) { Serial.printf("[OTA] Error: %u\n", e); });
  ArduinoOTA.begin();

  Serial.println("[SETUP] Complete");
}

void loop() {
  ArduinoOTA.handle();
  delay(1);
}
