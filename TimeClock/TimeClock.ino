/*
 * Time clock for the Cheap Yellow Display (ESP32-2432S028R)
 *
 * Features
 * - Check-in and check-out via touchscreen
 * - Automatic lunch break deduction once per day (on/off in the settings)
 * - One CSV line per check-out on the SD card
 * - Telegram messages and automatic time via Wi-Fi (on/off in the settings)
 * - State and settings are kept in flash and survive a power loss
 *
 * Setup
 * - Wi-Fi and bot access data are read from the config file on the SD card
 * - An empty config template is created if the file is missing
 *
 * Hardware notes
 * - SPI buses: display = HSPI, SD card = VSPI, touch = software SPI
 * - No battery-backed clock: after a power loss the time comes from the
 *   network or has to be set by hand
 */

#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <sys/time.h>
#include <time.h>

// ==================== User settings ====================

// Deducted once per day, as soon as the daily total exceeds this duration
constexpr int BREAK_MINUTES = 60;

// Some panels show all colors inverted (white background instead of black)
// If that happens, switch between true and false here
constexpr bool INVERT_DISPLAY = true;

// Colors as red, green, blue
#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
constexpr uint16_t COLOR_BACKGROUND = RGB(16, 20, 24);
constexpr uint16_t COLOR_SURFACE = RGB(32, 40, 48);   // cards and neutral buttons
constexpr uint16_t COLOR_TEXT = RGB(255, 255, 255);
constexpr uint16_t COLOR_MUTED = RGB(160, 172, 184);  // less important text
constexpr uint16_t COLOR_GREEN = RGB(27, 125, 87);    // check-in, save, switched on
constexpr uint16_t COLOR_RED = RGB(188, 60, 54);      // check-out, reset, errors
constexpr uint16_t COLOR_DOT_ON = RGB(64, 200, 140);  // status dot while clocked in
constexpr uint16_t COLOR_SWITCH_OFF = RGB(84, 96, 110);  // also the line in the card

// Touch calibration: raw values at the screen edges
constexpr int TOUCH_LEFT = 200;
constexpr int TOUCH_RIGHT = 3700;
constexpr int TOUCH_TOP = 240;
constexpr int TOUCH_BOTTOM = 3800;

// ==================== Constants ====================

// Pins
constexpr int PIN_TOUCH_IRQ = 36;
constexpr int PIN_TOUCH_MOSI = 32;
constexpr int PIN_TOUCH_MISO = 39;
constexpr int PIN_TOUCH_CLK = 25;
constexpr int PIN_TOUCH_CS = 33;
constexpr int PIN_SD_SCK = 18;
constexpr int PIN_SD_MISO = 19;
constexpr int PIN_SD_MOSI = 23;
constexpr int PIN_SD_CS = 5;

// Touch controller XPT2046
constexpr uint8_t TOUCH_READ_X = 0x90;
constexpr uint8_t TOUCH_READ_Y = 0xD0;
constexpr int TOUCH_SAMPLES = 4;

// Screen layout
constexpr int SCREEN_WIDTH = 320;
constexpr int SCREEN_HEIGHT = 240;
constexpr int HEADER_HEIGHT = 32;
constexpr int CLOCK_WIDTH = 240;
constexpr int CLOCK_HEIGHT = 48;
constexpr int CLOCK_Y = 44;
constexpr int COLUMN_WIDTH = 64;
constexpr int MARGIN = 8;
constexpr int PADDING = 12;
constexpr int CARD_WIDTH = SCREEN_WIDTH - 2 * MARGIN;
constexpr int CARD_Y = 100;
constexpr int CARD_HEIGHT = 58;
constexpr int CORNER_RADIUS = 10;
constexpr int SWITCH_WIDTH = 38;
constexpr int SWITCH_HEIGHT = 20;
constexpr uint8_t PRESSED_BRIGHTNESS = 80;  // white added to a pressed button, 0 to 255

// Timing in milliseconds
constexpr unsigned long NOTICE_MS = 2500;
constexpr unsigned long RESET_CONFIRM_MS = 4000;
constexpr unsigned long RELEASE_MS = 60;
constexpr unsigned long REPEAT_DELAY_MS = 500;
constexpr unsigned long REPEAT_INTERVAL_MS = 120;
constexpr unsigned long WIFI_RETRY_MS = 20000;
constexpr unsigned long REQUEST_RETRY_MS = 15000;
constexpr unsigned long RESPONSE_TIMEOUT_MS = 15000;
constexpr unsigned long PAIRING_POLL_MS = 3000;
constexpr unsigned long TOKEN_CHECK_MS = 60UL * 60 * 1000;  // also corrects the clock

// Durations in seconds
constexpr long MINUTE_S = 60;
constexpr long HOUR_S = 60 * MINUTE_S;
constexpr long DAY_S = 24 * HOUR_S;

// Any time before this one (November 2023) means that the clock is not set
constexpr time_t EARLIEST_VALID_TIME = 1700000000;

// Files and server
const char *const CSV_FILE = "/working_times.csv";
const char *const CONFIG_FILE = "/config.txt";
const char *const TELEGRAM_HOST = "api.telegram.org";
const char *const FORM_TYPE = "application/x-www-form-urlencoded";
constexpr int OUTBOX_SIZE = 10;
constexpr size_t MAX_RESPONSE_LENGTH = 4000;
constexpr size_t CHUNK_SIZE = 1024;
extern const char TELEGRAM_CERTIFICATES[];  // defined at the end of this file

// ==================== Types ====================

// Values in the settings screen, in display order
enum DateField { FIELD_HOUR, FIELD_MINUTE, FIELD_DAY, FIELD_MONTH, FIELD_YEAR, FIELD_COUNT };

// Actions a button can trigger, + and - use one ID per date field
enum Action {
  ACTION_CHECK_IN,
  ACTION_CHECK_OUT,
  ACTION_SETTINGS,
  ACTION_CANCEL,
  ACTION_SAVE,
  ACTION_TOGGLE_BREAK,
  ACTION_TOGGLE_TELEGRAM,
  ACTION_RESET,
  ACTION_PLUS,
  ACTION_MINUS = ACTION_PLUS + FIELD_COUNT
};

// Connection state shown on the Telegram button
enum NetStatus {
  NET_CONNECTING,
  NET_NO_CONFIG,
  NET_NO_WIFI,
  NET_WRONG_TOKEN,
  NET_NO_CHAT,
  NET_ERROR,
  NET_OK
};

struct Button {
  int x, y, w, h;
  String text;
  int action;
};

// Telegram message, optionally with the CSV file attached
struct Message {
  char text[256];
  bool withFile;
};

// Result of a finished booking, durations in seconds
struct Booking {
  time_t start;
  time_t end;
  long duration;
  long deduction;
  long netTotal;
  bool logged;
};

// Values in the settings screen that have not been saved yet
struct SettingsDraft {
  int values[FIELD_COUNT];
  int initialValues[FIELD_COUNT];
  bool breakEnabled;
  bool telegramEnabled;
};

