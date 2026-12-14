/*
 * main.c - ReagentGuard firmware entry: clocks, default outputs, RTOS objects,
 * task creation (PRD 5.1, 5.6), FreeRTOS hooks and small shared helpers.
 */
#include <string.h>

#include "app.h"
#include "board.h"
#include "uart_io.h"
#include "util.h"
#include "sensors.h"

/* ---- RTOS objects ---- */
QueueHandle_t qTelemetry, qMotionWin, qControlIn, qOutbound, mbOutputState;
EventGroupHandle_t egNet;
TaskHandle_t hControlTask, hMotionTask, hSensorTask, hCommTask, hHealthTask;

uint32_t g_boot_id;
const char *g_reset_cause = "UNKNOWN";
static volatile uint32_t s_fault_bits;

static bool SystemClock_Config(void);
static const char *read_reset_cause(void);

int main(void)
{
    HAL_Init();                       /* NVIC group 4, HAL tick from TIM6 */
    bool hse_ok = SystemClock_Config();
    board_gpio_init();                /* LEDs off, buzzer off (PRD 5.6 step 2) */
    g_reset_cause = read_reset_cause();
    uart_io_init();

    log_printf("=== ReagentGuard fw %s  device %s ===", FW_VERSION, APP_DEVICE_ID);
    log_printf("SYSCLK %lu Hz (%s), reset cause %s", (unsigned long)SystemCoreClock,
               hse_ok ? "HSE 8 MHz + PLL" : "HSI FALLBACK", g_reset_cause);
    if (!hse_ok) {
        fault_set(FAULT_HSE);
    }
    g_boot_id = board_random32();
    i2c2_init();                      /* I2C2 peripheral + mtxI2C2 (shared by Sensor and Motion tasks) */
    log_printf("boot_id %lu", (unsigned long)g_boot_id);

    /* ---- queues, mailbox, event group (PRD 5.2) ---- */
    qTelemetry    = xQueueCreate(60, sizeof(telemetry_rec_t));
    qMotionWin    = xQueueCreate(8, sizeof(motion_win_t));
    qControlIn    = xQueueCreate(8, sizeof(control_in_t));
    qOutbound     = xQueueCreate(10, sizeof(out_msg_t));
    mbOutputState = xQueueCreate(1, sizeof(output_state_t));
    egNet         = xEventGroupCreate();
    configASSERT(qTelemetry && qMotionWin && qControlIn && qOutbound && mbOutputState && egNet);
    vQueueAddToRegistry(qTelemetry, "qTelemetry");
    vQueueAddToRegistry(qMotionWin, "qMotionWin");
    vQueueAddToRegistry(qControlIn, "qControlIn");
    vQueueAddToRegistry(qOutbound, "qOutbound");
    vQueueAddToRegistry(mbOutputState, "mbOutput");

    /* ---- tasks (name, stack in words, priority) - PRD 5.1 ---- */
    bool ok = true;
    ok = ok && xTaskCreate(ControlTask, "Control", 512, NULL, 5, &hControlTask) == pdPASS;
    ok = ok && xTaskCreate(MotionTask,  "Motion",  512, NULL, 4, &hMotionTask) == pdPASS;
    ok = ok && xTaskCreate(SensorTask,  "Sensor",  640, NULL, 3, &hSensorTask) == pdPASS;
    ok = ok && xTaskCreate(CommTask,    "Comm",   1024, NULL, 2, &hCommTask) == pdPASS;
    ok = ok && xTaskCreate(HealthTask,  "Health",  512, NULL, 1, &hHealthTask) == pdPASS;
    configASSERT(ok);
    log_printf("free heap after init: %u B", (unsigned)xPortGetFreeHeapSize());

    vTaskStartScheduler();
    for (;;) {
        /* only reached if the idle task could not be created */
    }
}

/* HSE 8 MHz / M4 * N168 / P2 = 168 MHz SYSCLK, Q7 = 48 MHz (RNG/USB/SDIO).
 * Falls back to HSI 16 MHz / M8 with the same PLL if the crystal fails. */
static bool SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    bool hse = true;

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 4;
    osc.PLL.PLLN = 168;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 7;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        hse = false;
        memset(&osc, 0, sizeof osc);
        osc.OscillatorType = RCC_OSCILLATORTYPE_HSI;
        osc.HSIState = RCC_HSI_ON;
        osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
        osc.PLL.PLLState = RCC_PLL_ON;
        osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;
        osc.PLL.PLLM = 8;
        osc.PLL.PLLN = 168;
        osc.PLL.PLLP = RCC_PLLP_DIV2;
        osc.PLL.PLLQ = 7;
        if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
            return false;   /* stay on HSI 16 MHz */
        }
    }
    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;     /* 168 MHz */
    clk.APB1CLKDivider = RCC_HCLK_DIV4;      /* 42 MHz */
    clk.APB2CLKDivider = RCC_HCLK_DIV2;      /* 84 MHz */
    HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5);
    return hse;
}

