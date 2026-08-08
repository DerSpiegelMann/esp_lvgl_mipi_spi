#include "lvgl.h"

#if (LV_USE_GENERIC_MIPI)

// ============================================
// INCLUDES
// ============================================

#include "freertos/FreeRTOS.h"
#include "math.h"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "driver/ledc.h"

#include "esp_lvgl_mipi_spi.h"

// ============================================
// DISPLAY DRIVER SELECTION
// ============================================

#if LV_USE_ST7796
#include "drivers/display/st7796/lv_st7796.h"
#define lv_display_create lv_st7796_create
#define lv_display_set_gap lv_st7796_set_gap

#elif LV_USE_ST7789
#include "drivers/display/st7789/lv_st7789.h"
#define lv_display_create lv_st7789_create
#define lv_display_set_gap lv_st7789_set_gap

#elif LV_USE_ST7735
#include "drivers/display/st7735/lv_st7735.h"
#define lv_display_create lv_st7735_create
#define lv_display_set_gap lv_st7735_set_gap

#elif LV_USE_ILI9341
#include "drivers/display/ili9341/lv_ili9341.h"
#define lv_display_create lv_ili9341_create
#define lv_display_set_gap lv_ili9341_set_gap

#else
#error "No MIPI display driver enabled in lv_conf.h"
#endif

// ============================================
// CONFIG & ASSERTS
// ============================================

_Static_assert(CONFIG_ESP_LVGL_MIPI_SPI_TASK_DELAY_MIN_MS <= CONFIG_ESP_LVGL_MIPI_SPI_TASK_DELAY_MAX_MS, "ESP_LVGL_MIPI_SPI_TASK_DELAY_MIN_MS must not exceed MAX_MS");

static volatile uint32_t task_delay_min_ms = CONFIG_ESP_LVGL_MIPI_SPI_TASK_DELAY_MIN_MS;
static volatile uint32_t task_delay_max_ms = CONFIG_ESP_LVGL_MIPI_SPI_TASK_DELAY_MAX_MS;

// ============================================
// COLOR FORMAT & FRAMEBUFFER GEOMETRY
// ============================================

#if CONFIG_ESP_LVGL_MIPI_SPI_COLOR_FORMAT_RGB565_SWAPPED
#define DISP_COLOR_FORMAT LV_COLOR_FORMAT_RGB565_SWAPPED
#elif CONFIG_ESP_LVGL_MIPI_SPI_COLOR_FORMAT_RGB565
#define DISP_COLOR_FORMAT LV_COLOR_FORMAT_RGB565
#elif CONFIG_ESP_LVGL_MIPI_SPI_COLOR_FORMAT_RGB888
#define DISP_COLOR_FORMAT LV_COLOR_FORMAT_RGB888
#else
#error "No color format selected in menuconfig"
#endif

#define BYTE_PER_PIXEL (LV_COLOR_FORMAT_GET_SIZE(DISP_COLOR_FORMAT))

#define BUFFER_SIZE (CONFIG_ESP_LVGL_MIPI_SPI_HOR_RES *       \
                     CONFIG_ESP_LVGL_MIPI_SPI_BUFFER_HEIGHT * \
                     BYTE_PER_PIXEL)

// ============================================
// MEMORY ALLOCATION CAPS
// ============================================

#if CONFIG_ESP_LVGL_MIPI_SPI_BUFFERS_USE_SPIRAM
#define BUF_CAPS (MALLOC_CAP_8BIT | MALLOC_CAP_DMA | MALLOC_CAP_SPIRAM)
#else
#define BUF_CAPS (MALLOC_CAP_8BIT | MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)
#endif

#if CONFIG_ESP_LVGL_MIPI_SPI_TASKS_USE_SPIRAM
#define TASK_CAPS (MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM)
#else
#define TASK_CAPS (MALLOC_CAP_8BIT)
#endif

// ============================================
// LEDC CONFIG
// ============================================

#define LEDC_CHANNEL LEDC_CHANNEL_0
#define LEDC_TIMER LEDC_TIMER_0
#define LEDC_SPEED_MODE LEDC_LOW_SPEED_MODE
#define LEDC_TIMER_RES CONFIG_ESP_LVGL_MIPI_SPI_TIMER_RESOLUTION

// ============================================
// MISC CONSTANTS & MACROS
// ============================================

#ifdef CONFIG_ESP_LVGL_MIPI_SPI_INVERT_COLORS
static const bool INVERT_COLORS = true;
#else
static const bool INVERT_COLORS = false;
#endif

static const char *TAG = "ESP_LVGL_MIPI_SPI";