// ==================== State ====================

// Clock-in state, stored in flash
bool clockedIn = false;
time_t checkInTime = 0;
long totalSeconds = 0;      // finished bookings of totalDay, before break deduction
time_t totalDay = 0;
time_t breakBookedDay = 0;  // day whose break is already marked in the CSV file

// Settings, stored in flash
bool breakEnabled = true;
volatile bool telegramEnabled = true;
Preferences settings;

// Screen
TFT_eSPI tft;
TFT_eSprite clockSprite(&tft);
constexpr int MAX_BUTTONS = 15;
Button buttons[MAX_BUTTONS];
int buttonCount = 0;
bool inSettings = false;
SettingsDraft draft;

// Last drawn texts, only changes are redrawn to avoid flicker
String lastClockText, lastDateText, lastCardText, lastTelegramText;
bool lastClockedIn = false;

// Temporary message on the home screen
String notice;
uint16_t noticeColor = COLOR_SURFACE;
unsigned long noticeUntil = 0;

// The reset button has to be tapped twice
bool resetArmed = false;
unsigned long resetUntil = 0;

// Touch
bool fingerDown = false;
int activeButton = -1;
bool highlighted = false;
unsigned long nextRepeat = 0;

// SD card, shared by both tasks
bool sdMounted = false;
SemaphoreHandle_t sdLock;

// Access data from the config file
String wifiName, wifiPassword, botToken, chatId;

// Shared between the main loop and the network task
QueueHandle_t outbox;
volatile int netStatus = NET_CONNECTING;
volatile bool timeFromNetwork = false;
bool timeIsSet = false;

// Used by the network task only
Preferences pairing;
bool wifiStarted = false;
bool tokenVerified = false;
unsigned long lastWifiAttempt = 0;
unsigned long lastTokenCheck = 0;
Message pendingMessage;
bool hasPendingMessage = false;

// ==================== Time helpers ====================

// Checks whether a point in time (based on millis) has been reached
bool isReached(unsigned long moment) {
  return (long)(millis() - moment) >= 0;
}

// Formats a timestamp using a strftime pattern
String formatTime(time_t t, const char *pattern) {
  struct tm parts;
  gmtime_r(&t, &parts);
  char buffer[32];
  strftime(buffer, sizeof(buffer), pattern, &parts);
  return String(buffer);
}

// Formats a duration in seconds as HH:MM
String formatDuration(long seconds) {
  char buffer[16];
  snprintf(buffer, sizeof(buffer), "%02ld:%02ld", seconds / HOUR_S, (seconds % HOUR_S) / MINUTE_S);
  return String(buffer);
}

// Returns midnight of the given day
time_t startOfDay(time_t t) {
  return t - t % DAY_S;
}

// Returns the current time rounded down to the full minute
// Bookings use full minutes, so the durations match the times in the CSV file
time_t currentMinute() {
  time_t now = time(nullptr);
  return now - now % MINUTE_S;
}

// Returns the number of days in a month, including leap years
int daysInMonth(int month, int year) {
  if (month == 2) {
    bool leapYear = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return leapYear ? 29 : 28;
  }
  return (month == 4 || month == 6 || month == 9 || month == 11) ? 30 : 31;
}

// Builds a timestamp from its individual parts
time_t makeTime(int hour, int minute, int day, int month, int year) {
  struct tm parts = {};
  parts.tm_hour = hour;
  parts.tm_min = minute;
  parts.tm_mday = day;
  parts.tm_mon = month - 1;
  parts.tm_year = year - 1900;
  return mktime(&parts);
}

// Converts an English month abbreviation such as "Jan" to its number
int monthNumber(const char *abbreviation) {
  const char *names = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char *match = strstr(names, abbreviation);
  return match ? (match - names) / 3 + 1 : 1;
}

// Returns the compile time of the sketch, a good default for the first start
time_t compileTime() {
  char month[4];
  int day, year, hour, minute;
  sscanf(__DATE__, "%3s %d %d", month, &day, &year);
  sscanf(__TIME__, "%d:%d", &hour, &minute);
  return makeTime(hour, minute, day, monthNumber(month), year);
}

// Returns the last Sunday of a month at 01:00 UTC, when Europe changes the clocks
// Only valid for months with 31 days, which is the case for March and October
time_t clockChange(int month, int year) {
  time_t lastDay = makeTime(1, 0, 31, month, year);
  struct tm parts;
  gmtime_r(&lastDay, &parts);
  return lastDay - parts.tm_wday * DAY_S;
}

// Converts UTC to Central European Time, including daylight saving time
time_t utcToLocal(time_t utc) {
  struct tm parts;
  gmtime_r(&utc, &parts);
  int year = parts.tm_year + 1900;
  bool summerTime = utc >= clockChange(3, year) && utc < clockChange(10, year);
  return utc + (summerTime ? 2 : 1) * HOUR_S;
}

// Sets the system clock
void setClock(time_t t) {
  struct timeval now = {};
  now.tv_sec = t;
  settimeofday(&now, nullptr);
}

// ==================== Working time ====================

// Returns the seconds worked on the day of the given time, before break deduction
long grossSeconds(time_t now) {
  time_t today = startOfDay(now);
  long gross = (totalDay == today) ? totalSeconds : 0;
  if (clockedIn) {
    time_t start = checkInTime > today ? checkInTime : today;
    if (now > start) gross += now - start;
  }
  return gross;
}

// Returns the break to deduct from the daily total, never more than was worked
long breakDeduction(long gross) {
  constexpr long BREAK_S = BREAK_MINUTES * MINUTE_S;
  return (breakEnabled && gross > BREAK_S) ? BREAK_S : 0;
}

// ==================== Flash memory ====================

// Remembers the current time as a suggestion for the next start without network
void saveLastKnownTime() {
  settings.putLong64("lastKnown", time(nullptr));
}

// Saves the clock-in state
void saveState() {
  settings.putBool("clockedIn", clockedIn);
  settings.putLong64("checkIn", checkInTime);
  settings.putLong("total", totalSeconds);
  settings.putLong64("totalDay", totalDay);
  settings.putLong64("breakDay", breakBookedDay);
  saveLastKnownTime();
}

// Loads the clock-in state and the settings
void loadState() {
  clockedIn = settings.getBool("clockedIn", false);
  checkInTime = settings.getLong64("checkIn", 0);
  totalSeconds = settings.getLong("total", 0);
  totalDay = settings.getLong64("totalDay", 0);
  breakBookedDay = settings.getLong64("breakDay", 0);
  breakEnabled = settings.getBool("breakOn", true);
  telegramEnabled = settings.getBool("telegramOn", true);
}

// ==================== SD card ====================

// Mounts the SD card, also after it was reinserted
bool mountSd() {
  SD.end();
  sdMounted = SD.begin(PIN_SD_CS, SPI);
  return sdMounted;
}

