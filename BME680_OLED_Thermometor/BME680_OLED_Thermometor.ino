#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_BME680.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32
#define OLED_RESET -1
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

Adafruit_BME680 bme;

const int buttonPin = 2;
int currentReading = 0;

// Button variables
int lastButtonState = HIGH;
int buttonState = HIGH;

// Timing
unsigned long lastSensorUpdate = 0;
const unsigned long updateInterval = 1000; // 1 second refresh

// Sensor values
float tempF = 0;
float hum = 0;
float pres = 0;
float gasKOhm = 0;

void setup() {
  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  Wire.begin();

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) while (1);

  display.clearDisplay();
  display.display();
  delay(100);

  display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
  display.setTextSize(2);
  display.setCursor(0,0);
  display.println("hello world! :) ");
  display.display();
  delay(500);

  if (!bme.begin()) while (1);

  bme.setTemperatureOversampling(BME680_OS_8X);
  bme.setHumidityOversampling(BME680_OS_2X);
  bme.setPressureOversampling(BME680_OS_4X);
  bme.setIIRFilterSize(BME680_FILTER_SIZE_3);
  bme.setGasHeater(320, 150);
}

void loop() {
  // --- Button check (fast, non-blocking) ---
  int reading = digitalRead(buttonPin);
  if (reading != lastButtonState && reading == LOW) {
    // Button pressed
    currentReading = (currentReading + 1) % 4;
  }
  lastButtonState = reading;

  // --- Sensor & display update every 1 second ---
  unsigned long now = millis();
  if (now - lastSensorUpdate >= updateInterval) {
    lastSensorUpdate = now;

    if (bme.performReading()) {
      tempF = (bme.temperature * 9.0 / 5.0 + 32.0) - 3.8; //set your offset here: it's currently set to -4.
      hum = bme.humidity;
      pres = bme.pressure / 100.0;
      gasKOhm = bme.gas_resistance / 1000.0;
    }

    display.clearDisplay();

    String label;
    String value;

    switch (currentReading) {
      case 0:
        label = "Tempurature";
        value = String(tempF, 1) + "F";
        break;
      case 1:
        label = "Humidity";
        value = String(hum, 1) + "%";
        break;
      case 2:
        label = "Air Pressure";
        value = String(pres, 1) + "hPa";
        break;
      case 3:
        label = "VoCs";
        value = String(gasKOhm, 1) + "KΩ";
        break;
    }

    // Center label horizontally
    int16_t x1, y1;
    uint16_t w, h;
    display.setTextSize(1);
    display.getTextBounds(label, 0,0,&x1,&y1,&w,&h);
    display.setCursor((SCREEN_WIDTH - w)/2, 0);
    display.println(label);

    // Center value horizontally and vertically
    display.setTextSize(2);
    display.getTextBounds(value, 0,0,&x1,&y1,&w,&h);
    display.setCursor((SCREEN_WIDTH - w)/2, (SCREEN_HEIGHT - h)/2);
    display.println(value);

    display.display();
  }
}