#define RET_IF_ERROR(func)                                               \
    do                                                                   \
    {                                                                    \
        esp_err_t ret = (func);                                          \
        if (ret != ESP_OK)                                               \
        {                                                                \
            ESP_LOGE(TAG, "%s failed: %s", #func, esp_err_to_name(ret)); \
            return ret;                                                  \
        }                                                                \
    } while (0)

// ============================================
// TYPES
// ============================================

enum
{
    dc_cmd_level = 0,
    dc_data_level = 1,
};

static TaskHandle_t lvgl_task_handle = NULL;
static spi_device_handle_t device_handle;
static gpio_num_t gpio_dc = (gpio_num_t)CONFIG_ESP_LVGL_MIPI_SPI_GPIO_DC;

static esp_err_t esp_lvgl_mipi_spi_blk_init(void);

static esp_err_t spi_master_write_byte(const uint8_t *data, size_t size)
{
    if (!size)
        return ESP_ERR_NOT_FOUND;

    spi_transaction_t spi_transaction = {
        .length = size * 8,
        .tx_buffer = data,
    };

    return spi_device_transmit(device_handle, &spi_transaction);
}

static void send_cmd_cb(lv_display_t *display, const uint8_t *cmd, size_t cmd_size, const uint8_t *param, size_t param_size)
{
    if (cmd_size > 0)
    {
        gpio_set_level(gpio_dc, dc_cmd_level);
        spi_master_write_byte(cmd, cmd_size);
    }

    if (param_size > 0)
    {
        gpio_set_level(gpio_dc, dc_data_level);
        while (param_size > 0)
        {
            size_t buff_size = (param_size > SPI_MAX_DMA_LEN) ? SPI_MAX_DMA_LEN : param_size;

            spi_master_write_byte(param, buff_size);

            param_size -= buff_size;
            param += buff_size;
        }
    }
}

static void send_color_cb(lv_display_t *display, const uint8_t *cmd, size_t cmd_size, uint8_t *param, size_t param_size)
{
    send_cmd_cb(display, cmd, cmd_size, param, param_size);
    lv_disp_flush_ready(display);
}

static uint32_t lvgl_tick_get_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

__attribute__((noreturn)) static void lvgl_task(void *pvParameter)
{
    (void)pvParameter;
    uint32_t delay_ms = task_delay_min_ms;

    for (;;)
    {
        ESP_LVGL_MIPI_SPI_LOCKED()
        {
            delay_ms = lv_task_handler();
        }

        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LV_CLAMP(task_delay_min_ms, delay_ms, task_delay_max_ms)));
    }
}

void esp_lvgl_mipi_spi_render()
{
    xTaskNotifyGive(lvgl_task_handle);
}

esp_err_t esp_lvgl_mipi_spi_set_task_delay_range(uint32_t min_ms, uint32_t max_ms)
{
    if (min_ms == 0 || min_ms > max_ms)
        return ESP_ERR_INVALID_ARG;

    task_delay_min_ms = min_ms;
    task_delay_max_ms = max_ms;

    esp_lvgl_mipi_spi_render();
    return ESP_OK;
}