// Appends a line to the CSV file and writes the header first if the file is new
bool appendCsvLine(const String &line) {
  bool isNew = !SD.exists(CSV_FILE);
  File file = SD.open(CSV_FILE, FILE_APPEND);
  if (!file) return false;
  if (isNew) {
    file.println("Date;Check-in;Check-out;Working time;" + String(BREAK_MINUTES) +
                 " min break deducted;Total working time");
  }
  bool written = file.println(line) == line.length() + 2;  // println adds two characters
  file.close();
  return written;
}

// Logs a line to the CSV file, returns false on failure
bool logCsvLine(const String &line) {
  xSemaphoreTake(sdLock, portMAX_DELAY);
  bool logged = sdMounted && appendCsvLine(line);
  // The card may have been reinserted: remount once and retry
  if (!logged) logged = mountSd() && appendCsvLine(line);
  xSemaphoreGive(sdLock);
  return logged;
}

// Returns the size of the CSV file, or 0 if it cannot be read
size_t csvSize() {
  xSemaphoreTake(sdLock, portMAX_DELAY);
  File file = SD.open(CSV_FILE);
  size_t size = file ? file.size() : 0;
  file.close();
  xSemaphoreGive(sdLock);
  return size;
}

// Reads a part of the CSV file and returns the number of bytes read
// The card is only locked for a moment, so sending never blocks a check-out
size_t readCsv(size_t position, uint8_t *buffer, size_t size) {
  size_t length = 0;
  xSemaphoreTake(sdLock, portMAX_DELAY);
  File file = SD.open(CSV_FILE);
  if (file && file.seek(position)) length = file.read(buffer, size);
  file.close();
  xSemaphoreGive(sdLock);
  return length <= size ? length : 0;
}

// Creates an empty config file to fill in
void createConfigTemplate() {
  File file = SD.open(CONFIG_FILE, FILE_WRITE);
  if (!file) return;
  file.print("WIFI_NAME=\nWIFI_PASSWORD=\nBOT_TOKEN=\nCHAT_ID=\n");
  file.close();
}

// Applies one NAME=value line of the config file
void applyConfigLine(String line) {
  line.replace("\r", "");
  int separator = line.indexOf('=');
  if (separator < 0) return;
  String name = line.substring(0, separator);
  String value = line.substring(separator + 1);
  String trimmedValue = value;
  name.trim();
  trimmedValue.trim();

  // endsWith tolerates invisible bytes that some editors put at the start of a file
  if (name.endsWith("WIFI_NAME")) wifiName = value;
  else if (name == "WIFI_PASSWORD") wifiPassword = value;
  else if (name == "BOT_TOKEN") botToken = trimmedValue;
  else if (name == "CHAT_ID") chatId = trimmedValue;
}

// Reads the access data, or creates an empty template if there is no config file
void readConfig() {
  if (!sdMounted) return;
  if (!SD.exists(CONFIG_FILE)) {
    createConfigTemplate();
    return;
  }
  File file = SD.open(CONFIG_FILE);
  if (!file) return;
  while (file.available()) applyConfigLine(file.readStringUntil('\n'));
  file.close();
}

// ==================== Telegram ====================

// Sets the clock based on the "Date:" header of the server
void setClockFromHeader(const String &header) {
  char month[4];
  int day, year, hour, minute, second;
  int found = sscanf(header.c_str(), "%*[^,], %d %3s %d %d:%d:%d", &day, month, &year, &hour, &minute, &second);
  if (found != 6) return;
  time_t utc = makeTime(hour, minute, day, monthNumber(month), year) + second;
  if (utc < EARLIEST_VALID_TIME) return;

  time_t local = utcToLocal(utc);
  time_t deviation = local - time(nullptr);
  if (deviation < -1 || deviation > 1) setClock(local);
  timeFromNetwork = true;
}

// Reads the response of the server and returns the HTTP status
int readResponse(NetworkClientSecure &client, String &body) {
  int status = 0;
  bool inHeader = true;
  String line;
  unsigned long start = millis();
  while (millis() - start < RESPONSE_TIMEOUT_MS && body.length() < MAX_RESPONSE_LENGTH) {
    int c = client.read();
    if (c < 0) {
      if (!client.connected()) break;
      delay(10);
    } else if (!inHeader) {
      body += (char)c;
    } else if (c == '\n') {
      if (line.startsWith("HTTP/")) status = line.substring(9, 12).toInt();
      if (line.startsWith("Date:") || line.startsWith("date:")) setClockFromHeader(line);
      if (line.length() == 0) inHeader = false;
      line = "";
    } else if (c != '\r') {
      line += (char)c;
    }
  }
  return status;
}

// Sends the first bytes of the CSV file in small parts, so its size is not limited by the memory
bool sendCsvContent(NetworkClientSecure &client, size_t size) {
  static uint8_t buffer[CHUNK_SIZE];
  size_t position = 0;
  while (position < size) {
    size_t remaining = size - position;
    size_t length = readCsv(position, buffer, remaining < CHUNK_SIZE ? remaining : CHUNK_SIZE);
    if (length == 0 || client.write(buffer, length) != length) return false;
    position += length;
  }
  return true;
}

// Sends a POST request to the bot API, the request body is prefix + CSV file + suffix
// Returns the HTTP status, or 0 if the request failed
int telegramRequest(const char *method, const String &contentType, const String &prefix,
                    size_t fileSize, const String &suffix, String &response) {
  NetworkClientSecure client;
  client.setCACert(TELEGRAM_CERTIFICATES);
  client.setHandshakeTimeout(15);
  if (!client.connect(TELEGRAM_HOST, 443)) return 0;

  unsigned contentLength = prefix.length() + fileSize + suffix.length();
  client.print("POST /bot" + botToken + "/" + method + " HTTP/1.1\r\n" +
               "Host: " + TELEGRAM_HOST + "\r\n" +
               "Connection: close\r\n" +
               "Content-Type: " + contentType + "\r\n" +
               "Content-Length: " + String(contentLength) + "\r\n\r\n");
  client.print(prefix);
  if (!sendCsvContent(client, fileSize)) return 0;
  client.print(suffix);

  int status = readResponse(client, response);
  client.stop();
  return status;
}

// Sends a POST request with form fields
int telegramFormRequest(const char *method, const String &fields, String &response) {
  return telegramRequest(method, FORM_TYPE, fields, 0, "", response);
}

// Encodes text for use in a form field
String urlEncode(const String &text) {
  String result;
  char buffer[4];
  for (size_t i = 0; i < text.length(); i++) {
    unsigned char c = text[i];
    if (isalnum(c)) {
      result += (char)c;
    } else {
      snprintf(buffer, sizeof(buffer), "%%%02X", c);
      result += buffer;
    }
  }
  return result;
}

// Sends a text message, returns the HTTP status
int sendText(const String &text) {
  String response;
  return telegramFormRequest("sendMessage", "chat_id=" + urlEncode(chatId) + "&text=" + urlEncode(text), response);
}

