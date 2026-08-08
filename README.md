# esp_lvgl_mipi_spi

ESP-IDF component that ports **LVGL 9.x** to an ESP32 SPI display by driving
LVGL's own built-in generic MIPI controller drivers (`ST7789`, `ST7796`,
`ST7735`, `ILI9341`) over `spi_master`.

The component owns everything around the driver: SPI/GPIO bring-up (DC, RST,
BLK), framebuffer allocation, the LVGL task, the tick source, and optional
PWM backlight control. The pixel-pushing driver itself is not part of this
component — it's whichever generic MIPI driver ships with LVGL.

## Scope and limitations

- **Controller support is inherited from LVGL.** Only controllers with a
  driver under `src/drivers/display/*` that goes through
  `lv_lcd_generic_mipi` work here — currently `ST7789`, `ST7796`, `ST7735`,
  `ILI9341`. No LVGL driver for your panel means this component can't help;
  look at `esp_lcd` or write your own driver instead.
- **Only ST7789 has been tested** (170×320, 1.9", ESP32-H2). The other three
  are wired up identically but unverified — expect to tune `OFFSET_X/Y`,
  color inversion and byte order yourself.
- **SPI only.** No parallel (i80), RGB, or QSPI panels.
- **One display per component instance.**
- No deinit path, and no error handling on framebuffer allocation — an
  out-of-memory condition surfaces as a crash inside LVGL, not a clean
  return code.
- Flushes are synchronous (`spi_device_transmit`), so the LVGL task blocks
  for the duration of every SPI transfer.

## Requirements

- ESP-IDF 5.x or 6.x
- LVGL 9.x, with generic MIPI and exactly one driver enabled in `lv_conf.h`:

  ```c
  #define LV_USE_GENERIC_MIPI 1
  #define LV_USE_ST7789       1   /* or ST7796 / ST7735 / ILI9341 */
  ```

  If `LV_USE_GENERIC_MIPI` is off, the whole translation unit compiles to
  nothing. If it's on but no driver is selected, the build fails with
  `#error "No MIPI display driver enabled in lv_conf.h"`.

## Getting started

1. Copy this component into `components/esp_lvgl_mipi_spi`.
2. `idf.py menuconfig` → **ESP_LVGL_MIPI_SPI configuration**, and set pins, SPI host,
   clock, resolution and offsets for your panel.
3. Wire it up in your application:

   ```c
   #include "esp_lvgl_mipi_spi.h"

   void app_main(void)
   {
       esp_lvgl_mipi_spi_init();

       ESP_LVGL_MIPI_SPI_LOCKED()
       {
           lv_obj_t *label = lv_label_create(lv_screen_active());
           lv_label_set_text(label, "Hello, world");
           lv_obj_center(label);
       }

       esp_lvgl_mipi_spi_render();   /* wake the LVGL task now instead of waiting out its sleep */
   }
   ```

## API

| Function | Purpose |
|---|---|
| `void esp_lvgl_mipi_spi_init(void)` | One-shot bring-up: `lv_init()`, the LVGL mutex, GPIO, SPI, framebuffers, the LVGL task, and display creation/configuration. Call once, before any other LVGL call. |
| `void esp_lvgl_mipi_spi_render(void)` | Notifies the LVGL task to wake immediately instead of waiting out its sleep interval. Call after changing widgets from outside the LVGL task. |
| `esp_err_t esp_lvgl_mipi_spi_set_task_delay_range(uint32_t min_ms, uint32_t max_ms)` | Overrides the task's sleep bounds at runtime. Returns `ESP_ERR_INVALID_ARG` if `min_ms` is 0 or greater than `max_ms`. |
| `void esp_lvgl_mipi_spi_lock(void)` / `void esp_lvgl_mipi_spi_unlock(void)` | The LVGL mutex. Every LVGL call made from outside the LVGL task must be wrapped in this pair. Recursive, so nesting from an event callback that already holds it is safe. |
| `ESP_LVGL_MIPI_SPI_LOCKED() { ... }` | Scoped alternative to `esp_lvgl_mipi_spi_lock()`/`esp_lvgl_mipi_spi_unlock()` that releases the mutex on every exit path, including an early `return`. Prefer this over the manual pair. |
| `esp_err_t esp_lvgl_mipi_spi_set_blk_duty(int duty)` | PWM backlight only. Sets duty directly, in LEDC timer ticks. |
| `esp_err_t esp_lvgl_mipi_spi_set_blk_pct(uint8_t pct)` | PWM backlight only. Sets brightness as 0–100%. |
| `esp_err_t esp_lvgl_mipi_spi_blk_on(void)` / `esp_lvgl_mipi_spi_blk_off(void)` | Non-PWM backlight only. Drives the BLK pin high/low. |

Backlight functions only exist when `ESP_LVGL_MIPI_SPI_GPIO_BLK` is configured;
which pair you get depends on `ESP_LVGL_MIPI_SPI_BACKLIGHT_PWM`.

## Configuration (menuconfig)

Everything lives under **ESP_LVGL_MIPI_SPI configuration**, split into five submenus.

### Display panel

| Option | Notes |
|---|---|
| `ESP_LVGL_MIPI_SPI_HOR_RES` / `ESP_LVGL_MIPI_SPI_VER_RES` | Panel resolution in its native orientation (170×320 for the 1.9" ST7789). |
| `ESP_LVGL_MIPI_SPI_OFFSET_X` / `ESP_LVGL_MIPI_SPI_OFFSET_Y` | Offset of the visible area inside controller memory. A 170×320 ST7789 on 240×320 of controller RAM typically needs `X = 35`, `Y = 0`. |
| `ESP_LVGL_MIPI_SPI_ROTATION_CHOICE` | 0 / 90 / 180 / 270 degrees. |
| `ESP_LVGL_MIPI_SPI_INVERT_COLORS` | ST7789 IPS panels usually need this **on**, or the image renders as a negative. |
| `ESP_LVGL_MIPI_SPI_COLOR_FORMAT` | `RGB565_SWAPPED` (default), `RGB565`, or `RGB888`. |

An image shifted by a few pixels, or a garbage strip along one edge, is
almost always an offset problem, not a driver bug.

MIPI controllers expect big-endian RGB565 on the wire; the ESP32 is
little-endian, so the swapped format is the normal choice — LVGL swaps bytes
during rendering at no extra cost. Colors with red/blue swapped or green
fringing point here; don't confuse it with `INVERT_COLORS`, which produces a
full negative instead.

`RGB888` costs 50% more SPI traffic and 50% larger buffers, and requires the
panel to be switched to 18/24-bit pixel mode via MIPI command `0x3A` — check
that your LVGL version's `lv_lcd_generic_mipi.c` actually issues that command
before picking it.

### Rendering buffers

| Option | Notes |
|---|---|
| `ESP_LVGL_MIPI_SPI_BUFFER_HEIGHT` | Buffer height in lines. Byte size per buffer is `HOR_RES × BUFFER_HEIGHT × bytes_per_pixel`, capped by `VER_RES`. |
| `ESP_LVGL_MIPI_SPI_BUFFERS_USE_SPIRAM` | Allocate framebuffers from PSRAM instead of internal RAM. Hidden on targets without PSRAM. |

Two buffers are allocated and rendering runs in
`LV_DISPLAY_RENDER_MODE_PARTIAL`. The SPI bus `max_transfer_sz` is set to
`BUFFER_SIZE + 64`. Start around 1/10 of the screen height and grow it while
the heap allows.

### LVGL task

| Option | Notes |
|---|---|
| `ESP_LVGL_MIPI_SPI_TASK_PRIORITY` | FreeRTOS priority; keep it below Wi-Fi/BT system tasks (18+). |
| `ESP_LVGL_MIPI_SPI_TASK_STACK_SIZE` | Stack size **in bytes** — ESP-IDF FreeRTOS measures `usStackDepth` in bytes, not words. |
| `ESP_LVGL_MIPI_SPI_TASK_DELAY_MIN_MS` | Lower sleep bound; caps the refresh rate (4 ms ≈ 250 FPS ceiling). |
| `ESP_LVGL_MIPI_SPI_TASK_DELAY_MAX_MS` | Upper sleep bound; caps event latency when LVGL reports no pending work. |
| `ESP_LVGL_MIPI_SPI_TASKS_USE_SPIRAM` | Places the task stack in PSRAM. Works, but stack access is noticeably slower. |

`lv_task_handler()`'s return value is clamped into `[MIN_MS, MAX_MS]`. Both
bounds can be changed later at runtime with
`esp_lvgl_mipi_spi_set_task_delay_range()`.

### Control GPIOs / Backlight

| Option | Notes |
|---|---|
| `ESP_LVGL_MIPI_SPI_GPIO_DC` | Command/Data select. |
| `ESP_LVGL_MIPI_SPI_GPIO_RS` | Reset. `-1` skips the hardware reset pulse. |
| `ESP_LVGL_MIPI_SPI_GPIO_BLK` | Backlight. `-1` disables backlight control entirely. |
| `ESP_LVGL_MIPI_SPI_BACKLIGHT_PWM` | Switches BLK between LEDC PWM (brightness control) and plain on/off. |
| `ESP_LVGL_MIPI_SPI_TIMER_RESOLUTION`, `ESP_LVGL_MIPI_SPI_DEFAULT_BACKLIGHT_DUTY`, `ESP_LVGL_MIPI_SPI_BACKLIGHT_FREQ` | LEDC timer settings, only relevant when PWM backlight is enabled. |

Each GPIO option has a hidden companion `*_USED` bool that turns on once the
pin is set to a non-negative value — internal code checks that instead of
comparing against `-1` everywhere. Valid pin ranges are bounded per target by
the hidden `ESP_LVGL_MIPI_SPI_GPIO_NUM_MAX`.

### SPI configuration

| Option | Notes |
|---|---|
| `ESP_LVGL_MIPI_SPI_SPI_HOST_CHOICE` | SPI1 / SPI2 / SPI3, filtered to what the target actually exposes. |
| `ESP_LVGL_MIPI_SPI_GPIO_MOSI` / `ESP_LVGL_MIPI_SPI_GPIO_SCLK` / `ESP_LVGL_MIPI_SPI_GPIO_CS` | Data, clock, and chip-select lines. MISO is unused. |
| `ESP_LVGL_MIPI_SPI_SPI_CLOCK_SPEED_HZ` | Clock frequency, bounded per target by the hidden `ESP_LVGL_MIPI_SPI_SPI_CLOCK_MAX_HZ` (48 MHz on ESP32-H2, 40 MHz on ESP32-C2, 80 MHz on most others). |

The bus runs in SPI mode 3 with `SPI_DEVICE_NO_DUMMY`. The clock ceiling is a
property of the peripheral, not your wiring — long jumper leads or a module
without series resistors will glitch well below it. If pixels tear or look
noisy, halve the clock before suspecting anything else.

## How it works

- `lvgl_task` loops, calling `lv_task_handler()` under the mutex and
  sleeping for the returned interval (clamped to the configured range).
  `esp_lvgl_mipi_spi_render()` wakes it early via task notification.
- The tick source is `esp_timer_get_time()`, registered through
  `lv_tick_set_cb()` — no separate periodic timer.
- `send_cmd_cb` toggles DC for command vs. parameter bytes and splits large
  transfers into `SPI_MAX_DMA_LEN` chunks.
- `send_color_cb` does the same, then calls `lv_disp_flush_ready()`.
  Transfers block on `spi_device_transmit`; there's no queued/async DMA path,
  which is the main throughput ceiling on large panels or high frame rates.

