# mydazy_p30 board

ESP-Claw adaptation of the **MyDazy P30** hardware (originally driven by
`xiaozhi-esp32/main/boards/mydazy-p30-4g`). This board entry provides the
minimum needed to flash and run `basic_demo` over Wi-Fi.

## Hardware

- **MCU**: ESP32-S3, 240 MHz, 16 MB QIO flash @ 80 MHz, 8 MB Octal PSRAM @ 80 MHz
- **Display**: JD9853 SPI, 1.83" 240×284 IPS, rotated to 284×240 landscape
  (mirror_x + swap_xy). CS=39, DC=48, MOSI=38, SCLK=47. Reset is shared with
  the audio power rail (GPIO9), so the panel has no dedicated reset pin.
- **Backlight**: GPIO41 (driven HIGH at boot — full brightness, no PWM yet)
- **Audio DAC**: ES8311 @ I²C 0x30, I²S0 (MCLK=17, BCLK=16, WS=14, DOUT=13)
- **Audio ADC**: ES7210 @ I²C 0x80, I²S0 (DIN=18). 4 channels available;
  basic_demo enables the first two (mic + AEC reference).
- **PA enable**: GPIO10 (held HIGH)
- **Shared 3V3 rail**: GPIO9 — feeds ES8311 + ES7210 + LCD. Driven HIGH
  before any I²C/SPI traffic.

## What is intentionally **not** wired up here

- **AXS5106L touch**: the upstream driver registers itself directly as an
  LVGL `lv_indev_t` and does not expose the standard
  `esp_lcd_touch_handle_t` interface that `dev_lcd_touch_i2c` expects.
  Wiring it in needs an adapter layer (or a custom `type` in the device
  YAML). Ship Wi-Fi + display first, touch in a follow-up PR.
- **ML307R 4G modem**: ESP-Claw's network stack is plain LWIP-over-Wi-Fi;
  PPP/cellular routing is a separate change.
- **SC7A20H accelerometer wake**, **battery ADC + charger detect**, and the
  upstream **BluFi** provisioning path are dropped — `basic_demo`'s SoftAP
  captive portal already covers provisioning.
- **Upstream emote/Live2D assets** (`emoji/`, `emote.json`, `layout.json`):
  not migrated. The default `app_expression_emote.c` from `basic_demo` is
  used instead.

## Build & flash

```bash
source idf55                          # ESP-IDF v5.5.x recommended
cd application/basic_demo
pip install esp-bmgr-assist            # one-time
idf.py gen-bmgr-config -c ./boards -b mydazy_p30
idf.py menuconfig                      # set Wi-Fi SSID/password, LLM key, IM tokens
idf.py build
idf.py -p /dev/cu.usbmodem2101 -b 2000000 flash monitor
```

Boot acceptance: FATFS mount → backlight on → JD9853 init → STA join →
captive portal at `http://<ip>/` → CLI prompt over UART.
