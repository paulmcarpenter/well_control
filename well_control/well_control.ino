#include <SD.h>
#include "WiFiS3.h"
#include <WiFiUdp.h>
#include <ArduinoMDNS.h>
#include "arduino_secrets.h"
#include "initial_config.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SHT31.h>     // temperature and humidity
#include <Adafruit_MCP23X17.h>  // I2C buttons
#include <U8g2lib.h>
#include "RTC.h"
#include <NTPClient.h>
#include <EEPROM.h>
#include <BH1750.h>           // light sensor
#include "git_version.h"      // Use build.sh to make sure this is correct

// #define USE_MATRIX
#include "matrix_display.h"
#include "dst.h"
#include "UnoR4Watchdog.h"

#define ALLOW_DELETE_VIA_WEB     // POST /delete?file will delete from SD

UnoR4Watchdog Watchdog;

BH1750 lightMeter;

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0);

const char ssid[] = SECRET_SSID;        // your network SSID (name)
const char pass[] = SECRET_PASS;        // your network password (use for WPA, or use as key for WEP)
// int keyIndex = 0;                 // your network key index number (needed only for WEP)

bool wifi_enabled = true;
int wifi_status = WL_IDLE_STATUS;
WiFiServer server(80);

Adafruit_SHT31 sht31interior = Adafruit_SHT31();
Adafruit_SHT31 sht31exterior = Adafruit_SHT31();

// Temperature and humidity measurements
static bool measurements_valid = false;
static float temp = NAN;
static float humidity = NAN;
static float temp_ext = NAN;
static float humidity_ext = NAN;
static double average_dew_point = 0;
static float lux = -1;
static bool heater_on = false;
static long heater_start = 0;
static constexpr long HEATER_MAX_ON_MS = 6000;
static constexpr long HEATER_COOLDOWN_MS = 60000;
static long last_update_state_bathroom = 0;


static bool heater_on_or_cooldown() {
  return heater_start != 0;
}

long next_write_to_sd = 0;
long next_update_state = 0;
long bathroom_timer = 0;
long next_turn_off_wifi = 0;
long next_update_chart = 0;
long next_update_rtc_time = 0;
bool setRTC = false;

int ntfyLastSentYday = -1;
bool ntfyHumidityLatched = false;

bool lightSwitchOn = false;

bool display_on = true;
long lastButtonPressedTime = 0; // Turn display on for short time after pressing a button

WiFiUDP udp;
MDNS mdns(udp);

// Display size
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

// I2C address (most common is 0x3C)
#define OLED_ADDR 0x3C

Adafruit_MCP23X17 mcp;
#define BUTTON0_PIN_MCP 0   // GPA0
#define BUTTON1_PIN_MCP 1   // GPA1
#define BUTTON2_PIN_MCP 2   // GPA2
#define BUTTON0_PIN 3
#define BUTTON1_PIN 4
#define BUTTON2_PIN 5

// SPI for SD card
#define SPI_CS_PIN 10

// Separate fan and dehumidifier
#define FAN_PIN 7
#define DEHUMIDIFIER_PIN 6
// Desiccant dehumidifier with external humidistat
#define POWER_PIN 7      // supply power: on its own gives a fan with no dehumidifier action
#define HUMIDISTAT_PIN 6 // external humidistat: turn on dehumidifier (+ fan)

#define LIGHT_SWITCH_PIN 2 // if cfg.bathroom == 1

#define WIFI

WiFiUDP Udp; // A UDP instance to let us send and receive packets over UDP
NTPClient timeClient(Udp);

// ---- Config stored in EEPROM ----
struct Config {
  uint32_t magic;              // used to detect "initialized"
  uint16_t version;            // schema version
  int lightThresholdOn;     // e.g., 0..1023 or 0..16383 depending on your ADC mapping
  int lightThresholdOff;
  int humidityTargetFanOn;
  int humidityTargetFanOff;
  int humidityTargetDehumidifierOn;
  int humidityTargetDehumidifierOff;
  int minTimeOn;    // Seconds
  int minTimeOff;   // Seconds
  int wifiTurnOff;  // Minutes
  int loggingInterval; // Minutes
  int rtcScalePPM;
  int fanOnlyDewPointDeltaX10; 
  int fanAssistDewPointDeltaX10;
  char description[32];       // Description
  char hostname[32];          // mDNS hostname (no spaces)
  uint8_t hasFan;             // 0/1
  uint8_t hasDehumidifier;    // 0/1
  // Version 9 below
  int desiccantDehumidifier;
  int buttonsOnMCP;           // 1 if the buttons are on an MCP
  // Version 10 below
  int ntfyHumidityThreshold;
  char ntfyServer[96];
  char ntfyTopic[64];
  // Version 11 below
  int loggingDeltaHumidity; // log whenever humidity changes by more than this
  // Version 12 below
  int bathroom;
  int noExteriorSHT; // only possible in bathroom mode
  int bathroomTimePeriodMins;
  int bathroomDewPointDelta;
};

typedef struct  {
  const char *longDesc; // for HTML form
  const char *desc;     // for printConfig
  const char *label;    // for HTML form
  int *valptr;          // pointer to the variable
  int minval;
  int maxval;
  bool isX10;
} ConfigLabel;

Config cfg;

#define NUM_CONFIG_LABELS 17
ConfigLabel configLabels[NUM_CONFIG_LABELS] = {
  { "Light threshold to turn on", "lightThresholdOn", "light_threshold_on", &cfg.lightThresholdOn, 0, 16383, false },
  { "Light threshold to turn off", "lightThresholdOff", "light_threshold_off", &cfg.lightThresholdOff, 0, 16383, false },
  { "Humidity target with fan", "humidityTargetFanOn", "humidity_target_fan_on", &cfg.humidityTargetFanOn, 0, 100, false },
  { "Humidity to turn on fan",  "humidityTargetFanOff", "humidity_target_fan_off", &cfg.humidityTargetFanOff, 0, 100, false },
  { "Humidity target with dehumidifier", "humidityTargetDehumidifierOn", "humidity_target_dehumidifier_on", &cfg.humidityTargetDehumidifierOn, 0, 100, false },
  { "Humidity target to turn on dehumidifier", "humidityTargetDehumidifierOff", "humidity_target_dehumidifier_off", &cfg.humidityTargetDehumidifierOff, 0, 100, false },
  { "Min time on (seconds)", "minTimeOn", "min_time_on", &cfg.minTimeOn, 1, 10000, false },
  { "Min time off (seconds)", "minTimeOff", "min_time_off", &cfg.minTimeOff, 1, 10000, false },
  { "Turn WiFi off after (minutes)", "wifiTurnOff", "wifi_turn_off", &cfg.wifiTurnOff, 0, 10000, false },
  { "Interval to log to SD (minutes)", "loggingInterval", "logging_interval", &cfg.loggingInterval, 1, 60, false },
  { "RTC scale adjustment (ppm)", "rtcScalePPM", "rtcscale_ppm", &cfg.rtcScalePPM, -1000000, 1000000, false },
  { "Run only the fan if difference in dew point greater than", "fanOnlyDewPointDeltaX10", "fan_only_dew_point_delta_x10", &cfg.fanOnlyDewPointDeltaX10, 0, 50, true },
  { "Run fan assist if difference in dew point greater than", "fanAssistDewPointDeltaX10", "fan_assist_dew_point_delta_x10", &cfg.fanAssistDewPointDeltaX10, 0, 50, true },
  { "Humidity to raise ntfy alert", "ntfyHumidityThreshold", "ntfy_humidity_threshold", &cfg.ntfyHumidityThreshold, 0, 100, false},
  { "Log to SD if humidity changes by more than", "loggingDeltaHumidity", "logging_delta_humidity", &cfg.loggingDeltaHumidity, 5, 50, false},
  { "Bathroom dew point delta", "bathroomDewPointDelta", "bathroom_dew_point_delta", &cfg.bathroomDewPointDelta, 1, 10, false},
  { "Bathroom time period (minutes)", "bathroomTimePeriodMins", "bathroom_time_period_mins", &cfg.bathroomTimePeriodMins, 5, 3*60, false}
};

uint32_t refRTC = 0;

static constexpr uint32_t CFG_MAGIC = 0xC0FFEE42;
static constexpr uint16_t CFG_VERSION = 12;
static constexpr int EEPROM_CONFIG_ADDR = 0;



// mDNS hostnames are best kept to letters/digits/hyphen, 1..31 chars.
static void sanitizeHostnameInPlace(char *buf, size_t buflen) {
  // Trim leading/trailing spaces
  String s = String(buf);
  s.trim();
  // Convert spaces/underscores to hyphen, strip everything else not allowed
  String t;
  t.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
      t += c;
    } else if (c == ' ' || c == '_') {
      t += '-';
    }
    // silently drop other characters
  }
  if (t.length() == 0) t = "Arduino";
  if (t.length() > 31) t.remove(31);
  t.toCharArray(buf, buflen);
}

int nanCount = 0; // Total number of NaNs since last write_to_sd
uint32_t timeOfFirstNaN = 0;

static inline void setDefaultConfig() {
  cfg.magic = CFG_MAGIC;
  cfg.version = CFG_VERSION;
  cfg.lightThresholdOn = 12;
  cfg.lightThresholdOff = 1;
  cfg.humidityTargetFanOn = 45;
  cfg.humidityTargetFanOff = 35;
  cfg.humidityTargetDehumidifierOn = 70;
  cfg.humidityTargetDehumidifierOff = 60;
  cfg.minTimeOn = 60; // seconds
  cfg.minTimeOff = 60; // seconds
  cfg.wifiTurnOff = 0; // minutes
  cfg.loggingInterval = 15; // minutes
  cfg.rtcScalePPM = -32417;
  cfg.fanOnlyDewPointDeltaX10 = 15;
  cfg.fanAssistDewPointDeltaX10 = 5;
  strncpy(cfg.description, "Arduino", sizeof(cfg.description)); cfg.description[sizeof(cfg.description)-1] = 0;
  strncpy(cfg.hostname, "Arduino", sizeof(cfg.hostname)); cfg.hostname[sizeof(cfg.hostname)-1] = 0;
  cfg.hasFan = HAS_FAN;
  cfg.hasDehumidifier = HAS_DEHUMIDIFIER;
  // Version 9
  cfg.desiccantDehumidifier = DESICCANT_DEHUMIDIFIER;
  cfg.buttonsOnMCP = BUTTONS_ON_MCP;
  // Version 10
  cfg.ntfyHumidityThreshold = 80;
  strncpy(cfg.ntfyServer, "https://ntfy.sh", sizeof(cfg.ntfyServer)); cfg.ntfyServer[sizeof(cfg.ntfyServer)-1] = 0;
  strncpy(cfg.ntfyTopic, DEFAULT_NTFY_TOPIC, sizeof(cfg.ntfyTopic)); cfg.ntfyTopic[sizeof(cfg.ntfyTopic)-1] = 0;
  // Version 11
  cfg.loggingDeltaHumidity = 10;
  // Version 12
  cfg.bathroom = IS_BATHROOM;
  cfg.noExteriorSHT = IS_BATHROOM && NO_EXTERIOR_SHT;
  cfg.bathroomDewPointDelta = 5;
  cfg.bathroomTimePeriodMins = 2 * 60; // 2 hours
}


static inline void loadConfig() {
  EEPROM.get(EEPROM_CONFIG_ADDR, cfg);

  if (cfg.magic == CFG_MAGIC && cfg.version == 8) {
    cfg.desiccantDehumidifier = 0;
    cfg.buttonsOnMCP = 1;
    cfg.version = 9;
    saveConfig();
  }

  if (cfg.magic == CFG_MAGIC && cfg.version == 9) {
    cfg.ntfyHumidityThreshold = 80;
    strncpy(cfg.ntfyServer, "https://ntfy.sh", sizeof(cfg.ntfyServer)); cfg.ntfyServer[sizeof(cfg.ntfyServer)-1] = 0;
    strncpy(cfg.ntfyTopic, DEFAULT_NTFY_TOPIC, sizeof(cfg.ntfyTopic)); cfg.ntfyTopic[sizeof(cfg.ntfyTopic)-1] = 0;
    cfg.version = 10;
    saveConfig();
  }

  if (cfg.magic == CFG_MAGIC && cfg.version == 10) {
    cfg.loggingDeltaHumidity = 10;
    cfg.version = 11;
    saveConfig();
  }

  if (cfg.magic == CFG_MAGIC && cfg.version == 11) {
    cfg.bathroom = 0;
    cfg.noExteriorSHT = 0;
    cfg.version = 12;
    saveConfig();
  }

  if (cfg.magic != CFG_MAGIC || cfg.version != CFG_VERSION) {
    setDefaultConfig();
    Serial.println("Set default config");
    EEPROM.put(EEPROM_CONFIG_ADDR, cfg); // write defaults once
    return;
  }

  // Ensure hostname is always valid even if EEPROM contains junk.
  sanitizeHostnameInPlace(cfg.hostname, sizeof(cfg.hostname));
  cfg.ntfyTopic[sizeof(cfg.ntfyTopic)-1] = 0;
  cfg.ntfyServer[sizeof(cfg.ntfyServer)-1] = 0;
}

static void saveConfig() {
  // EEPROM.put() only writes bytes that changed (like update), reducing wear.
  EEPROM.put(EEPROM_CONFIG_ADDR, cfg);
}

static void printConfig() {
  Serial.print("magic: ");
  Serial.println(cfg.magic);
  Serial.print("version: ");
  Serial.println(cfg.version);
  for(int i=0; i<NUM_CONFIG_LABELS; i++) {
    Serial.print(configLabels[i].desc);
    Serial.print(": ");
    Serial.println(*configLabels[i].valptr);
  }
  Serial.print("Description: ");
  Serial.println(cfg.description);
  Serial.print("hostname: ");
  Serial.println(cfg.hostname);
  Serial.print("hasFan: ");
  Serial.println(cfg.hasFan);
  Serial.print("hasDehumidifier: ");
  Serial.println(cfg.hasDehumidifier);
  Serial.print("desiccantDehumidifier: ");
  Serial.println(cfg.desiccantDehumidifier);
  Serial.print("buttonsOnMCP: ");
  Serial.println(cfg.buttonsOnMCP);
  Serial.print("ntfyServer: ");
  Serial.println(cfg.ntfyServer);
  Serial.print("ntfyTopic: ");
  Serial.println(cfg.ntfyTopic);
  Serial.print("loggingDeltaHumidity: ");
  Serial.println(cfg.loggingDeltaHumidity);
  Serial.print("bathroom: ");
  Serial.println(cfg.bathroom);
  Serial.print("noExteriorSHT: ");
  Serial.println(cfg.noExteriorSHT);
}


