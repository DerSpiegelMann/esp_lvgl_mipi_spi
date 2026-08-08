#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // ============================================
    // MUTEX
    // ============================================

    /**
     * @brief Create the LVGL mutex.
     *
     * Called by `esp_lvgl_mipi_spi_init()` as part of bring-up. Application code
     * should not call it directly.
     *
     * @note Must complete before any other function in this header is used.
     */
    void esp_lvgl_mipi_spi_lock_init(void);

    /**
     * @brief Acquire the LVGL mutex.
     *
     * LVGL is not thread-safe. Every LVGL API call made outside the LVGL task
     * itself must happen between `esp_lvgl_mipi_spi_lock()` and `esp_lvgl_mipi_spi_unlock()`.
     *
     * The mutex is recursive, so nesting is safe: taking it inside an event
     * callback — which already runs with it held — will not deadlock, provided
     * every acquisition is matched by a release.
     *
     * Prefer `ESP_LVGL_MIPI_SPI_LOCKED()` over calling this pair by hand; it cannot leak the
     * lock on an early exit.
     *
     * @note Blocks indefinitely until the mutex is available.
     * @note Do not call from an ISR.
     */
    void esp_lvgl_mipi_spi_lock(void);

    /**
     * @brief Release the LVGL mutex.
     *
     * Because the mutex is recursive, it is only actually released once the
     * number of `esp_lvgl_mipi_spi_unlock()` calls matches the number of `esp_lvgl_mipi_spi_lock()` calls
     * made by this task.
     *
     * @note Only the task that holds the mutex may release it.
     */
    void esp_lvgl_mipi_spi_unlock(void);

    // ============================================
    // SCOPED LOCK
    // ============================================

    /** @cond INTERNAL */

    static inline void esp_lvgl_mipi_spi_unlock_cleanup(const int *unused)
    {
        (void)unused;
        esp_lvgl_mipi_spi_unlock();
    }

#define ESP_LVGL_MIPI_SPI_CONCAT_(a, b) a##b
#define ESP_LVGL_MIPI_SPI_CONCAT(a, b) ESP_LVGL_MIPI_SPI_CONCAT_(a, b)

#define ESP_LVGL_MIPI_SPI_LOCKED_(var) \
    for (int var __attribute__((cleanup(esp_lvgl_mipi_spi_unlock_cleanup))) = (esp_lvgl_mipi_spi_lock(), 0); !var; var = 1)

/** @endcond */

/**
 * @brief Execute the following block with the LVGL mutex held.
 *
 * The lock is taken on entry and released on every exit path, including an
 * early `return` or a `goto` that jumps out of the block.
 *
 * @code
 * ESP_LVGL_MIPI_SPI_LOCKED()
 * {
 *     lv_label_set_text_fmt(angle_label, "%.1f°", angle);
 *     lv_arc_set_value(angle_arc, (int32_t)angle);
 * }
 *
 * esp_lvgl_mipi_spi_render();
 * @endcode
 *
 * Declare any variable you need to read afterwards outside the block —
 * everything declared inside it dies with the block.
 *
 * @warning `break` and `continue` inside the block bind to this macro's
 *          hidden loop, not to an enclosing one. They leave the locked
 *          section safely, but will not exit a surrounding `for` or
 *          `while`. Set a flag and check it after the block instead.
 *
 * @note Keep the block short. Anything slow — I2C reads, JSON parsing, NVS
 *       access — belongs outside it, or rendering stalls for that long.
 *
 * @note Relies on the `cleanup` variable attribute, a GCC/Clang extension.
 */
#define ESP_LVGL_MIPI_SPI_LOCKED() ESP_LVGL_MIPI_SPI_LOCKED_(ESP_LVGL_MIPI_SPI_CONCAT(_lv_once_, __COUNTER__))

#ifdef __cplusplus
}
#endif