// Sends the CSV file with a caption, or only the text if there is no file
int sendCsv(const String &caption) {
  size_t size = csvSize();
  if (size == 0) return sendText(caption);

  const String boundary = "----timeclock7d2f41";
  const String partStart = "--" + boundary + "\r\nContent-Disposition: form-data; name=";
  String prefix = partStart + "\"chat_id\"\r\n\r\n" + chatId + "\r\n" +
                  partStart + "\"caption\"\r\n\r\n" + caption + "\r\n" +
                  partStart + "\"document\"; filename=\"working_times.csv\"\r\n" +
                  "Content-Type: text/csv\r\n\r\n";
  String suffix = "\r\n--" + boundary + "--\r\n";
  String response;
  return telegramRequest("sendDocument", "multipart/form-data; boundary=" + boundary,
                         prefix, size, suffix, response);
}

// Finds the private chat that wrote to the bot last
bool findChat() {
  String response;
  if (telegramFormRequest("getUpdates", "offset=-1&limit=1", response) != 200) return false;

  const String marker = "\"chat\":{\"id\":";
  int start = response.indexOf(marker.c_str());
  if (start < 0 || response.indexOf("\"type\":\"private\"", start) < 0) return false;
  start += marker.length();
  int end = start;
  while (end < (int)response.length() && isdigit((unsigned char)response[end])) end++;
  if (end == start) return false;
  chatId = response.substring(start, end);
  return true;
}

// ==================== Network task ====================

// FNV-1a checksum, used to notice when a different bot token is configured
uint32_t checksum(const String &text) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < text.length(); i++) hash = (hash ^ (uint8_t)text[i]) * 16777619u;
  return hash;
}

// Switches Wi-Fi off and discards messages that have not been sent
void goOffline() {
  if (wifiStarted) WiFi.disconnect(true);
  wifiStarted = false;
  tokenVerified = false;
  hasPendingMessage = false;
  xQueueReset(outbox);
}

// Returns true if Wi-Fi is connected, otherwise tries again from time to time
bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  if (wifiStarted && millis() - lastWifiAttempt <= WIFI_RETRY_MS) return false;

  if (wifiStarted) netStatus = NET_NO_WIFI;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.begin(wifiName.c_str(), wifiPassword.c_str());
  wifiStarted = true;
  lastWifiAttempt = millis();
  return false;
}

// Checks the bot token from time to time, every request also updates the clock
bool ensureToken() {
  if (tokenVerified && millis() - lastTokenCheck <= TOKEN_CHECK_MS) return true;

  String response;
  int status = telegramFormRequest("getMe", "", response);
  if (status != 200) {
    netStatus = (status == 401 || status == 404) ? NET_WRONG_TOKEN : NET_ERROR;
    delay(REQUEST_RETRY_MS);
    return false;
  }
  tokenVerified = true;
  lastTokenCheck = millis();
  return true;
}

// Returns true if a chat is known, otherwise waits until someone writes to the bot
bool ensureChat() {
  if (chatId.length() > 0) return true;

  netStatus = NET_NO_CHAT;
  if (!findChat()) {
    delay(PAIRING_POLL_MS);
    return false;
  }
  pairing.putString("chat", chatId);
  pairing.putULong("token", checksum(botToken));
  sendText("Time clock connected. You will receive your working times here from now on.");
  return true;
}

// Sends the oldest message, it is kept until it was delivered
bool sendNextMessage() {
  if (!hasPendingMessage) hasPendingMessage = xQueueReceive(outbox, &pendingMessage, 0) == pdTRUE;
  if (!hasPendingMessage) return true;

  int status = pendingMessage.withFile ? sendCsv(pendingMessage.text) : sendText(pendingMessage.text);
  if (status == 200) {
    hasPendingMessage = false;
    return true;
  }
  // The token may have been revoked: check it again, so the settings show the reason
  if (status == 401 || status == 404) tokenVerified = false;
  // Rejected for good, for example because the bot was blocked: do not try again
  if (status == 400 || status == 403) hasPendingMessage = false;
  netStatus = NET_ERROR;
  delay(REQUEST_RETRY_MS);
  return false;
}

// Keeps the connection, sets the clock and sends queued messages
void networkTask(void *) {
  pairing.begin("telegram", false);
  bool sameToken = pairing.getULong("token", 0) == checksum(botToken);
  if (chatId.length() == 0 && sameToken) chatId = pairing.getString("chat", "");
  const bool hasConfig = wifiName.length() > 0 && botToken.length() > 0;

  for (;;) {
    delay(300);
    if (!hasConfig || !telegramEnabled) {
      netStatus = hasConfig ? NET_CONNECTING : NET_NO_CONFIG;
      goOffline();
    } else if (ensureWifi() && ensureToken() && ensureChat() && sendNextMessage()) {
      netStatus = NET_OK;
    }
  }
}

// Queues a message, the oldest one is dropped if the queue is full
void queueMessage(const String &text, bool withFile) {
  if (!telegramEnabled) return;
  Message message = {};
  snprintf(message.text, sizeof(message.text), "%s", text.c_str());
  message.withFile = withFile;
  if (xQueueSend(outbox, &message, 0) == pdTRUE) return;

  Message oldest;
  xQueueReceive(outbox, &oldest, 0);
  xQueueSend(outbox, &message, 0);
}

// ==================== Drawing ====================

// Draws text without clearing the background
void drawText(const String &text, int x, int y, const GFXfont *font, uint8_t alignment, uint16_t color = COLOR_TEXT) {
  tft.setFreeFont(font);
  tft.setTextDatum(alignment);
  tft.setTextColor(color);
  tft.drawString(text, x, y);
}

// Returns true for the settings that are shown as a row with a switch
bool isSwitchAction(int action) {
  return action == ACTION_TOGGLE_BREAK || action == ACTION_TOGGLE_TELEGRAM;
}

// Returns the font for a button, small buttons use a smaller one
const GFXfont *buttonFont(int action) {
  switch (action) {
    case ACTION_SETTINGS:
      return &FreeSans9pt7b;
    case ACTION_RESET:
    case ACTION_CANCEL:
    case ACTION_SAVE:
      return &FreeSansBold9pt7b;
    default:
      return &FreeSansBold12pt7b;
  }
}

// Returns the color of a button, only the useful next step is highlighted
uint16_t buttonColor(int action) {
  switch (action) {
    case ACTION_CHECK_IN:  return clockedIn ? COLOR_SURFACE : COLOR_GREEN;
    case ACTION_CHECK_OUT: return clockedIn ? COLOR_RED : COLOR_SURFACE;
    case ACTION_RESET:     return resetArmed ? COLOR_RED : COLOR_SURFACE;
    case ACTION_SAVE:      return COLOR_GREEN;
    default:               return COLOR_SURFACE;
  }
}

// Returns the text color of a button, check-in or check-out is muted when it does not apply
uint16_t buttonTextColor(int action) {
  bool isMuted = (action == ACTION_CHECK_IN && clockedIn) || (action == ACTION_CHECK_OUT && !clockedIn);
  return isMuted ? COLOR_MUTED : COLOR_TEXT;
}