static bool i2cBusRecover(uint32_t clockPulseDelayUs = 5) {
  // Shut down I2C peripheral first
  Wire.end();

  // Release lines
  pinMode(SDA, INPUT_PULLUP);
  pinMode(SCL, INPUT_PULLUP);
  delayMicroseconds(clockPulseDelayUs);

  // If SCL is stuck low, we can't clock anything — bail out
  if (digitalRead(SCL) == LOW) {
    // Some device is holding SCL low (clock stretching gone wrong or hard fault)
    return false;
  }

  // If SDA is stuck low, try to free it by clocking SCL
  if (digitalRead(SDA) == LOW) {
    // Pulse SCL up to 9 times to let a slave shift out remaining bits
    for (int i = 0; i < 9; i++) {
      // Drive SCL low
      pinMode(SCL, OUTPUT);
      digitalWrite(SCL, LOW);
      delayMicroseconds(clockPulseDelayUs);

      // Release SCL high
      pinMode(SCL, INPUT_PULLUP);
      delayMicroseconds(clockPulseDelayUs);

      // If SDA released, stop pulsing early
      if (digitalRead(SDA) == HIGH) break;
    }
  }

  // Generate a STOP condition: SDA low -> SCL high -> SDA high
  // (Only if we can control SDA)
  pinMode(SDA, OUTPUT);
  digitalWrite(SDA, LOW);
  delayMicroseconds(clockPulseDelayUs);

  pinMode(SCL, INPUT_PULLUP);  // ensure SCL high
  delayMicroseconds(clockPulseDelayUs);

  pinMode(SDA, INPUT_PULLUP);  // release SDA high (STOP)
  delayMicroseconds(clockPulseDelayUs);

  // Re-init Wire
  Wire.begin();
  Wire.setClock(50000);
  Wire.setWireTimeout(5000);

  // Confirm bus idle (both high)
  return (digitalRead(SCL) == HIGH) && (digitalRead(SDA) == HIGH);
}

int timeZoneOffsetHours = 1;

static bool getNtpUnixTime(uint32_t &out)
{
  const uint32_t MIN_OK = 1577836800UL; // 2020-01-01
  const uint32_t MAX_OK = 2082758400UL; // 2036-01-01

  for (int i = 0; i < 5; i++) {
    if (timeClient.update()) {
      uint32_t t = timeClient.getEpochTime(); // UTC
      if (t >= MIN_OK && t <= MAX_OK) {
        out = t;
        return true;
      }
    }
    Watchdog.poll();
    delay(250);
  }
  return false;
}

static bool setTimeRTC() {
  RTC.begin();
  Serial.println("\nStarting connection to NTP server...");
  timeClient.begin();
  uint32_t t;
  bool ok = getNtpUnixTime(t);
  if (!ok) {
    return false;
  }

  // Get the current date and time from an NTP server and convert
  // it to UTC +1 by passing the time zone offset in hours.
  // You may change the time zone offset to your local one.
  auto unixTime = t + (timeZoneOffsetHours * 3600);
  refRTC = unixTime;
  Serial.print("Unix time = ");
  Serial.println(unixTime);
  RTCTime timeToSet = RTCTime(unixTime);
  RTC.setTime(timeToSet);

  // Retrieve the date and time from the RTC and print them
  RTCTime currentTime;
  RTC.getTime(currentTime); 
  Serial.print("The RTC was just set to: ");
  Serial.println(currentTime);
  return true;
}

static void updateTimeRTC() {
  Serial.println("\nStarting connection to NTP server...");
  uint32_t t;
  bool ok = getNtpUnixTime(t);
  if (!ok) {
    return;
  }

  // Get the current date and time from an NTP server and convert
  // it to UTC +1 by passing the time zone offset in hours.
  // You may change the time zone offset to your local one.
  uint32_t newUnixTime = t + (timeZoneOffsetHours * 3600);

  RTCTime currentTime;
  RTC.getTime(currentTime);
  uint32_t rtcTime = currentTime.getUnixTime();

  double rtcScale = (double)(newUnixTime - refRTC) / (double)(rtcTime - refRTC);
  cfg.rtcScalePPM = (rtcScale - 1.0) * 1000000;
  saveConfig();
}

void message(const char *msgStr) {
    Serial.println(msgStr);

    // Turn display on if necessary
    if (!display_on) {
      display_on = true;     
      u8g2.setPowerSave(0); 
    }

   u8g2.clearBuffer(); 
    u8g2.setFont(u8g2_font_5x7_tf);
    String line = "";
    String word = "";
    const char *c = msgStr;
    int y = 10;
    int n = 0;
    while (1) {
      if (*c == 0 || *c == ' ') {
        // Take current word
        if (line.length() > 0) {
          line = line + " ";
        }
        line += word;
        word = "";
      }
      if (*c == 0 || n * 6 >= SCREEN_WIDTH) {
          if (line.length() == 0) {
            line = word;
            word = "";
          }
          u8g2.drawStr(0, y, line.c_str());
          y += 8;
          line = "";
          if (*c == 0 || y >= SCREEN_HEIGHT) {
            break;
          }
          line = "";
          n = 0;
          if (*c != ' ') {
            word += *c;
            n++;
          }
      } else {
        if (*c != ' ') {
          word += *c;
          n++;
        }
      }
      c++;
    }
    u8g2.sendBuffer();
}

static void error(const char *msgStr)
{
  message(msgStr);
  while (1) delay(100);
}
// Write one byte to SH1106 display RAM.
// page:   0..7
// column: 0..131
// value:  byte to store
void sh1106WriteByte(uint8_t i2cAddr, uint8_t page, uint8_t column, uint8_t value) {
  if (page > 7) page = 7;
  if (column > 131) column = 131;

  // SH1106 RAM is 132 columns wide, often shifted by +2
  uint8_t col = column + 2;

  Wire.beginTransmission(i2cAddr);
  Wire.write(0x00);                    // command mode
  Wire.write(0xB0 | page);             // page address
  Wire.write(0x00 | (col & 0x0F));     // lower column nibble
  Wire.write(0x10 | (col >> 4));       // upper column nibble
  Wire.endTransmission();

  Wire.beginTransmission(i2cAddr);
  Wire.write(0x40);                    // data mode
  Wire.write(value);
  Wire.endTransmission();
}

// Read one byte from SH1106 display RAM.
// page:   0..7
// column: 0..131
//
// Returns the byte stored at that page/column.
uint8_t sh1106ReadByte(uint8_t i2cAddr, uint8_t page, uint8_t column) {
  if (page > 7) page = 7;
  if (column > 131) column = 131;

  // SH1106 has 132 columns, often shifted by +2 for visible 128 columns
  uint8_t col = column + 2;

  // Set page and column address
  Wire.beginTransmission(i2cAddr);
  Wire.write(0x00);                    // command mode
  Wire.write(0xB0 | page);             // page address
  Wire.write(0x00 | (col & 0x0F));     // lower column nibble
  Wire.write(0x10 | (col >> 4));       // upper column nibble
  Wire.endTransmission();

  // Switch to data read mode
  Wire.beginTransmission(i2cAddr);
  Wire.write(0x40);                    // data mode
  Wire.endTransmission(false);         // repeated start

  // First byte returned is usually a dummy byte
  Wire.requestFrom((int)i2cAddr, 2);

  uint8_t dummy = 0;
  uint8_t value = 0;

  if (Wire.available()) {
    dummy = Wire.read();
  }
  if (Wire.available()) {
    value = Wire.read();
  }

  return value;
}




void setup() {
  // put your setup code here, to run once:
  Serial.begin(115200);
  while (!Serial) {
    ; // wait for serial port to connect. Needed for native USB port only
  }
  delay(5000); // to not lose serial
  Wire.begin();
  Wire.setClock(50000);
  Wire.setWireTimeout(5000);   // in us: prevent lockups

  Serial.println("Well control!");

  pinMode(7,  OUTPUT);
  while (1) {

    Serial.println("Power off");
    digitalWrite(7, HIGH);
    delay(10000);

    Serial.println("Power on");
    digitalWrite(7, LOW);
    delay(10000);
  }




  Serial.print("Commit ID: 0x");
  Serial.println(GIT_COMMIT_ID, HEX);

  Serial.print("Dirty: ");
  Serial.println(GIT_DIRTY);

  Serial.print("Effective ID: 0x");
  Serial.println(GIT_COMMIT_ID_EFFECTIVE, HEX);

  loadConfig();
  printConfig();

  // Initialize display


  u8g2.begin();
  u8g2.sendF("c", 0xA7);  // invert black/white
  
  #ifdef USE_MATRIX
  matrix.begin();
  show_canvas(123, 1);
  #endif // USE_MATRIX

  // Set up interior SHT31-D for humidity and temperature
  if (!sht31interior.begin(0x44)) {
    error("Couldn't find interior SHT31 at 0x44");
  }

  Serial.println("Interior SHT31 found!");

  // Set up exterior SHT31-D for humidity and temperature
  if (!cfg.noExteriorSHT) {
    if (!sht31exterior.begin(0x45)) {
      error("Couldn't find exterior SHT31 at 0x45");
    }
    Serial.println("Exterior SHT31 found!");
  }


  // ===
  if (cfg.bathroom) {
    pinMode(LIGHT_SWITCH_PIN, INPUT);
  }

  // Initialize SD card
  message("Initialize SD card...");
  if (!SD.begin(SPI_CS_PIN))
  {
    error("SD initialization failed!");
    while (1);
  }

  Serial.println("SD initialization done.");


#ifdef WIFI
  String fv = WiFi.firmwareVersion();
  if (fv < WIFI_FIRMWARE_LATEST_VERSION) {
    error("Please upgrade the WiFi firmware");
  }
#endif

  next_write_to_sd = millis();
  next_update_state = millis();
  next_update_chart = millis();
  next_update_rtc_time = 0; // need to set it first


  next_turn_off_wifi = millis() + 1000 * 60 * cfg.wifiTurnOff;

    // Set up relays
    pinMode(FAN_PIN, OUTPUT);
    pinMode(DEHUMIDIFIER_PIN, OUTPUT);
    digitalWrite(FAN_PIN, HIGH); // off
    digitalWrite(DEHUMIDIFIER_PIN, HIGH); // off

    lightMeter.begin();
    lux = lightMeter.readLightLevel();
    if (lux == -2) {
      error("BHT1750 light meter not found");
    }

    init_chart();

    Serial.print("sizeof(Config) = ");
    Serial.println(sizeof(Config));
    delay(1000);

  bool swrf   = R_SYSTEM->RSTSR1_b.SWRF;    // Software reset (watchdog)
  bool wdtrf  = R_SYSTEM->RSTSR1_b.WDTRF;
  bool iwdtrf = R_SYSTEM->RSTSR1_b.IWDTRF;
  // bool porf   = R_SYSTEM->RSTSR0_b.PORF;    // Power on reset

  if (swrf || wdtrf || iwdtrf) {
      File f = SD.open("BOOT.LOG", FILE_WRITE);
      f.print("Last reset type(s): ");
      if (swrf) {
        f.print("SWRF (software watchdog) ");
      }
      if (wdtrf) {
        f.print("WDT (hardware watchdog) ");
      }
      if (iwdtrf) {
        f.print("IWDT (independent hardware watchdog) ");
      }
      f.println();
      f.close(); 
  }

    // Start watchdog
    Watchdog.begin(cfg.buttonsOnMCP, 60000);
    int lastEEPROM;
    bool haveEEPROM = Watchdog.takeLastDebug(lastEEPROM);
    bool haveDebugMCP = false;
    if (cfg.buttonsOnMCP) {
      haveDebugMCP = swrf || wdtrf;
    }
    if (haveEEPROM || haveDebugMCP) {
      File f = SD.open("BOOT.LOG", FILE_WRITE);
      Serial.print("Recovered watchdog debug checkpoint");
      f.print("Recovered watchdog debug checkpoint");
      if (haveEEPROM) {
        Serial.print(" from EEPROM: ");
        f.print(" from EEPROM: ");
        Serial.print(lastEEPROM);
        f.print(lastEEPROM);
      }
      if (haveDebugMCP) {
        Serial.print(" from MCP: ");
        f.print(" from MCP: ");
        int lastNoInit = mcpReadDebugByte();
        Serial.print(lastNoInit);
        f.print(lastNoInit);
      }
      Serial.println();
      f.println();
      f.close();  
    }

    #if 0

    Watchdog.debug(mcpReadDebugByte() + 1);
    // Code to test watchdog timer
    for (int i=0; i<100; i++) {
      char buf[128];
      snprintf(buf, 128, "Watchdog %d", i);
      message(buf);
      delay(1000);
    }
    #endif

    if (cfg.buttonsOnMCP) {
    // e.g. bunker shed
    if (!mcp.begin_I2C(0x20)) {
      error("MCP23017 not found");
      while (1);
    }
    Serial.println("MCP23017 ready");
    mcp.pinMode(BUTTON0_PIN_MCP, INPUT_PULLUP);
    mcp.pinMode(BUTTON1_PIN_MCP, INPUT_PULLUP);
    mcp.pinMode(BUTTON2_PIN_MCP, INPUT_PULLUP);
  } else {
    // e.g. shed
    pinMode(BUTTON0_PIN, INPUT_PULLUP);
    pinMode(BUTTON1_PIN, INPUT_PULLUP);
    pinMode(BUTTON2_PIN, INPUT_PULLUP);   
  }
}

#if 0
static void printWifiStatus() {
  // print the SSID of the network you're attached to:
  Serial.print("SSID: ");
  Serial.println(WiFi.SSID());

  // print your board's IP address:
  IPAddress ip = WiFi.localIP();
  Serial.print("IP Address: ");
  Serial.println(ip);

  // print the received signal strength:
  long rssi = WiFi.RSSI();
  Serial.print("signal strength (RSSI):");
  Serial.print(rssi);
  Serial.println(" dBm");
  // print where to go in a browser:
  Serial.print("To see this page in action, open a browser to http://");
  Serial.println(ip);
}
#endif

const uint8_t icon_heater_on_8x8[] PROGMEM = {

  0b00100010, 
  0b01000100,
  0b01000100,
  0b00100010,
  0b00100010,
  0b01000100,
  0b00000000,
  0b11111110
};

const uint8_t icon_heater_cooldown_8x8[] PROGMEM = {

  0b00000000, 
  0b01000100,
  0b00000000,
  0b00100010,
  0b00000000,
  0b01000100,
  0b00000000,
  0b11111110
};

