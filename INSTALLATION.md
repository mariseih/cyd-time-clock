# Installation

This guide sets up the [CYD Time Clock](README.md) step by step.

## What you need

| Item | Details |
|---|---|
| Display | Cheap Yellow Display **ESP32-2432S028R**, 2.8 inch, resistive touch |
| USB cable | **Data** cable, not a charge-only cable |
| microSD card | **32 GB or smaller**, formatted as **FAT32** |
| Computer | With card reader and [Arduino IDE 2](https://www.arduino.cc/en/software) |
| For Telegram | 2.4 GHz Wi-Fi or phone hotspot, and a Telegram account |

Telegram and Wi-Fi are optional. Without them, skip steps 5 to 7.

### microSD card

Use a microSD or microSDHC card with up to 32 GB. It must be formatted as FAT32, because exFAT and NTFS do not work. Even the smallest card has enough space, as one check-out takes less than 100 bytes.

Cards with 64 GB or more (microSDXC) usually come formatted as exFAT and are not recognized that way. They may work after formatting them as FAT32, but this is not tested.

Formatting deletes everything on the card, so back up your files first.

**Windows:** Right-click the card in the Explorer and select **Format** > **FAT32**.

**macOS:** Open **Disk Utility**, select the card and choose **Erase** > **MS-DOS (FAT)**. If you are asked for a scheme, choose **Master Boot Record**.

## 1. Set up the Arduino IDE

1. Open the settings of the Arduino IDE and add this URL to **Additional boards manager URLs**:
   ```
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
2. Open the **Boards Manager**, search for `esp32` and install **esp32 by Espressif Systems**. The program was compiled with version 4.0.0.
3. Open the **Library Manager** and install **TFT_eSPI by Bodmer**.

All other libraries are part of the esp32 package.

## 2. Configure the display

1. Open the library folder `Arduino/libraries/TFT_eSPI`. By default, the `Arduino` folder is in your documents folder.
2. Replace `User_Setup.h` with the file [`tft_espi/User_Setup.h`](tft_espi/User_Setup.h) from this project.
3. If your board has **two USB ports**, follow the comment in that file to change the display driver.

An update of TFT_eSPI can overwrite this file. In that case, copy it again.

## 3. Upload the program

1. Insert the microSD card and connect the display via USB.
2. Open `TimeClock/TimeClock.ino` in the Arduino IDE.
3. Select **Tools > Board > esp32 > ESP32 Dev Module** and the matching **Port**.
4. Click **Upload**.

If the upload fails with "Failed to connect", hold the **BOOT** button on the board until "Writing" appears.

## 4. First start

If the time is not known yet, the display asks for it. Set it with **+** and **-** and tap **Save**. The time clock is now ready to use, even without Wi-Fi.

## 5. Create the Telegram bot

1. Open Telegram and search for **@BotFather**. Choose the account with the blue check mark.
2. Tap **Start** and send:
   ```
   /newbot
   ```
3. Send a display name, for example `My Time Clock`.
4. Send a username. It must be unique and end with `bot`, for example `my_time_clock_bot`.
5. BotFather replies with a **token** that looks like `1234567890:AAH...`. Copy it completely, including the number before the colon.

Treat the token like a password: anyone who has it can control your bot. If it becomes public, send `/revoke` to BotFather to get a new one.

## 6. Fill in config.txt

1. Copy [`config.example.txt`](config.example.txt) to the top level of the microSD card and rename it to `config.txt`. If the card already contains an empty `config.txt`, replace it.
2. Enter your own data:
   ```
   WIFI_NAME=YourWiFiName
   WIFI_PASSWORD=YourWiFiPassword
   BOT_TOKEN=1234567890:ReplaceWithYourBotToken
   CHAT_ID=
   ```

| Entry | Meaning |
|---|---|
| `WIFI_NAME` | Name of the Wi-Fi network, case-sensitive |
| `WIFI_PASSWORD` | Password of the Wi-Fi network |
| `BOT_TOKEN` | Token from BotFather |
| `CHAT_ID` | Leave empty, the device finds it during pairing |

Do not use quotation marks or spaces around `=`.

The ESP32 only supports **2.4 GHz** Wi-Fi. On an iPhone hotspot, enable **Maximize Compatibility**. On Android, set the hotspot band to 2.4 GHz. Networks that require a username are not supported.

## 7. Pair the bot

1. Disconnect the USB cable, insert the card and connect the cable again. `config.txt` is only read at startup.
2. Tap **Settings** and wait until the Telegram row shows **Telegram: message your bot**.
3. Open your bot in Telegram and tap **Start**.
4. The bot replies "Time clock connected". The settings now show **Telegram: connected**.

The device pairs with the private chat that wrote to the bot last. Do not share the bot name before pairing is complete.

## Troubleshooting

| Problem | Solution |
|---|---|
| No port in the Arduino IDE | Try another USB cable, then install the CH340 driver |
| `HSPI_HOST was not declared` | Use the `User_Setup.h` from this project |
| `Sketch too big` | Select **Tools > Partition Scheme > Huge APP** |
| Screen stays white or shows a distorted image | Switch the display driver in `User_Setup.h` |
| Colors are inverted (white background) | Change `INVERT_DISPLAY` at the top of `TimeClock.ino` |
| Touch position is off | Adjust the `TOUCH_LEFT`, `TOUCH_RIGHT`, `TOUCH_TOP` and `TOUCH_BOTTOM` values at the top of `TimeClock.ino` |
| `Clocked out, but SD card error` | Check that the card is inserted, 32 GB or smaller and formatted as FAT32 |
| `Telegram: config.txt is empty` | Check the file name, its location on the card, `WIFI_NAME` and `BOT_TOKEN` |
| `Telegram: no Wi-Fi` | Check the name, the password and the 2.4 GHz setting |
| `Telegram: wrong token` | Copy the complete token from BotFather again |
| `Telegram: sending failed` | Check the internet connection and that the bot is not blocked |
