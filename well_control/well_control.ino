#include <SD.h>
#include "WiFiS3.h"
#include <WiFiUdp.h>
#include <ArduinoMDNS.h>
#include "arduino_secrets.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <U8g2lib.h>
#include "RTC.h"
#include <NTPClient.h>
#include <EEPROM.h>
#include <BH1750.h>           // light sensor
#include "git_version.h"      // Use build.sh to make sure this is correct
#include <Adafruit_ADS1X15.h>

// #define USE_MATRIX
#include "matrix_display.h"
#include "dst.h"
#include "UnoR4Watchdog.h"

#define ALLOW_DELETE_VIA_WEB     // POST /delete?file will delete from SD
// #define USE_WATCHDOG

UnoR4Watchdog Watchdog;

BH1750 lightMeter;

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0);

const char ssid[] = SECRET_SSID;        // your network SSID (name)
const char pass[] = SECRET_PASS;        // your network password (use for WPA, or use as key for WEP)
// int keyIndex = 0;                 // your network key index number (needed only for WEP)

bool wifi_enabled = true;
int wifi_status = WL_IDLE_STATUS;
WiFiServer server(80);

static float lux = -1;

// Well state
bool pump_on = false;
float water_depth = 0.0;
float min_water_depth = 100.0;
float max_water_depth = -100.0;
long pump_on_time = 0;

long next_write_to_sd = 0;
long next_write_to_sd_monthly = 0;
long next_update_state = 0;
long next_update_chart = 0;
long next_update_rtc_time = 0;
bool setRTC = false;

int ntfyLastSentYday = -1;
bool ntfyTimeOnLatched = false;

bool display_on = true;
bool in_setup_mode = false;
long end_setup_time = 0;

WiFiUDP udp;
MDNS mdns(udp);

Adafruit_ADS1115 ads;


// Display size
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

// I2C address (most common is 0x3C)
#define OLED_ADDR 0x3C

// SPI for SD card
#define SPI_CS_PIN 10

// Pin to detect pump on
#define PUMP_PIN 9

// Pin to supply power to the sensor
#define SENSOR_ENABLE_PIN 7
const int SENSOR_ADC_PIN = A0;

// Your current-sense resistor
const float SHUNT_OHMS = 220.0;
// Sensor scaling
const float SENSOR_MIN_MA = 4.0;
const float SENSOR_MAX_MA = 20.0;
const float DEPTH_MAX_M = 5.0;

// UNO R4 / Arduino ADC settings.
// This uses 12-bit readings: 0..4095
const float ADC_REF_V = 4.899; // when running from 24V PSU
const int ADC_BITS = 12;
const int ADC_MAX = (1 << ADC_BITS) - 1;

// ADS1115
// ADS1115 GAIN_TWOTHIRDS = ±6.144 V
const float ADS_LSB_V = 0.0001875;

// Fault threshold: normal full scale is 20 mA -> 4.40 V with 220 Ω.
// 4.5 V is slightly above expected full scale.
const float ADC_OVERVOLTAGE_LIMIT = 4.5;

const int SUPPLY_24V_TIME_MS = 1000;   // Time for 24V supply to stabilise before taking a measurement
const int MEASUREMENT_TIME_MS = 500;   // Time over which to take a measurement
const int MEASUREMENT_TIME_MS_SETUP = 250;   // Time over which to take a measurement
const int MEASUREMENT_SLACK_MS = 1000; // Time to ensure we get at least one measurement 
float sum_adc_voltages = 0;
int num_adc_voltages = 0;
long measurement_start_time = 0;
bool supply_24v_on = false;
long supply_24v_on_time = 0;
long next_measurement_time = 0;
long last_web_busy = 0;
bool overvoltage_hit = false;



#define WIFI

WiFiUDP Udp; // A UDP instance to let us send and receive packets over UDP
NTPClient timeClient(Udp);

// ---- Config stored in EEPROM ----
struct Config {
  uint32_t magic;              // used to detect "initialized"
  uint16_t version;            // schema version
  int lightThresholdOn;     // e.g., 0..1023 or 0..16383 depending on your ADC mapping
  int lightThresholdOff;
  
  int loggingInterval; // Minutes
  int loggingIntervalWithPump; // Minutes
  int rtcScalePPM;
  char description[32];       // Description
  char hostname[32];          // mDNS hostname (no spaces)

