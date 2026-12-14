/*
 * sensors.c - I2C2 bus (HAL, mutex-protected), software I2C, and the
 * AHT21 / AP3216C / ICM-20608-G drivers.
 *
 * I2C transfers are short HAL polling transfers (<= 2 ms at 100 kHz) done
 * while holding mtxI2C2 (priority inheritance), so MotionTask (P4) and
 * SensorTask (P3) never interleave on the shared bus.
 */
#include "sensors.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "uart_io.h"

/* ================================================================== */
/* I2C2                                                                */
/* ================================================================== */
static I2C_HandleTypeDef hi2c2;
static SemaphoreHandle_t mtxI2C2;

static void i2c2_hw_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_I2C2_CLK_ENABLE();

    g.Pin = I2C2_SDA_PIN | I2C2_SCL_PIN;
    g.Mode = GPIO_MODE_AF_OD;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF4_I2C2;
    HAL_GPIO_Init(I2C2_PORT, &g);

    hi2c2.Instance = I2C2;
    hi2c2.Init.ClockSpeed = 100000;
    hi2c2.Init.DutyCycle = I2C_DUTYCYCLE_2;
    hi2c2.Init.OwnAddress1 = 0;
    hi2c2.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c2.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    HAL_I2C_Init(&hi2c2);
}

bool i2c2_init(void)
{
    if (mtxI2C2 == NULL) {
        mtxI2C2 = xSemaphoreCreateMutex();
        vQueueAddToRegistry(mtxI2C2, "mtxI2C2");
    }
    i2c2_hw_init();
    return mtxI2C2 != NULL;
}

bool i2c2_read(uint8_t addr7, uint8_t reg, uint8_t *buf, uint16_t n)
{
    HAL_StatusTypeDef st;
    if (xSemaphoreTake(mtxI2C2, pdMS_TO_TICKS(50)) != pdTRUE) {
        return false;
    }
    st = HAL_I2C_Mem_Read(&hi2c2, (uint16_t)(addr7 << 1), reg, I2C_MEMADD_SIZE_8BIT, buf, n, 10);
    xSemaphoreGive(mtxI2C2);
    return st == HAL_OK;
}

bool i2c2_write(uint8_t addr7, uint8_t reg, uint8_t val)
{
    HAL_StatusTypeDef st;
    if (xSemaphoreTake(mtxI2C2, pdMS_TO_TICKS(50)) != pdTRUE) {
        return false;
    }
    st = HAL_I2C_Mem_Write(&hi2c2, (uint16_t)(addr7 << 1), reg, I2C_MEMADD_SIZE_8BIT, &val, 1, 10);
    xSemaphoreGive(mtxI2C2);
    return st == HAL_OK;
}

void i2c2_recover(void)
{
    GPIO_InitTypeDef g = {0};
    if (xSemaphoreTake(mtxI2C2, pdMS_TO_TICKS(200)) != pdTRUE) {
        return;
    }
    HAL_I2C_DeInit(&hi2c2);
    /* Clock out a slave that is holding SDA low: 9 SCL pulses, then STOP */
    g.Pin = I2C2_SCL_PIN;
    g.Mode = GPIO_MODE_OUTPUT_OD;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(I2C2_PORT, &g);
    for (int i = 0; i < 9; i++) {
        HAL_GPIO_WritePin(I2C2_PORT, I2C2_SCL_PIN, GPIO_PIN_RESET);
        board_delay_us(5);
        HAL_GPIO_WritePin(I2C2_PORT, I2C2_SCL_PIN, GPIO_PIN_SET);
        board_delay_us(5);
    }
    __HAL_RCC_I2C2_FORCE_RESET();
    __HAL_RCC_I2C2_RELEASE_RESET();
    i2c2_hw_init();
    xSemaphoreGive(mtxI2C2);
    fault_set(FAULT_I2C_RECOV);
    log_printf("I2C2 bus recovered");
}

