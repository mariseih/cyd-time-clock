# CYD Time Clock

A small touchscreen time clock for the "Cheap Yellow Display" (ESP32-2432S028R).

Tap to check in, tap to check out. Working times are stored on a microSD card and can be sent to you by a Telegram bot.

| Home screen | Button pressed | Settings |
|---|---|---|
| ![Home screen](docs/home.png) | ![Check-in button pressed](docs/check-in.png) | ![Settings screen](docs/settings.png) |

*Simulated screenshots, created with AI*

## Features

- Check-in and check-out on the touchscreen, with the next useful button in color
- Daily total with automatic 1 hour lunch break, deducted once per day, can be switched off
- One CSV line per check-out on the microSD card
- Telegram message for every check-in and check-out, with the CSV file at check-out
- Automatic time via Wi-Fi, or manual time without Wi-Fi
- Offline use, with up to 10 waiting messages while the device has power
- Running check-in and settings kept after a power loss
- "Reset today" button with confirmation and a mark in the CSV file

## Installation

See [INSTALLATION.md](INSTALLATION.md). It also explains how to create the Telegram bot.

## 3D print

[Frog Desk Buddy](https://github.com/mariseih/frog-desk-buddy) is a 3D-printed, frog-shaped desk stand made for this time clock. It fits the ESP32-2432S028R with USB-C. The files and print settings are in that repository, which has its own license (CC BY-NC 4.0).

## CSV format

Working times are saved to `working_times.csv`, separated by semicolons. Example:

| Date | Check-in | Check-out | Working time | 60 min break deducted | Total working time |
|---|---|---|---|---|---|
| 04.01.2027 | 08:00 | 10:00 | 02:00 | yes | 01:00 |
| 04.01.2027 | 10:20 | 17:00 | 06:40 | already | 07:40 |
| 04.01.2027 | RESET | 17:05 | | | 00:00 |

**Working time** is the time between check-in and check-out, without break deduction. **Total working time** is the total of the day so far, after break deduction.

The break is deducted as soon as the daily total exceeds 60 minutes. The break column shows what happened:

| Value | Meaning |
|---|---|
| `yes` | Break deducted in this line |
| `already` | Break deducted earlier that day |
| `no` | Nothing deducted so far |

**RESET** marks when "Reset today" was used, with the time in the next column. Earlier lines are kept, and the daily total starts at zero again.

## Folder structure

| Path | Content |
|---|---|
| `TimeClock/` | Arduino program |
| `tft_espi/` | Display configuration for the TFT_eSPI library |
| `config.example.txt` | Template for the access data on the microSD card |
| `docs/` | Images |

## Good to know

**microSD card:** The card must be 32 GB or smaller and formatted as FAT32. See [INSTALLATION.md](INSTALLATION.md#microsd-card) for details.

**Time zone:** The automatic time is fixed to Central European Time, including daylight saving time. For other time zones, change `utcToLocal()` in [`TimeClock.ino`](TimeClock/TimeClock.ino).

**Power loss:** The board has no battery-backed clock. After a power loss it needs Wi-Fi or manual input to get the time.

**Night shifts:** The day starts at midnight. After a shift past midnight, "Total working time" only contains the hours since midnight.

**Access data:** `config.txt` is stored unencrypted on the microSD card. Never publish it. It is already listed in `.gitignore`.

## Credits

- [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) by Bodmer, display library
- [Arduino core for the ESP32](https://github.com/espressif/arduino-esp32) by Espressif Systems

## License

[MIT](LICENSE), Copyright (c) 2026 [mariseih](https://github.com/mariseih)

---

<p align="center"><em>This project was designed with the help of Claude (Anthropic).</em></p>
