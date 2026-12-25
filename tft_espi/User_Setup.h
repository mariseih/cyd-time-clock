// TFT_eSPI configuration for the Cheap Yellow Display (ESP32-2432S028R)
// Replaces the file User_Setup.h in the TFT_eSPI library folder

#define USER_SETUP_INFO "CYD"

// Needed for ESP32 board package 4.0, harmless for older versions
#ifndef HSPI_HOST
#define HSPI_HOST SPI2_HOST
#endif
#ifndef VSPI_HOST
#define VSPI_HOST SPI3_HOST
#endif

// Boards with ONE USB port
#define ILI9341_2_DRIVER

// Boards with TWO USB ports: comment out the line above and enable these lines
// #define ST7789_DRIVER
// #define TFT_RGB_ORDER TFT_BGR
// #define TFT_INVERSION_OFF

#define TFT_WIDTH  240
#define TFT_HEIGHT 320

#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1
#define TFT_BL   21
#define TFT_BACKLIGHT_ON HIGH

#define USE_HSPI_PORT

#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_GFXFF
#define SMOOTH_FONT

#define SPI_FREQUENCY      40000000
#define SPI_READ_FREQUENCY 20000000
