#pragma once

#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_lvgl_mipi_spi_lock.h"
#include "lvgl.h"

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // ============================================
    // LIFECYCLE
    // ============================================

    /**
     * @brief Initialise the display port and start the LVGL runtime.
     *
     * Performs the full bring-up sequence in one call:
     *  - `lv_init()` and creation of the LVGL mutex;
     *  - GPIO configuration for DC, and for RST/BLK when they are enabled;
     *  - hardware reset pulse on RST, if configured;
     *  - SPI bus and device setup (mode 3, no dummy bits);
     *  - allocation of the two partial render buffers;
     *  - registration of `esp_timer` as the LVGL tick source;
     *  - creation of the LVGL task;
     *  - creation of the display and application of rotation, colour format,
     *    inversion and gap offsets.
     *
     * All parameters come from Kconfig; there is nothing to pass in.
     *
     * @note Must be called exactly once, before any other LVGL API call.
     * @note There is no matching deinit function. Buffers, the SPI device and
     *       the task live for the lifetime of the application.
     * @warning Aborts via `ESP_ERROR_CHECK` if GPIO or SPI setup fails. Buffer
     *          allocation is not checked, so an undersized heap surfaces as a
     *          crash inside LVGL rather than an error here.
     */
    void esp_lvgl_mipi_spi_init(void);

    // ============================================
    // RENDERING
    // ============================================

    /**
     * @brief Wake the LVGL task immediately instead of waiting out its sleep.
     *
     * The task sleeps for the interval returned by `lv_task_handler()`, clamped
     * to the configured delay range. Call this after modifying widgets so the
     * change is drawn without waiting up to `ESP_LVGL_MIPI_SPI_TASK_DELAY_MAX_MS`.
     * Useful mainly when that upper bound is set high to save power.
     *
     * Call it after releasing the mutex, not inside a `ESP_LVGL_MIPI_SPI_LOCKED()` block —
     * otherwise the task wakes up only to block on a lock you still hold.
     *
     * Redundant calls are harmless: the notification is a binary flag, so
     * several calls before the task runs collapse into a single wake-up.
     *
     * @note Safe to call from any task. Does not require the LVGL mutex.
     * @note Not ISR-safe — it uses `xTaskNotifyGive()`, not the FromISR variant.
     */
    void esp_lvgl_mipi_spi_render(void);

    // ============================================
    // TASK TIMING
    // ============================================

    /**
     * @brief Override the LVGL task sleep bounds at runtime.
     *
     * The interval returned by `lv_task_handler()` is clamped into
     * `[min_ms, max_ms]`. Defaults come from `ESP_LVGL_MIPI_SPI_TASK_DELAY_MIN_MS`
     * and `ESP_LVGL_MIPI_SPI_TASK_DELAY_MAX_MS`.
     *
     * The lower bound caps the refresh rate; the upper bound caps how long the
     * UI can lag behind an event when LVGL reports no pending work. Raising
     * both saves power in an idle state — pair that with `esp_lvgl_mipi_spi_render()`
     * to keep the interface responsive when something actually changes.
     *
     * New bounds take effect immediately: the task is woken so it does not
     * finish sleeping on the previous interval.
     *
     * @param min_ms Lower bound in milliseconds. Must be non-zero.
     * @param max_ms Upper bound in milliseconds. Must be >= @p min_ms.
     *
     * @return
     *  - ESP_OK on success
     *  - ESP_ERR_INVALID_ARG if @p min_ms is 0 or greater than @p max_ms
     *
     * @note Safe to call from any task.
     */
    esp_err_t esp_lvgl_mipi_spi_set_task_delay_range(uint32_t min_ms, uint32_t max_ms);

    // ============================================
    // BACKLIGHT
    // ============================================

#if CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK >= 0
#ifdef CONFIG_ESP_LVGL_MIPI_SPI_BACKLIGHT_PWM

    /**
     * @brief Set display backlight brightness (duty cycle).
     *
     * This function sets the PWM duty cycle for the display backlight using the
     * configured LEDC timer and channel. The duty value must be less than
     * 2^LEDC_TIMER_RES; otherwise, ESP_ERR_INVALID_ARG is returned.
     *
     * @param duty PWM duty value in timer ticks (range: [0, 2^LEDC_TIMER_RES - 1]).
     *
     * @return
     *      - ESP_OK on success
     *      - ESP_ERR_INVALID_ARG if duty is out of valid range
     *      - Other error codes from ledc_set_duty_and_update() on failure
     */
    esp_err_t esp_lvgl_mipi_spi_set_blk_duty(int duty);

    /**
     * @brief Set display backlight brightness as a percentage.
     *
     * This function converts a brightness percentage in the range 0–100% to a
     * PWM duty value in the range [0, 2^LEDC_TIMER_RES - 1] using lv_map(), and
     * then applies it via esp_lvgl_mipi_spi_set_blk_duty().
     *
     * @param pct Backlight brightness percentage (0–100).
     *
     * @return
     *      - ESP_OK on success
     *      - ESP_ERR_INVALID_ARG if the resulting duty is out of valid range
     *      - Other error codes from esp_lvgl_mipi_spi_set_blk_duty() on failure
     */
    esp_err_t esp_lvgl_mipi_spi_set_blk_pct(uint8_t pct);
#else
    /**
     * @brief Turn display backlight on.
     *
     * This function sets the backlight control pin configured via
     * CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK to logic level 1, effectively
     * turning the display backlight on when the hardware is wired
     * in an active‑high configuration.
     *
     * @note If CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK is set to -1, this
     *       function should not be called, as no GPIO is configured
     *       for backlight control.
     *
     * @return
     *      - ESP_OK on success
     *      - ESP_ERR_INVALID_ARG if the GPIO number is invalid
     *      - Other error codes from gpio_set_level() on failure
     */
    esp_err_t esp_lvgl_mipi_spi_blk_on(void);

    /**
     * @brief Turn display backlight off.
     *
     * This function sets the backlight control pin configured via
     * CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK to logic level 0, effectively
     * turning the display backlight off when the hardware is wired
     * in an active‑high configuration.
     *
     * @note If CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK is set to -1, this
     *       function should not be called, as no GPIO is configured
     *       for backlight control.
     *
     * @return
     *      - ESP_OK on success
     *      - ESP_ERR_INVALID_ARG if the GPIO number is invalid
     *      - Other error codes from gpio_set_level() on failure
     */
    esp_err_t esp_lvgl_mipi_spi_blk_off(void);
#endif
#endif

#ifdef __cplusplus
}
#endif