void i2c2_scan(void)
{
    char line[120];
    int n = 0;
    if (xSemaphoreTake(mtxI2C2, pdMS_TO_TICKS(200)) != pdTRUE) {
        return;
    }
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (HAL_I2C_IsDeviceReady(&hi2c2, (uint16_t)(a << 1), 1, 5) == HAL_OK && n < 100) {
            n += snprintf(line + n, sizeof line - (size_t)n, " 0x%02X", a);
        }
    }
    xSemaphoreGive(mtxI2C2);
    log_printf("I2C2 scan:%s", n ? line : " (no device)");
}

/* ================================================================== */
/* Software I2C (open-drain bit-bang, ~100 kHz)                        */
/* ================================================================== */
#define SW_DLY() board_delay_us(5)

static inline void scl(bool high) { HAL_GPIO_WritePin(SWI2C_PORT, SWI2C_SCL_PIN, high ? GPIO_PIN_SET : GPIO_PIN_RESET); }
static inline void sda(bool high) { HAL_GPIO_WritePin(SWI2C_PORT, SWI2C_SDA_PIN, high ? GPIO_PIN_SET : GPIO_PIN_RESET); }
static inline bool sda_in(void) { return HAL_GPIO_ReadPin(SWI2C_PORT, SWI2C_SDA_PIN) == GPIO_PIN_SET; }

static void scl_release(void)
{
    scl(true);
    for (int i = 0; i < 100 && HAL_GPIO_ReadPin(SWI2C_PORT, SWI2C_SCL_PIN) == GPIO_PIN_RESET; i++) {
        board_delay_us(1);   /* tolerate a little clock stretching */
    }
}

void swi2c_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOE_CLK_ENABLE();
    HAL_GPIO_WritePin(SWI2C_PORT, SWI2C_SCL_PIN | SWI2C_SDA_PIN, GPIO_PIN_SET);
    g.Pin = SWI2C_SCL_PIN | SWI2C_SDA_PIN;
    g.Mode = GPIO_MODE_OUTPUT_OD;   /* input register still readable */
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(SWI2C_PORT, &g);
}

static void sw_start(void)
{
    sda(true); scl_release(); SW_DLY();
    sda(false); SW_DLY();
    scl(false); SW_DLY();
}

static void sw_stop(void)
{
    sda(false); SW_DLY();
    scl_release(); SW_DLY();
    sda(true); SW_DLY();
}

static bool sw_write_byte(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        sda((b & 0x80u) != 0u);
        b <<= 1;
        SW_DLY();
        scl_release(); SW_DLY();
        scl(false);
    }
    sda(true);   /* release for ACK */
    SW_DLY();
    scl_release(); SW_DLY();
    bool ack = !sda_in();
    scl(false); SW_DLY();
    return ack;
}

static uint8_t sw_read_byte(bool ack)
{
    uint8_t b = 0;
    sda(true);
    for (int i = 0; i < 8; i++) {
        SW_DLY();
        scl_release(); SW_DLY();
        b = (uint8_t)((b << 1) | (sda_in() ? 1u : 0u));
        scl(false);
    }
    sda(!ack);
    SW_DLY();
    scl_release(); SW_DLY();
    scl(false);
    sda(true);
    SW_DLY();
    return b;
}

bool swi2c_write(uint8_t addr7, const uint8_t *data, uint8_t n)
{
    bool ok;
    sw_start();
    ok = sw_write_byte((uint8_t)(addr7 << 1));
    for (uint8_t i = 0; ok && i < n; i++) {
        ok = sw_write_byte(data[i]);
    }
    sw_stop();
    return ok;
}

bool swi2c_read(uint8_t addr7, uint8_t *data, uint8_t n)
{
    bool ok;
    sw_start();
    ok = sw_write_byte((uint8_t)((addr7 << 1) | 1u));
    if (ok) {
        for (uint8_t i = 0; i < n; i++) {
            data[i] = sw_read_byte(i + 1u < n);
        }
    }
    sw_stop();
    return ok;
}

/* ================================================================== */
/* AHT21 (Aosong) - temperature / humidity                             */
/* ================================================================== */
#define AHT_ADDR 0x38

static uint8_t aht_crc8(const uint8_t *d, int n)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x31u) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

