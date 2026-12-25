# CYD Time Clock

A small touchscreen time clock for the "Cheap Yellow Display" (ESP32-2432S028R).
Tap to check in, tap to check out. Working times are stored on a microSD card and can be sent to you by a Telegram bot.

| Home screen | Button pressed | Settings |
|---|---|---|
| ![Home screen](docs/home.png) | ![Check-in button pressed](docs/check-in.png) | ![Settings screen](docs/settings.png) |

*Simulated screenshots*

## Features

- Check-in and check-out on the touchscreen, the next useful button is highlighted in color
- Daily total with an automatic 1 hour lunch break, deducted once per day (can be switched off)
- One CSV line per check-out on the microSD card
- Telegram message for every check-in and check-out, with the CSV file attached at check-out
- Time is set automatically via Wi-Fi, or by hand without Wi-Fi
- Works offline: up to 10 messages wait until the connection is back, as long as the device has power
- A running check-in and the settings survive a power loss
- "Reset today" button with confirmation, the reset is marked in the CSV file

## Installation

See [INSTALLATION.md](INSTALLATION.md). It also explains how to create the Telegram bot.

## 3D print: Frog Desk Buddy

A frog-shaped desk stand for the display (ESP32-2432S028R with USB-C). The files are in [`3d_print/`](3d_print/), as STL and as 3MF with wall and infill settings.

| Part | Quantity | Color | Walls | Infill |
|---|---|---|---|---|
| Fit test, print this first | 1 | any | 2 | 15 % |
| Body | 1 | green | 3 | 60 % |
| Back cover | 1 | green | 4 | 40 % |
| Eye | 2 | white | 3 | 100 % |
| Pupil | 2 | black | 3 | 100 % |

- Print in PLA with 0.2 mm layers and without supports. All parts are already in print orientation
- The eye and pupil files already contain both pieces, so print each file once
- You also need 4 stick-on rubber feet, 8 mm round and 2 mm high
- Remove the microSD card before fitting the board
- Stability was only simulated, and the snap-fit cover and the eye fit are untested. Have someone with experience check the design first

The 3D-printed frog stand was designed with the help of Claude (Anthropic), based on my own sketch and measurements. It is licensed under [CC BY-NC 4.0](3d_print/LICENSE.txt), not under the MIT license of the code.

## CSV format

Working times are saved to `working_times.csv` (semicolon separated):

| Date | Check-in | Check-out | Working time | 60 min break deducted | Total working time |
|---|---|---|---|---|---|
| 04.01.2027 | 08:00 | 10:00 | 02:00 | yes | 01:00 |
| 04.01.2027 | 10:20 | 17:00 | 06:40 | already | 07:40 |
| 04.01.2027 | RESET | 17:05 | | | 00:00 |

- **Working time** is the time between check-in and check-out, without break deduction
- **Total working time** is the total of the day so far, after break deduction
- **yes** means the break was deducted in this line, **already** that it was deducted earlier that day, **no** that nothing was deducted so far
- **RESET** marks when "Reset today" was used, the time is in the next column. Earlier lines are kept, and the daily total starts at zero again
- The break is deducted as soon as the daily total exceeds 60 minutes

## Folder structure

| Path | Content |
|---|---|
| `TimeClock/` | Arduino sketch |
| `tft_espi/` | Display configuration for the TFT_eSPI library |
| `config.example.txt` | Template for the access data on the microSD card |
| `3d_print/` | Frog stand as STL and 3MF files |
| `docs/` | Images |

## Good to know

- The microSD card must be **32 GB or smaller** and formatted as **FAT32**, see [INSTALLATION.md](INSTALLATION.md#microsd-card)
- The automatic time is fixed to Central European Time, including daylight saving time. For other time zones, change `utcToLocal()` in the sketch
- The board has no battery-backed clock. After a power loss it needs Wi-Fi or manual input to get the time
- The day starts at midnight. After a shift past midnight, "Total working time" only contains the hours since midnight
- `config.txt` is stored unencrypted on the microSD card. Never publish it, it is already listed in `.gitignore`

## Credits

This project was designed with the help of Claude (Anthropic), based on my own sketch and measurements.

- [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) by Bodmer, display library
- [Arduino core for the ESP32](https://github.com/espressif/arduino-esp32) by Espressif Systems

## License

Copyright (c) 2026 [mariseih](https://github.com/mariseih)

- **Code and documentation:** [MIT](LICENSE)
- **3D model (everything in `3d_print/`):** [CC BY-NC 4.0](3d_print/LICENSE.txt). You may share and adapt it with attribution, but not use it commercially