// Draws the switch at the right edge of a settings row
void drawSwitch(const Button &button, bool isOn, uint16_t rowColor) {
  uint16_t color = isOn ? COLOR_GREEN : COLOR_SWITCH_OFF;
  int x = button.x + button.w - PADDING - SWITCH_WIDTH;
  int y = button.y + (button.h - SWITCH_HEIGHT) / 2;
  int knobSize = SWITCH_HEIGHT - 6;
  int knobX = isOn ? x + SWITCH_WIDTH - knobSize - 3 : x + 3;
  tft.fillSmoothRoundRect(x, y, SWITCH_WIDTH, SWITCH_HEIGHT, SWITCH_HEIGHT / 2 - 1, color, rowColor);
  tft.fillSmoothRoundRect(knobX, y + 3, knobSize, knobSize, knobSize / 2 - 1, COLOR_TEXT, color);
}

// Draws a button, it lights up while pressed
void drawButton(int index, bool pressed) {
  const Button &button = buttons[index];
  uint16_t color = buttonColor(button.action);
  if (pressed) color = tft.alphaBlend(PRESSED_BRIGHTNESS, TFT_WHITE, color);
  tft.fillSmoothRoundRect(button.x, button.y, button.w, button.h, CORNER_RADIUS, color, COLOR_BACKGROUND);

  int centerY = button.y + button.h / 2 - 1;
  if (isSwitchAction(button.action)) {
    bool isOn = button.action == ACTION_TOGGLE_BREAK ? draft.breakEnabled : draft.telegramEnabled;
    drawText(button.text, button.x + PADDING, centerY, &FreeSans9pt7b, ML_DATUM);
    drawSwitch(button, isOn, color);
  } else {
    drawText(button.text, button.x + button.w / 2, centerY, buttonFont(button.action), MC_DATUM,
             buttonTextColor(button.action));
  }
}

// Adds a button to the current screen and draws it
void addButton(int x, int y, int w, int h, const String &text, int action) {
  if (buttonCount >= MAX_BUTTONS) return;
  buttons[buttonCount] = {x, y, w, h, text, action};
  drawButton(buttonCount, false);
  buttonCount++;
}

// Changes the label of the button with the given action
void setButtonText(int action, const String &text) {
  for (int i = 0; i < buttonCount; i++) {
    if (buttons[i].action != action) continue;
    buttons[i].text = text;
    drawButton(i, false);
  }
}

// Redraws all buttons, for example after their colors have changed
void redrawButtons() {
  for (int i = 0; i < buttonCount; i++) drawButton(i, false);
}

// Clears the screen and removes all buttons
void clearScreen() {
  buttonCount = 0;
  tft.fillScreen(COLOR_BACKGROUND);
}

// ==================== Home screen ====================

// Stores a new text and returns true if it differs from the last one
bool hasChanged(String &lastText, const String &text) {
  if (text == lastText) return false;
  lastText = text;
  return true;
}

// Draws the time via a sprite, so it does not flicker
void drawClock(const String &text) {
  clockSprite.fillSprite(TFT_BLACK);
  clockSprite.setFreeFont(&FreeSansBold24pt7b);
  clockSprite.setTextDatum(MC_DATUM);
  clockSprite.setTextColor(TFT_WHITE);
  clockSprite.drawString(text, CLOCK_WIDTH / 2, CLOCK_HEIGHT / 2 - 1);
  clockSprite.pushSprite((SCREEN_WIDTH - CLOCK_WIDTH) / 2, CLOCK_Y);
}

// Draws the date in the top left corner
void drawDate(const String &text) {
  tft.fillRect(0, MARGIN, 200, HEADER_HEIGHT, COLOR_BACKGROUND);
  drawText(text, MARGIN + 4, MARGIN + HEADER_HEIGHT / 2 - 1, &FreeSans9pt7b, ML_DATUM, COLOR_MUTED);
}

// Draws a notice in place of the card content
void drawNotice() {
  tft.fillSmoothRoundRect(MARGIN, CARD_Y, CARD_WIDTH, CARD_HEIGHT, CORNER_RADIUS, noticeColor, COLOR_BACKGROUND);
  drawText(notice, SCREEN_WIDTH / 2, CARD_Y + CARD_HEIGHT / 2 - 1, &FreeSansBold9pt7b, MC_DATUM);
}

// Draws the card with the clock-in state and the working time of today
void drawCard(const String &since, const String &total, bool breakDeducted) {
  const int left = MARGIN + PADDING;
  const int right = MARGIN + CARD_WIDTH - PADDING;
  const int firstRow = CARD_Y + 15;
  const int secondRow = CARD_Y + CARD_HEIGHT - 16;
  tft.fillSmoothRoundRect(MARGIN, CARD_Y, CARD_WIDTH, CARD_HEIGHT, CORNER_RADIUS, COLOR_SURFACE, COLOR_BACKGROUND);

  tft.fillSmoothCircle(left + 4, firstRow, 4, clockedIn ? COLOR_DOT_ON : COLOR_MUTED, COLOR_SURFACE);
  drawText(clockedIn ? "Clocked in since" : "Clocked out", left + 16, firstRow, &FreeSans9pt7b, ML_DATUM);
  if (clockedIn) drawText(since, right, firstRow, &FreeSansBold9pt7b, MR_DATUM);

  tft.drawFastHLine(left, CARD_Y + CARD_HEIGHT / 2 - 1, right - left, COLOR_SWITCH_OFF);

  drawText("Today", left, secondRow, &FreeSans9pt7b, ML_DATUM);
  if (breakDeducted) {
    drawText("-" + String(BREAK_MINUTES) + " min break", left + 62, secondRow, &FreeSans9pt7b, ML_DATUM, COLOR_MUTED);
  }
  drawText(total, right, secondRow, &FreeSansBold9pt7b, MR_DATUM);
}

// Redraws the card if its content has changed
void updateCard(time_t now) {
  if (notice.length() > 0 && isReached(noticeUntil)) notice = "";
  if (notice.length() > 0) {
    if (hasChanged(lastCardText, notice)) drawNotice();
    return;
  }

  String since;
  if (clockedIn) {
    bool sinceToday = startOfDay(checkInTime) == startOfDay(now);
    since = formatTime(checkInTime, sinceToday ? "%H:%M" : "%d.%m. %H:%M");
  }
  long gross = grossSeconds(currentMinute());
  long deduction = breakDeduction(gross);
  String total = formatDuration(gross - deduction) + " h";
  String content = since + "|" + total + "|" + String(deduction);
  if (hasChanged(lastCardText, content)) drawCard(since, total, deduction > 0);
}

// Redraws the parts of the home screen that have changed
void updateHomeScreen() {
  time_t now = time(nullptr);
  String clock = formatTime(now, "%H:%M:%S");
  String date = formatTime(now, "%a, %d.%m.%Y");

  if (hasChanged(lastClockText, clock)) drawClock(clock);
  if (hasChanged(lastDateText, date)) drawDate(date);
  updateCard(now);
  if (clockedIn != lastClockedIn) {
    lastClockedIn = clockedIn;
    redrawButtons();
  }
}

