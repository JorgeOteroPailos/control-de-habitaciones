// =============================================================================
// RoomSense (Grupo 3) - Nodo 2: presencia (PIR) + luz de la habitación (LED 3 W)
// Placa: DFRobot FireBeetle 2 ESP32-S3
//
// El nodo no toma decisiones: toda la lógica está en Node-RED.
//   - Publica la presencia en   roomsenseg3/<habitacion>/sensores
//   - Recibe órdenes de luz de  roomsenseg3/<habitacion>/actuadores
//
// Broker MQTT con respaldo (P4):
//   1. Intenta conectarse al FOG (Raspberry Pi 5, IP fija).
//   2. Si el Fog no responde, se conecta al CLOUDLET (portátil, práctica 3).
//   3. Mientras está en el Cloudlet, comprueba cada 30 s si el Fog ha vuelto
//      y, en cuanto responde, se cambia otra vez a él.
//
// Bibliotecas: PubSubClient (Nick O'Leary) y ArduinoJson (Benoit Blanchon, v7)
// En Tools: "USB CDC On Boot" -> Enabled, para ver el monitor serie en la S3.
// =============================================================================

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// =============================================================================
// CONFIGURACIÓN
// =============================================================================

// 1 = sin hardware: el PIR se simula y la luz solo se imprime por serie.
// 0 = hardware real.
#define SIMULAR 1

const char* WIFI_SSID     = "Prueba";
const char* WIFI_PASSWORD = "12345678u";

// Brokers MQTT. El Fog es el principal y el Cloudlet es el de respaldo.
const char* MQTT_FOG      = "192.168.1.50";    // Raspberry Pi 5 (IP fija). CAMBIAR por la real
const char* MQTT_CLOUDLET = "10.126.193.20";   // Portátil del Cloudlet (P3)
const int   MQTT_PORT      = 1883;
const char* MQTT_CLIENT_ID = "roomsenseg3-hab1-nodo2";  // tiene que ser único en el broker

const char* HABITACION = "hab1";

// Pines: PLACEHOLDERS, cambiar cuando estén los componentes
const int PIN_PIR = 4;
const int PIN_LUZ = 5;

// Cada cuánto se publican los sensores.
// Por ahora solo se publica cada 5 s. Más adelante se puede publicar también
// en el momento en que cambia el PIR, para que el dashboard reaccione antes.
const unsigned long INTERVALO_PUBLICACION = 5000;

// Cada cuánto se reintenta la conexión si se cae el WiFi o el broker
const unsigned long INTERVALO_REINTENTO = 5000;

// Estando en el Cloudlet, cada cuánto se comprueba si el Fog ha vuelto
const unsigned long INTERVALO_VOLVER_A_FOG = 30000;

// En simulación, la presencia cambia cada minuto (1 min sin gente, 1 min con gente)
const unsigned long INTERVALO_SIM_PRESENCIA = 60000;

// =============================================================================
// ESTADO
// =============================================================================

WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

String topicSensores;
String topicActuadores;

// A qué broker está conectado el nodo ahora mismo
const int BROKER_NINGUNO  = 0;
const int BROKER_FOG      = 1;
const int BROKER_CLOUDLET = 2;
int brokerActual = BROKER_NINGUNO;

// Sobre el overflow de millis() (da la vuelta cada ~49 días):
// comparar siempre como  millis() - anterior >= intervalo  con unsigned long.
// La resta sin signo da el tiempo correcto aunque millis() haya dado la vuelta.
// NO usar  millis() >= anterior + intervalo, que sí falla con el overflow.
unsigned long ultimaPublicacion      = 0;
unsigned long ultimoReintento        = 0;
unsigned long ultimaComprobacionFog  = 0;

// Luz: el callback MQTT guarda la orden y el loop la aplica
bool luzPedida = false;
bool luzActual = false;

// =============================================================================
// HARDWARE (lo único que cambia entre simular y usar los componentes reales)
// =============================================================================

void iniciarPerifericos() {
#if SIMULAR
  Serial.println("[SIM] Modo simulación: sin PIR ni LED reales");
#else
  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_LUZ, OUTPUT);
  digitalWrite(PIN_LUZ, LOW);
#endif
}

bool leerPresencia() {
#if SIMULAR
  // Alterna cada INTERVALO_SIM_PRESENCIA: false el primer minuto, true el siguiente...
  return (millis() / INTERVALO_SIM_PRESENCIA) % 2 == 1;
#else
  return digitalRead(PIN_PIR);
#endif
}

void aplicarLuz(bool encendida) {
#if SIMULAR
  if (encendida) {
    Serial.println("[SIM] Luz -> ENCENDIDA");
  } else {
    Serial.println("[SIM] Luz -> APAGADA");
  }
#else
  if (encendida) {
    digitalWrite(PIN_LUZ, HIGH);
    Serial.println("Luz -> ENCENDIDA");
  } else {
    digitalWrite(PIN_LUZ, LOW);
    Serial.println("Luz -> APAGADA");
  }
#endif
}

// =============================================================================
// MQTT
// =============================================================================

// Se ejecuta cada vez que llega un mensaje a un topic suscrito.
// Formato esperado: {"habitacion":"hab1","actuador":"luz","valor":"ON"}
void alRecibirMensaje(char* topic, byte* payload, unsigned int length) {
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, payload, length);
  if (error) {
    Serial.printf("Mensaje no válido en %s: %s\n", topic, error.c_str());
    return;
  }

  const char* actuador = doc["actuador"] | "";
  const char* valor    = doc["valor"] | "";

  // Por este topic también llegan órdenes de ventana y calefacción: se ignoran
  if (strcmp(actuador, "luz") != 0) return;

  Serial.printf("Orden recibida: luz = %s\n", valor);
  if (strcmp(valor, "ON") == 0) {
    luzPedida = true;
  } else if (strcmp(valor, "OFF") == 0) {
    luzPedida = false;
  } else {
    Serial.println("Valor de luz desconocido, se ignora");
  }
}

