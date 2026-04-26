/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "esp_lcd_jd9853.h"

static const char *TAG = "MYDAZY_P30_SETUP_DEVICE";

#define MYDAZY_P30_AUD_PWR_GPIO     GPIO_NUM_9   // shared 3V3 for ES8311 / ES7210 / LCD
#define MYDAZY_P30_BACKLIGHT_GPIO   GPIO_NUM_41  // active high
#define MYDAZY_P30_BACKLIGHT_DELAY_US (1200 * 1000ULL)  // 1.2 s after panel factory

// Run before app_main(): pull AUD_VDD-3.3V (GPIO9) HIGH and force the LCD
// backlight (GPIO41) LOW. By the time esp_board_manager_init() touches the
// codec/LCD over I²C/SPI, the rails have had ~hundreds of ms to settle —
// this is what fixes the "Fail to write to dev 30" race seen with the
// codecs and silences the white/garbled boot flash on the panel.
__attribute__((constructor))
static void mydazy_p30_early_power_setup(void)
{
    gpio_config_t pwr_io = {
        .pin_bit_mask = (1ULL << MYDAZY_P30_AUD_PWR_GPIO) | (1ULL << MYDAZY_P30_BACKLIGHT_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    (void)gpio_config(&pwr_io);

    // Backlight stays off until the panel timer arms it; the user must
    // never see the JD9853's POR / init garble.
    (void)gpio_set_level(MYDAZY_P30_BACKLIGHT_GPIO, 0);

    // Soft-reset the shared audio + LCD rail (matches upstream timing):
    //   pull LOW for 10 ms → pull HIGH → wait 200 ms for ES8311/ES7210 to
    //   exit POR before any I2C write hits them. We're still in the libc
    //   constructor phase so vTaskDelay() is unavailable; busy-wait is the
    //   only option, and 210 ms here is what makes the difference between
    //   a working codec and the "Fail to write to dev 30" failure mode.
    (void)gpio_set_level(MYDAZY_P30_AUD_PWR_GPIO, 0);
    esp_rom_delay_us(10 * 1000);
    (void)gpio_set_level(MYDAZY_P30_AUD_PWR_GPIO, 1);
    esp_rom_delay_us(200 * 1000);
    esp_rom_printf("[mydazy_p30] AUD_VDD ready; codec POR settled\n");
}

static void mydazy_p30_backlight_on_cb(void *arg)
{
    (void)arg;
    gpio_set_level(MYDAZY_P30_BACKLIGHT_GPIO, 1);
}

static void mydazy_p30_arm_backlight_timer(void)
{
    static esp_timer_handle_t s_bl_timer;
    if (s_bl_timer) {
        return;
    }
    const esp_timer_create_args_t args = {
        .callback = mydazy_p30_backlight_on_cb,
        .name = "p30_bl_on",
    };
    if (esp_timer_create(&args, &s_bl_timer) != ESP_OK) {
        // Timer subsystem not ready or out of memory — fall back to immediate on
        // (still better than leaving the screen dark forever).
        gpio_set_level(MYDAZY_P30_BACKLIGHT_GPIO, 1);
        return;
    }
    esp_timer_start_once(s_bl_timer, MYDAZY_P30_BACKLIGHT_DELAY_US);
}

esp_err_t lcd_panel_factory_entry_t(esp_lcd_panel_io_handle_t io,
                                    const esp_lcd_panel_dev_config_t *panel_dev_config,
                                    esp_lcd_panel_handle_t *ret_panel)
{
    esp_lcd_panel_dev_config_t panel_dev_cfg = {0};
    memcpy(&panel_dev_cfg, panel_dev_config, sizeof(esp_lcd_panel_dev_config_t));
    esp_err_t ret = esp_lcd_new_panel_jd9853(io, &panel_dev_cfg, ret_panel);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_jd9853 failed: %s", esp_err_to_name(ret));
        return ret;
    }
    // The board manager will run reset/init/swap_xy/disp_on on this panel
    // synchronously after we return; the emote app then needs a few hundred
    // ms more to render its first frame. Defer the backlight long enough to
    // cover both, so the user only ever sees a steady image.
    mydazy_p30_arm_backlight_timer();
    return ESP_OK;
}