const uint8_t icon_heater_off_8x8[] PROGMEM = {

  0b00000000, 
  0b00000000,
  0b00000000,
  0b00000000,
  0b00000000,
  0b00000000,
  0b00000000,
  0b00000000
};



const uint8_t icon_wifi_no_ip_16x8[] PROGMEM = {

  0b01100111, 0b00000000,
  0b01010101, 0b00000000,
  0b01010111, 0b00000000,
  0b00000000, 0b00000000,
  0b01110110, 0b00000000,
  0b00100101, 0b00000000,
  0b00100110, 0b00000000,
  0b01110100, 0b00000000,
};

const uint8_t icon_wifi_ip_16x8[] PROGMEM = {
  0b01110110, 0b00000000,
  0b00100101, 0b00000000,
  0b00100110, 0b00000000,
  0b01110100, 0b00000000,
  0b00000000, 0b00000000,
  0b00011100, 0b00000000,
  0b00000000, 0b00000000,
  0b00001000, 0b00000000
};

const uint8_t icon_wifi_no_rtc_16x8[] PROGMEM = {
  0b11001011, 0b11101110,
  0b10101000, 0b10001001,
  0b10011000, 0b10001110,
  0b10001000, 0b10001000,
  0b10001000, 0b10001000,
  0b00000000, 0b00000000,
  0b00000000, 0b00000000,
  0b00000000, 0b00000000
};

const uint8_t icon_wifi_16x8[] PROGMEM = {
  0b00000000, 0b00000000,
  0b01111111, 0b00000000,
  0b00000000, 0b00000000,
  0b00111110, 0b00000000,
  0b00000000, 0b00000000,
  0b00011100, 0b00000000,
  0b00000000, 0b00000000,
  0b00001000, 0b00000000
};

const uint8_t icon_light_switch_16x8[] PROGMEM = {
  0b00000001, 0b10000000,
  0b00000010, 0b01000000,
  0b00000011, 0b11000000,
  0b00000111, 0b11100000,
  0b11001111, 0b11110110,
  0b00001111, 0b11110000,
  0b00100111, 0b11100100,
  0b01000011, 0b11000010
};

const uint8_t icon_fan_on_16x16[] PROGMEM = {
  0b00000000, 0b11100000,
  0b00000001, 0b11110000,
  0b00000011, 0b11110000,
  0b01100011, 0b11100000,
  0b11110011, 0b11000000,
  0b11111011, 0b10000000,
  0b11111101, 0b01111000,
  0b01111111, 0b11111100,
  0b00111101, 0b01111110,
  0b00000011, 0b10111110,
  0b00000111, 0b10011110,
  0b00001111, 0b10001100,
  0b00011111, 0b10000000,
  0b00011111, 0b00000000,
  0b00001110, 0b00000000,
  0b00000000, 0b00000000
};

const uint8_t icon_fan_off_16x16[] PROGMEM = {
  0b00000000, 0b11100000,
  0b00000001, 0b00010000,
  0b00000010, 0b00010000,
  0b01100010, 0b00100000,
  0b10010010, 0b01000000,
  0b10001011, 0b10000000,
  0b10000101, 0b01111000,
  0b01000111, 0b10000100,
  0b00111101, 0b01000010,
  0b00000011, 0b10100010,
  0b00000100, 0b10010010,
  0b00001000, 0b10001100,
  0b00010000, 0b10000000,
  0b00010001, 0b00000000,
  0b00001110, 0b00000000,
  0b00000000, 0b00000000
};

const uint8_t icon_dehumidifier_on_16x16[] PROGMEM = {
  0b00000011, 0b11000000,
  0b00000011, 0b11000000,
  0b00000111, 0b11100000,
  0b00000111, 0b11100000,
  0b00001111, 0b11110000,
  0b00001111, 0b11110000,
  0b00011111, 0b11111000,
  0b00111111, 0b11111100,
  0b00111111, 0b11111100,
  0b01111111, 0b11111110,
  0b01111111, 0b11111110,
  0b00111111, 0b11111100,
  0b00111111, 0b11111100,
  0b00011111, 0b11111000,
  0b00001111, 0b11110000,
  0b00000111, 0b11100000
};

const uint8_t icon_dehumidifier_off_16x16[] PROGMEM = {
  0b00000011, 0b11000000,
  0b00000010, 0b01000000,
  0b00000100, 0b00100000,
  0b00000100, 0b00100000,
  0b00001000, 0b00010000,
  0b00001000, 0b00010000,
  0b00010000, 0b00001000,
  0b00100000, 0b00000100,
  0b00100000, 0b00000100,
  0b01000000, 0b00000010,
  0b01000000, 0b00000010,
  0b00100000, 0b00000100,
  0b00100000, 0b00000100,
  0b00010000, 0b00001000,
  0b00001000, 0b00010000,
  0b00000111, 0b11100000
};

const uint8_t icon_menu_16x16[] PROGMEM = {

  0b00000000, 0b00000000,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b00000000, 0b00000000,
  0b00000000, 0b00000000,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b00000000, 0b00000000,
  0b00000000, 0b00000000,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b01100111, 0b11111100,
  0b00000000, 0b00000000,
  0b00000000, 0b00000000
};

#ifdef USE_MATRIX
int counter_matrix = 0;
#endif

int part = 0;
bool show_ip = true;
bool on_fan = false;
bool on_dehumidifier = false;
bool force_fan = false;
bool force_dehumidifier = false;
unsigned long unforce_time = 0; 
unsigned long wifi_begin_time = 0;
unsigned long wifi_timeout_time = 0;
bool server_running = false;

bool last_on_fan = false; // write to SD whenever values change
bool last_on_dehumidifier = false;
float last_humidity = NAN;

#define CHART_X_MIN 19
#define CHART_LEN 80

float temp_chart[CHART_LEN];
float humidity_chart[CHART_LEN];

static inline void init_chart()
{
  for(int i=0; i<CHART_LEN; i++) {
    temp_chart[i] = humidity_chart[i] = NAN;
  }
}

int chart_pos = 0;
static inline void update_chart(float temp, float humidity)
{
  temp_chart[chart_pos] = temp;
  humidity_chart[chart_pos] = humidity;
  chart_pos = (1 + chart_pos) % CHART_LEN;
}


static void draw_data(int y_min, int y_max, const float *data, int x_skip, int *min_v, int *max_v)
{
 // get min and max temp
  float min_y = 100;
  float max_y = -100;
  for(int x = 0; x<CHART_LEN; x ++)
  {
      float y = data[x];
      if (!isnan(y)) { // Not collected yet or NaN from the sensor
        if (y < min_y) {
          min_y = floor(y);
        }
        if (y > max_y) {
          max_y = ceil(y);
        }
      }
  }
  *min_v = min_y;
  *max_v = max_y;

  if (min_y < max_y) {
    float scale = (y_max - y_min) * 1.0 / (max_y - min_y);
    int y_old = -1;
    int j = 0;
    for(int i = 0; i<CHART_LEN; i ++) {
      int x = CHART_X_MIN + i;
      float u = data[(i+chart_pos) % CHART_LEN];
      if (!isnan(u)) {
        int y = y_max - (int)((u-min_y)*scale);
        if (y_old >= 0) {
          while (y > y_old) {
            { j++; if ((j%x_skip)==0) u8g2.drawPixel(x, y_old); }
            y_old ++;
          }
          while (y < y_old) {
            { j++; if ((j%x_skip)==0) u8g2.drawPixel(x, y_old); }
            y_old --;
          }
        }

        { j++; if ((j%x_skip)==0) u8g2.drawPixel(x, y); }
        y_old = y;
      }
    }
  }
}

static void draw_chart(int y_min, int y_max)
{
  // Temperature chart
  int y_mid = (y_min + y_max) / 2;
  int min_temp, max_temp;
  draw_data(y_min, y_mid-1, temp_chart, 1, &min_temp, &max_temp);
 
  char buf[10];
  u8g2.setFont(u8g2_font_4x6_tf);
  sprintf(buf, "%dC", max_temp);
  u8g2.drawStr(CHART_X_MIN - 16,y_min+7-1, buf);
  sprintf(buf, "%dC", min_temp);
  u8g2.drawStr(CHART_X_MIN - 16,y_mid, buf);

  // Humidity chart
  int min_humidity, max_humidity;
  draw_data(y_mid+1, y_max, humidity_chart, 1, &min_humidity, &max_humidity);
 
  u8g2.setFont(u8g2_font_4x6_tf);
  sprintf(buf, "%d%%", max_humidity);
  u8g2.drawStr(CHART_X_MIN - 16, y_mid+7, buf);
  sprintf(buf, "%d%%", min_humidity);
  u8g2.drawStr(CHART_X_MIN - 16, y_max+1, buf);
}



static uint32_t getCorrectedRTCUnixTime()
{
  RTCTime currentTime;
  RTC.getTime(currentTime);
  uint32_t rtcNow = currentTime.getUnixTime();
  double rtcScale = 1.0 + ((double)cfg.rtcScalePPM / 1000000.0);
  return refRTC + (rtcNow - refRTC) * rtcScale;
}

static RTCTime getCorrectedRTCTime()
{
  uint32_t corrected = getCorrectedRTCUnixTime();
  if (is_dst(corrected)) {
    corrected += 60 * 60; // Correct for daylight savings time (as defined in Europe)
  }
  return RTCTime(corrected);
}

static void write_boot_log(const char *desc)
{
    RTCTime currentTime = getCorrectedRTCTime(); 
    char buf[128];
    sprintf(buf, "%s: %4d-%02d-%02d at %02d:%02d:%02d",
              desc,
              currentTime.getYear(),
              Month2int(currentTime.getMonth()),
              currentTime.getDayOfMonth(),
              currentTime.getHour(),
              currentTime.getMinutes(),
              currentTime.getSeconds());
    File f = SD.open("BOOT.LOG", FILE_WRITE);
    f.println(buf);
    f.close();       
}

static void write_to_sd()
{
    RTCTime currentTime = getCorrectedRTCTime();

    char filename[128];
    char buf[128];

    sprintf(filename, "/%4d",
          currentTime.getYear()
          );
    SD.mkdir(filename);
    sprintf(filename, "/%4d/%02d",
          currentTime.getYear(),
          Month2int(currentTime.getMonth())
          );
    SD.mkdir(filename);
    sprintf(filename, "/%4d/%02d/%02d.CSV",
          currentTime.getYear(),
          Month2int(currentTime.getMonth()),
          currentTime.getDayOfMonth()
          );

    float ti = temp;
    float hi = humidity;
    float to = temp_ext;
    float ho = humidity_ext;
    if (heater_on_or_cooldown()) {
      if (!cfg.bathroom) {
        to = ho = NAN;
      } else {
        ti = hi = NAN;
      }
    }

    sprintf(buf, "%4d,%02d,%02d,%02d,%02d,%02d,%f,%f,%f,%f,%d,%d,%d",
          currentTime.getYear(),
          Month2int(currentTime.getMonth()),
          currentTime.getDayOfMonth(),
          currentTime.getHour(),
          currentTime.getMinutes(),
          currentTime.getSeconds(),
          ti, hi, to, ho,
          on_fan, on_dehumidifier,
          nanCount);
    nanCount = 0;

    bool existed = SD.exists(filename);
    File f = SD.open(filename, FILE_WRITE);
    if (!existed) {
      f.println("year,month,day,hour,min,sec,temp_int,humidity_int,temp_ext,humidity_ext,on_fan,on_dehumidifier,nanCount");
    }

    f.println(buf);
    f.close();
    Serial.print("Write to log: ");
    Serial.println(buf);
}

static void initBathroomStateFromLog()
{ 
    char filename[256];
     RTCTime currentTime = getCorrectedRTCTime();
     sprintf(filename, "/%4d/%02d/%02d.CSV",
          currentTime.getYear(),
          Month2int(currentTime.getMonth()),
          currentTime.getDayOfMonth()
          );

    Serial.print("Init bathroom state from ");
    Serial.println(filename);

    File f = SD.open(filename);
    // skip header
    char inbuf[256];
    (void)f.readBytesUntil('\n', inbuf, sizeof(inbuf)-1);
    bool first = true;
    long time_last_line = 0;
    long time_last_fan = 0;
    while (f.available()) {
      Watchdog.poll();
      int n = f.readBytesUntil('\n', inbuf, sizeof(inbuf)-1);
      if (n < 10) {
        continue;
      }
      inbuf[n] = 0;
      if (n > 0 && inbuf[n-1] == '\r')
        inbuf[n-1] = 0;

      // parse using c-string
      float ti2, hi2, to2, ho2;
      int fan2, dehum2;
      // (use a small helper with sscanf on line.c_str())
      int y,mo,da,hh,mm,ss,nan;

      if (!parseCsv13(inbuf, y,mo,da,hh,mm,ss, ti2,hi2,to2,ho2, fan2,dehum2,nan)) {
        continue;
      }
  
      long now_time = hh*3600 + mm*60 + ss;
      if (!fan2) {
        float dew = calc_dew_point(ti2, hi2);
        if (first) {
          average_dew_point = dew;
        } else {
          long delta = 1000 * (now_time - time_last_line);
          Serial.print("update_average_dew_point ");
          Serial.print(dew);
          Serial.print(" delta: ");
          Serial.print(delta);
          Serial.print(" is ");
          update_average_dew_point(dew, delta);
          Serial.println(average_dew_point);
        }
        first = false;
      }
      time_last_line = now_time;
      if (fan2) {
        time_last_fan = now_time;
      } else {
        time_last_fan = 0;
      }
    }
    f.close();

    if (!first) {
      last_update_state_bathroom = millis();
    }

    if (time_last_fan != 0) {
        long real_time_now = 3600 * currentTime.getHour() + 60 * currentTime.getMinutes() + currentTime.getSeconds();
        long time_end_fan = time_last_fan + 1000 * cfg.minTimeOn;
        long delta = time_end_fan - real_time_now;
        if (delta > 0) {
          bathroom_timer = millis() + 1000 * delta;
          on_fan = true;
        }
    }
    Serial.print("average_dew_point ");
    Serial.println(average_dew_point);
    Serial.print("bathroom_timer ");
    Serial.println(bathroom_timer);
}

