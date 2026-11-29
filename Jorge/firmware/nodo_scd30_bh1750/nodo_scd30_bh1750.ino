// Nodo RoomSense de sensores ambientales: SCD30 (CO2, temperatura, humedad) + BH1750 (luz).
// Placa: FireBeetle 2 ESP32-S3 (en el IDE: "DFRobot Firebeetle 2 ESP32-S3").
// Bus I2C en los pines SDA=GPIO1 y SCL=GPIO2 de la placa.
//
// Publica cada 10 s en roomsenseg3/<hab>/sensores un JSON con las mismas claves que el
// simulador de Node-RED (temperatura, humedad, co2, luz), así que el dashboard lo muestra
// sin cambios. Es un nodo solo de sensores: no recibe órdenes (los actuadores van en otro nodo).
//
// Los drivers del SCD30 y del BH1750 son los de Sistemas Encaixados (proyecto2), pasados
// de ESP-IDF a la librería Wire de Arduino, y con comprobación del CRC del SCD30.
//
// Librerías: PubSubClient (Nick O'Leary) y ArduinoJson (Benoit Blanchon), ambas desde el
// gestor de librerías del IDE.

#include <WiFi.h>
#include <Wire.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Falta secrets.h: copia secrets.h.example como secrets.h y pon el nombre y la contraseña de tu WiFi"
#endif

// ---------------------------------------------------------------------------------------
// Configuración
// ---------------------------------------------------------------------------------------
const char* HABITACION = "hab2";  // hab1 ya la usan los nodos de George y Federico

const char* MQTT_SERVER = "test.mosquitto.org";
const int MQTT_PORT = 1883;

const int PIN_SDA = 1;
const int PIN_SCL = 2;

const unsigned long PERIODO_LECTURA_MS = 2500;   // el SCD30 da una medida nueva cada 2 s
const unsigned long PERIODO_PUBLICAR_MS = 10000;
const unsigned long REINTENTO_MQTT_MS = 5000;

// ---------------------------------------------------------------------------------------
// BH1750
// ---------------------------------------------------------------------------------------
const uint8_t BH1750_ADDR = 0x23;
const uint8_t BH1750_POWER_ON = 0x01;
const uint8_t BH1750_CONT_H_RES_MODE = 0x10;  // medida continua, 1 lx de resolución, ~120 ms

bool bh1750Ok = false;

bool bh1750Comando(uint8_t cmd) {
  Wire.beginTransmission(BH1750_ADDR);
  Wire.write(cmd);
  return Wire.endTransmission() == 0;
}

bool bh1750Iniciar() {
  return bh1750Comando(BH1750_POWER_ON) && bh1750Comando(BH1750_CONT_H_RES_MODE);
}

// Devuelve los lux, o un valor negativo si el sensor no responde
float bh1750Leer() {
  if (Wire.requestFrom(BH1750_ADDR, (uint8_t)2) != 2) return -1;
  uint16_t raw = (Wire.read() << 8) | Wire.read();
  return raw / 1.2f;
}

// ---------------------------------------------------------------------------------------
// SCD30 (protocolo I2C de Sensirion: comandos de 16 bits, cada palabra de datos lleva CRC)
// ---------------------------------------------------------------------------------------
const uint8_t SCD30_ADDR = 0x61;
const uint16_t SCD30_START_CONT = 0x0010;  // argumento: presión ambiente en mbar (0 = sin compensar)
const uint16_t SCD30_SET_INTERVAL = 0x4600;
const uint16_t SCD30_DATA_READY = 0x0202;
const uint16_t SCD30_READ_MEAS = 0x0300;
const uint16_t SCD30_SOFT_RESET = 0xD304;
const unsigned long SCD30_ARRANQUE_MS = 2000;  // no responde hasta que termina de arrancar
const unsigned long SCD30_ENTRE_CMDS_MS = 200;

