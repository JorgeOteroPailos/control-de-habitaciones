// Escáner I2C (FireBeetle 2 ESP32-S3). Esperado: 0x23 BH1750, 0x36 placa, 0x61 SCD30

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

// En reposo SDA y SCL deben estar a 1
void comprobarLineas() {
  Wire.end();
  pinMode(PIN_SDA, INPUT_PULLUP);
  pinMode(PIN_SCL, INPUT_PULLUP);
  delay(5);
  int sda = digitalRead(PIN_SDA);
  int scl = digitalRead(PIN_SCL);
  Serial.printf("Líneas en reposo: SDA (GPIO%d) = %d, SCL (GPIO%d) = %d\n", PIN_SDA, sda, PIN_SCL, scl);
  if (!sda || !scl) {
    Serial.println("  ¡Hay una línea a 0!");
  }
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(50000);
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.printf("\nChip: %s rev %d\n", ESP.getChipModel(), ESP.getChipRevision());
}

void loop() {
  comprobarLineas();
  Serial.println("Escaneando bus I2C...");

  int encontrados = 0;
  int errores[6] = {0};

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
  Serial.printf("  |  sin respuesta: %d, error de bus: %d, timeout: %d\n\n",
                errores[2] + errores[3], errores[4], errores[5]);
  delay(5000);
}
