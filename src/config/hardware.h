#pragma once

#define FIRMWARE_VERSION "2.0.2-scd-retry-demo"

#define ERROR_LED 2
#define RXD2 16
#define TXD2 17
#define CONFIG_BUTTON 25
#define RESET_BUTTON 33
#define BUZZER_PIN 26
// MH-FMD passive buzzer module with a low-level trigger.
#ifndef BUZZER_PASSIVE
#define BUZZER_PASSIVE 1
#endif
#ifndef BUZZER_ACTIVE_LOW
#define BUZZER_ACTIVE_LOW 1
#endif
#define BUZZER_FREQUENCY_HZ 2500
#define BUZZER_CO2_THRESHOLD_PPM 3000

#define I2C_SDA 21
#define I2C_SCL 22

#define TFT_SCL 18
#define TFT_SDA 23
#define TFT_RES 15
#define TFT_DC 27
#define TFT_CS 5