static void update_icons(int include_menu)
{
#ifdef WIFI
    if (wifi_status == WL_CONNECTED) {
      IPAddress ip = WiFi.localIP();
      if (ip[0] != 0) {
        if (server_running) {
            if (setRTC) {
              u8g2.drawBitmap(4, 2, 2, 8, icon_wifi_16x8);
            } else {
              u8g2.drawBitmap(4, 2, 2, 8, icon_wifi_no_rtc_16x8);
            }
        } else {
           u8g2.drawBitmap(4, 2, 2, 8, icon_wifi_ip_16x8);
        }
      } else {
           u8g2.drawBitmap(4, 2, 2, 8, icon_wifi_no_ip_16x8);
      }
    }
#endif

  u8g2.drawBitmap(20, 1, 1, 8,
                  heater_on_or_cooldown() ? 
                    (heater_on ? icon_heater_on_8x8 : icon_heater_cooldown_8x8)
                    : icon_heater_off_8x8);

  if (cfg.bathroom && lightSwitchOn) {
    u8g2.drawBitmap(36, 1, 2, 8,
                    icon_light_switch_16x8);
  }

    if (cfg.hasFan) {
      u8g2.drawBitmap(110, 2, 2, 16, on_fan ? icon_fan_on_16x16 : icon_fan_off_16x16);
      if (force_fan) {
        u8g2.drawLine(111, 19, 124,19);
      }
    }
    if (cfg.hasDehumidifier) {
      u8g2.drawBitmap(110, 25, 2, 16, on_dehumidifier ? icon_dehumidifier_on_16x16 : icon_dehumidifier_off_16x16);
      if (force_dehumidifier) {
        u8g2.drawLine(111, 42, 124,42);
      }
    }
    if (include_menu) {
      u8g2.drawBitmap(110, 48, 2, 16, icon_menu_16x16);
    }
}

static void wifi_loading_screen()
{
   u8g2.clearBuffer(); 
   u8g2.setFont(u8g2_font_5x7_tf);
   u8g2.drawStr(1,32,"Connecting to Wifi...");
   u8g2.drawStr(1,41, SECRET_SSID); 
   update_icons(0 /* include_menu*/);
   u8g2.sendBuffer();
}

static void update_main_screen()
{
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_helvB14_tf);
    char buf[20];
    int t = (int)(temp*10);
    sprintf(buf, "%d.%dC %d%%", t/10, t%10, (int)humidity);
    u8g2.drawStr(12,23,buf);

    if (!cfg.bathroom) {
      // Normal mode
      t = (int)(temp_ext*10);
      u8g2.setFont(u8g2_font_5x7_tf);
      sprintf(buf, "Out: %d.%dC %d%%", t/10, t%10, (int)humidity_ext);
    } else {
      // Bathroom mode
      float dew = calc_dew_point(temp, humidity);
      u8g2.setFont(u8g2_font_tiny5_tr);
      sprintf(buf, "Dew point: %.1fC Avg: %.1fC", dew, average_dew_point);
    }
    u8g2.drawStr(12,63,buf);

    draw_chart(27, 53);
    // u8g2.drawFrame(0,16,128,48);
    update_icons(1 /* include_menu*/);
    u8g2.sendBuffer();
}

static float calc_dew_point(float temp, float humidity)
{
    float u = log(humidity/100) + 17.625 * temp / (243.04 + temp);
    return (243.04 * u) / (17.624 - u);
}

static void update_detail_screen()
{
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_5x7_tf);

    char buf[20];

#ifdef WIFI
    IPAddress ip = WiFi.localIP();
    sprintf(buf, "IP: %d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    u8g2.drawStr(2,20, buf);
#endif

    int t = (int)(temp*10);
    float dew = calc_dew_point(temp, humidity);

    u8g2.setFont(u8g2_font_tiny5_tr);
    u8g2.drawStr(2,31,"IN");
    u8g2.setFont(u8g2_font_5x7_tf);
    sprintf(buf, "%d.%dC %d%% Dew: %.1fC", t/10, t%10, (int)humidity, dew);
    u8g2.drawStr(2,40,buf);

    t = (int)(temp_ext*10);
    dew = calc_dew_point(temp_ext, humidity_ext);

    if (!cfg.bathroom) {
      u8g2.setFont(u8g2_font_tiny5_tr);
      u8g2.drawStr(2,51,"OUT");
      u8g2.setFont(u8g2_font_5x7_tf);
      sprintf(buf, "%d.%dC %d%% Dew: %.1fC", t/10, t%10, (int)humidity_ext, dew);
      u8g2.drawStr(2,60,buf);
    }
    // u8g2.drawFrame(0,16,128,48);
    update_icons(1 /* include_menu */);
    u8g2.sendBuffer();
}

#define NUM_FORCE_DURATIONS 5
#define TIME_MIN 60 * 1000
const int force_durations[NUM_FORCE_DURATIONS] = {1, 15 * TIME_MIN, 60 * TIME_MIN, 120 * TIME_MIN, 0};
const char *force_durations_str[NUM_FORCE_DURATIONS] = {
    /* Disable: only if currently forced */ "0 secs", "15 mins", "1 hour", "2 hours", "Cancel"
};

int force_duration_idx = 0;
int force_num = 0;                // which force screen are we on
uint32_t force_screen_timer = 0;  // return to normal screen after 1 minute

static void update_force_screen()
{
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_5x7_tf);

    char buf[32];
    sprintf(buf, "Force %s", (force_num == 1) ? "fan" : "dehumidifier"),

    u8g2.drawStr(2, 30, buf);
    u8g2.drawStr(2, 40, force_durations_str[force_duration_idx]);
    if (force_num == 1) {
      u8g2.drawLine(50, 35, 70,35);
      u8g2.drawLine(70, 35, 70,10);
      u8g2.drawLine(70, 10, 108,10);
    } else {
      u8g2.drawLine(50, 35, 108,35);
    }

    update_icons(0 /* include_menu */);
    if (force_duration_idx < NUM_FORCE_DURATIONS-1) {
        u8g2.drawStr(112, 60, "OK");
    } else {
       u8g2.drawStr(92, 60, "CANCEL");
    }
    u8g2.sendBuffer();
}

static void html_directory(WiFiClient client, File root, const char *dirname)
{
    // Serial.print("html_directory: ");
    // Serial.println(dirname);
    while (true)
    {
      File entry = root.openNextFile();

      if (!entry)
        break;

      // if (!entry.isDirectory())
      {
        // Serial.print("Found ");
        // Serial.println(entry.name());
        client.print("<p><a href=\"http://");
        IPAddress ip = WiFi.localIP();
        client.print(ip);
        client.print("/");
        client.print(dirname);
        if (dirname[0] != 0) {
          client.print("/");
        }
        client.print(entry.name());
        client.print("\">");
        client.print(entry.name());
        client.println("</p>");
      }
      entry.close();
    }
    root.close();
}

static void send_404(WiFiClient &client) {
  client.println(
    "HTTP/1.1 404 Not Found\r\n"
    "Connection: close\r\n");
}

static void redirect_to_home(WiFiClient &client) {
    client.println(
        "HTTP/1.1 303 See Other\r\n"
        "Location: /\r\n"
        "Connection: close\r\n");
}

static void send_500(WiFiClient &client, const char *msg) {
  client.println(
    "HTTP/1.1 500 Internal Server Error\r\n"
    "Content-Type: text/plain; charset=utf-8\r\n"
    "Connection: close\r\n");
  client.println(msg);
}

static void json_escape(char *out, const char *s, int n) {
  for (const char *p = s; *p; p++) {
    n -= 2;
    if (n < 1) {
      break;
    }
    char c = *p;
    switch (c) {
      case '\\': *out++ = '\\'; *out++ = '\\'; break;
      case '\"': *out++ = '\\'; *out++ = '"'; break;
      case '\n': *out++ = '\\'; *out++ = 'n'; break;
      case '\r': *out++ = '\\'; *out++ = 'r'; break;
      case '\t': *out++ = '\\'; *out++ = 't'; break;
      default:
        if ((unsigned char)c < 32)
          *out++ = ' ';
        else 
          *out++ = c;
    }
  }
  *out = 0;
}

void show_config_json(WiFiClient &client) {
  char hostname_escaped[64];
  char description_escaped[96];
  char ntfy_server_escaped[64];
  char buf[2048];

  json_escape(description_escaped, cfg.description, sizeof(description_escaped));
  json_escape(hostname_escaped, cfg.hostname, sizeof(hostname_escaped));
  json_escape(ntfy_server_escaped, cfg.ntfyServer, sizeof(ntfy_server_escaped));

  int n = snprintf(buf, sizeof(buf),
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json; charset=utf-8\r\n"
      "Cache-Control: no-store\r\n"
      "Connection: close\r\n"
      "\r\n"
      "{\"description\":\"%s\""
      ",\"hostname\":\"%s\""
      ",\"hasFan\":%s"
      ",\"hasDehumidifier\":%s"
      ",\"lightThresholdOn\":%d"
      ",\"lightThresholdOff\":%d"
      ",\"humidityTargetFanOn\":%d"
      ",\"humidityTargetFanOff\":%d"
      ",\"humidityTargetDehumidifierOn\":%d"
      ",\"humidityTargetDehumidifierOff\":%d"
      ",\"minTimeOn\":%d"
      ",\"minTimeOff\":%d"
      ",\"wifiTurnOff\":%d"
      ",\"loggingInterval\":%d"
      ",\"rtcScalePPM\":%d"
      ",\"fanOnlyDewPointDelta\":%.1f"
      ",\"fanAssistDewPointDelta\":%.1f\r\n"
      ",\"ntfyServer\":\"%s\""
      ",\"ntfyTopic\":\"%s\""
      ",\"gitCommitId\":\"%08x\"\r\n"
      ",\"gitDirty\":%s"
      ",\"wdtMaxDelta\":%d}\r\n",
      description_escaped,
      hostname_escaped,
      cfg.hasFan ? "true" : "false",
      cfg.hasDehumidifier ? "true" : "false",
      cfg.lightThresholdOn,
      cfg.lightThresholdOff,
      cfg.humidityTargetFanOn,
      cfg.humidityTargetFanOff,
      cfg.humidityTargetDehumidifierOn,
      cfg.humidityTargetDehumidifierOff,
      cfg.minTimeOn,
      cfg.minTimeOff,
      cfg.wifiTurnOff,
      cfg.loggingInterval,
      cfg.rtcScalePPM,
      cfg.fanOnlyDewPointDeltaX10 * 0.1,
      cfg.fanAssistDewPointDeltaX10 * 0.1,
      ntfy_server_escaped,
      cfg.ntfyTopic,
      (int)GIT_COMMIT_ID,
      GIT_DIRTY ? "true" : "false",
      Watchdog.getMaxDelta());
  
  Watchdog.clearMaxDelta();

  if (n >= (int)sizeof(buf))
      n = sizeof(buf) - 1; // truncated
  if (n > 0)
      client.write((const uint8_t*)buf, (size_t)n);
}

static void show_status_json(WiFiClient client)
{
  char buf[512];

  // Compute dew points once here
  float dew_in  = calc_dew_point(temp, humidity);
  float dew_out = calc_dew_point(temp_ext, humidity_ext);
  float dew_delta = dew_in - dew_out;

  RTCTime currentTime = getCorrectedRTCTime();
  String ts = String(currentTime);

  char a[16], b[16], c[16], d[16], e[16], f[16], g[16];
  const char *pa, *pb, *pc, *pd, *pe, *pf, *pg;

  if (isfinite(temp)) { snprintf(a, 16, "%.1f", temp); pa = a; } else { pa = "null"; }
  if (isfinite(humidity)) { snprintf(b, 16, "%.0f", humidity); pb = b; } else { pb = "null"; }
  if (isfinite(dew_in)) { snprintf(c, 16, "%.1f", dew_in); pc = c; } else { pc = "null"; }
  if (isfinite(temp_ext)) { snprintf(d, 16, "%.1f", temp_ext); pd = d; } else { pd = "null"; }
  if (isfinite(humidity_ext)) { snprintf(e, 16, "%.0f", humidity_ext); pe = e; } else { pe = "null"; }
  if (isfinite(dew_out)) { snprintf(f, 16, "%.1f", dew_out); pf = f; } else { pf = "null"; }
  if (isfinite(dew_delta)) { snprintf(g, 16, "%.1f", dew_delta); pg = g; } else { pg = "null"; }

  int n = snprintf(buf, sizeof(buf),
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json\r\n"
      "Cache-Control: no-cache\r\n"
      "Connection: close\r\n"
      "\r\n"
      "{\"time\":\"%s\","
      "\"in\":{\"t\":%s,\"h\":%s,\"dew\":%s},"
      "\"out\":{\"t\":%s,\"h\":%s,\"dew\":%s},"
      "\"fan\":%s,\"dehum\":%s,\"forceFan\":%s,"
      "\"forceDehum\":%s,\"nanCount\":%d,\"dewDelta\":%s,"
      "\"extHeaterOnOrCooldown\":%s,"
      "\"lux\":%.2f}\r\n",
      ts.c_str(),
      pa, pb, pc, pd, pe, pf,
      on_fan ? "true" : "false", on_dehumidifier ? "true" : "false", force_fan ? "true" : "false",
      force_dehumidifier ? "true" : "false", nanCount, pg,
      heater_on_or_cooldown() ? "true" : "false",
      lux);

  if (n >= (int)sizeof(buf))
      n = sizeof(buf) - 1; // truncated
  if (n > 0)
      client.write((const uint8_t*)buf, (size_t)n);
}