// Opens the home screen
void openHomeScreen() {
  inSettings = false;
  clearScreen();
  lastClockText = lastDateText = lastCardText = "";
  lastClockedIn = clockedIn;
  addButton(216, MARGIN, 96, HEADER_HEIGHT, "Settings", ACTION_SETTINGS);
  addButton(MARGIN, 166, 148, 66, "Check-In", ACTION_CHECK_IN);
  addButton(164, 166, 148, 66, "Check-Out", ACTION_CHECK_OUT);
  updateHomeScreen();
}

// Shows a message on the home screen for a short time
void showNotice(const String &text, uint16_t color) {
  notice = text;
  noticeColor = color;
  noticeUntil = millis() + NOTICE_MS;
}

// ==================== Settings screen ====================

// Returns the horizontal center of a date field
int fieldCenter(int field) {
  return field * COLUMN_WIDTH + COLUMN_WIDTH / 2;
}

// Draws the value of a date field
void drawValue(int field) {
  char text[8];
  snprintf(text, sizeof(text), field == FIELD_YEAR ? "%04d" : "%02d", draft.values[field]);
  tft.fillRect(field * COLUMN_WIDTH + 1, 53, COLUMN_WIDTH - 2, 22, COLOR_BACKGROUND);
  drawText(text, fieldCenter(field), 64, &FreeSansBold12pt7b, MC_DATUM);
}

// Returns the label of the break button
String breakText() {
  return "Lunch break: " + String(BREAK_MINUTES) + " min";
}

// Returns the label of the Telegram button, including the connection state
String telegramText() {
  if (!draft.telegramEnabled) return "Telegram: off";
  if (!telegramEnabled) return "Telegram: on";
  switch (netStatus) {
    case NET_NO_CONFIG:   return "Telegram: config.txt is empty";
    case NET_NO_WIFI:     return "Telegram: no Wi-Fi";
    case NET_WRONG_TOKEN: return "Telegram: wrong token";
    case NET_NO_CHAT:     return "Telegram: message your bot";
    case NET_ERROR:       return "Telegram: sending failed";
    case NET_OK:          return "Telegram: connected";
    default:              return "Telegram: connecting...";
  }
}

// Asks for confirmation of the reset, or takes the question back
void setResetArmed(bool armed) {
  resetArmed = armed;
  resetUntil = millis() + RESET_CONFIRM_MS;
  setButtonText(ACTION_RESET, armed ? "Sure?" : "Reset today");
}

// Redraws the parts of the settings screen that have changed
void updateSettingsScreen() {
  String telegram = telegramText();
  if (hasChanged(lastTelegramText, telegram)) setButtonText(ACTION_TOGGLE_TELEGRAM, telegram);
  if (resetArmed && isReached(resetUntil)) setResetArmed(false);
}

// Fills the draft with the current time and settings
void loadDraft() {
  time_t t = time(nullptr);
  if (!timeIsSet) {
    // Clock not set, for example after a power loss: suggest the latest known time
    time_t lastKnown = settings.getLong64("lastKnown", 0);
    time_t compiled = compileTime();
    t = lastKnown > compiled ? lastKnown : compiled;
  }
  struct tm parts;
  gmtime_r(&t, &parts);
  draft.values[FIELD_HOUR] = parts.tm_hour;
  draft.values[FIELD_MINUTE] = parts.tm_min;
  draft.values[FIELD_DAY] = parts.tm_mday;
  draft.values[FIELD_MONTH] = parts.tm_mon + 1;
  draft.values[FIELD_YEAR] = parts.tm_year + 1900;
  memcpy(draft.initialValues, draft.values, sizeof(draft.values));
  draft.breakEnabled = breakEnabled;
  draft.telegramEnabled = telegramEnabled;
}

// Opens the settings screen
void openSettings() {
  inSettings = true;
  resetArmed = false;
  loadDraft();
  clearScreen();

  const char *labels[FIELD_COUNT] = {"Hour", "Min", "Day", "Month", "Year"};
  for (int field = 0; field < FIELD_COUNT; field++) {
    int x = field * COLUMN_WIDTH + 2;
    drawText(labels[field], fieldCenter(field), 8, &FreeSans9pt7b, MC_DATUM, COLOR_MUTED);
    addButton(x, 20, COLUMN_WIDTH - 4, 31, "+", ACTION_PLUS + field);
    addButton(x, 77, COLUMN_WIDTH - 4, 31, "-", ACTION_MINUS + field);
    drawValue(field);
  }

  lastTelegramText = telegramText();
  addButton(MARGIN, 115, CARD_WIDTH, 34, breakText(), ACTION_TOGGLE_BREAK);
  addButton(MARGIN, 154, CARD_WIDTH, 34, lastTelegramText, ACTION_TOGGLE_TELEGRAM);

  // Without a valid time there is nothing to go back to or to reset
  if (timeIsSet) {
    addButton(MARGIN, 193, 116, 40, "Reset today", ACTION_RESET);
    addButton(130, 193, 88, 40, "Cancel", ACTION_CANCEL);
    addButton(224, 193, 88, 40, "Save", ACTION_SAVE);
  } else {
    addButton(MARGIN, 193, CARD_WIDTH, 40, "Save", ACTION_SAVE);
  }
}

// Changes a date field, wrapping around at its limits
void changeValue(int field, int step) {
  int *values = draft.values;
  const int minimum[FIELD_COUNT] = {0, 0, 1, 1, 2024};
  const int maximum[FIELD_COUNT] = {23, 59, daysInMonth(values[FIELD_MONTH], values[FIELD_YEAR]), 12, 2099};
  values[field] += step;
  if (values[field] > maximum[field]) values[field] = minimum[field];
  if (values[field] < minimum[field]) values[field] = maximum[field];
  drawValue(field);

  // The new month may be shorter
  int lastDay = daysInMonth(values[FIELD_MONTH], values[FIELD_YEAR]);
  if (values[FIELD_DAY] > lastDay) {
    values[FIELD_DAY] = lastDay;
    drawValue(FIELD_DAY);
  }
}

// Applies and stores the draft
void saveSettings() {
  breakEnabled = draft.breakEnabled;
  telegramEnabled = draft.telegramEnabled;
  settings.putBool("breakOn", breakEnabled);
  settings.putBool("telegramOn", telegramEnabled);

  // Only set the clock if the time was changed, otherwise it would lose the seconds
  bool timeChanged = memcmp(draft.values, draft.initialValues, sizeof(draft.values)) != 0;
  if (timeChanged || !timeIsSet) {
    const int *values = draft.values;
    setClock(makeTime(values[FIELD_HOUR], values[FIELD_MINUTE], values[FIELD_DAY],
                      values[FIELD_MONTH], values[FIELD_YEAR]));
    timeIsSet = true;
    saveLastKnownTime();
  }
  showNotice("Settings saved", COLOR_GREEN);
}

// ==================== Actions ====================