// Intenta conectarse a UN broker. Si la IP no responde, connect() tarda
// unos 3 s en rendirse (es el timeout de conexión del ESP32).
bool intentarBroker(const char* ip, const char* nombre) {
  Serial.printf("Probando broker %s (%s)... ", nombre, ip);
  mqtt.setServer(ip, MQTT_PORT);
  if (mqtt.connect(MQTT_CLIENT_ID)) {
    Serial.println("OK");
    return true;
  }
  Serial.printf("fallo (estado %d)\n", mqtt.state());
  return false;
}

// Primero el Fog; si no responde, el Cloudlet.
bool conectarMQTT() {
  if (intentarBroker(MQTT_FOG, "Fog")) {
    brokerActual = BROKER_FOG;
  } else if (intentarBroker(MQTT_CLOUDLET, "Cloudlet")) {
    brokerActual = BROKER_CLOUDLET;
    ultimaComprobacionFog = millis();
  } else {
    brokerActual = BROKER_NINGUNO;
    return false;
  }

  mqtt.subscribe(topicActuadores.c_str());
  if (brokerActual == BROKER_FOG) {
    Serial.println("Conectado al FOG");
  } else {
    Serial.println("Conectado al CLOUDLET (el Fog no responde)");
  }
  Serial.printf("Suscrito a %s\n", topicActuadores.c_str());
  return true;
}

// Comprueba si el Fog acepta conexiones TCP, sin tocar la conexión actual.
bool fogAlcanzable() {
  WiFiClient sonda;
  bool alcanzable = false;
  if (sonda.connect(MQTT_FOG, MQTT_PORT, 1500)) {
    alcanzable = true;
  }
  sonda.stop();
  return alcanzable;
}

void publicarSensores(bool presencia) {
  JsonDocument doc;
  doc["habitacion"] = HABITACION;
  doc["presencia"]  = presencia;

  char buffer[128];
  serializeJson(doc, buffer);

  if (mqtt.publish(topicSensores.c_str(), buffer)) {
    Serial.printf("Publicado en %s: %s\n", topicSensores.c_str(), buffer);
  } else {
    Serial.println("Error al publicar");
  }
}

// =============================================================================
// CONEXIÓN
// =============================================================================

void conectarWiFi() {
  Serial.printf("Conectando a la WiFi %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\nWiFi conectada. IP: %s\n", WiFi.localIP().toString().c_str());
}

// Devuelve true si WiFi y MQTT están conectados.
// Si algo se cayó, reintenta cada INTERVALO_REINTENTO sin bloquear el loop.
bool revisarConexion() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - ultimoReintento >= INTERVALO_REINTENTO) {
      ultimoReintento = millis();
      Serial.println("WiFi desconectada, reintentando...");
      WiFi.reconnect();
    }
    return false;
  }

  if (!mqtt.connected()) {
    if (millis() - ultimoReintento >= INTERVALO_REINTENTO) {
      ultimoReintento = millis();
      Serial.println("Broker caído, buscando uno disponible...");
      conectarMQTT();  // prueba el Fog y, si falla, el Cloudlet
    }
    return mqtt.connected();
  }

  // Conectado al Cloudlet: ver de vez en cuando si el Fog ha vuelto
  if (brokerActual == BROKER_CLOUDLET) {
    if (millis() - ultimaComprobacionFog >= INTERVALO_VOLVER_A_FOG) {
      ultimaComprobacionFog = millis();
      if (fogAlcanzable()) {
        Serial.println("El Fog vuelve a responder, cambiando a él");
        mqtt.disconnect();  // la siguiente vuelta del loop reconecta (Fog primero)
        ultimoReintento = 0;
        return false;
      }
    }
  }

  return true;
}

// =============================================================================
// SETUP Y LOOP
// =============================================================================

void setup() {
  // 1. Monitor serie
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== RoomSense - Nodo 2 (PIR + luz) ===");

  // 2. Periféricos
  iniciarPerifericos();

  // 3. Conexión
  topicSensores   = String("roomsenseg3/") + HABITACION + "/sensores";
  topicActuadores = String("roomsenseg3/") + HABITACION + "/actuadores";

  conectarWiFi();
  mqtt.setKeepAlive(5);  // detecta un broker caído en ~5-10 s (por defecto serían 15 s)
  mqtt.setCallback(alRecibirMensaje);
  conectarMQTT();  // si falla, el loop lo vuelve a intentar
}

void loop() {
  // 1. Revisar que siga todo conectado; si no, se reintenta y se sale
  if (!revisarConexion()) return;

  // 2. Atender MQTT: aquí se reciben los mensajes (llama a alRecibirMensaje)
  mqtt.loop();

  // 3. Cada INTERVALO_PUBLICACION: leer sensores y publicarlos
  if (millis() - ultimaPublicacion >= INTERVALO_PUBLICACION) {
    ultimaPublicacion = millis();
    bool presencia = leerPresencia();
    publicarSensores(presencia);
  }

  // 4. Actuadores: aplicar la orden si cambió.
  // Va fuera del temporizador para que la luz responda al momento.
  if (luzPedida != luzActual) {
    aplicarLuz(luzPedida);
    luzActual = luzPedida;
  }
}