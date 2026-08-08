#include <stdio.h>
#include "esp_lvgl_mipi_spi_lock.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t mutex;

void esp_lvgl_mipi_spi_lock_init()
{
    mutex = xSemaphoreCreateRecursiveMutex();
    assert(mutex != NULL);
}

void esp_lvgl_mipi_spi_lock_tick(TickType_t xBlockTime)
{
    if (xBlockTime)
        xSemaphoreTake(mutex, xBlockTime);
    else
        xSemaphoreTake(mutex, portMAX_DELAY);
}

void esp_lvgl_mipi_spi_lock()
{
    esp_lvgl_mipi_spi_lock_tick(0);
}

void esp_lvgl_mipi_spi_unlock()
{
    xSemaphoreGive(mutex);
}