static void show_list_json(WiFiClient client, const char *dirArg)
{
  // dirArg is URL-decoded path like "/" or "/2026/03"
  // Basic safety: must start with '/'
  String dir = dirArg && dirArg[0] ? String(dirArg) : String("/");
  if (dir[0] != '/') dir = "/" + dir;

  // Normalize: remove trailing slash except root
  if (dir.length() > 1 && dir.endsWith("/")) dir.remove(dir.length()-1);

  File d = SD.open(dir.c_str());
  if (!d || !d.isDirectory()) {
    client.println(
      "HTTP/1.1 404 Not Found\r\n"
      "Content-Type: application/json\r\n"
      "Connection: close\r\n"
      "\r\n"
      "{\"error\":\"not a directory\"}");
    return;
  }

  // parent path
  String parent = "/";
  if (dir != "/") {
    int slash = dir.lastIndexOf('/');
    parent = (slash <= 0) ? "/" : dir.substring(0, slash);
  }

  char outbuf[1024];
  char *p = outbuf;
  int m = sizeof(outbuf)-1;

  int n = snprintf(p, m, 
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json; charset=utf-8\r\n"
      "Cache-Control: no-cache\r\n"
      "Connection: close\r\n"
      "\r\n"
      "{\"dir\":\"%s\","
      "\"parent\":\"%s\","
      "\"entries\":[",
      dir.c_str(),
      parent.c_str());
  p += n;
  m -= n;

  bool first = true;
  while (true) {
    File e = d.openNextFile();
    if (!e) break;

    if (!first) {
      *p++ = ',';
      m--;
    }
    first = false;

    const char *filename = e.name();
    bool isDir = e.isDirectory();

    String name = String(filename);

    if (m < 9 + (int)strlen(filename) + 2
            + 8 + (int)dir.length() + 1 + (int)strlen(filename) + 2
            + 8 + 4 + 1
            + 9 + 10 + 1 + 2 + /* safety */ 32) {
      // May not fit, so write out buffer so far
      client.write((uint8_t*)outbuf, p - outbuf);
      p = outbuf;
      m = sizeof(outbuf)-1;
    }

    n = snprintf(p, m,
      "{\"name\":\"%s\","
      "\"path\":\"%s%s%s\","
      "\"type\":\"%s\"",
        filename,
        dir.c_str(),
        (dir == "/") ? "" : "/",
        filename,
        isDir ? "dir" : "file");
    p += n;
    m -= n;

    if (!isDir) {
      n = snprintf(p, m,
        ",\"size\":%d",
        (int)e.size());
      p += n;
      m -= n;
    }
    *p++ = '}';
    m--;

    e.close();
  }

  d.close();
  *p++ = ']';
  *p++ = '}';
  *p++ = '\r';
  *p++ = '\n';
  client.write((uint8_t*)outbuf, p - outbuf);
}

static bool read_line(WiFiClient &client, String &out, unsigned long timeout_ms = 1000) {
  out = "";
  unsigned long t0 = millis();
  while ((millis() - t0) < timeout_ms) {
    while (client.available()) {
      char c = client.read();
      if (c == '\r') continue;
      if (c == '\n') return true;
      out += c;
      if (out.length() > 512) return true; // safety
    }
    yield();
  }
  return out.length() > 0;
}

static int parse_content_length(const String &h) {
  // expects "Content-Length: 123"
  int idx = h.indexOf(':');
  if (idx < 0) return -1;
  return h.substring(idx + 1).toInt();
}

static String get_query_param(const String &path, const char *key) {
  // path like "/upload?name=/index.html"
  int q = path.indexOf('?');
  if (q < 0) return "";
  String qs = path.substring(q + 1);
  String k = String(key) + "=";
  int p = qs.indexOf(k);
  if (p < 0) return "";
  p += k.length();
  int e = qs.indexOf('&', p);
  String v = (e < 0) ? qs.substring(p) : qs.substring(p, e);

  // minimal URL decode for %xx and '+'
  String out = "";
  for (int i = 0; i < (int)v.length(); i++) {
    char c = v[i];
    if (c == '+') c = ' ';
    if (c == '%' && i + 2 < (int)v.length()) {
      auto hex = [](char x)->int {
        if (x>='0'&&x<='9') return x-'0';
        if (x>='a'&&x<='f') return 10 + x-'a';
        if (x>='A'&&x<='F') return 10 + x-'A';
        return 0;
      };
      c = (char)((hex(v[i+1])<<4) | hex(v[i+2]));
      i += 2;
    }
    out += c;
  }
  return out;
}

static void handle_upload(WiFiClient &client, const String &path) {
  // Read headers
  int contentLen = -1;
  String line;
  while (read_line(client, line)) {
    if (line.length() == 0) break; // end headers
    if (line.startsWith("Content-Length:") || line.startsWith("Content-length:")) {
      contentLen = parse_content_length(line);
    }
  }

  if (contentLen <= 0) {
    send_500(client, "Missing/invalid Content-Length");
    return;
  }

  String name = get_query_param(path, "name");
  if (name.length() == 0) name = "/index.html";

  // Safety: only allow writing under root and forbid directory traversal
  /*if (name[0] != '/' || name.indexOf("..") >= 0) {
    send_500(client, "Bad name");
    return;
  }*/

  // Write body to SD
  if (SD.exists(name.c_str())) {
    SD.remove(name.c_str());
  }   

  Serial.print("Upload ");
  Serial.println(name.c_str());

  File f = SD.open(name.c_str(), FILE_WRITE);
  if (!f) { send_500(client, "SD open for write failed"); return; }

  int remaining = contentLen;
  uint8_t buf[256];
  unsigned long t0 = millis();
  while (remaining > 0) {
    int n = client.read(buf, (remaining > (int)sizeof(buf)) ? (int)sizeof(buf) : remaining);
    if (n > 0) {
      f.write(buf, n);
      remaining -= n;
      t0 = millis();
    } else {
      if (millis() - t0 > 2000) { // timeout waiting for body
        f.close();
        send_500(client, "Upload timeout");
        return;
      }
      yield();
    }
  }

  f.close();

  // Reply
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Connection: close");
  client.println();
  client.print("{\"ok\":true,\"bytes\":");
  client.print(contentLen);
  client.print(",\"name\":\"");
  client.print(name);
  client.println("\"}");
}

static void handle_heater(WiFiClient &client, const String &body) {
    Serial.print("handle_heater ");
    Serial.println(body);
    int eq = body.indexOf("on=");
    if (eq < 0) { httpText(client, 400, "missing command"); return; }

  String p = body.substring(eq + 3);
  int amp = p.indexOf('&');
  const char *response = 0;
  if (amp >= 0) p = p.substring(0, amp);

    if (p == "on" || p == "1") {
      if (!heater_start) {
        heater_on = true;
        heater_start = millis();

        if (!cfg.bathroom) {
          sht31exterior.heater(true);
        } else {
          sht31interior.heater(true);
        }
        Serial.println("Turned heater on");
        response = "Heater turned on";
      } else {
        response = "Heater during cooldown";
      }
    } else {
      heater_on = false;

      if (!cfg.bathroom) {
        sht31exterior.heater(false);
      } else {
        sht31interior.heater(false);
      }
      Serial.println("Turned heater off");
      response = "Heater turned off";
    }

  httpText(client, 200, response);
}

static bool deleteRecursive(const char* path) {
  File f = SD.open(path);
  if (!f) return false;

  if (!f.isDirectory()) {
    f.close();
    return SD.remove(path);
  }

  // Directory: delete children first
  while (true) {
    File entry = f.openNextFile();
    if (!entry) break;

    char child[256];
    // Build "path/entryname"
    snprintf(child, sizeof(child), "%s/%s", path, entry.name());

    bool isDir = entry.isDirectory();
    entry.close();

    bool ok = isDir ? deleteRecursive(child) : SD.remove(child);
    if (!ok) {
      f.close();
      return false;
    }
  }
  f.close();

  // Remove the now-empty directory itself
  return SD.rmdir(path);

  // If SD.rmdir() doesn't exist in your core, see section (3) below (SdFat).
  return false;
}

static String urlDecode(const String& s) {
  String out;
  out.reserve(s.length());
  for (int i = 0; i < (int)s.length(); i++) {
    char c = s[i];
    if (c == '+') out += ' ';
    else if (c == '%' && i + 2 < (int)s.length()) {
      char h1 = s[i+1], h2 = s[i+2];
      auto hex = [](char x)->int {
        if (x>='0'&&x<='9') return x-'0';
        if (x>='a'&&x<='f') return x-'a'+10;
        if (x>='A'&&x<='F') return x-'A'+10;
        return -1;
      };
      int a = hex(h1), b = hex(h2);
      if (a >= 0 && b >= 0) { out += char((a<<4) | b); i += 2; }
      else out += c;
    } else out += c;
  }
  return out;
}

static bool pathSafe(const String& p) {
  // keep it simple: must be absolute and no ".."
  if (p.length() == 0) return false;
  if (p[0] != '/') return false;
  if (p.indexOf("..") != -1) return false;
  return true;
}

static void httpText(WiFiClient& client, int code, const char* msg) {
  client.print("HTTP/1.1 ");
  client.print(code);
  client.println(code==200 ? " OK" : (code==400 ? " Bad Request" : " Error"));
  client.println("Content-Type: text/plain; charset=utf-8");
  client.println("Cache-Control: no-cache");
  client.println("Connection: close");
  client.println();
  client.println(msg);
}

#ifdef ALLOW_DELETE_VIA_WEB
static void handle_delete(WiFiClient& client, const String& body) {
  // Expect: path=/some/file
  int eq = body.indexOf("path=");
  if (eq < 0) { httpText(client, 400, "missing path"); return; }

  String p = body.substring(eq + 5);
  int amp = p.indexOf('&');
  if (amp >= 0) p = p.substring(0, amp);
  p = urlDecode(p);

  if (!pathSafe(p)) { httpText(client, 400, "unsafe path"); return; }
  if (p == "/") { httpText(client, 400, "refuse to delete /"); return; }

  Serial.print("delete ");
  Serial.println(p.c_str());

  bool ok = deleteRecursive(p.c_str());
  if (!ok) { httpText(client, 500, "delete failed"); return; }

  httpText(client, 200, "deleted");
}
#endif


static void show_config(WiFiClient client)
{
  // --- Page head (uses shared SD CSS) ---
  client.println(
    "HTTP/1.1 200 OK\r\n"
    "Content-type:text/html; charset=utf-8\r\n"
    "Cache-Control: no-cache\r\n"
    "Connection: close\r\n"
    "\r\n"
    "<!doctype html><html><head>"
    "<meta name='viewport' content='width=device-width, initial-scale=1'>"
    "<link rel='stylesheet' href='/app.css'>"
    "<title>Config</title>"
    "</head><body>"
    "<div class='wrap'>"
    "<div class='top'>"
    "<div class='title'>Config</div>"
    "<div class='time'><a href='/'>Back</a></div>"
    "</div>"
    "<form method='POST' action='/save'>");

  
  // --- Hardware / identity ---
  {
    char b[2048];

    int n = snprintf(
      b, sizeof(b),
      "<div class='card' style='margin-top:14px'>"
        "<div class='k'>Identity &amp; hardware</div>"
        "<div class='row' style='margin-top:12px;align-items:center'>"
          "<div class='sub' style='flex:1'>Description (mDNS)</div>"
          "<div style='margin-top:1px'>"
            "<input type='text' style='width:180px' name='description' maxlength='31' value='%s'>"
          "</div>"
        "</div>"
        "<div class='row' style='margin-top:12px;align-items:center'>"
          "<div class='sub' style='flex:1'>Hostname (mDNS)</div>"
          "<div style='margin-top:1px'>"
            "<input type='text' style='width:180px' name='hostname' maxlength='31' value='%s'>"
          "</div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>Fan connected</div>"
          "<div><input type='checkbox' name='hasFan' %s></div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>Dehumidifier connected</div>"
          "<div><input type='checkbox' name='hasDehumidifier' %s></div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>Desiccant dehumidifier</div>"
          "<div><input type='checkbox' name='desiccantDehumidifier' %s></div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>ntfy server</div>"
          "<div><input type='text' name='ntfyServer' maxlength='95' value='%s' placeholder='https://ntfy.sh/'></div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>ntfy topic</div>"
          "<div><input type='text' name='ntfyTopic' maxlength='63' value='%s' placeholder='my-secret-topic'></div>"
        "</div>"
        "<div class='row' style='margin-top:10px;align-items:center'>"
          "<div class='sub' style='flex:1'>Firmware version</div>"
          "<div class='k'>%08x%s</div>"
        "</div>"
      "</div>",
      cfg.description,
      cfg.hostname,
      cfg.hasFan ? "checked" : "",
      cfg.hasDehumidifier ? "checked" : "",
      cfg.desiccantDehumidifier ? "checked" : "",
      cfg.ntfyServer,
      cfg.ntfyTopic,
      (int)GIT_COMMIT_ID,
      GIT_DIRTY ? "-dirty" : ""
    );
    Serial.print("Config len: ");
    Serial.println(n);
    if (n > 0) client.write((const uint8_t*)b, (size_t)n);
  }

auto row = [&](int idx) {
   char b[400];
   int n;
   if (!configLabels[idx].isX10) {
      // Normal case: an integer
      n = snprintf(
        b, sizeof(b),
        "<div class='row' style='margin-top:12px;align-items:center'>"
          "<div class='sub' style='flex:1'>%s (%d…%d)</div>"
          "<div style='margin-top:1px'>"
            "<input type='number' inputmode='numeric' style='width:110px' name='%s' min='%d' max='%d' value='%d'>"
          "</div>"
        "</div>\n",
        configLabels[idx].longDesc,
        configLabels[idx].minval, configLabels[idx].maxval,
        configLabels[idx].label,
        configLabels[idx].minval, configLabels[idx].maxval,
        *configLabels[idx].valptr
      );
   } else {
    // dew point deltas are integers, but multiplied by 10
    n = snprintf(
      b, sizeof(b),
      "<div class='row' style='margin-top:12px;align-items:center'>"
        "<div class='sub' style='flex:1'>%s (%.1f…%.1f)</div>"
        "<div style='margin-top:1px'>"
          "<input type='number' step='0.1' style='width:110px' name='%s' min='%.1f' max='%.1f' value='%.1f'>"
        "</div>"
      "</div>\n",
      configLabels[idx].longDesc,
      configLabels[idx].minval * 0.1, configLabels[idx].maxval * 0.1,
      configLabels[idx].label,
      configLabels[idx].minval * 0.1, configLabels[idx].maxval * 0.1,
      (*configLabels[idx].valptr) * 0.1
    );
   }
    if (n > 0)
      client.write((const uint8_t*)b, (size_t)n);
  };

  if (!cfg.bathroom) {
    // --- Sections (by current configLabels order) ---
    client.println("<div class='card' style='margin-top:14px'>"
                  "<div class='k'>Humidity targets</div>");
    row(2); // humidityTargetFanOn
    row(3); // humidityTargetFanOff
    row(4); // humidityTargetDehumidifierOn
    row(5); // humidityTargetDehumidifierOff
    row(13); // ntfyHumidityThreshold
    client.println("</div>");

    client.println("<div class='card' style='margin-top:14px'>"
                  "<div class='k'>Dew-point logic</div>");
    row(11); // fanOnlyDewPointDeltaX10
    row(12); // fanAssistDewPointDeltaX10
    client.println("</div>");
  } else {
    client.println("<div class='card' style='margin-top:14px'>"
                  "<div class='k'>Bathroom mode</div>");
    row(2); // humidityTargetFanOn
    row(15); // bathroomTimePeriodMins
    row(16); // bathroomDewPointDelta
    client.println("</div>");
  }

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Timing</div>");
  row(6); // minTimeOn
  row(7); // minTimeOff
  row(9); // loggingInterval
  row(14); // loggingDeltaHumidity
  client.println("</div>");

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>WiFi</div>");
  row(8); // wifiTurnOff
  row(0); // lightThresholdOn
  row(1); // lightThresholdOff
  client.println("</div>");

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Timekeeping</div>");
  row(10); // rtcScalePPM
  client.println("</div>");
  // --- Actions ---
  client.println("<div class='row' style='margin-top:14px'>"
                 "<button class='btn' type='submit'>Save</button>");
  if (!ntfyCanSendToday()) {
     client.println("<button class='btn' type='submit' name='resetNtfyNow' value='1'>Save + Reset ntfy</button>");
  }
  client.println("<a class='btn' href='/'>Cancel</a>"
                 "</div>"
                 "</form>"
                  "</div></body></html>");
  client.println();
}

