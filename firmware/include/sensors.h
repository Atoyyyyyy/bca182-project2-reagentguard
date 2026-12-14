/*
 * sensors.h - bus drivers and sensor drivers (written for STM32Cube HAL from
 * the datasheets; the vendor drivers target RT-Thread and are not used).
 *
 *   I2C2 (hardware, PF1 SCL / PF0 SDA, 100 kHz, shared -> mtxI2C2)
 *     AP3216C  0x1E  ambient light + proximity
 *     ICM-20608-G 0x68 accelerometer + gyroscope
 *   Software I2C (PE0 SCL / PE1 SDA, SensorTask only, no mutex)
 *     AHT21    0x38  temperature + humidity (handout calls it AHT10)
 */
#ifndef SENSORS_H
#define SENSORS_H

#include <stdbool.h>
#include <stdint.h>
#include "app.h"

/* ---- I2C2 shared bus ---- */
bool i2c2_init(void);
bool i2c2_read(uint8_t addr7, uint8_t reg, uint8_t *buf, uint16_t n);
bool i2c2_write(uint8_t addr7, uint8_t reg, uint8_t val);
void i2c2_recover(void);           /* 9 SCL pulses + peripheral re-init */
void i2c2_scan(void);              /* logs every address that ACKs */

/* ---- Software I2C ---- */
void swi2c_init(void);
bool swi2c_write(uint8_t addr7, const uint8_t *data, uint8_t n);
bool swi2c_read(uint8_t addr7, uint8_t *data, uint8_t n);

/* ---- AHT21 ---- */
bool aht21_init(void);
bool aht21_read(float *temp_c, float *rh_pct);

/* ---- AP3216C ---- */
bool ap3216c_init(void);
bool ap3216c_read(float *lux, uint16_t *ps, bool *ps_valid);

/* ---- ICM-20608 ---- */
typedef struct { vec3_t accel_g; vec3_t gyro_dps; float temp_c; } icm_sample_t;
bool icm20608_init(uint8_t *who_am_i);
bool icm20608_read(icm_sample_t *s);

#endif /* SENSORS_H */