// CRC-8 de Sensirion: polinomio 0x31, valor inicial 0xFF
uint8_t crc8(const uint8_t* datos, size_t n) {
  uint8_t crc = 0xFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= datos[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (crc << 1) ^ 0x31 : (crc << 1);
  }
  return crc;
}

bool scd30Comando(uint16_t cmd) {
  Wire.beginTransmission(SCD30_ADDR);
  Wire.write(cmd >> 8);
  Wire.write(cmd & 0xFF);
  return Wire.endTransmission() == 0;
}

bool scd30ComandoArg(uint16_t cmd, uint16_t arg) {
  uint8_t a[2] = {(uint8_t)(arg >> 8), (uint8_t)(arg & 0xFF)};
  Wire.beginTransmission(SCD30_ADDR);
  Wire.write(cmd >> 8);
  Wire.write(cmd & 0xFF);
  Wire.write(a, 2);
  Wire.write(crc8(a, 2));
  return Wire.endTransmission() == 0;
}

// Envía el comando, espera y lee n bytes (grupos de 2 bytes + CRC). Comprueba todos los CRC.
bool scd30Leer(uint16_t cmd, uint8_t* buf, size_t n) {
  if (!scd30Comando(cmd)) return false;
  delay(5);  // el SCD30 pide al menos 3 ms entre la escritura y la lectura
  if (Wire.requestFrom(SCD30_ADDR, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
  for (size_t i = 0; i < n; i += 3) {
    if (crc8(&buf[i], 2) != buf[i + 2]) {
      Serial.println("[SCD30] CRC incorrecto");
      return false;
    }
  }
  return true;
}

bool scd30Iniciar() {
  delay(SCD30_ARRANQUE_MS);
  // Soft reset para partir de un estado conocido; tras él vuelve a arrancar
  if (!scd30Comando(SCD30_SOFT_RESET)) return false;
  delay(SCD30_ARRANQUE_MS);
  // Primero el intervalo y luego la medida continua, dejando que procese cada comando
  if (!scd30ComandoArg(SCD30_SET_INTERVAL, 2)) return false;
  delay(SCD30_ENTRE_CMDS_MS);
  if (!scd30ComandoArg(SCD30_START_CONT, 0)) return false;
  delay(SCD30_ENTRE_CMDS_MS);
  return true;
}

// Junta dos palabras de 16 bits (saltándose el CRC) en un float big-endian
float palabrasAFloat(const uint8_t* p) {
  uint32_t u = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[3] << 8) | p[4];
  float f;
  memcpy(&f, &u, sizeof(f));
  return f;
}

// Lee una medida nueva si la hay. Devuelve true solo si ha actualizado los valores.
bool scd30LeerMedida(float& co2, float& temp, float& hum) {
  uint8_t dr[3];
  if (!scd30Leer(SCD30_DATA_READY, dr, sizeof(dr))) {
    Serial.println("[SCD30] no responde");
    return false;
  }
  if (((dr[0] << 8) | dr[1]) == 0) return false;  // aún no hay medida nueva

  uint8_t m[18];
  if (!scd30Leer(SCD30_READ_MEAS, m, sizeof(m))) {
    Serial.println("[SCD30] error al leer la medida");
    return false;
  }
  co2 = palabrasAFloat(&m[0]);
  temp = palabrasAFloat(&m[6]);
  hum = palabrasAFloat(&m[12]);
  return true;
}

// ---------------------------------------------------------------------------------------
// Últimas lecturas válidas
// ---------------------------------------------------------------------------------------
float co2 = NAN, temperatura = NAN, humedad = NAN, lux = NAN;
unsigned long ultimaMedidaScd30 = 0;
const unsigned long CADUCIDAD_SCD30_MS = 15000;  // sin medida nueva en 15 s, no se publica

void leerSensores() {
  float c, t, h;
  if (scd30LeerMedida(c, t, h)) {
    co2 = c;
    temperatura = t;
    humedad = h;
    ultimaMedidaScd30 = millis();
  } else if (!isnan(temperatura) && millis() - ultimaMedidaScd30 > CADUCIDAD_SCD30_MS) {
    co2 = temperatura = humedad = NAN;  // mejor no enviar nada que enviar datos viejos
  }

  if (!bh1750Ok) bh1750Ok = bh1750Iniciar();  // reintenta si arrancó sin él o se cayó
  float l = bh1750Ok ? bh1750Leer() : -1;
  if (l >= 0) {
    lux = l;
  } else {
    Serial.println("[BH1750] no responde");
    bh1750Ok = false;
    lux = NAN;
  }
}

// ---------------------------------------------------------------------------------------
// MQTT
// ---------------------------------------------------------------------------------------
WiFiClient espClient;
PubSubClient mqtt(espClient);
char topicSensores[48];
char clientId[40];

void publicar() {
  JsonDocument doc;
  doc["habitacion"] = HABITACION;
  doc["nodo"] = "scd30_bh1750";
  // Solo se envía lo que se ha medido de verdad: si un sensor falla, su campo no va
  if (!isnan(temperatura)) {
    doc["temperatura"] = serialized(String(temperatura, 1));
    doc["humedad"] = serialized(String(humedad, 1));
    doc["co2"] = (int)lroundf(co2);
  }
  if (!isnan(lux)) doc["luz"] = (int)lroundf(lux);

  char buf[200];
  serializeJson(doc, buf);
  bool ok = mqtt.publish(topicSensores, buf);
  Serial.printf("[MQTT] %s %s %s\n", ok ? "->" : "FALLO", topicSensores, buf);
}

void conectarMqtt() {
  static unsigned long ultimoIntento = 0;
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  if (ultimoIntento != 0 && millis() - ultimoIntento < REINTENTO_MQTT_MS) return;
  ultimoIntento = millis();

  Serial.printf("[MQTT] conectando a %s como %s... ", MQTT_SERVER, clientId);
  if (mqtt.connect(clientId)) {
    Serial.println("OK");
  } else {
    Serial.printf("error %d, reintento en %lu s\n", mqtt.state(), REINTENTO_MQTT_MS / 1000);
  }
}

void conectarWiFi() {
  Serial.printf("[WiFi] conectando a %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);  // si se cae, el ESP32 reconecta solo
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\n[WiFi] conectado, IP %s\n", WiFi.localIP().toString().c_str());
}

// ---------------------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(1000);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(50000);   // el SCD30 admite como mucho 100 kHz; Sensirion recomienda <= 50 kHz
  Wire.setTimeOut(200);   // el SCD30 estira el reloj mientras procesa

  bh1750Ok = bh1750Iniciar();
  Serial.printf("[BH1750] %s\n", bh1750Ok ? "OK" : "no responde");
  bool scd30Ok = scd30Iniciar();
  Serial.printf("[SCD30] %s\n", scd30Ok ? "midiendo cada 2 s" : "no responde (revisa cables y alimentación)");

  snprintf(topicSensores, sizeof(topicSensores), "roomsenseg3/%s/sensores", HABITACION);
  // El ID de cliente tiene que ser único en el broker público: se usa la MAC
  snprintf(clientId, sizeof(clientId), "roomsenseg3-%s-%06llx", HABITACION, ESP.getEfuseMac() & 0xFFFFFF);

  conectarWiFi();
  mqtt.setServer(MQTT_SERVER, MQTT_PORT);
}

void loop() {
  conectarMqtt();
  mqtt.loop();

  static unsigned long ultimaLectura = 0, ultimaPublicacion = 0;
  unsigned long ahora = millis();

  if (ahora - ultimaLectura >= PERIODO_LECTURA_MS) {
    ultimaLectura = ahora;
    leerSensores();
  }
  if (ahora - ultimaPublicacion >= PERIODO_PUBLICAR_MS && mqtt.connected()) {
    ultimaPublicacion = ahora;
    publicar();
  }
}