static bool isTodaysCsvPath(const char* path){
  RTCTime t = getCorrectedRTCTime();

  char today[32];
  snprintf(today, sizeof(today), "%04d/%02d/%02d.CSV",
           t.getYear(), Month2int(t.getMonth()), t.getDayOfMonth());

  return (strcasecmp(path, today) == 0);
}

static const char* getContentType(const char *name, bool &cacheable)
{
  const char *ext = strrchr(name, '.');
  cacheable = true; // Default  cacheable
  if (!ext) return "application/octet-stream";

  ext++; // skip the dot

  if (strcasecmp(ext, "html") == 0 || strcasecmp(ext, "htm") == 0)
    return "text/html; charset=utf-8";
  if (strcasecmp(ext, "css") == 0)
    return "text/css";
  if (strcasecmp(ext, "js") == 0)
    return "application/javascript";
  if (strcasecmp(ext, "json") == 0)
    return "application/json";
  if (strcasecmp(ext, "csv") == 0)
    return "text/plain"; // Not "text/csv" to see in browser rather than downloading
  if (strcasecmp(ext, "txt") == 0)
    return "text/plain";
  if (strcasecmp(ext, "png") == 0)
    return "image/png";
  if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0)
    return "image/jpeg";
  if (strcasecmp(ext, "gif") == 0)
    return "image/gif";
  if (strcasecmp(ext, "ico") == 0)
    return "image/x-icon";
  if (strcasecmp(ext, "svg") == 0)
    return "image/svg+xml";
  if (strcasecmp(ext, "log") == 0) {
    cacheable = false;
    return "text/plain";
  }

  return "text/plain"; // default fallback
}

static void show_file(WiFiClient client, const char *name)
{
     // HTTP headers always start with a response code (e.g. HTTP/1.1 200 OK)
    // and a content-type so the client knows what's coming, then a blank line:

    // Serial.print("Reading file: ");
    // Serial.println(name);
    if (!SD.exists(name)) {
        send_404(client);
        return;
    }

    File file = SD.open(name); // , FILE_READ);
    if (file) {
      if (file.isDirectory()) {
        // Directory
        client.println(
          "HTTP/1.1 200 OK\r\n"
          "Content-type:text/html\r\n"
          "Connection: close\r\n"
          "\r\n"
          "<html><body>");
        html_directory(client, file, name);
        client.print("</p></body></html>");

        // The HTTP response ends with another blank line:
        client.println();
      } else {
        // Normal file
        bool cacheable;
        const char *ctype = getContentType(name, cacheable);
        client.print(
          "HTTP/1.1 200 OK\r\n"
          "Content-Type: ");
        client.println(ctype);

        // Special case: today's CSV should NOT be cached
        const char *ext = strrchr(name, '.');
        if (ext && strcasecmp(ext+1, "csv") == 0 && isTodaysCsvPath(name)) {
          cacheable = false;
        }

        if (cacheable) {
          client.println("Cache-Control: public, max-age=31536000, immutable");
        } else {
          client.println("Cache-Control: no-cache");
        }
        client.println("Connection: close");
        client.println();
        char buf[2048];

        int len;
        while ((len = file.read(buf, sizeof(buf))) > 0)
        {
          Watchdog.poll();
          if (!client.connected()) {
            break;
          }
          client.write((uint8_t*)buf, len);
          yield();
        }
      }
      file.close();
    }
    client.println();
}

static void parseConfig(String line)
{
    const char *p = line.c_str();

    // Checkboxes are omitted when unchecked, so we default to 0 and set to 1 if present.
    uint8_t newHasFan = 0;
    uint8_t newHasDehumidifier = 0;
    uint8_t newDesiccantDehumidifier = 0;

    while (*p != 0) {
        String label = "";
        String valstr = "";
        const char *q = p;
        while (*q && *q != '=' && *q != '&' ) {
          label = label + *q;
          q++;
        }
        // p..q is the name
        if (*q == '=') {
          const char *r = q+1;
          while (*r && *r != '&') {
            valstr = valstr + *r;
            r++;
          }
          if (*r) {
            p = r+1;
          } else {
            p = r;
          }

          // --- New fields ---
          if (label == "description") {
            String decoded = urlDecode(valstr);
            decoded.toCharArray(cfg.description, sizeof(cfg.description));
            continue;
          }
          if (label == "ntfyServer") {
            String decoded = urlDecode(valstr);
            decoded.toCharArray(cfg.ntfyServer, sizeof(cfg.ntfyServer));
            continue;
          }
          if (label == "resetNtfyNow") {
            resetNtfyDailyLimit();
            continue;
          };
          if (label == "ntfyTopic") {
            valstr.toCharArray(cfg.ntfyTopic, sizeof(cfg.ntfyTopic));
            continue;
          }
          if (label == "hostname") {
            String decoded = urlDecode(valstr);
            decoded.toCharArray(cfg.hostname, sizeof(cfg.hostname));
            sanitizeHostnameInPlace(cfg.hostname, sizeof(cfg.hostname));
            continue;
          }
          else if (label == "hasFan") {
            newHasFan = 1;
            continue;
          }
          else if (label == "hasDehumidifier") {
            newHasDehumidifier = 1;
            continue;
          }
          else if (label == "desiccantDehumidifier") {
            newDesiccantDehumidifier = 1;
            continue;
          }

          // --- Existing numeric fields ---
          int i;
          for(i = 0; i < NUM_CONFIG_LABELS; i++) {
              if (strcmp(label.c_str(), configLabels[i].label) == 0) {
                  if (!configLabels[i].isX10) {
                    // Normal case: an integer
                    *configLabels[i].valptr = atoi(valstr.c_str());
                  } else {
                    *configLabels[i].valptr = (int)round(10 * atof(valstr.c_str()));
                  }
                  break;
              }
          }
        } else {
          p = q; // Shouldn't happen
        }
    }

    // Apply checkbox values (unchecked boxes are absent, so remain 0)
    cfg.hasFan = newHasFan;
    cfg.hasDehumidifier = newHasDehumidifier;
    cfg.desiccantDehumidifier = newDesiccantDehumidifier;

    if (!cfg.hasFan) {
      on_fan = false;
      force_fan = false;
    }
    if (!cfg.hasFan) {
      on_dehumidifier = false;
      force_dehumidifier = false;
    }

    saveConfig();
    printConfig();
}



static bool parseCsv13(const char* s,
                       int &y,int &mo,int &da,int &hh,int &mm,int &ss,
                       float &ti,float &hi,float &to,float &ho,
                       int &fan,int &dehum,int &nan)
{
  // Helper to skip a comma if present
  auto skipComma = [&](const char* &p) {
    if (*p == ',') p++;
  };

  const char* p = s;
  char* endp = nullptr;

  // ints
  y   = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  mo  = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  da  = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  hh  = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  mm  = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  ss  = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);

  // floats (use strtod; cast to float)
  ti  = (float)strtod(p, &endp); if (endp==p) return false; p=endp; skipComma(p);
  hi  = (float)strtod(p, &endp); if (endp==p) return false; p=endp; skipComma(p);
  to  = (float)strtod(p, &endp); if (endp==p) return false; p=endp; skipComma(p);
  ho  = (float)strtod(p, &endp); if (endp==p) return false; p=endp; skipComma(p);

  // ints
  fan   = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  dehum = (int)strtol(p, &endp, 10); if (endp==p) return false; p=endp; skipComma(p);
  nan   = (int)strtol(p, &endp, 10); if (endp==p) return false;

  return true;
}

static void show_series_json(WiFiClient &client, const char *pathCsv, int maxPoints)
{
  char inbuf[256], outbuf[2048];
  File f = SD.open(pathCsv);
  if (!f) { send_404(client); return; }

  // Build output in outbuf
  char *p = outbuf;
  int m = sizeof(outbuf)-1;
  const bool today = isTodaysCsvPath(pathCsv);

  int n = snprintf(p, m,
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/json\r\n"
    "Cache-Control: %s\r\n"
    "Connection: close\r\n\r\n"
    "{\"path\":\"%s\",\"points\":[",
    today ? "no-cache" : "public, max-age=31536000, immutable",
    pathCsv);
  p += n;
  m -= n;
  // skip header
  (void)f.readBytesUntil('\n', inbuf, sizeof(inbuf)-1);

  bool first = true;
  int idx = 0;

  while (f.available()) {
    Watchdog.poll();
    int n = f.readBytesUntil('\n', inbuf, sizeof(inbuf)-1);
    if (n < 10) {
      continue;
    }
    inbuf[n] = 0;
    if (n > 0 && inbuf[n-1] == '\r')
      inbuf[n-1] = 0;

    // parse using c-string
    float ti2, hi2, to2, ho2;
    int fan2, dehum2;
    // (use a small helper with sscanf on line.c_str())
    int y,mo,da,hh,mm,ss,nan;

    if (!parseCsv13(inbuf, y,mo,da,hh,mm,ss, ti2,hi2,to2,ho2, fan2,dehum2,nan)) {
      continue;
    }
    //Serial.println("ok");

    if (m < 2 + (8 + 1) * 7 + 10 ) {
      // May not fit, so write out buffer so far
      if (!client.connected()) {
        break;
      }
      client.write((uint8_t*)outbuf, p - outbuf);
      p = outbuf;
      m = sizeof(outbuf)-1;
      yield();
    }

    if (!first) {
      *p++ = ',';
      m--;
    }
    first = false;

    auto floatOrNullAndComma = [&](float val) {
      int n;
      if (isfinite(val)) {
        n = snprintf(p, m, "%.2f,", val);
      } else {
        n = snprintf(p, m, "null,");
      }
      p += n;
      m -= n;
    };

    // pack time as minutes since midnight (tiny) + values
    int tmin = hh*60 + mm;
    n = snprintf(p, m, "[%d,", tmin);
    p += n;  m -= n;
    floatOrNullAndComma(ti2);
    floatOrNullAndComma(hi2);
    floatOrNullAndComma(to2);
    floatOrNullAndComma(ho2);
    n = snprintf(p, m, "%d,%d]", fan2, dehum2);
    p += n;  m -= n;

    idx ++;
    if (maxPoints > 0 && idx >= maxPoints) {
      break;
    }
  }

  f.close();

  n = snprintf(p, m, "]}\r\n");
  p += n;
  client.write((uint8_t*)outbuf, p - outbuf);
}

