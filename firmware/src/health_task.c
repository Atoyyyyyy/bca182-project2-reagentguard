/*
 * health_task.c - HealthTask (P1, 1000 ms).
 *  - Feeds the independent watchdog only if every task checked in recently
 *    (catches a hung task, PRD 5.7).
 *  - Every 30 s logs heap, per-task stack high-water marks and queue levels
 *    (evidence for the sustained-run test, PRD 10.8).
 */
#include "app.h"
#include "board.h"
#include "uart_io.h"

static volatile uint32_t s_alive[ALIVE_COUNT];
static const char *const ALIVE_NAMES[ALIVE_COUNT] = {"Control", "Motion", "Sensor", "Comm"};

void app_alive(alive_id_t id)
{
    if (id < ALIVE_COUNT) {
        s_alive[id] = (uint32_t)xTaskGetTickCount();
    }
}

static void iwdg_start(void)
{
#if APP_USE_IWDG
    DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;   /* pause while halted in a debugger */
    IWDG->KR = 0x5555u;
    IWDG->PR = 6u;          /* LSI / 256 */
    IWDG->RLR = 1500u;      /* ~12 s at 32 kHz (8.2-22 s over the LSI tolerance) */
    IWDG->KR = 0xCCCCu;
    IWDG->KR = 0xAAAAu;
#endif
}

static void iwdg_feed(void)
{
#if APP_USE_IWDG
    IWDG->KR = 0xAAAAu;
#endif
}

void HealthTask(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    uint32_t n = 0;
    uint32_t now = (uint32_t)wake;

    for (int i = 0; i < ALIVE_COUNT; i++) {
        s_alive[i] = now;
    }
    iwdg_start();
    log_printf("HealthTask: watchdog %s", APP_USE_IWDG ? "ON (~12 s)" : "OFF");

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));
        now = (uint32_t)xTaskGetTickCount();
        n++;

        bool all_alive = true;
        for (int i = 0; i < ALIVE_COUNT; i++) {
            if ((now - s_alive[i]) > ALIVE_TIMEOUT_MS) {
                all_alive = false;
                log_printf("task %s has not checked in for %lu ms", ALIVE_NAMES[i],
                           (unsigned long)(now - s_alive[i]));
            }
        }
        if (all_alive) {
            iwdg_feed();
        }

        if ((n % 30u) == 0u) {
            log_printf("health: heap free %u min %u | stack free (words) Ctl %u Mot %u Sen %u Com %u Hlt %u"
                       " | q tel %u out %u | uart ovr %lu | faults 0x%02lX",
                       (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize(),
                       (unsigned)uxTaskGetStackHighWaterMark(hControlTask),
                       (unsigned)uxTaskGetStackHighWaterMark(hMotionTask),
                       (unsigned)uxTaskGetStackHighWaterMark(hSensorTask),
                       (unsigned)uxTaskGetStackHighWaterMark(hCommTask),
                       (unsigned)uxTaskGetStackHighWaterMark(NULL),
                       (unsigned)uxQueueMessagesWaiting(qTelemetry),
                       (unsigned)uxQueueMessagesWaiting(qOutbound),
                       (unsigned long)uart_rx_overruns(), (unsigned long)fault_get());
        }
    }
}