  int ntfyPumpOnTime;
  char ntfyServer[96];
  char ntfyTopic[64];
  int setupModeTime; // minutes with fast depth display
  int loggingIntervalMonthly; // Minutes
  int zeroOfs_mm; // zero offset (millimeters)
  int scaleAdj_ppm; // scale adjustment (parts per thousand)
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

#define NUM_CONFIG_LABELS 10
ConfigLabel configLabels[NUM_CONFIG_LABELS] = {
  { "Light threshold to turn on", "lightThresholdOn", "light_threshold_on", &cfg.lightThresholdOn, 0, 16383, false },
  { "Light threshold to turn off", "lightThresholdOff", "light_threshold_off", &cfg.lightThresholdOff, 0, 16383, false },
  { "Interval to log to SD (minutes)", "loggingInterval", "logging_interval", &cfg.loggingInterval, 1, 24 * 60, false },
  { "Interval to log to SD (minutes) when pump is on", "loggingIntervalWithPump", "logging_interval_with_pump", &cfg.loggingIntervalWithPump, 1, 60, false },
  { "RTC scale adjustment (ppm)", "rtcScalePPM", "rtcscale_ppm", &cfg.rtcScalePPM, -1000000, 1000000, false },
  { "Pump on time (minutes) to raise ntfy alert", "ntfyPumpOnTime", "ntfy_pump_on_time", &cfg.ntfyPumpOnTime, 0, 120, false},
  { "Setup mode time (minutes)", "setupModeTime", "setup_mode_time", &cfg.setupModeTime, 0, 10, false},
  { "Interval for monthly log to SD (minutes)", "loggingIntervalMonthly", "logging_interval_monthly", &cfg.loggingIntervalMonthly, 1, 24 * 60, false },
  { "Zero offset (mm)", "zeroOfs_mm", "zero_ofs_mm", &cfg.zeroOfs_mm, -100, 100, false},
  { "Scale adjustment (parts per thousand)", "scaleAdj_ppm", "scale_adj_ppm", &cfg.scaleAdj_ppm, -500, 500, false}
};

uint32_t refRTC = 0;

static constexpr uint32_t CFG_MAGIC = 0xdab11e5;
static constexpr uint16_t CFG_VERSION = 3;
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

static inline void setDefaultConfig() {
  cfg.magic = CFG_MAGIC;
  cfg.version = CFG_VERSION;
  cfg.lightThresholdOn = 12;
  cfg.lightThresholdOff = 1;
  cfg.loggingInterval = 24 * 60; // minutes: once per day
  cfg.loggingIntervalWithPump = 5; // minutes
  cfg.loggingIntervalMonthly = 15; // minutes
  cfg.rtcScalePPM = -32417;
  cfg.zeroOfs_mm = 0;
  cfg.scaleAdj_ppm = 0;
  strncpy(cfg.description, "Arduino", sizeof(cfg.description)); cfg.description[sizeof(cfg.description)-1] = 0;
  strncpy(cfg.hostname, "Arduino", sizeof(cfg.hostname)); cfg.hostname[sizeof(cfg.hostname)-1] = 0;
  cfg.ntfyPumpOnTime = 60; // minutes
  strncpy(cfg.ntfyServer, "https://ntfy.sh", sizeof(cfg.ntfyServer)); cfg.ntfyServer[sizeof(cfg.ntfyServer)-1] = 0;
  strncpy(cfg.ntfyTopic, DEFAULT_NTFY_TOPIC, sizeof(cfg.ntfyTopic)); cfg.ntfyTopic[sizeof(cfg.ntfyTopic)-1] = 0;
}


static inline void loadConfig() {
  EEPROM.get(EEPROM_CONFIG_ADDR, cfg);

  if (cfg.magic == CFG_MAGIC && cfg.version == 1) {
    cfg.version = 2;
    cfg.loggingIntervalMonthly = 2 * 60;
    EEPROM.put(EEPROM_CONFIG_ADDR, cfg); // write defaults once
  }

  if (cfg.magic == CFG_MAGIC && cfg.version == 2) {
    cfg.version = 3;
    cfg.zeroOfs_mm = 0;
    cfg.scaleAdj_ppm = 0;
    EEPROM.put(EEPROM_CONFIG_ADDR, cfg); // write defaults once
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



float readAdcVoltage(int readTime_ms) {

  long long total = 0;
  for (int t = 0; t < readTime_ms; t++) {
    // total += analogRead(SENSOR_ADC_PIN); // If using internal ADC
    total += ads.readADC_SingleEnded(0) * ADS_LSB_V;
    delay(1);
  }

  float raw_avg = (float)total / readTime_ms;

  // return raw_avg * ADC_REF_V / ADC_MAX; // If using internal ADC
  return raw_avg * ADS_LSB_V;
}

float get_water_depth()
{
  float voltage = readAdcVoltage(500);
  // Serial.print("Read voltage ");
  // Serial.println(voltage);
  // Convert voltage across shunt to loop current.
  float current_mA = voltage / SHUNT_OHMS * 1000.0;
  // Serial.print("Read current ");
  // Serial.println(current_mA);
  return (current_mA - SENSOR_MIN_MA) *
            DEPTH_MAX_M / (SENSOR_MAX_MA - SENSOR_MIN_MA);
}


void setup() {

  // Immediately turn off the supply for the sensor
  pinMode(SENSOR_ENABLE_PIN,  OUTPUT);
  digitalWrite(SENSOR_ENABLE_PIN, HIGH); // sensor power off

  // put your setup code here, to run once:
  Serial.begin(115200);
  while (!Serial) {
    ; // wait for serial port to connect. Needed for native USB port only
  }
  delay(2000); // to not lose serial
  Wire.begin();
  Wire.setClock(50000);
  Wire.setWireTimeout(5000);   // in us: prevent lockups

  // Internal ADC (if used): Use higher resolution than the Arduino default.
  analogReadResolution(ADC_BITS);
  ads.setGain(GAIN_TWOTHIRDS);  // ±6.144 V
  ads.setDataRate(RATE_ADS1115_128SPS);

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
  
  // Initialize SD card
  message("Initialize SD card...");
  if (!SD.begin(SPI_CS_PIN))
  {
    error("SD initialization failed!");
    while (1);
  }

  Serial.println("SD initialization done.");

  if (!ads.begin()) {
    error("ADS1115 not found");
  }

#if 0
  while(true) {
      float raw = analogRead(SENSOR_ADC_PIN);
      Serial.print("raw: ");
      Serial.println(raw);
      float instant_voltage_internal = raw * ADC_REF_V / ADC_MAX;
      float instant_voltage_ADS1115 = ads.readADC_SingleEnded(0) * ADS_LSB_V;
      Serial.print("Voltage internal: ");
      Serial.print(instant_voltage_internal);
      Serial.print(" ADS1115: ");
      Serial.println(instant_voltage_ADS1115);
      delay(500);
  }
  #endif

pinMode(PUMP_PIN, INPUT);

#ifdef WIFI
  String fv = WiFi.firmwareVersion();
  if (fv < WIFI_FIRMWARE_LATEST_VERSION) {
    error("Please upgrade the WiFi firmware");
  }
#endif

  next_write_to_sd = millis();
  next_write_to_sd_monthly = millis();
  next_update_state = millis();
  next_update_chart = millis();
  next_update_rtc_time = 0; // need to set it first

    lightMeter.begin();
    lux = lightMeter.readLightLevel();
    if (lux == -2) {
      error("BHT1750 light meter not found");
    }

    init_chart();

#ifdef USE_WATCHDOG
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
    Watchdog.begin(false, 60000);
    int lastEEPROM;
    bool haveEEPROM = Watchdog.takeLastDebug(lastEEPROM);
    if (haveEEPROM) {
      File f = SD.open("BOOT.LOG", FILE_WRITE);
      Serial.print("Recovered watchdog debug checkpoint");
      f.print("Recovered watchdog debug checkpoint");
      if (haveEEPROM) {
        Serial.print(" from EEPROM: ");
        f.print(" from EEPROM: ");
        Serial.print(lastEEPROM);
        f.print(lastEEPROM);
      }
      Serial.println();
      f.println();
      f.close();  
    }

    #if 0
    // Code to test watchdog timer
    for (int i=0; i<100; i++) {
      char buf[128];
      snprintf(buf, 128, "Watchdog %d", i);
      message(buf);
      delay(1000);
    }
    #endif
#endif


#if 1
Serial.println("Reading INDEX.HTM");
{
    File f = SD.open("INDEX.HTM", FILE_WRITE);
    char inbuf[4096];
    f.readBytesUntil('\n', inbuf, sizeof(inbuf)-1);
    f.close();    
}
Serial.println("DONE!");
#endif

  next_measurement_time = millis() + SUPPLY_24V_TIME_MS + MEASUREMENT_SLACK_MS + MEASUREMENT_TIME_MS;

  if (cfg.setupModeTime > 0) {
    in_setup_mode = true;
    end_setup_time = millis() + 1000 * 60 * cfg.setupModeTime;
  } else {
    in_setup_mode = false;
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


const uint8_t icon_pump_on_16x16_A[] PROGMEM = {
  0b00000000, 0b00000000,
  0b00000100, 0b00000000,
  0b00011111, 0b00000000,
  0b00000100, 0b00000000,
  0b00001110, 0b00000000,
  0b01001110, 0b00000000,
  0b01001111, 0b11110000,
  0b01001110, 0b00100000,
  0b01000000, 0b00100000,
  0b00000000, 0b00100000,
  0b00000001, 0b01000000,
  0b00000000, 0b00100000,
  0b00000010, 0b10100000,
  0b00010101, 0b01010000,
  0b00101010, 0b10101000,
  0b01010101, 0b01010100
};

const uint8_t icon_pump_on_16x16_B[] PROGMEM = {
  0b00000000, 0b00000000,
  0b00000100, 0b00000000,
  0b00011111, 0b00000000,
  0b00000100, 0b00000000,
  0b00001110, 0b00000000,
  0b01001110, 0b00000000,
  0b01001111, 0b11110000,
  0b01001110, 0b00100000,
  0b01000000, 0b00100000,
  0b00000001, 0b01000000,
  0b00000000, 0b00100000,
  0b00000001, 0b01000000,
  0b00000000, 0b00101000,
  0b00001010, 0b10100000,
  0b01010101, 0b01010100,
  0b00101010, 0b10101010
};


#ifdef USE_MATRIX
int counter_matrix = 0;
#endif

int part = 0;
bool show_ip = true;
unsigned long wifi_begin_time = 0;
unsigned long wifi_timeout_time = 0;
bool server_running = false;


#define CHART_X_MIN 15
#define CHART_LEN 90

float depth_chart[CHART_LEN];

static inline void init_chart()
{
  for(int i=0; i<CHART_LEN; i++) {
    depth_chart[i] = NAN;
  }
}

int chart_pos = 0;
static inline void update_chart(float depth)
{
  depth_chart[chart_pos] = depth;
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
  int min_depth, max_depth;
  draw_data(y_min, y_max-1, depth_chart, 1, &min_depth, &max_depth);
 
  char buf[10];
  u8g2.setFont(u8g2_font_4x6_tf);
  sprintf(buf, "%dm", max_depth);
  u8g2.drawStr(CHART_X_MIN - 13,y_min+7-1, buf);
  sprintf(buf, "%dm", min_depth);
  u8g2.drawStr(CHART_X_MIN - 13,y_max, buf);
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
    sprintf(buf, "%s: %4d-%02d-%02d at %02d:%02d:%02d version: %08x%s",
              desc,
              currentTime.getYear(),
              Month2int(currentTime.getMonth()),
              currentTime.getDayOfMonth(),
              currentTime.getHour(),
              currentTime.getMinutes(),
              currentTime.getSeconds(),
              GIT_VERSION,
              GIT_DIRTY ? " dirty" : "");
    File f = SD.open("BOOT.LOG", FILE_WRITE);
    f.println(buf);
    f.close();       
}

static void write_to_sd(bool is_monthly)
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

    if (!is_monthly) {
      // Daily CSV; e.g. /2026/05/23.CSV
      sprintf(filename, "/%4d/%02d/%02d.CSV",
            currentTime.getYear(),
            Month2int(currentTime.getMonth()),
            currentTime.getDayOfMonth()
            );
    } else {
        // Monthly CSV; e.g. /2026/05/MONTH.CSV
        sprintf(filename, "/%4d/%02d/MONTH.CSV",
            currentTime.getYear(),
            Month2int(currentTime.getMonth())
            );    
    }

    sprintf(buf, "%4d,%02d,%02d,%02d,%02d,%02d,%f,%d",
          currentTime.getYear(),
          Month2int(currentTime.getMonth()),
          currentTime.getDayOfMonth(),
          currentTime.getHour(),
          currentTime.getMinutes(),
          currentTime.getSeconds(),
          water_depth, pump_on);

    bool existed = SD.exists(filename);
    File f = SD.open(filename, FILE_WRITE);
    if (!existed) {
      f.println("year,month,day,hour,min,sec,depth,pump_on");
    }

    f.println(buf);
    f.close();
    Serial.print("Write to ");
    if (is_monthly) {
      Serial.print("monthly ");
    }
    Serial.print("log: ");
    Serial.println(buf);
}

static void update_icons()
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

  if (pump_on) {
      int frame = (millis() & 2048) ? 1 : 0; // for now
      u8g2.drawBitmap(110, 2, 2, 16, frame ? icon_pump_on_16x16_B : icon_pump_on_16x16_A);
  }

  if (in_setup_mode) {
    u8g2.setFont(u8g2_font_tiny5_tr);
    u8g2.drawStr(110, 35, "SET");
    u8g2.drawStr(112, 41, "UP");
  }

}

static void wifi_loading_screen()
{
   u8g2.clearBuffer(); 
   u8g2.setFont(u8g2_font_5x7_tf);
   u8g2.drawStr(1,32,"Connecting to Wifi...");
   u8g2.drawStr(1,41, SECRET_SSID); 
   update_icons();
   u8g2.sendBuffer();
}

static void update_main_screen()
{
    u8g2.clearBuffer();

    char buf[20];
    if (overvoltage_hit) {
      u8g2.setFont(u8g2_font_helvB14_tf); // u8g2_font_helvB14_tf);
      u8g2.drawStr(12,40, "Overvoltage");
    } else {
      if (isnan(water_depth)) {
        u8g2.setFont(u8g2_font_helvB10_tf); // u8g2_font_helvB14_tf);
        u8g2.drawStr(12,23, "Sensor not");
        u8g2.drawStr(12,33, "connected");
      } else {
        u8g2.setFont(u8g2_font_helvB14_tf); // u8g2_font_helvB14_tf);
        sprintf(buf, "%.3f m", water_depth);
        u8g2.drawStr(12,23,buf);
        u8g2.setFont(u8g2_font_tiny5_tr);
        sprintf(buf, "min: %.3f m  max: %.3f m", min_water_depth, max_water_depth);
        u8g2.drawStr(12,30,buf);
      }
      draw_chart(33, 53);
    }

#ifdef WIFI
    u8g2.setFont(u8g2_font_tiny5_tr);
    IPAddress ip = WiFi.localIP();
    sprintf(buf, "IP: %d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    u8g2.drawStr(12,63, buf);
#endif

    // u8g2.drawFrame(0,16,128,48);
    update_icons();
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
      ",\"lightThresholdOn\":%d"
      ",\"lightThresholdOff\":%d"
      ",\"loggingInterval\":%d"
      ",\"loggingIntervalWithPump\":%d"
      ",\"loggingIntervalMonthly\":%d"
      ",\"rtcScalePPM\":%d"
      ",\"ntfyPumpOnTime\":%d"
      ",\"setupModeTime\":%d"
      ",\"zeroOfs_mm\":%d"
      ",\"scaleAdj_ppm\":%d"
      ",\"ntfyServer\":\"%s\""
      ",\"ntfyTopic\":\"%s\""
      ",\"gitCommitId\":\"%08x\"\r\n"
      ",\"gitDirty\":%s"
      ",\"wdtMaxDelta\":%d}\r\n",
      description_escaped,
      hostname_escaped,
      cfg.lightThresholdOn,
      cfg.lightThresholdOff,
      cfg.loggingInterval,
      cfg.loggingIntervalWithPump,
      cfg.loggingIntervalMonthly,
      cfg.rtcScalePPM,
      cfg.ntfyPumpOnTime,
      cfg.setupModeTime,
      cfg.zeroOfs_mm,
      cfg.scaleAdj_ppm,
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


  RTCTime currentTime = getCorrectedRTCTime();
  String ts = String(currentTime);


  int n = snprintf(buf, sizeof(buf),
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json\r\n"
      "Cache-Control: no-cache\r\n"
      "Connection: close\r\n"
      "\r\n"
      "{\"time\":\"%s\","
      "\"depth\":%.3f,"
      "\"pump\":%s,"
      "\"lux\":%.2f}\r\n",
      ts.c_str(),
      water_depth,
      pump_on ? "true" : "false",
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

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Timing</div>");

  row(2); // loggingInterval
  row(3); // loggingIntervalWithPump
  row(7); // loggingIntervalMonthly
  row(6); // setupModeTime
  client.println("</div>");

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>WiFi</div>");
  row(0); // lightThresholdOn
  row(1); // lightThresholdOff
  client.println("</div>");
  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Timekeeping</div>");
  row(4); // rtcScalePPM
  client.println("</div>");

  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Callibration</div>");
  row(8); // zeroOfs_mm
  row(9); // scaleAdj_ppm
  client.println("</div>");


  client.println("<div class='card' style='margin-top:14px'>"
                 "<div class='k'>Alerts</div>");
  row(5); // ntfyPumpOnTime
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

static bool isThisMonthsCsvPath(const char* path){
  RTCTime t = getCorrectedRTCTime();

  char thismonth[32];
  snprintf(thismonth, sizeof(thismonth), "%04d/%02d/MONTH.CSV",
           t.getYear(), Month2int(t.getMonth()));

  return (strcasecmp(path, thismonth) == 0);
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
        if (ext && strcasecmp(ext+1, "csv") == 0 && isThisMonthsCsvPath(name)) {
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

    saveConfig();
    printConfig();
}



static bool parseCsv8(const char* s,
                       int &y,int &mo,int &da,int &hh,int &mm,int &ss,
                       float &wd, int &pu)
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
  wd  = (float)strtod(p, &endp); if (endp==p) return false; p=endp; skipComma(p);
  // ints
  pu   = (int)strtol(p, &endp, 10); if (endp==p) return false;

  return true;
}

static void show_series_json(WiFiClient &client, const char *pathCsv, int maxPoints)
{
  char inbuf[256], outbuf[2048];
  File f = SD.open(pathCsv);
  if (!f) { send_404(client); return; }

  bool is_monthly = strstr(pathCsv, "MONTH.CSV");
  /*Serial.print("Series: ");
  Serial.print(pathCsv);
  Serial.print(" is_monthly ");
  Serial.println(is_monthly);*/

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
    float wd;
    int pu;
    // (use a small helper with sscanf on line.c_str())
    int y,mo,da,hh,mm,ss;

    if (!parseCsv8(inbuf, y,mo,da,hh,mm,ss, wd, pu)) {
      Serial.print("Bad log line: ");
      Serial.println(inbuf);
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
        n = snprintf(p, m, "%.4f,", val);
      } else {
        n = snprintf(p, m, "null,");
      }
      p += n;
      m -= n;
    };

    // pack time as minutes since midnight (tiny) + values
    int tmin = hh*60 + mm;
    if(is_monthly) {
      tmin += da * 24 * 60;
    }

    n = snprintf(p, m, "[%d,", tmin);
    p += n;  m -= n;
    floatOrNullAndComma(wd);
    n = snprintf(p, m, "%d]", pu);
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

  if (!client) {
    return false;         // Return if no client
  }

  // if you get a client,

  // Serial.println("new client");           // print a message out the serial port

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
        Serial.println("Show config json");
        show_config_json(client);
        Serial.println("Did config json");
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
        Serial.println("Did config");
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

  if (setConfig || doDelete) {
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
      int oldLoggingInterval = pump_on ? cfg.loggingIntervalWithPump : cfg.loggingInterval;
      int oldLoggingIntervalMonthly = cfg.loggingIntervalMonthly;
      int oldSetupModeTime = cfg.setupModeTime;
      parseConfig(body);

      // Update time of next write to the SD. It's OK if it's in the past as
      // in this case it will be done at the next opportunity.
      int newLoggingInterval = pump_on ? cfg.loggingIntervalWithPump : cfg.loggingInterval;
      long last_write_to_sd = millis() - oldLoggingInterval * 60 * 1000;
      next_write_to_sd = last_write_to_sd + newLoggingInterval * 60 * 1000;
      long last_write_to_sd_monthly = millis() - oldLoggingIntervalMonthly * 60 * 1000;
      next_write_to_sd_monthly = last_write_to_sd_monthly + cfg.loggingIntervalMonthly * 60 * 1000;

      if (cfg.setupModeTime > oldSetupModeTime) {
        // Go into setup mode automatically
        in_setup_mode = true;
        end_setup_time = millis() + cfg.setupModeTime * 60 * 1000;
        next_update_chart = millis() + SUPPLY_24V_TIME_MS + MEASUREMENT_SLACK_MS + MEASUREMENT_TIME_MS;
      }

      redirect_to_home(client);
    }
#ifdef ALLOW_DELETE_VIA_WEB
    else if (doDelete) {
      Watchdog.debug(125);
      handle_delete(client, body);
    }
#endif
  }
  Watchdog.debug(126);

  // close the connection:
  client.stop();
  // Serial.println("client disconnected");
  Watchdog.debug(127);
  return true;
}


int counter_disp = 0;
int counter_wifi = 0;
int cc = 0;


static inline void wifi_connect_or_disconnect()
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

static bool ntfyPublishWithClient(Client &client, const ParsedNtfyServer &server, const char *body) {
  RTCTime now = getCorrectedRTCTime();

  const int contentLength = strlen(body);
  client.print("POST ");
  client.print(server.basePath);
  client.print(cfg.ntfyTopic);
  client.println(" HTTP/1.1");
  client.print("Host: ");
  client.println(server.host);
  client.println("User-Agent: UNO-R4-WellControl/1.0");
  client.println("Content-Type: text/plain; charset=utf-8");
  client.print("Title: ");
  client.print(cfg.description);
  client.println(" alert");
  client.println("Priority: high");
  client.println("Tags: warning,well");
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
  if (overvoltage_hit) {
    return false;
  }
  RTCTime now = getCorrectedRTCTime();
  return dayOfYearId(now) != ntfyLastSentYday;
}

static void resetNtfyDailyLimit() {
  ntfyLastSentYday = -1;
  ntfyTimeOnLatched = false;
  overvoltage_hit = false;
}

static bool ntfyPublishAlert(const char *body) {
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
    return ntfyPublishWithClient(ssl, server, body);
  }

  WiFiClient plain;
  plain.setTimeout(8000);
  if (!plain.connect(server.host, server.port)) {
    Serial.println("ntfy: connect failed");
    return false;
  }
  return ntfyPublishWithClient(plain, server, body);
}

static void maybeSendNtfyPumpOnAlert() {
  if (ntfyTimeOnLatched || !ntfyCanSendToday()) {
    return;
  }
  if (pump_on_time == 0) {
    return;
  }
  long delta = millis() - pump_on_time;
  if (delta < cfg.ntfyPumpOnTime * 60 * 1000) {
      return;
  }

  char body[256];
  snprintf(body, sizeof(body),
           "%s: Pump on time exceeded %d minute%s.",
           cfg.description[0] ? cfg.description : cfg.hostname,
           cfg.ntfyPumpOnTime,
           cfg.ntfyPumpOnTime == 1 ? "" : "s");
  if (ntfyPublishAlert(body)) {
    ntfyTimeOnLatched = true;
    ntfyLastSentYday = dayOfYearId(getCorrectedRTCTime());
  }
}

long lastPrint = 0;



void loop() {

  Watchdog.poll();
  Watchdog.debug(10);

  long millis_at_start = millis();

  bool busyWeb = false;

  Watchdog.debug(11);
  if (server_running) {
      // Required for ArduinoMDNS library
      mdns.run();
      busyWeb = handle_web_server();
      if (busyWeb) {
        last_web_busy = millis();
      }
      maybeSendNtfyPumpOnAlert();
  }
  Watchdog.debug(12);

  bool pump_was_on = pump_on;
  pump_on = !digitalRead(PUMP_PIN);
  if (!pump_on) {
    pump_on_time = 0;
  } else if (pump_on_time == 0) {
    pump_on_time = millis();
  }

  if (pump_on != pump_was_on) {
    // Note: Write to SD when pump switched on/off is delayed to get an up-to-date measurement
    long delta = next_write_to_sd - millis();
    long new_delta = SUPPLY_24V_TIME_MS + MEASUREMENT_SLACK_MS + MEASUREMENT_TIME_MS;
    if (new_delta < delta) {
      next_write_to_sd = millis() + new_delta;
    }
  }


  // When is the next measurement?
  long delta_sd = next_write_to_sd - millis();
  long delta_sd_monthly = next_write_to_sd_monthly - millis();
  long delta_chart = next_update_chart - millis();
  if (delta_sd < 0) { delta_sd = 1000 * 1000; }
  if (delta_sd_monthly < 0) { delta_sd_monthly = 1000 * 1000; }
  if (delta_chart < 0) { delta_chart = 1000 * 1000; }
  next_measurement_time = millis() + min(delta_sd, min(delta_chart, delta_sd_monthly));

  if (display_on || millis() - last_web_busy < 10 * 1000) {
    next_measurement_time = millis() + 1000;
  }

  // Turn off power if it makes sense
  long delta_off = millis() + 2 * SUPPLY_24V_TIME_MS + MEASUREMENT_SLACK_MS + MEASUREMENT_TIME_MS - next_measurement_time;
  if (!next_measurement_time ||
      (delta_off < 0)) {
    if (supply_24v_on) {
      Serial.println("Turn off power");
      digitalWrite(SENSOR_ENABLE_PIN, HIGH); // sensor power off
      supply_24v_on = false;
    }
  }

  if (next_measurement_time) {

    long delta = millis() + SUPPLY_24V_TIME_MS + MEASUREMENT_SLACK_MS + MEASUREMENT_TIME_MS - next_measurement_time;
    // Serial.print("Time since power on: ");
    //Serial.println(delta);

    if (delta > 0) {
      if (!supply_24v_on && !overvoltage_hit) {
        Serial.println("Turn on power");
        digitalWrite(SENSOR_ENABLE_PIN, LOW); // sensor power on
        supply_24v_on = true;
        supply_24v_on_time = millis();
      } else {
        // Serial.println("Power already on");
      }
    }

    if (supply_24v_on) {
      // float instant_voltage = analogRead(SENSOR_ADC_PIN) * ADC_REF_V / ADC_MAX;  // If using internal ADC
      float instant_voltage = ads.readADC_SingleEnded(0) * ADS_LSB_V;
      if (instant_voltage > ADC_OVERVOLTAGE_LIMIT) {
          digitalWrite(SENSOR_ENABLE_PIN, HIGH); // sensor power off
          Serial.println("Overvoltage");
          supply_24v_on = false;
          overvoltage_hit = true;
          water_depth = NAN;
          char body[256];
          snprintf(body, sizeof(body),
                  "%s: Overvoltage %.2fV > %.2fV",
                  cfg.description[0] ? cfg.description : cfg.hostname,
                  instant_voltage,
                  ADC_OVERVOLTAGE_LIMIT);
          if (ntfyPublishAlert(body)) {
            ntfyTimeOnLatched = true;
            ntfyLastSentYday = dayOfYearId(getCorrectedRTCTime());
          }
      }

      long delta = millis() - supply_24v_on_time;
      if (delta> SUPPLY_24V_TIME_MS) {

          if (measurement_start_time == 0) {
            measurement_start_time = millis();
            sum_adc_voltages = 0;
            num_adc_voltages = 0;
          }
  
          // Supply is on and stabilized
          sum_adc_voltages += instant_voltage;
          num_adc_voltages ++;
      }
    }

    delta = millis() - measurement_start_time;
    int actual_measurement_time = in_setup_mode ? MEASUREMENT_TIME_MS_SETUP : MEASUREMENT_TIME_MS;
    if (delta >= actual_measurement_time) {

      float voltage = num_adc_voltages > 0 ? sum_adc_voltages / num_adc_voltages : 0;

      float current_mA = voltage / SHUNT_OHMS * 1000.0;
      water_depth =  (current_mA - SENSOR_MIN_MA) * DEPTH_MAX_M / (SENSOR_MAX_MA - SENSOR_MIN_MA);

      // Callibration
      water_depth += cfg.zeroOfs_mm / 1000.0; // zero offset (millimeters)
      water_depth *= 1.0 + cfg.scaleAdj_ppm / 1000.0; // scale adjustment (parts per thousand)

      if (water_depth < -1.00) {
        water_depth = NAN;
      }

      // Serial.print("depth: ");
      // Serial.print(water_depth);
      // Serial.print(" num_adc_values: ");
      // Serial.print(num_adc_values);
      // Serial.print(" voltage: ");
      // Serial.println(voltage);
      min_water_depth = min(water_depth, min_water_depth);
      max_water_depth = max(water_depth, max_water_depth);
      measurement_start_time = 0;
    }
  }



  int change_screen_state = 0;

  bool do_update_chart = 0;
  long delta = millis() - next_update_chart;
  if (delta >= 0) {
    do_update_chart = 1;

    int interval = in_setup_mode ? 250 : 24 * 60 * 60 * 1000 / CHART_LEN;
    next_update_chart = millis() + interval;
  }
  if (in_setup_mode) {
    long delta = millis() - end_setup_time;
    if (delta > 0) {
      in_setup_mode = false;
      init_chart();
    }
  }


    // Write to SD
    if (setRTC) {
      // Need time set up via NTP
      long delta = millis() - next_write_to_sd;
      if (delta >= 0) { // Note: Write to SD when pump switched on/off is delayed to get an up-to-date measurement
        write_to_sd(/* is_monthly */ false);
        int loggingInterval = pump_on ? cfg.loggingIntervalWithPump : cfg.loggingInterval;
        next_write_to_sd = millis() + loggingInterval * 60 * 1000;
      }
      delta = millis() - next_write_to_sd_monthly;
      if (delta >= 0) { // Note: Write to SD when pump switched on/off is delayed to get an up-to-date measurement
        write_to_sd(/* is_monthly */ true);
        next_write_to_sd_monthly = millis() + cfg.loggingIntervalMonthly * 60 * 1000;
      }
    }

    // Update the on-display chart
    if (do_update_chart) {
      update_chart(water_depth);
      change_screen_state = 1;
    }


  // Update display
  if (counter_disp == 0 || change_screen_state) {

      lux = lightMeter.readLightLevel();
      
      if (display_on && lux < cfg.lightThresholdOff) {
        Serial.print(lux);
        Serial.print(" lx < ");
        Serial.print(cfg.lightThresholdOff);
        Serial.println(" => turn display off");
        display_on = false;
        u8g2.setPowerSave(1);
      } else if (!display_on && lux > cfg.lightThresholdOn) {
        Serial.print(lux);
        Serial.print(" lx > ");
        Serial.print(cfg.lightThresholdOn);
        Serial.println(" => turn display on");
        display_on = true;     
        u8g2.setPowerSave(0); 
      }

    if (display_on) {
      update_main_screen();
    }
    counter_disp = 20;
  }
  counter_disp --;

  Watchdog.debug(13);
  wifi_connect_or_disconnect();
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