void esp_lvgl_mipi_spi_init(void)
{
    lv_init();
    esp_lvgl_mipi_spi_lock_init();

    uint64_t pin_bit_mask = BIT(gpio_dc);

#if (CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK > -1)
    // pin_bit_mask |= BIT(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK);
    esp_lvgl_mipi_spi_blk_init();
#endif

#if (CONFIG_ESP_LVGL_MIPI_SPI_GPIO_RS > -1)
    pin_bit_mask |= BIT(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_RS);
#endif

    gpio_config_t gpiocfg = {
        .pin_bit_mask = pin_bit_mask,
        .mode = GPIO_MODE_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };

    spi_bus_config_t buscfg = {
        .mosi_io_num = CONFIG_ESP_LVGL_MIPI_SPI_GPIO_MOSI,
        .sclk_io_num = CONFIG_ESP_LVGL_MIPI_SPI_GPIO_SCLK,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BUFFER_SIZE + 64,
    };

    spi_device_interface_config_t devcfg = {
        .mode = 3,
        .queue_size = 10,
        .flags = SPI_DEVICE_NO_DUMMY,
        .spics_io_num = CONFIG_ESP_LVGL_MIPI_SPI_GPIO_CS,
        .clock_speed_hz = CONFIG_ESP_LVGL_MIPI_SPI_SPI_CLOCK_SPEED_HZ,
    };

    ESP_ERROR_CHECK(gpio_config(&gpiocfg));
    ESP_ERROR_CHECK(spi_bus_initialize(CONFIG_ESP_LVGL_MIPI_SPI_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
    ESP_ERROR_CHECK(spi_bus_add_device(CONFIG_ESP_LVGL_MIPI_SPI_SPI_HOST, &devcfg, &device_handle));

    // #if (CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK > -1)
    //     gpio_set_level(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK, 1);
    // #endif

#if (CONFIG_ESP_LVGL_MIPI_SPI_GPIO_RS > -1)
    gpio_set_level(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_RS, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_RS, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
#endif

    lv_tick_set_cb(lvgl_tick_get_cb);

    xTaskCreateWithCaps(lvgl_task, "lvgl_task",
                        CONFIG_ESP_LVGL_MIPI_SPI_TASK_STACK_SIZE,
                        NULL,
                        CONFIG_ESP_LVGL_MIPI_SPI_TASK_PRIORITY,
                        &lvgl_task_handle, TASK_CAPS);

    lv_display_t *display = lv_display_create(CONFIG_ESP_LVGL_MIPI_SPI_HOR_RES, CONFIG_ESP_LVGL_MIPI_SPI_VER_RES, LV_LCD_FLAG_NONE, send_cmd_cb, send_color_cb);
    uint8_t *buf_1 = heap_caps_malloc(BUFFER_SIZE, BUF_CAPS);
    uint8_t *buf_2 = heap_caps_malloc(BUFFER_SIZE, BUF_CAPS);

    lv_display_set_buffers(display, buf_1, buf_2, BUFFER_SIZE, LV_DISPLAY_RENDER_MODE_PARTIAL);

    lv_lcd_generic_mipi_set_invert(display, INVERT_COLORS);

    lv_display_set_rotation(display, CONFIG_ESP_LVGL_MIPI_SPI_ROTATION);
    lv_display_set_color_format(display, DISP_COLOR_FORMAT);

    lv_display_set_gap(display, CONFIG_ESP_LVGL_MIPI_SPI_OFFSET_X, CONFIG_ESP_LVGL_MIPI_SPI_OFFSET_Y);
}

// ============================================
// BACKLIGHT
// ============================================

#if CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK >= 0
#ifdef CONFIG_ESP_LVGL_MIPI_SPI_BACKLIGHT_PWM

static esp_err_t esp_lvgl_mipi_spi_blk_init()
{
    ledc_timer_config_t timcfg = {
        .timer_num = LEDC_TIMER,
        .clk_cfg = LEDC_AUTO_CLK,
        .speed_mode = LEDC_SPEED_MODE,
        .freq_hz = CONFIG_ESP_LVGL_MIPI_SPI_BACKLIGHT_FREQ,
        .duty_resolution = LEDC_TIMER_RES,
    };
    RET_IF_ERROR(ledc_timer_config(&timcfg));

    ledc_channel_config_t chancfg = {
        .channel = LEDC_CHANNEL,
        .gpio_num = CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK,
        .timer_sel = LEDC_TIMER,
        .speed_mode = LEDC_SPEED_MODE,
        .hpoint = 0,
        .duty = CONFIG_ESP_LVGL_MIPI_SPI_DEFAULT_BACKLIGHT_DUTY,
    };
    RET_IF_ERROR(ledc_channel_config(&chancfg));

    RET_IF_ERROR(ledc_fade_func_install(0));

    return ESP_OK;
}

esp_err_t esp_lvgl_mipi_spi_set_blk_duty(int duty)
{
    if (duty < 0 || duty > pow(2, LEDC_TIMER_RES))
    {
        return ESP_ERR_INVALID_ARG;
    }

    RET_IF_ERROR(ledc_set_duty_and_update(LEDC_SPEED_MODE, LEDC_CHANNEL, duty, 0));
    return ESP_OK;
}

esp_err_t esp_lvgl_mipi_spi_set_blk_pct(uint8_t pct)
{
    int duty = lv_map(pct, 0, 100, 0, pow(2, LEDC_TIMER_RES));
    ESP_LOGE("1", "%d => %d\n", pct, duty);
    return esp_lvgl_mipi_spi_set_blk_duty(duty);
}

#else

static esp_err_t esp_lvgl_mipi_spi_blk_init()
{
    gpio_config_t gpiocfg = {
        .pin_bit_mask = BIT64(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK),
        .mode = GPIO_MODE_OUTPUT,
    };
    RET_IF_ERROR(gpio_reset_pin(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK));
    RET_IF_ERROR(gpio_config(&gpiocfg));
    RET_IF_ERROR(esp_lvgl_mipi_spi_blk_on());
    return ESP_OK;
}

esp_err_t esp_lvgl_mipi_spi_blk_on()
{
    return gpio_set_level(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK, 1);
}

esp_err_t esp_lvgl_mipi_spi_blk_off()
{
    return gpio_set_level(CONFIG_ESP_LVGL_MIPI_SPI_GPIO_BLK, 0);
}
#endif
#endif

#else
/*This dummy typedef exists purely to silence -Wpedantic.*/
typedef int keep_pedantic_happy;
#endif