// Clocks in, the CSV line follows at check-out
// Until then the check-in time is kept in flash
void checkIn() {
  if (clockedIn) {
    showNotice("You are already clocked in", COLOR_SURFACE);
    return;
  }
  clockedIn = true;
  checkInTime = currentMinute();
  saveState();
  queueMessage("Clocked in\n" + formatTime(checkInTime, "%d.%m.%Y, %H:%M"), false);
  showNotice("Welcome!", COLOR_GREEN);
}

// Returns the break column for the CSV file, "yes" appears only once per day
const char *bookBreak(long deduction, time_t today) {
  if (deduction == 0) return "no";
  if (breakBookedDay == today) return "already";
  breakBookedDay = today;
  return "yes";
}

// Ends the running check-in and logs it to the CSV file
Booking finishBooking(time_t now) {
  Booking booking = {};
  booking.start = checkInTime;
  booking.end = now;
  booking.duration = now > checkInTime ? now - checkInTime : 0;

  totalSeconds = grossSeconds(now);
  totalDay = startOfDay(now);
  clockedIn = false;
  booking.deduction = breakDeduction(totalSeconds);
  booking.netTotal = totalSeconds - booking.deduction;
  const char *breakColumn = bookBreak(booking.deduction, totalDay);
  saveState();

  booking.logged = logCsvLine(formatTime(booking.start, "%d.%m.%Y;%H:%M;") + formatTime(booking.end, "%H:%M;") +
                              formatDuration(booking.duration) + ";" + breakColumn + ";" +
                              formatDuration(booking.netTotal));
  return booking;
}

// Clocks out, logs the booking and sends it via Telegram
void checkOut() {
  if (!clockedIn) {
    showNotice("You are not clocked in", COLOR_SURFACE);
    return;
  }
  Booking booking = finishBooking(currentMinute());
  String text = "Clocked out\n" + formatTime(booking.start, "%d.%m.%Y, %H:%M - ") + formatTime(booking.end, "%H:%M") +
                "\nWorking time: " + formatDuration(booking.duration) + " h" +
                "\nTotal working time: " + formatDuration(booking.netTotal) + " h";
  if (booking.deduction > 0) text += " (" + String(BREAK_MINUTES) + " min break deducted)";
  queueMessage(text, booking.logged);
  if (booking.logged) showNotice("Clocked out, see you soon!", COLOR_GREEN);
  else showNotice("Clocked out, but SD card error", COLOR_RED);
}

// Sets the daily total to zero and marks the reset in the CSV file
// Earlier lines are kept, a running check-in is logged before the reset
void resetToday() {
  time_t now = currentMinute();
  bool logged = !clockedIn || finishBooking(now).logged;
  totalSeconds = 0;
  totalDay = startOfDay(now);
  breakBookedDay = 0;
  saveState();
  logged = logCsvLine(formatTime(now, "%d.%m.%Y;RESET;%H:%M;;;") + formatDuration(0)) && logged;
  if (logged) showNotice("Today was reset to zero", COLOR_GREEN);
  else showNotice("Reset done, but SD card error", COLOR_RED);
}

// Returns true for + and - buttons, which react on press and auto-repeat
bool isValueAction(int action) {
  return action >= ACTION_PLUS;
}

// Runs the action of a + or - button
void runValueAction(int action) {
  if (action >= ACTION_MINUS) changeValue(action - ACTION_MINUS, -1);
  else changeValue(action - ACTION_PLUS, 1);
}

// Runs the action of all other buttons
void runAction(int action) {
  switch (action) {
    case ACTION_CHECK_IN:
      checkIn();
      break;
    case ACTION_CHECK_OUT:
      checkOut();
      break;
    case ACTION_SETTINGS:
      openSettings();
      break;
    case ACTION_CANCEL:
      openHomeScreen();
      break;
    case ACTION_SAVE:
      saveSettings();
      openHomeScreen();
      break;
    case ACTION_TOGGLE_BREAK:
      draft.breakEnabled = !draft.breakEnabled;
      setButtonText(ACTION_TOGGLE_BREAK, breakText());
      break;
    case ACTION_TOGGLE_TELEGRAM:
      draft.telegramEnabled = !draft.telegramEnabled;
      updateSettingsScreen();
      break;
    case ACTION_RESET:
      if (resetArmed) {
        resetToday();
        openHomeScreen();
      } else {
        setResetArmed(true);
      }
      break;
  }
}

// ==================== Touch ====================

// Sends one clock pulse to the touch controller and returns the received bit
int touchClock(int bitToSend) {
  digitalWrite(PIN_TOUCH_MOSI, bitToSend);
  digitalWrite(PIN_TOUCH_CLK, HIGH);
  delayMicroseconds(1);
  int received = digitalRead(PIN_TOUCH_MISO);
  digitalWrite(PIN_TOUCH_CLK, LOW);
  delayMicroseconds(1);
  return received;
}

// Sends a command to the touch controller and returns the 12-bit result
int readTouchValue(uint8_t command) {
  digitalWrite(PIN_TOUCH_CS, LOW);
  for (int i = 7; i >= 0; i--) touchClock((command >> i) & 1);
  uint16_t value = 0;
  for (int i = 0; i < 16; i++) value = (value << 1) | touchClock(LOW);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  return (value >> 3) & 0x0FFF;
}

// Checks the interrupt pin of the touch controller, it is low while touched
bool isTouched() {
  return digitalRead(PIN_TOUCH_IRQ) == LOW;
}

// Reads the touch position in pixels, returns false if the screen is not touched
bool readTouch(int &x, int &y) {
  if (!isTouched()) return false;
  long sumX = 0, sumY = 0;
  for (int i = 0; i < TOUCH_SAMPLES; i++) {
    sumX += readTouchValue(TOUCH_READ_X);
    sumY += readTouchValue(TOUCH_READ_Y);
  }
  if (!isTouched()) return false;
  x = map(sumX / TOUCH_SAMPLES, TOUCH_LEFT, TOUCH_RIGHT, 0, SCREEN_WIDTH - 1);
  y = map(sumY / TOUCH_SAMPLES, TOUCH_TOP, TOUCH_BOTTOM, 0, SCREEN_HEIGHT - 1);
  x = constrain(x, 0, SCREEN_WIDTH - 1);
  y = constrain(y, 0, SCREEN_HEIGHT - 1);
  return true;
}

// Checks whether a point lies on a button
bool isOnButton(int index, int x, int y) {
  const Button &button = buttons[index];
  return x >= button.x && x < button.x + button.w && y >= button.y && y < button.y + button.h;
}

// Returns the index of the button at a point, or -1 if there is none
int findButton(int x, int y) {
  for (int i = 0; i < buttonCount; i++) {
    if (isOnButton(i, x, y)) return i;
  }
  return -1;
}

// The finger touches the screen: highlight the button, + and - react at once
void onPress(int x, int y) {
  fingerDown = true;
  activeButton = findButton(x, y);
  if (activeButton < 0) return;
  highlighted = true;
  drawButton(activeButton, true);
  int action = buttons[activeButton].action;
  if (isValueAction(action)) {
    runValueAction(action);
    nextRepeat = millis() + REPEAT_DELAY_MS;
  }
}

