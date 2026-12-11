# Flappy Bird on an 8x8 LED Matrix

A one-button Flappy Bird game running on my custom ESP32-S3 LED matrix board. The bird, pipes, ground, and score are all drawn on 64 individually addressable RGB LEDs.

## Features
- Gravity and flap physics with frame-rate-independent timing
- Randomized pipe gaps, and the game speeds up as your score climbs
- Bright white crash flash when you lose
- Your score scrolls across the display after each round
- High score is saved to flash memory, so it survives power-off. A new record shows in gold.

## Controls
- **INPUT (GPIO6)** or **BOOT (GPIO0)**: flap / start / restart
- **RESET**: reboot the board
- Hold **INPUT** while powering on, or send `t` over serial at 115200 baud, to run an LED mapping test

## Hardware
| Function | Pin / Part |
|---|---|
| MCU | ESP32-S3-MINI-1 |
| LED data | GPIO5, through an SN74AHCT1G125 3.3V-to-5V level shifter |
| LEDs | 64x SK6812MINI-E, serpentine by column |
| Buttons | INPUT on GPIO6, BOOT on GPIO0, RESET on EN |
| Power | USB-C, 500 mA current cap set in firmware |

## Flashing (Arduino IDE)
1. Install the ESP32 board package by Espressif.
2. Install **FastLED** by Daniel Garcia from the Library Manager.
3. Select **ESP32S3 Dev Module** and set **USB CDC On Boot** to Enabled.
4. Open `flappy.ino` and upload.

## Customizing
Colors and brightness live near the top of `flappy.ino`:
- `COL_BIRD`, `COL_PIPE`, `COL_GROUND`, `COL_SCORE`, `COL_RECORD`
- `BRIGHTNESS` for gameplay, `FLASH_BRIGHTNESS` for the crash flash
- `GRAVITY` and `FLAP_VEL` to change how the bird feels

If the display shows up mirrored or rotated on a different board, change the `MIRROR_X`, `MIRROR_Y`, and `SWAP_XY` flags.