static bool handle_web_server()
{
  #ifdef USE_MATRIX
 if (show_ip) {
    if (counter_matrix == 0) {
        counter_matrix = 10;

        IPAddress ip = WiFi.localIP();
        show_canvas(ip[part], part != 3);
        part = (part + 1) % 4;
    }
    counter_matrix --;
  }
  #endif /* USE_MATRIX */

  Watchdog.debug(100);
  WiFiClient client = server.available();   // listen for incoming clients
  bool setConfig = false;
  bool doDelete = false;
  bool doHeater = false;

  if (!client) {
    return false;         // Return if no client
  }

  // if you get a client,
  next_turn_off_wifi = millis() + 1000 * 60 * cfg.wifiTurnOff;
  Serial.println("new client");           // print a message out the serial port

  unsigned long start = millis();
  
  bool done = false;

  Watchdog.debug(101);
  while (!done && client.connected() && (millis() - start) < 1000) {

    char currentLine[256];
    int n = client.readBytesUntil('\n', currentLine, sizeof(currentLine)-1);
    currentLine[n] = 0;
    if (n > 0 && currentLine[n-1] == '\r') {
      currentLine[n-1] = 0;
    }

    // Finish on an empty line
    if (currentLine[0] == 0) {
      done = true;
      break;
    }

    // Process the line
    if (strncmp(currentLine, "GET /", 5) == 0) {
      char filename_only[256];
      char filename[256]; // with ? and everything afterwards
      const char *p = currentLine + 5;
      char *q = filename_only;
      char *r = filename;
      while (*p != ' ' && *p != 0 && *p != '?') {
        *q++ = *r++ = *p++;
      }
      while (*p != ' ' && *p != 0) {
        *r++ = *p++;
      }
      *q = 0;
      *r = 0;

      if (filename_only[0] == 0) {
        Serial.println("Show index.html");
          Watchdog.debug(102);
        show_file(client, "index.htm");
      } else if (strncmp(filename, "config.json", 11) == 0) {
          Watchdog.debug(103);
        show_config_json(client);
      } else if (strncmp(filename, "status.json", 11) == 0) {
          Watchdog.debug(104);
        show_status_json(client);
      }  else if (strncmp(filename, "series.json", 11) == 0) {
        Watchdog.debug(105);
          // extract ?path=... and ?max=...
          const char *q = strchr(filename, '?');

          String path = "/2026/03/04.CSV";   // default for testing
          int maxPoints = 300;

          if (q) {
        Watchdog.debug(106);
            const char *p;

            // path=
            p = strstr(q, "path=");
            if (p) {
              p += 5;
              path = "";
              while (*p && *p != '&') {
                char c = *p++;
                if (c == '+') c = ' ';
                if (c == '%' && isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1])) {
                  auto hex = [](char x)->int {
                    if (x>='0'&&x<='9') return x-'0';
                    if (x>='a'&&x<='f') return 10+x-'a';
                    if (x>='A'&&x<='F') return 10+x-'A';
                    return 0;
                  };
                  c = (char)((hex(p[0])<<4) | hex(p[1]));
                  p += 2;
                }
                path += c;
              }
            }
        Watchdog.debug(107);
            // max=
            p = strstr(q, "max=");
            if (p) {
              maxPoints = atoi(p + 4);
            }
          }

        Watchdog.debug(108);

          Serial.print("Series request: ");
          Serial.print(path);
          Serial.print(" points ");
          Serial.println(maxPoints);

        Watchdog.debug(109);
          show_series_json(client, path.c_str(), maxPoints);
        Watchdog.debug(110);
      } else if (strncmp(filename, "list.json", 9) == 0) {
        Watchdog.debug(111);
        // extract ?dir=...
        const char *q = strchr(filename, '?');
        String dir = "/";
        if (q) {
          // very small query parser: look for "dir="
          const char *p = strstr(q, "dir=");
          if (p) {
            p += 4;
            dir = "";
            while (*p && *p != '&') {
              char c = *p++;
              // minimal URL decode for %2F and %20 etc
              if (c == '+') c = ' ';
              if (c == '%' && isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1])) {
                auto hex = [](char x)->int {
                  if (x>='0'&&x<='9') return x-'0';
                  if (x>='a'&&x<='f') return 10+x-'a';
                  if (x>='A'&&x<='F') return 10+x-'A';
                  return 0;
                };
                c = (char)((hex(p[0])<<4) | hex(p[1]));
                p += 2;
              }
              dir += c;
            }
          }
        }
        Watchdog.debug(112);
        show_list_json(client, dir.c_str());
        Watchdog.debug(113);
      } else if (strcmp(filename, "config.html") == 0) {
        Watchdog.debug(114);
        Serial.println("Show config");
        show_config(client);
      } else {
        Watchdog.debug(115);
        Serial.print("Show file:");
        Serial.println(filename_only);
        show_file(client, filename_only);
      }
    } else if (strncmp(currentLine, "POST ", 5) == 0) {
      Watchdog.debug(116);
      String line = currentLine;
      int sp1 = line.indexOf(' ');
      int sp2 = line.indexOf(' ', sp1 + 1);
      String path = line.substring(sp1 + 1, sp2);

      if (path.startsWith("/upload")) {
        Watchdog.debug(117);
        handle_upload(client, path);
      } else if (path == "/save") {
        Watchdog.debug(118);
        setConfig = true;
      } else if (path == "/heater") {
        Watchdog.debug(119);
        doHeater = true;
      }
#ifdef ALLOW_DELETE_VIA_WEB
      else if (path.startsWith("/delete")) {
        Watchdog.debug(120);
        doDelete = true;
      }
#endif
      else {
        send_404(client);
      }
    }
  }
  Watchdog.debug(121);

  if (setConfig || doDelete || doHeater) {
    // Serial.println("Read body");
    String body = "";
    unsigned long t0 = millis();
      Watchdog.debug(122);
    while (client.connected() && (millis() - t0) < 500) {
      while (client.available()) {  
        char c = client.read();             // read a byte, then
        // Serial.write(c);                    // print it out to the serial monitor
        if (c != '\r') {
          body += c;
        }
      }
      yield();
    }
      Watchdog.debug(123);
    // Serial.println("Done read body");

    if (setConfig) {

      Watchdog.debug(124);
      int oldLoggingInterval = cfg.loggingInterval;
      parseConfig(body);

      // Update time of next write to the SD. It's OK if it's in the past as
      // in this case it will be done at the next opportunity.
      uint32_t last_write_to_sd = millis() - oldLoggingInterval * 60 * 1000;
      next_write_to_sd = last_write_to_sd + cfg.loggingInterval * 60 * 1000;

      // Enable turning off of WiFi if necessary.
      next_turn_off_wifi = millis() + 1000 * 60 * cfg.wifiTurnOff;

      redirect_to_home(client);
    }
#ifdef ALLOW_DELETE_VIA_WEB
    else if (doDelete) {
      Watchdog.debug(125);
      handle_delete(client, body);
    }
#endif
    else if (doHeater) {
      handle_heater(client, body);
    }
  }
  Watchdog.debug(126);

  // close the connection:
  client.stop();
  Serial.println("client disconnected");
  Watchdog.debug(127);
  return true;
}

// 

static void update_average_dew_point(float dew, long delta) {
    double expVal = exp( -1.0 * delta / (cfg.bathroomTimePeriodMins * 60 * 1000)); // small
    average_dew_point = dew + expVal * (average_dew_point - dew);
}

static inline bool update_state_bathroom()
{
    float dew = calc_dew_point(temp, humidity);
    if (last_update_state_bathroom == 0) {
      average_dew_point = dew;
    } else {
      if (!on_fan) {
        // Update averages only if the fan isn't on
        long delta = millis() - last_update_state_bathroom;
        update_average_dew_point(dew, delta);
        last_update_state_bathroom = millis();
      }
    }

    last_update_state_bathroom = millis();

    bool fanShouldBeOn;
    if (dew > average_dew_point + cfg.bathroomDewPointDelta &&
        humidity >= cfg.humidityTargetFanOn) {
      fanShouldBeOn = true;
    } else {
       fanShouldBeOn = false;
    }

    // In bathroom mode, keep resetting the timer to turn off while
    // the humidity is still high. The fan should continue running
    // for this time after the humidity drops.
    if (fanShouldBeOn) {
      // Restart the bathroom timer while the fan should be on
      bathroom_timer = millis() + 1000 * cfg.minTimeOn;
    }
    long delta = millis() - bathroom_timer;
    if (delta < 0) {
      // Bathroom timer not expired: keep the fan on
      fanShouldBeOn = true;
    }

    // By default, check again in one second (may get overridden later)
    next_update_state = millis() + 1000;
    if (fanShouldBeOn != on_fan) {
      if (fanShouldBeOn < on_fan) {
        // Min time off
        next_update_state = millis() + 1000 * cfg.minTimeOff;
      }
      on_fan = fanShouldBeOn;
      return true; // update screen
    } else {
      return false;
    }
}

static inline bool update_state()
{ 
      float interior_dew = calc_dew_point(temp, humidity);
      float exterior_dew = calc_dew_point(temp_ext, humidity_ext);

      // By default, check again in one second (may get overridden later)
      next_update_state = millis() + 1000;

      int humidityTargetDehumidifier = on_dehumidifier ? cfg.humidityTargetDehumidifierOff : cfg.humidityTargetDehumidifierOn;
      int humidityTargetFan = on_fan ? cfg.humidityTargetFanOff : cfg.humidityTargetFanOn;
      float dew_point_delta = interior_dew - exterior_dew;

      bool dehumidifierShouldBeOn = false;
      bool fanShouldBeOn = false;

      if (cfg.hasDehumidifier) {
        dehumidifierShouldBeOn =
            humidity > humidityTargetDehumidifier
            && (!cfg.hasFan || dew_point_delta < cfg.fanOnlyDewPointDeltaX10 * 0.1);
      }

      if (cfg.hasFan) {
        // Fan on if:
        //     (1) Humidity higher than the target for the fan
        // and (2) Either (a) Dehumidifier is off and outside humidity < inside humidity (fan only)
        //             or (b) (Dehumidifier is on) and outside humidity << inside humidity (fan assist)
        fanShouldBeOn =
            humidity > humidityTargetFan
            && ( (!dehumidifierShouldBeOn && dew_point_delta > 0)
                  || (!cfg.desiccantDehumidifier && dew_point_delta > cfg.fanAssistDewPointDeltaX10 * 0.1));
      }

      if (on_dehumidifier != dehumidifierShouldBeOn ||
          on_fan != fanShouldBeOn) {

          if (fanShouldBeOn > on_fan || dehumidifierShouldBeOn > on_dehumidifier) {
            next_update_state = millis() + 1000 * cfg.minTimeOn;
          } else {
            next_update_state = millis() + 1000 * cfg.minTimeOff;
          }

          on_dehumidifier = dehumidifierShouldBeOn;
          on_fan = fanShouldBeOn;
          return true; /* update the screen */
      }
      return false; /* didn't update the screen */
}

int counter_disp = 0;
int counter_wifi = 0;
int screen_state = 0;

int cc = 0;

#define FORCE_SCREEN_TIME (1000 * 60) // One minute

static int debouncedBtn = -1;               // candidate button being debounced (0/1/2)
static uint32_t debounceStartMs = 0;        // when candidate became active
static bool button_latched = false;                // true once we've emitted an event; wait for release
static const uint32_t DEBOUNCE_MS = 50;    // debounce time (ms)

static uint8_t stableReadMask()
{
  // 3 quick reads; take majority vote per bit (cheap + effective)
  uint8_t a = mcp.readGPIOA();
  delayMicroseconds(200);
  uint8_t b = mcp.readGPIOA();
  delayMicroseconds(200);
  uint8_t c = mcp.readGPIOA();

  // majority vote bitwise: (a&b) | (a&c) | (b&c)
  return (a & b) | (a & c) | (b & c);
}

static int readButtonsDebounced()
{
  bool p0, p1, p2;
  if (cfg.buttonsOnMCP) {
    // On I2C bus, be somewhat robust to glitches
    uint16_t gpio = stableReadMask();
    p0 = !(gpio & (1 << BUTTON0_PIN_MCP));
    p1 = !(gpio & (1 << BUTTON1_PIN_MCP));
    p2 = !(gpio & (1 << BUTTON2_PIN_MCP));
  } else {
    p0 = !digitalRead(BUTTON0_PIN);
    p1 = !digitalRead(BUTTON1_PIN);
    p2 = !digitalRead(BUTTON2_PIN);
  }

  int sum = (int)p0 + (int)p1 + (int)p2;

  // Must fully release before another event can fire
  if (button_latched) {
    if (sum == 0) {
      button_latched = false;
      debouncedBtn = -1;
      debounceStartMs = 0;
    }
    return -1;
  }

  // Reject "none" and "multiple" — great for I2C-glitch immunity
  if (sum != 1) {
    debouncedBtn = -1;
    debounceStartMs = 0;
    return -1;
  }

  // Exactly one button is pressed -> identify it
  int b = p0 ? 0 : (p1 ? 1 : 2);

  // Start timer when first pressed
  if (debouncedBtn == -1) {
      debouncedBtn = b;
      debounceStartMs = millis();
  } else if (debouncedBtn != b) {
    // Cancel debounce if candidate changes
    debouncedBtn = -1;
    debounceStartMs = 0;
    return -1;
  }

  // Same candidate still pressed -> has it been stable long enough?
  if ((int32_t)(millis() - debounceStartMs) >= (int32_t)DEBOUNCE_MS) {
    button_latched = true;       // emit exactly once until release
    return debouncedBtn;  // 0/1/2
  }
  return -1;
}

static inline bool handle_buttons(int &fired_num)
{
  fired_num = readButtonsDebounced();
  bool down0 = cfg.hasFan && (fired_num == 0);
  bool down1 = cfg.hasDehumidifier && (fired_num == 1);
  bool down2 = (fired_num == 2);
  bool change_screen_state = false;

  if (!force_num) {
    if (down0) {
      force_num = 1;
      force_screen_timer = millis() + FORCE_SCREEN_TIME;
      if (force_duration_idx == NUM_FORCE_DURATIONS-1) {
        // Was previously cancel
        force_duration_idx = 1;
      }
      if (force_fan) {
        // Already forced: start with 0 secs option to stop
        force_duration_idx = 0;
      }
      change_screen_state = true;
    } else if (down1) {
      force_num = 2;
      force_screen_timer = millis() + FORCE_SCREEN_TIME;
      if (force_duration_idx == NUM_FORCE_DURATIONS-1 or force_duration_idx == 0) {
        // Was previously cancel
        force_duration_idx = 1;
      }
      if (force_dehumidifier) {
        // Already forced: start with 0 secs option to stop
        force_duration_idx = 0;
      }
      change_screen_state = true;
    } else if (down2) {
      change_screen_state = true;
      screen_state = (1 + screen_state) % 2;
    }
  } else if (force_num == 1) {
    // Force fan
      if (down0) {
          // Go to next duration
          force_duration_idx = (1 + force_duration_idx) % NUM_FORCE_DURATIONS;
          change_screen_state = true;
      } else if (down1) {
          force_num = 2;
          force_screen_timer = millis() + FORCE_SCREEN_TIME;
          change_screen_state = true;
      } else if (down2) {
          if (force_duration_idx < NUM_FORCE_DURATIONS-1) {
              force_fan = true;
              on_fan = true;
              force_dehumidifier = false; 
              on_dehumidifier = false;
              unforce_time = millis() + force_durations[force_duration_idx];
          }
          force_num = 0;
          change_screen_state = true;
      }
  } else {
    // Force dehumidifier
      if (down1) {
          // Go to next duration
          force_duration_idx = (1 + force_duration_idx) % NUM_FORCE_DURATIONS;

          change_screen_state = true;
      } else if (down0) {
          force_num = 1;
          force_screen_timer = millis() + FORCE_SCREEN_TIME;
          change_screen_state = true;
      } else if (down2) {
          if (force_duration_idx < NUM_FORCE_DURATIONS-1) {
              force_fan = false;
              on_fan = false;
              force_dehumidifier = true; 
              on_dehumidifier = true;
              unforce_time = millis() + force_durations[force_duration_idx];
          }
          force_num = 0;
          change_screen_state = true;
      }
  }
  if (force_num == 1 && !force_fan && force_duration_idx == 0) {
      // Disable (0 secs): only if currently forced
      force_duration_idx = 1;
  }
  if (force_num == 2 && !force_dehumidifier && force_duration_idx == 0) {
      // Disable (0 secs): only if currently forced
      force_duration_idx = 1;
  }

  // Return to normal screen after 1 minute
  if (force_num != 0) {
     int32_t delta = (int32_t)(millis() - force_screen_timer);
     if (delta >= 0) {
      force_num = 0;
      force_screen_timer = 0;
      change_screen_state = 1;
    }
  }

  return change_screen_state;
}

