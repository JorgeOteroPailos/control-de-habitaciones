#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ---------- CONFIG ----------
#define SIMULAR 1                 // 1 = simulate, 0 = real relay + button
const char* WIFI_SSID = "";       // fill in locally, do NOT commit
const char* WIFI_PASS = "";
const char* MQTT_HOST = "test.mosquitto.org";
const int   MQTT_PORT = 1883;

const char* HABITACION = "hab1";
const int PIN_RELE  = 3;          // ESP32-S3 (GPIO 13 in Fritzing/ESP32-E)
const int PIN_BOTON = 38;         // ESP32-S3 (GPIO 4 in Fritzing/ESP32-E)
const bool RELE_ACTIVO_BAJO = false;

String topicSensores, topicActuadores;
String clientId = "roomsenseg3-nodo5-mohamed";

WiFiClient espClient;
PubSubClient client(espClient);
bool releOn = false;

void aplicarRele(bool on) {
  releOn = on;
#if SIMULAR
  Serial.printf("[SIM] Calefaccion -> %s\n", on ? "ON" : "OFF");
#else
  digitalWrite(PIN_RELE, (on != RELE_ACTIVO_BAJO) ? HIGH : LOW);
  Serial.printf("Calefaccion -> %s\n", on ? "ON" : "OFF");
#endif
}

bool leerPulsador() {
#if SIMULAR
  static unsigned long t = 0;
  static bool v = false;
  if (millis() - t > 60000) { t = millis(); v = !v; }
  return v;
#else
  return digitalRead(PIN_BOTON) == LOW;
#endif
}

void publicarEstado(bool pulsador) {
  JsonDocument doc;
  doc["habitacion"] = HABITACION;
  doc["nodo"] = "rele_pulsador";
  doc["pulsador"] = pulsador;
  doc["rele"] = releOn ? "ON" : "OFF";
  char buf[160];
  serializeJson(doc, buf);
  client.publish(topicSensores.c_str(), buf);
  Serial.printf("[MQTT] -> %s %s\n", topicSensores.c_str(), buf);
}

void callback(char* topic, byte* payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) return;
  const char* act = doc["actuador"] | "";
  const char* val = doc["valor"] | "";
  if (strcmp(act, "clima") == 0 || strcmp(act, "calefaccion") == 0) {
    aplicarRele(strcmp(val, "ON") == 0);
  }
}

void reconnect() {
  while (!client.connected()) {
    Serial.print("[MQTT] conectando...");
    if (client.connect(clientId.c_str())) {
      Serial.println("OK");
      client.subscribe(topicActuadores.c_str());
    } else {
      Serial.printf("error=%d, reintento en 5s\n", client.state());
      delay(5000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RELE, OUTPUT);
  pinMode(PIN_BOTON, INPUT_PULLUP);
  aplicarRele(false);

  topicSensores   = String("roomsenseg3/") + HABITACION + "/sensores";
  topicActuadores = String("roomsenseg3/") + HABITACION + "/actuadores";

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println("\nWiFi OK");
  client.setServer(MQTT_HOST, MQTT_PORT);
  client.setCallback(callback);
}

bool pulsadorAnt = false;
unsigned long ultimoPub = 0;

void loop() {
  if (!client.connected()) reconnect();
  client.loop();

  bool p = leerPulsador();
  if (p != pulsadorAnt) {
    pulsadorAnt = p;
    publicarEstado(p);
    ultimoPub = millis();
  }
  if (millis() - ultimoPub > 10000) {
    ultimoPub = millis();
    publicarEstado(p);
  }
}