#pragma once

// ESP32 sound-machine PCB, revision A. GPIO numbers, not module pad numbers.
constexpr int SD_CS = 4, SD_MOSI = 5, SD_SCK = 6, SD_MISO = 7;
constexpr int I2S_BCLK = 8, I2S_LRC = 9, I2S_DOUT = 10;
constexpr int AMP_ENABLE = 11, LED_DATA = 12;
constexpr int BTN_MODE = 13, BTN_NEXT = 14, BTN_VOLUME = 15, BTN_LIGHT = 16;
constexpr int SD_DETECT = 17, USB_PRESENT = 18;

constexpr int PCB_GPIO_PINS[] = {
    SD_CS, SD_MOSI, SD_SCK, SD_MISO, I2S_BCLK, I2S_LRC, I2S_DOUT,
    AMP_ENABLE, LED_DATA, BTN_MODE, BTN_NEXT, BTN_VOLUME, BTN_LIGHT,
    SD_DETECT, USB_PRESENT};
constexpr bool validPcbPins() {
  for (unsigned i = 0; i < sizeof(PCB_GPIO_PINS) / sizeof(*PCB_GPIO_PINS); ++i) {
    if (PCB_GPIO_PINS[i] < 4 || PCB_GPIO_PINS[i] > 18) return false;
    for (unsigned j = 0; j < i; ++j)
      if (PCB_GPIO_PINS[i] == PCB_GPIO_PINS[j]) return false;
  }
  return true;
}
static_assert(validPcbPins(), "PCB signals must use unique, nonreserved GPIOs");