static inline void wifi_connect_or_disconnect(int button_down)
{
  // Try to connect to the WiFi if necessary
  if (wifi_enabled) {
    wifi_status = WiFi.status();
    if (wifi_status != WL_CONNECTED) {
      // Not connected yet....
      if (counter_wifi == 0) {
        Serial.print("Attempting to connect to Network named: ");
        Serial.println(ssid);                   // print the network name (SSID);
        wifi_loading_screen();
        // Connect to WPA/WPA2 network. Change this line if using open or WEP network:
        Watchdog.poll();
        wifi_status = WiFi.begin(ssid, pass);
        Watchdog.poll();
        counter_wifi = 100; // wait one second before trying again
        if (wifi_status == WL_CONNECTED) {
          Serial.println("Connected");
          wifi_begin_time = millis() + 10000;
          wifi_timeout_time = millis() + 20000; // Retry if no NTP
        }
      }
      counter_wifi --;
    } else if (!server_running) {
      // Connected, but server not yet begun: do we have an IP address?
      IPAddress ip = WiFi.localIP();
      if (ip[0] != 0) {
          signed long delta = (signed long)(millis() - wifi_begin_time);
          if (delta >= 0) {
            // WiFi is now ready for use
            mdns.begin(WiFi.localIP(), cfg.hostname);
            mdns.addServiceRecord((String(cfg.hostname) + " dehumidifier control._http").c_str(),
                        80,
                        MDNSServiceTCP);
            
            if (!setRTC) {
              if (setTimeRTC()) {
                setRTC = true;
                next_update_rtc_time = millis() + (long)25 * 60 * 60 * 1000; // update the RTC via NTP in roughly 25 hours

                // Write to boot log now that we have the time
                write_boot_log("BOOT");

                if (cfg.bathroom) {
                  message("Initializing bathroom state from log");
                  initBathroomStateFromLog();
                }
              }
            }

            Serial.println("Start server with IP = ");
            Serial.println(ip);
            server_running = true;
            server.begin();   // start the web server on port 80
          }
      }
    }

    if (wifi_status == WL_CONNECTED && !setRTC) {
      int delta = millis() - wifi_timeout_time;
      if (delta >= 0) {
        message("WiFi connection without Internet: retry");
        if (server_running) {
          server.end();
        }
        server_running = false;
        WiFi.end();
        Watchdog.poll();
        delay(1000);
        // Next time it will try to connect again
      }
    }
  }

  if (button_down != -1) {
      if (!wifi_enabled) {
          Serial.println("Turn on the wifi");
          wifi_enabled = true;
      }
      next_turn_off_wifi = millis() + 1000 * 60 * cfg.wifiTurnOff;
  } else if (wifi_enabled && cfg.wifiTurnOff != 0) {
    long delta = millis() - next_turn_off_wifi;
    if (delta > 0) {
      Serial.println("Turn off the wifi");
      wifi_status = WL_IDLE_STATUS;
      if (server_running) {
        server.end();
      }
      WiFi.end();
      wifi_enabled = false;
      server_running = false;
    }
  }
}

struct ParsedNtfyServer {
  bool useTls;
  uint16_t port;
  char host[64];
  char basePath[64];
};

static bool parseNtfyServer(const char *server, struct ParsedNtfyServer &parsed) {
  if (server == nullptr || server[0] == 0) return false;

  String s = String(server);
  s.trim();
  if (s.length() == 0) return false;

  parsed.useTls = true;
  parsed.port = 443;

  if (s.startsWith("https://")) {
    s.remove(0, 8);
    parsed.useTls = true;
    parsed.port = 443;
  } else if (s.startsWith("http://")) {
    s.remove(0, 7);
    parsed.useTls = false;
    parsed.port = 80;
  }

  int slash = s.indexOf('/');
  String hostPort = slash >= 0 ? s.substring(0, slash) : s;
  String path = slash >= 0 ? s.substring(slash) : "/";
  if (!path.endsWith("/")) path += "/";

  int colon = hostPort.indexOf(':');
  String host = colon >= 0 ? hostPort.substring(0, colon) : hostPort;
  String portStr = colon >= 0 ? hostPort.substring(colon + 1) : "";

  host.trim();
  path.trim();
  if (host.length() == 0 || path.length() == 0) return false;
  if (host.length() >= (int)sizeof(parsed.host) || path.length() >= (int)sizeof(parsed.basePath)) return false;

  host.toCharArray(parsed.host, sizeof(parsed.host));
  path.toCharArray(parsed.basePath, sizeof(parsed.basePath));

  if (portStr.length() > 0) {
    int port = portStr.toInt();
    if (port <= 0 || port > 65535) return false;
    parsed.port = (uint16_t)port;
  }

  return true;
}

static bool ntfyPublishWithClient(Client &client, const ParsedNtfyServer &server, float currentHumidity) {
  RTCTime now = getCorrectedRTCTime();
  float dew = calc_dew_point(temp, humidity);
  char body[256];
  snprintf(body, sizeof(body),
           "%s humidity %.1f%% exceeded threshold %d%% at %04d-%02d-%02d %02d:%02d:%02d. Dew point %.1fC.",
           cfg.description[0] ? cfg.description : cfg.hostname,
           currentHumidity, cfg.ntfyHumidityThreshold,
           now.getYear(), Month2int(now.getMonth()), now.getDayOfMonth(),
           now.getHour(), now.getMinutes(), now.getSeconds(), dew);

  const int contentLength = strlen(body);
  client.print("POST ");
  client.print(server.basePath);
  client.print(cfg.ntfyTopic);
  client.println(" HTTP/1.1");
  client.print("Host: ");
  client.println(server.host);
  client.println("User-Agent: UNO-R4-Dehumidifier/1.0");
  client.println("Content-Type: text/plain; charset=utf-8");
  client.print("Title: ");
  client.print(cfg.description);
  client.println(" humidity alert");
  client.println("Priority: high");
  client.println("Tags: warning,droplet");
  client.print("Content-Length: ");
  client.println(contentLength);
  client.println("Connection: close");
  client.println();
  client.write((const uint8_t*)body, contentLength);

  unsigned long deadline = millis() + 8000;
  String statusLine;
  while (millis() < deadline) {
    if (client.available()) {
      statusLine = client.readStringUntil('\n');
      break;
    }
    if (!client.connected()) break;
    delay(10);
  }

  statusLine.trim();
  Serial.print("ntfy status: ");
  Serial.println(statusLine);
  return statusLine.startsWith("HTTP/1.1 200") || statusLine.startsWith("HTTP/1.1 202");
}

int dayOfYearId(const RTCTime &t)
{
  return t.getDayOfMonth() + 50 * Month2int(t.getMonth());
}

static bool ntfyCanSendToday() {
  RTCTime now = getCorrectedRTCTime();
  return dayOfYearId(now) != ntfyLastSentYday;
}

static void resetNtfyDailyLimit() {
  ntfyLastSentYday = -1;
  ntfyHumidityLatched = false;
}

static bool ntfyPublishAlert(float currentHumidity) {
  if (cfg.ntfyTopic[0] == 0) return false;

  ParsedNtfyServer server;
  if (!parseNtfyServer(cfg.ntfyServer, server)) {
    Serial.println("ntfy: invalid server URL");
    return false;
  }

  if (server.useTls) {
    WiFiSSLClient ssl;
    ssl.setTimeout(8000);
    if (!ssl.connect(server.host, server.port)) {
      Serial.println("ntfy: TLS connect failed");
      return false;
    }
    return ntfyPublishWithClient(ssl, server, currentHumidity);
  }

  WiFiClient plain;
  plain.setTimeout(8000);
  if (!plain.connect(server.host, server.port)) {
    Serial.println("ntfy: connect failed");
    return false;
  }
  return ntfyPublishWithClient(plain, server, currentHumidity);
}

static void maybeSendNtfyHumidityAlert() {
  if (!isfinite(humidity)) return;
  if (cfg.bathroom) return;

  if (humidity < cfg.humidityTargetDehumidifierOff) {
    ntfyHumidityLatched = false;
  }

  if (cfg.ntfyHumidityThreshold <= 0) return;
  if (cfg.ntfyTopic[0] == 0) return;
  if (humidity <= cfg.ntfyHumidityThreshold) return;
  if (ntfyHumidityLatched) return;
  if (!ntfyCanSendToday()) return;

  if (ntfyPublishAlert(humidity)) {
    ntfyHumidityLatched = true;
    ntfyLastSentYday = dayOfYearId(getCorrectedRTCTime());
  }
}

long lastPrint = 0;

void loop() {

  Watchdog.poll();
  Watchdog.debug(10);

  long d = millis() - lastPrint;
  if (d > 1000) {
      Serial.print("maxDelta ");
      Serial.println(Watchdog.getMaxDelta());
      lastPrint = millis();
  }

  long millis_at_start = millis();

  if (heater_on) {
    // Turn off after max on time
    if ((long)(millis() - heater_start) >= HEATER_MAX_ON_MS) {
      // Turn off after maximum time
      heater_on = false;
      if (!cfg.bathroom) {
        sht31exterior.heater(false);
      } else {
        sht31interior.heater(false);
      }
    }
  }
  if ((long)(millis() - heater_start) >= HEATER_COOLDOWN_MS) {
    // Reset timer after cooldown
    heater_start = 0;
  }

  bool busyWeb = false;

  Watchdog.debug(11);
  if (server_running) {
      // Required for ArduinoMDNS library
      mdns.run();
      busyWeb = handle_web_server();
  }
  Watchdog.debug(12);

  int change_screen_state = 0;

  if (unforce_time != 0) {
    signed long delta = (signed long)(millis() - unforce_time);
    if (delta >= 0) {
      unforce_time = 0;
      force_fan = 0;
      force_dehumidifier = 0;
      change_screen_state = 1;
    }
  }

  bool do_update_state = 0;
  long delta = millis() - next_update_state;
  if (delta >= 0) {
      if (force_fan == 0 && force_dehumidifier == 0) {
        do_update_state = 1;
      } else {
        next_update_state = millis() + 1000; // check again in one second
      }
  }

  bool do_update_chart = 0;
  delta = millis() - next_update_chart;
  if (delta >= 0) {
    do_update_chart = 1;
    int interval = 24 * 60 * 60 * 1000 / CHART_LEN;
    next_update_chart = millis() + interval;
  } 

  if (do_update_chart || counter_disp == 0 || do_update_state) {
    // Get humidity and temperature
    sht31interior.readBoth(&temp, &humidity);  // °C, %RH
    if (!cfg.noExteriorSHT) {
      sht31exterior.readBoth(&temp_ext, &humidity_ext);  // °C, %RH
    }

    if (isnan(temp) || isnan(humidity)
          || (!cfg.bathroom && (isnan(temp_ext) || isnan(humidity_ext)))) {

      nanCount ++;
      if (timeOfFirstNaN == 0)
        timeOfFirstNaN = millis();

      if ((millis() - timeOfFirstNaN) > 1000 * 60 * 10) {
        // Ten minutes of NaN => reboot board

        write_boot_log("AUTO-SHUTDOWN");
        message("Auto-shutdown after SHT-31 unresponsive for 10 mins");
        while(true) {}; // Watchdog will reboot
      }

      // Reset I2C to try to recover
      bool ok = i2cBusRecover();
      if (!ok) {
        Serial.println("I2C recovery failed (SDA/SCL stuck).");
      }

      measurements_valid = false;
    } else {
      // Normal: we have measurements
      measurements_valid = true;
      timeOfFirstNaN = 0;
      maybeSendNtfyHumidityAlert();
    }

    if (cfg.bathroom) {
      lightSwitchOn = !digitalRead(LIGHT_SWITCH_PIN);
    }
  }

  // Update the state
  if (do_update_state) {
    if (measurements_valid) {

      if (cfg.bathroom) {
        change_screen_state |= update_state_bathroom();
      } else {
        change_screen_state |= update_state();
      }
    } else if ((millis() - timeOfFirstNaN) > 1000 * 60) {
      // One minute of consecutive NaNs => turn off both fan and dehumidifier
      on_fan = false;
      on_dehumidifier = false;
      next_update_state = millis() + 1000 * 60;
      change_screen_state = true;
    }
  }

  // Write to SD and update chart: delay up to 1 second of consecutive NaNs
  if (measurements_valid || (millis() - timeOfFirstNaN) > 1000 * 1 ) {

    // Write to SD
    if (setRTC) {
      // Need time set up via NTP
      long delta = millis() - next_write_to_sd;
      if (delta >= 0
          || on_fan != last_on_fan
          || on_dehumidifier != last_on_dehumidifier
          || (measurements_valid && !isnan(last_humidity) && (fabs(humidity - last_humidity) > cfg.loggingDeltaHumidity))) {

        last_on_fan = on_fan;
        last_on_dehumidifier = on_dehumidifier;
        last_humidity = humidity;

        write_to_sd();
        next_write_to_sd = millis() + cfg.loggingInterval * 60 * 1000;
      }
    }

    // Update the on-display chart
    if (do_update_chart) {
      update_chart(temp, humidity);
      change_screen_state = 1;
    }
  }

  int button_down;
  bool button_pressed = handle_buttons(button_down);
  change_screen_state |= button_pressed;

  // Control relay
  if (cfg.desiccantDehumidifier) {
    digitalWrite(POWER_PIN, (on_fan || on_dehumidifier) ? LOW : HIGH); // power to unit
    digitalWrite(HUMIDISTAT_PIN, on_dehumidifier ? LOW : HIGH);      // external humidistat
  } else {
    digitalWrite(FAN_PIN, on_fan ? LOW : HIGH);
    digitalWrite(DEHUMIDIFIER_PIN, on_dehumidifier ? LOW : HIGH);
  }

  // Update display
  if (counter_disp == 0 || change_screen_state) {

      lux = lightMeter.readLightLevel();
      
      if (display_on && lux < cfg.lightThresholdOff && !button_pressed) {
        
        long delta = millis() - lastButtonPressedTime;
        if (lastButtonPressedTime == 0 || (delta > 10 * 1000)) {
          lastButtonPressedTime = 0;
          Serial.print(lux);
          Serial.print(" lx < ");
          Serial.print(cfg.lightThresholdOff);
          Serial.println(" => turn display off");
          display_on = false;
          u8g2.setPowerSave(1);
        }
      } else if (!display_on && lux > cfg.lightThresholdOn) {
        Serial.print(lux);
        Serial.print(" lx > ");
        Serial.print(cfg.lightThresholdOn);
        Serial.println(" => turn display on");
        display_on = true;     
        u8g2.setPowerSave(0); 
      } else if (!display_on && button_pressed) {
        Serial.println("Button pressed: turn on display");
        display_on = true;     
        u8g2.setPowerSave(0);
      }
      if (button_pressed) {
        lastButtonPressedTime = millis();
      }

    if (display_on) {
      if (force_num == 0) {
        if (screen_state == 0) {
          update_main_screen();
        } else {
          update_detail_screen();
        }
      } else {
          update_force_screen();
      }
    }
    counter_disp = 20;
  }
  counter_disp --;

  Watchdog.debug(13);
  wifi_connect_or_disconnect(button_down);
  Watchdog.debug(14);
  if (setRTC && server_running) {
    delta = (signed long)(millis() - next_update_rtc_time);
    if (delta >= 0) {
      Serial.println("Update RTC");
      updateTimeRTC();
      next_update_rtc_time = millis() + (long)25 * 60 * 60 * 1000; // update the RTC via NTP in roughly 25 hours
    }
  }

  // Do not run the loop more than once every 10 ms
  // Don't delay when serving web pages

  Watchdog.debug(15);
  if (!busyWeb) {
    long delta = millis() - millis_at_start;
    if (delta < 10) {
      delay(10 - delta);
    }
  }
}