bool aht21_init(void)
{
    uint8_t st = 0;
    swi2c_init();
    const uint8_t get_status = 0x71;
    vTaskDelay(pdMS_TO_TICKS(100));                 /* >= 100 ms after power-up */
    if (!swi2c_write(AHT_ADDR, &get_status, 1) || !swi2c_read(AHT_ADDR, &st, 1)) {
        return false;
    }
    if ((st & 0x08u) == 0u) {                       /* not calibrated: AHT2x init */
        const uint8_t init_cmd[3] = {0xBE, 0x08, 0x00};
        swi2c_write(AHT_ADDR, init_cmd, 3);
        vTaskDelay(pdMS_TO_TICKS(20));
        if (!swi2c_read(AHT_ADDR, &st, 1)) {
            return false;
        }
    }
    log_printf("AHT21 status 0x%02X (calibrated=%d)", st, (st & 0x08u) ? 1 : 0);
    return true;
}

bool aht21_read(float *temp_c, float *rh_pct)
{
    const uint8_t trig[3] = {0xAC, 0x33, 0x00};
    uint8_t d[7];

    if (!swi2c_write(AHT_ADDR, trig, 3)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(80));                  /* conversion time; not a busy wait */
    for (int attempt = 0; attempt < 3; attempt++) {
        if (!swi2c_read(AHT_ADDR, d, 7)) {
            return false;
        }
        if ((d[0] & 0x80u) == 0u) {
            break;                                  /* not busy */
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (d[0] & 0x80u) {
        return false;
    }
    /* AHT21 sends a CRC8 byte; an AHT10 does not (bus idles at 0xFF). */
    if (aht_crc8(d, 6) != d[6] && d[6] != 0xFFu) {
        return false;
    }
    uint32_t hr = ((uint32_t)d[1] << 12) | ((uint32_t)d[2] << 4) | ((uint32_t)d[3] >> 4);
    uint32_t tr = (((uint32_t)d[3] & 0x0Fu) << 16) | ((uint32_t)d[4] << 8) | d[5];
    *rh_pct = (float)hr * 100.0f / 1048576.0f;
    *temp_c = (float)tr * 200.0f / 1048576.0f - 50.0f;
    /* plausibility (PRD 5.7) */
    if (*rh_pct < 0.0f || *rh_pct > 100.0f || *temp_c < -40.0f || *temp_c > 85.0f) {
        return false;
    }
    return true;
}

/* ================================================================== */
/* AP3216C (LITE-ON) - ambient light + proximity                       */
/* ================================================================== */
#define AP_ADDR        0x1E
#define AP_SYS_CONFIG  0x00
#define AP_ALS_LOW     0x0C
#define AP_ALS_HIGH    0x0D
#define AP_PS_LOW      0x0E
#define AP_PS_HIGH     0x0F

bool ap3216c_init(void)
{
    uint8_t v = 0;
    if (!i2c2_write(AP_ADDR, AP_SYS_CONFIG, 0x04)) {   /* SW reset */
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!i2c2_write(AP_ADDR, AP_SYS_CONFIG, 0x03)) {   /* ALS + PS + IR active */
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(150));                    /* first conversions */
    if (!i2c2_read(AP_ADDR, AP_SYS_CONFIG, &v, 1)) {
        return false;
    }
    return v == 0x03;
}

bool ap3216c_read(float *lux, uint16_t *ps, bool *ps_valid)
{
    uint8_t lo, hi, pl, ph;
    if (!i2c2_read(AP_ADDR, AP_ALS_LOW, &lo, 1) || !i2c2_read(AP_ADDR, AP_ALS_HIGH, &hi, 1) ||
        !i2c2_read(AP_ADDR, AP_PS_LOW, &pl, 1) || !i2c2_read(AP_ADDR, AP_PS_HIGH, &ph, 1)) {
        return false;
    }
    /* Default ALS range 0 (0-20661 lux): 0.36 lux per count (datasheet) */
    *lux = (float)(((uint16_t)hi << 8) | lo) * 0.36f;
    /* PS: 10 bits; bit 6 of PS_LOW = IR overflow -> PS not valid */
    *ps = (uint16_t)((((uint16_t)ph & 0x3Fu) << 4) | (pl & 0x0Fu));
    *ps_valid = (pl & 0x40u) == 0u;
    return true;
}

/* ================================================================== */
/* ICM-20608-G (TDK InvenSense) - 3-axis accel + gyro                  */
/* ================================================================== */
#define ICM_ADDR          0x68
#define ICM_SMPLRT_DIV    0x19
#define ICM_CONFIG        0x1A
#define ICM_GYRO_CONFIG   0x1B
#define ICM_ACCEL_CONFIG  0x1C
#define ICM_ACCEL_CONFIG2 0x1D
#define ICM_ACCEL_XOUT_H  0x3B
#define ICM_PWR_MGMT_1    0x6B
#define ICM_PWR_MGMT_2    0x6C
#define ICM_WHO_AM_I      0x75

#define ICM_ACCEL_LSB_PER_G   8192.0f   /* +-4 g */
#define ICM_GYRO_LSB_PER_DPS  16.4f     /* +-2000 dps */

bool icm20608_init(uint8_t *who_am_i)
{
    uint8_t who = 0;
    if (!i2c2_write(ICM_ADDR, ICM_PWR_MGMT_1, 0x80)) {      /* device reset */
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!i2c2_write(ICM_ADDR, ICM_PWR_MGMT_1, 0x01)) {      /* wake, auto clock */
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    if (!i2c2_read(ICM_ADDR, ICM_WHO_AM_I, &who, 1)) {
        return false;
    }
    if (who_am_i) {
        *who_am_i = who;
    }
    if (who != 0xAF && who != 0xAE) {                        /* -G = 0xAF, -D = 0xAE */
        return false;
    }
    bool ok = true;
    ok &= i2c2_write(ICM_ADDR, ICM_SMPLRT_DIV, 19);          /* 1 kHz / 20 = 50 Hz */
    ok &= i2c2_write(ICM_ADDR, ICM_CONFIG, 0x04);            /* gyro DLPF 20 Hz */
    ok &= i2c2_write(ICM_ADDR, ICM_GYRO_CONFIG, 0x18);       /* +-2000 dps */
    ok &= i2c2_write(ICM_ADDR, ICM_ACCEL_CONFIG, 0x08);      /* +-4 g */
    ok &= i2c2_write(ICM_ADDR, ICM_ACCEL_CONFIG2, 0x03);     /* accel DLPF 44.8 Hz */
    ok &= i2c2_write(ICM_ADDR, ICM_PWR_MGMT_2, 0x00);        /* all axes on */
    return ok;
}

bool icm20608_read(icm_sample_t *s)
{
    uint8_t d[14];
    if (!i2c2_read(ICM_ADDR, ICM_ACCEL_XOUT_H, d, sizeof d)) {
        return false;
    }
    int16_t ax = (int16_t)((d[0] << 8) | d[1]);
    int16_t ay = (int16_t)((d[2] << 8) | d[3]);
    int16_t az = (int16_t)((d[4] << 8) | d[5]);
    int16_t t = (int16_t)((d[6] << 8) | d[7]);
    int16_t gx = (int16_t)((d[8] << 8) | d[9]);
    int16_t gy = (int16_t)((d[10] << 8) | d[11]);
    int16_t gz = (int16_t)((d[12] << 8) | d[13]);
    s->accel_g.x = (float)ax / ICM_ACCEL_LSB_PER_G;
    s->accel_g.y = (float)ay / ICM_ACCEL_LSB_PER_G;
    s->accel_g.z = (float)az / ICM_ACCEL_LSB_PER_G;
    s->gyro_dps.x = (float)gx / ICM_GYRO_LSB_PER_DPS;
    s->gyro_dps.y = (float)gy / ICM_GYRO_LSB_PER_DPS;
    s->gyro_dps.z = (float)gz / ICM_GYRO_LSB_PER_DPS;
    s->temp_c = (float)t / 326.8f + 25.0f;
    return true;
}
