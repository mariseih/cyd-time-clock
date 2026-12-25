# CYD Time Clock

A small touchscreen time clock for the "Cheap Yellow Display" (ESP32-2432S028R).

Tap to check in, tap to check out. Working times are stored on a microSD card and can be sent to you by a Telegram bot. A matching 3D-printed desk stand is available in the [Frog Desk Buddy](https://github.com/mariseih/frog-desk-buddy) repository.

| Home | Check-in | Settings |
|---|---|---|
| ![Home screen](docs/clock_home.png) | ![Check-in button pressed](docs/clock_check_in.png) | ![Settings screen](docs/clock_settings.png) |

*Simulated screenshots, created with AI. The actual result may differ.*

## Features

- Check-in and check-out by touch
- Daily total with automatic 1 hour lunch break
- CSV file on the microSD card
- Telegram message at check-in and check-out, with the CSV file at check-out
- Automatic time via Wi-Fi
- Offline use without Wi-Fi and Telegram

The next useful button is always shown in color. The lunch break is deducted once per day and can be switched off in the settings.

If the connection is lost, up to 10 messages wait until it is back, as long as the device has power. A running check-in and the settings survive a power loss.

"Reset today" sets the daily total to zero. It asks for confirmation and leaves a mark in the CSV file.

## Parts

| Part | Quantity | Details |
|---|---|---|
| Display | 1 | ESP32-2432S028R, 2.8 inch, resistive touch |
| microSD card | 1 | 32 GB or smaller, FAT32, see [formatting](INSTALLATION.md#microsd-card) |
| USB cable | 1 | Data cable, not charge-only |
| Desk stand | 1 | Optional, [Frog Desk Buddy](https://github.com/mariseih/frog-desk-buddy) for the USB-C version |

## Installation

Follow the steps in [INSTALLATION.md](INSTALLATION.md). The guide covers the Arduino IDE, the display, the Telegram bot and troubleshooting.

| File | Purpose |
|---|---|
| [TimeClock.ino](TimeClock/TimeClock.ino) | Arduino program |
| [User_Setup.h](tft_espi/User_Setup.h) | Display configuration for the TFT_eSPI library |
| [config.example.txt](config.example.txt) | Template for the Wi-Fi and Telegram access data |

## CSV file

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

## Good to know

**Time zone:** The automatic time is fixed to Central European Time, including daylight saving time. For other time zones, change `utcToLocal()` in [`TimeClock.ino`](TimeClock/TimeClock.ino).

**Power loss:** The board has no battery-backed clock. After a power loss it needs Wi-Fi or manual input to get the time.

**Night shifts:** The day starts at midnight. After a shift past midnight, "Total working time" only contains the hours since midnight.

**Access data:** `config.txt` is stored unencrypted on the microSD card. Never publish it. It is already listed in `.gitignore`.

**Disclaimer:** This is a non-commercial hobby project. It is provided as is, without any warranty, and has not been professionally tested or certified. You build and use it at your own risk. Check the recorded times before you rely on them. To the extent permitted by law, no liability is accepted for any damage, injury or loss of data.

## Credits

- [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) by Bodmer, display library
- [GNU FreeFont](https://www.gnu.org/software/freefont/) (FreeSans), display font, included in TFT_eSPI
- [Arduino core for the ESP32](https://github.com/espressif/arduino-esp32) by Espressif Systems

## License

[MIT](LICENSE), Copyright (c) 2026 [mariseih](https://github.com/mariseih). You may use, change and share the code, also commercially, as long as the copyright and license notice is kept. The Frog Desk Buddy has its own license (CC BY-NC 4.0).

---

<p align="center"><em>This project was designed with the help of Claude (Anthropic).</em></p>
