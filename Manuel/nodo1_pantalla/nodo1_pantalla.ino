// RoomSense (Grupo 3) — Nodo 1: Pantalla LCD 0802 (8x2, paralelo en modo 4 bits) del kit Keyestudio
// Se suscribe al topic de la pantalla y muestra el texto recibido.
// Publica periódicamente su estado (para verlo en un nodo Debug de Node-RED).
// Payload esperado en el topic de la pantalla: "linea1\nlinea2" (máx. 8 caracteres por línea).

#include <WiFi.h>
#include <PubSubClient.h>
#include <LiquidCrystal.h>

// ======================= CONFIGURACIÓN =======================
#define USAR_LCD_REAL 0                 // 0 = simulada (monitor serie), 1 = LCD real

const char* WIFI_SSID = "iPhone de Manuel Amigo";
const char* WIFI_PASS = "manu2003";

//const char* MQTT_HOST = "test.mosquitto.org";
const char* MQTT_HOST = "172.20.10.3";
//const uint16_t MQTT_PORT = 1883;
const uint16_t MQTT_PORT = 1883;
const char* NODO_ID = "roomsenseg3-nodo1-pantalla";   // ID de cliente MQTT: debe ser único

const char* T_PANTALLA = "roomsenseg3/hab1/actuadores/pantalla";  // orden: texto a mostrar
const char* T_ESTADO   = "roomsenseg3/nodos/pantalla/estado";     // estado del nodo

// Pines de la LCD (GPIO de la FireBeetle 2 ESP32-S3; serigrafía entre paréntesis). RW de la LCD va a GND.
const uint8_t PIN_RS = 38 /*D3*/, PIN_E = 18 /*D6*/, PIN_D4 = 9 /*D7*/, PIN_D5 = 12 /*D12*/, PIN_D6 = 13 /*D11*/, PIN_D7 = 17 /*SCK*/;
const uint8_t LCD_COLS = 8, LCD_ROWS = 2;
const unsigned long PERIODO_ESTADO_MS = 10000;
// =============================================================

LiquidCrystal lcd(PIN_RS, PIN_E, PIN_D4, PIN_D5, PIN_D6, PIN_D7);
WiFiClient espClient;
PubSubClient client(espClient);

String ultimoTexto = "";
unsigned long tUltimoEstado = 0;

// ---------- Actuador: pantalla (real o simulada) ----------
void pantallaInit() {
#if USAR_LCD_REAL
  lcd.begin(LCD_COLS, LCD_ROWS);
#endif
}

void pantallaMostrar(const String& l1, const String& l2) {
  String a = l1.substring(0, LCD_COLS), b = l2.substring(0, LCD_COLS);
#if USAR_LCD_REAL
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(a);
  lcd.setCursor(0, 1); lcd.print(b);
#else
  Serial.printf("[LCD] |%-8s|\n[LCD] |%-8s|\n", a.c_str(), b.c_str());
#endif
}

// ---------- Estado del nodo (para el Debug de Node-RED) ----------
void publicarEstado() {
  String txt = ultimoTexto;
  txt.replace("\n", " | ");
  txt.replace("\"", "'");
  String json = String("{\"nodo\":\"pantalla\",\"online\":true,\"rssi\":") + WiFi.RSSI() +
                ",\"uptime_s\":" + (millis() / 1000) + ",\"texto\":\"" + txt + "\"}";
  client.publish(T_ESTADO, json.c_str(), true);
  Serial.println("Estado -> " + json);
}

// ---------- Recepción de órdenes ----------
void callback(char* topic, byte* payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  Serial.printf("Mensaje [%s]: %s\n", topic, msg.c_str());

  if (String(topic) == T_PANTALLA) {
    int sep = msg.indexOf('\n');
    pantallaMostrar(sep < 0 ? msg : msg.substring(0, sep),
                    sep < 0 ? ""  : msg.substring(sep + 1));
    ultimoTexto = msg;
    publicarEstado();                    // confirma lo que se está mostrando
  }
}

// ---------- Conexiones ----------
void conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("Conectando a %s", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.print("\nWiFi conectada. IP: "); Serial.println(WiFi.localIP());
}

void conectarMQTT() {
  while (!client.connected()) {
    Serial.print("Conectando al broker MQTT... ");
    // Last Will: si el nodo se desconecta, el broker publica online:false
    if (client.connect(NODO_ID, T_ESTADO, 0, true, "{\"nodo\":\"pantalla\",\"online\":false}")) {
      Serial.println("conectado");
      client.subscribe(T_PANTALLA);
      publicarEstado();
    } else {
      Serial.printf("error %d, reintento en 5 s\n", client.state());
      delay(5000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pantallaInit();
  pantallaMostrar("Room", "Sense");
  conectarWiFi();
  client.setServer(MQTT_HOST, MQTT_PORT);
  client.setCallback(callback);
}

void loop() {
  conectarWiFi();
  if (!client.connected()) conectarMQTT();
  client.loop();

  if (millis() - tUltimoEstado >= PERIODO_ESTADO_MS) {
    tUltimoEstado = millis();
    publicarEstado();
  }
}
