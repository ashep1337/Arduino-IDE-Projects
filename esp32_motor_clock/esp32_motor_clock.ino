#include <Adafruit_NeoPixel.h>

// Stepper Motor Pins (L298N)
int IN1 = 8;
int IN2 = 9;
int IN3 = 10;
int IN4 = 11;

// Joystick X-axis
int joyX = A0;

// Stepper config
int stepDelay = 4;
int lastStepTime = 0;
int stepIndex = 0;

// Stepper sequence (full-step)
int stepSequence[4][4] = {
  {1,0,1,0},
  {0,1,1,0},
  {0,1,0,1},
  {1,0,0,1}
};

// LED Strip config
#define LED_PIN 6
#define LED_COUNT 8
Adafruit_NeoPixel strip(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);

int motorDirection = 0;

void setup() {
  pinMode(IN1, OUTPUT);
  pinMode(IN2, OUTPUT);
  pinMode(IN3, OUTPUT);
  pinMode(IN4, OUTPUT);

  pinMode(joyX, INPUT);

  strip.begin();
  strip.show();
}

void loop() {
  // Read joystick X-axis
  int xValue = analogRead(joyX);
  if (xValue < 400) motorDirection = -1;
  else if (xValue > 600) motorDirection = 1;
  else motorDirection = 0;

  // Step motor non-blocking
  if (motorDirection != 0) {
    unsigned long now = millis();
    if (now - lastStepTime >= stepDelay) {
      lastStepTime = now;
      stepIndex += motorDirection;
      if (stepIndex > 3) stepIndex = 0;
      if (stepIndex < 0) stepIndex = 3;
      digitalWrite(IN1, stepSequence[stepIndex][0]);
      digitalWrite(IN2, stepSequence[stepIndex][1]);
      digitalWrite(IN3, stepSequence[stepIndex][2]);
      digitalWrite(IN4, stepSequence[stepIndex][3]);
    }
    setLEDColor(strip.Color(255,0,0)); // RED while moving
  } else {
    stopMotor();
    setLEDColor(strip.Color(255,255,255)); // WHITE when stationary
  }
}

void stopMotor() {
  digitalWrite(IN1, LOW);
  digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW);
  digitalWrite(IN4, LOW);
}

void setLEDColor(uint32_t color) {
  for (int i=0; i<LED_COUNT; i++) strip.setPixelColor(i, color);
  strip.show();
}