static const char *read_reset_cause(void)
{
    uint32_t csr = RCC->CSR;
    const char *c = "UNKNOWN";
    if (csr & RCC_CSR_IWDGRSTF) c = "IWDG";
    else if (csr & RCC_CSR_WWDGRSTF) c = "WWDG";
    else if (csr & RCC_CSR_SFTRSTF) c = "SW";
    else if (csr & RCC_CSR_BORRSTF) c = "BOR";
    else if (csr & RCC_CSR_PORRSTF) c = "POR";
    else if (csr & RCC_CSR_PINRSTF) c = "PIN";
    else if (csr & RCC_CSR_LPWRRSTF) c = "LPWR";
    RCC->CSR |= RCC_CSR_RMVF;
    return c;
}

/* ---- shared helpers ---- */
void fault_set(uint32_t bits)
{
    taskENTER_CRITICAL();
    s_fault_bits |= bits;
    taskEXIT_CRITICAL();
}

void fault_clear(uint32_t bits)
{
    taskENTER_CRITICAL();
    s_fault_bits &= ~bits;
    taskEXIT_CRITICAL();
}

uint32_t fault_get(void) { return s_fault_bits; }

void app_post_event(uint8_t type, float value)
{
    control_in_t m;
    m.kind = CIN_EVENT;
    m.u.ev.type = type;
    m.u.ev.value = value;
    m.u.ev.tick = (uint32_t)xTaskGetTickCount();
    if (xQueueSend(qControlIn, &m, 0) != pdPASS) {
        fault_set(FAULT_CTLQ_FULL);
        return;
    }
    xTaskNotify(hControlTask, CTL_BIT_QUEUE, eSetBits);
}

static const char *const EV_NAMES[EV_COUNT] = {
    "TEMP_HIGH", "TEMP_OK", "RH_HIGH", "RH_OK", "DOOR_OPEN", "DOOR_CLOSED",
    "DOOR_OPEN_TOO_LONG", "ACCESS", "SHOCK", "TILT", "TILT_CLEAR", "BUTTON"};
static const char *const EV_UNITS[EV_COUNT] = {
    "degC", "degC", "%RH", "%RH", "lux", "lux", "s", "counts", "g", "deg", "deg", "id"};

const char *event_name(uint8_t t) { return t < EV_COUNT ? EV_NAMES[t] : "UNKNOWN"; }
const char *event_unit(uint8_t t) { return t < EV_COUNT ? EV_UNITS[t] : ""; }

static const char *const RJ_NAMES[RJ_COUNT] = {
    "NONE", "PAYLOAD_TOO_LARGE", "RETAINED", "MALFORMED_JSON", "BAD_VERSION",
    "MISSING_FIELD", "WRONG_DEVICE", "BAD_TYPE", "UNKNOWN_FIELD", "UNKNOWN_VALUE",
    "OUT_OF_RANGE", "DUPLICATE_ID", "RATE_LIMITED", "LOCAL_OVERRIDE", "UNKNOWN_COMMAND"};
const char *reject_name(uint8_t r) { return r < RJ_COUNT ? RJ_NAMES[r] : "UNKNOWN"; }

/* ---- FreeRTOS hooks / fault reporting ---- */
static void fatal(const char *what, const char *detail)
{
    taskDISABLE_INTERRUPTS();
    uart_panic_write("\r\n!!! FATAL: ");
    uart_panic_write(what);
    uart_panic_write(" ");
    uart_panic_write(detail ? detail : "");
    uart_panic_write(" -> reset\r\n");
    for (volatile uint32_t i = 0; i < 4000000u; i++) {
    }
    NVIC_SystemReset();
}

void vAssertCalled(const char *file, int line)
{
    char buf[16];
    int i = 0;
    int v = line;
    char tmp[12];
    int k = 0;
    do { tmp[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 11);
    while (k) buf[i++] = tmp[--k];
    buf[i] = '\0';
    uart_panic_write("\r\nassert ");
    uart_panic_write(file);
    uart_panic_write(":");
    fatal("configASSERT line", buf);
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    fatal("stack overflow in task", name);
}

void vApplicationMallocFailedHook(void)
{
    fatal("malloc failed", "(FreeRTOS heap exhausted)");
}

void HardFault_Handler(void)
{
    fatal("HardFault", "");
}

void Error_Handler(void)
{
    fatal("Error_Handler", "");
}
