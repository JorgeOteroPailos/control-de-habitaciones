// Escáner I2C para el nodo SCD30 + BH1750 (FireBeetle 2 ESP32-S3).
// Recorre todas las direcciones del bus cada 5 s e imprime las que responden.
// Esperado: 0x23 (BH1750), 0x61 (SCD30) y 0x36 (chip de alimentación de la cámara de la placa).
//
// Si no aparece nada, ni siquiera 0x36, el fallo es del bus entero: mira la línea
// "Líneas en reposo" y el resumen de errores que se imprimen en cada pasada.

#include <Wire.h>

const int PIN_SDA = 1;
const int PIN_SCL = 2;

const char* nombreDispositivo(uint8_t dir) {
  switch (dir) {
    case 0x23: return "BH1750";
    case 0x5C: return "BH1750 (con ADDR a VCC)";
    case 0x61: return "SCD30";
    case 0x36: return "AXP313A, integrado en la placa";
    default:   return "desconocido";
  }
}

// Con el bus parado y los pull-up internos, SDA y SCL tienen que leerse a 1.
// Si alguna está a 0, algo la está tirando a GND.
void comprobarLineas() {
  Wire.end();
  pinMode(PIN_SDA, INPUT_PULLUP);
  pinMode(PIN_SCL, INPUT_PULLUP);
  delay(5);
  int sda = digitalRead(PIN_SDA);
  int scl = digitalRead(PIN_SCL);
  Serial.printf("Líneas en reposo: SDA (GPIO%d) = %d, SCL (GPIO%d) = %d\n", PIN_SDA, sda, PIN_SCL, scl);
  if (!sda || !scl) {
    Serial.println("  ¡Hay una línea a 0! Corto con GND, o un sensor con VCC/GND cruzados o sin alimentar.");
  }
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(50000);  // el SCD30 admite como mucho 100 kHz
}

void setup() {
  Serial.begin(115200);
  delay(1500);  // con USB CDC, da tiempo a que el monitor serie se conecte
  Serial.printf("\nChip: %s rev %d\n", ESP.getChipModel(), ESP.getChipRevision());
}

void loop() {
  comprobarLineas();
  Serial.println("Escaneando bus I2C...");

  int encontrados = 0;
  int errores[6] = {0};  // códigos de Wire.endTransmission(): 1..5

  for (uint8_t dir = 1; dir < 127; dir++) {
    Wire.beginTransmission(dir);
    uint8_t err = Wire.endTransmission();
    if (err == 0) {
      Serial.printf("  0x%02X  %s\n", dir, nombreDispositivo(dir));
      encontrados++;
    } else if (err < 6) {
      errores[err]++;
    }
  }

  Serial.printf("%d dispositivo(s) encontrados", encontrados);
  // 2 = nadie responde en esa dirección (lo normal); 4 o 5 = el bus no funciona
  Serial.printf("  |  sin respuesta: %d, error de bus: %d, timeout: %d\n\n",
                errores[2] + errores[3], errores[4], errores[5]);
  delay(5000);
}