// The finger stays on the screen: follow it and repeat + and -
void onHold(int x, int y) {
  if (activeButton < 0) return;
  bool isOver = isOnButton(activeButton, x, y);
  if (isOver != highlighted) {
    highlighted = isOver;
    drawButton(activeButton, highlighted);
  }
  int action = buttons[activeButton].action;
  if (isOver && isValueAction(action) && isReached(nextRepeat)) {
    runValueAction(action);
    nextRepeat = millis() + REPEAT_INTERVAL_MS;
  }
}

// The finger leaves the screen: run the action if it was still on the button
void onRelease() {
  fingerDown = false;
  if (activeButton < 0) return;
  int action = buttons[activeButton].action;
  drawButton(activeButton, false);
  activeButton = -1;
  if (highlighted && !isValueAction(action)) runAction(action);
}

// Turns raw touch readings into press, hold and release
void handleTouch() {
  static int contactCount = 0;
  static unsigned long lastTouch = 0;

  int x, y;
  if (readTouch(x, y)) {
    lastTouch = millis();
    contactCount++;
    if (fingerDown) onHold(x, y);
    else if (contactCount >= 2) onPress(x, y);  // a single reading may be a glitch
  } else {
    contactCount = 0;
    if (fingerDown && millis() - lastTouch > RELEASE_MS) onRelease();
  }
}

// ==================== Setup and main loop ====================

// Prepares the pins of the touch controller
void setupTouch() {
  pinMode(PIN_TOUCH_CS, OUTPUT);
  pinMode(PIN_TOUCH_CLK, OUTPUT);
  pinMode(PIN_TOUCH_MOSI, OUTPUT);
  pinMode(PIN_TOUCH_MISO, INPUT);
  pinMode(PIN_TOUCH_IRQ, INPUT);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  digitalWrite(PIN_TOUCH_CLK, LOW);
}

// Prepares the display
void setupDisplay() {
  tft.init();
  tft.setRotation(1);
  tft.invertDisplay(INVERT_DISPLAY);
  tft.fillScreen(COLOR_BACKGROUND);
  clockSprite.setColorDepth(1);
  clockSprite.createSprite(CLOCK_WIDTH, CLOCK_HEIGHT);
  clockSprite.setBitmapColor(COLOR_TEXT, COLOR_BACKGROUND);
}

// Loads the state from flash and the access data from the SD card
void setupStorage() {
  settings.begin("timeclock", false);
  loadState();
  sdLock = xSemaphoreCreateMutex();
  SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  mountSd();
  readConfig();
}

// Starts the network task on core 0, so a slow connection never blocks the screen
void setupNetwork() {
  outbox = xQueueCreate(OUTBOX_SIZE, sizeof(Message));
  xTaskCreatePinnedToCore(networkTask, "network", 12288, nullptr, 1, nullptr, 0);
}

void setup() {
  // Run the clock without a time zone, so it shows exactly what was entered
  setenv("TZ", "UTC0", 1);
  tzset();

  setupTouch();
  setupDisplay();
  setupStorage();
  setupNetwork();

  timeIsSet = time(nullptr) > EARLIEST_VALID_TIME;
  if (timeIsSet) openHomeScreen();
  else openSettings();
}

// Leaves the time input as soon as the network has set the clock
void acceptNetworkTime() {
  timeFromNetwork = false;
  if (timeIsSet) return;
  timeIsSet = true;
  saveLastKnownTime();
  openHomeScreen();
}

void loop() {
  handleTouch();
  // Never change the screen while a button is being pressed
  if (timeFromNetwork && !fingerDown) acceptNetworkTime();
  if (!inSettings) updateHomeScreen();
  else if (!fingerDown) updateSettingsScreen();
  delay(10);
}

// ==================== Certificates ====================

// Public root certificates used to verify that the server really is Telegram
// Go Daddy Root CA G2, ISRG Root X1 (Let's Encrypt), DigiCert Global Root G2
const char TELEGRAM_CERTIFICATES[] = R"EOF(-----BEGIN CERTIFICATE-----
MIIDxTCCAq2gAwIBAgIBADANBgkqhkiG9w0BAQsFADCBgzELMAkGA1UEBhMCVVMx
EDAOBgNVBAgTB0FyaXpvbmExEzARBgNVBAcTClNjb3R0c2RhbGUxGjAYBgNVBAoT
EUdvRGFkZHkuY29tLCBJbmMuMTEwLwYDVQQDEyhHbyBEYWRkeSBSb290IENlcnRp
ZmljYXRlIEF1dGhvcml0eSAtIEcyMB4XDTA5MDkwMTAwMDAwMFoXDTM3MTIzMTIz
NTk1OVowgYMxCzAJBgNVBAYTAlVTMRAwDgYDVQQIEwdBcml6b25hMRMwEQYDVQQH
EwpTY290dHNkYWxlMRowGAYDVQQKExFHb0RhZGR5LmNvbSwgSW5jLjExMC8GA1UE
AxMoR28gRGFkZHkgUm9vdCBDZXJ0aWZpY2F0ZSBBdXRob3JpdHkgLSBHMjCCASIw
DQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBAL9xYgjx+lk09xvJGKP3gElY6SKD
E6bFIEMBO4Tx5oVJnyfq9oQbTqC023CYxzIBsQU+B07u9PpPL1kwIuerGVZr4oAH
/PMWdYA5UXvl+TW2dE6pjYIT5LY/qQOD+qK+ihVqf94Lw7YZFAXK6sOoBJQ7Rnwy
DfMAZiLIjWltNowRGLfTshxgtDj6AozO091GB94KPutdfMh8+7ArU6SSYmlRJQVh
GkSBjCypQ5Yj36w6gZoOKcUcqeldHraenjAKOc7xiID7S13MMuyFYkMlNAJWJwGR
tDtwKj9useiciAF9n9T521NtYJ2/LOdYq7hfRvzOxBsDPAnrSTFcaUaz4EcCAwEA
AaNCMEAwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAQYwHQYDVR0OBBYE
FDqahQcQZyi27/a9BUFuIMGU2g/eMA0GCSqGSIb3DQEBCwUAA4IBAQCZ21151fmX
WWcDYfF+OwYxdS2hII5PZYe096acvNjpL9DbWu7PdIxztDhC2gV7+AJ1uP2lsdeu
9tfeE8tTEH6KRtGX+rcuKxGrkLAngPnon1rpN5+r5N9ss4UXnT3ZJE95kTXWXwTr
gIOrmgIttRD02JDHBHNA7XIloKmf7J6raBKZV8aPEjoJpL1E/QYVN8Gb5DKj7Tjo
2GTzLH4U/ALqn83/B2gX2yKQOC16jdFU8WnjXzPKej17CuPKf1855eJ1usV2GDPO
LPAvTK33sefOT6jEm0pUBsV/fdUID+Ic/n4XuKxe9tQWskMJDE32p2u0mYRlynqI
4uJEvlz36hz1
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)EOF";
