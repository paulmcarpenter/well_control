/*
  UnoR4Watchdog.h
  Software watchdog for Arduino UNO R4 WiFi / Minima
  with hardware WDT backstop

  Usage:
    #include "UnoR4Watchdog.h"

    UnoR4Watchdog watchdog;

    void setup() {
      Serial.begin(115200);

      // Start 60 s watchdog
      watchdog.begin(60000);

      int last;
      if (watchdog.takeLastDebug(last)) {
        Serial.print("Recovered watchdog debug checkpoint: ");
        Serial.println(last);
      }
    }

    void loop() {
      watchdog_poll();   // call often
      watchdog_debug(10);

      // ... your code ...
    }

  Notes:
    - watchdog_debug(s) writes s to flash-backed EEPROM only when s changes.
    - If the board resets for some other reason, the stored value may still be present
      until you consume it with takeLastDebug().
*/

#pragma once

#include <Arduino.h>
#include <EEPROM.h>
#include <FspTimer.h>
#include <WDT.h>
#include <Adafruit_MCP23X17.h>  // I2C buttons

void message(const char *msgStr);

void mcpWriteDebugByte(uint8_t value) {
  // GPA configured as outputs
  Wire.beginTransmission(0x20);
  Wire.write(0x15); // OLATB register
  Wire.write(value);
  Wire.endTransmission();
}

int mcpReadDebugByte() {
  Wire.beginTransmission(0x20);
  Wire.write(0x15); // OLATB register
  Wire.endTransmission(false);

  Wire.requestFrom(0x20, 1);
  if (Wire.available()) {
    return Wire.read();
  }
  return -1;
}

class UnoR4Watchdog {
public:
  bool begin(bool hasMCP, uint32_t timeoutMs = 60000, uint32_t hwTimeoutMs = 5592) {
    _instance = this;
    _timeoutMs = timeoutMs;
	  _hwTimeoutMs = hwTimeoutMs;
    _lastPollMs = millis();
    _expired = false;
    _hasMCP = hasMCP;
    _maxDelta = 0;
    _lastInterrupt = 0;

    uint8_t timerType;
    int8_t timerIndex = FspTimer::get_available_timer(timerType, true);
    if (timerIndex < 0) {
      return false;
    }

    // 4 Hz callback = every 250 ms
    const float freqHz = 4.0f;

    if (!_timer.begin(TIMER_MODE_PERIODIC, timerType, timerIndex,
                      freqHz, 0.0f, timerCallback, nullptr)) {
      return false;
    }
    if (!_timer.setup_overflow_irq()) {
      return false;
    }
    if (!_timer.open()) {
      return false;
    }
    if (!_timer.start()) {
      return false;
    }

    // Start hardware WDT after setting up software watchdog
    // On the current Renesas core, WDT.begin(timeout_ms) starts the watchdog
    // and WDT.refresh() pets it.
    if (!WDT.begin(_hwTimeoutMs)) {
      return false;
    }

    return true;
  }

  void end() {
    _timer.stop();
    _timer.close();
    _instance = nullptr;
  }

  void poll() {
    //noInterrupts();
    WDT.refresh();
    _lastPollMs = millis();
    //interrupts();
  }

  void debug(int s) {
    //noInterrupts();
    _lastDebug = s;
    if (_hasMCP) {
      mcpWriteDebugByte(s);
    }
    //interrupts();
  }

  int getMaxDelta() {
    return _maxDelta;
  }

  void clearMaxDelta() {
    _maxDelta = 0;
  }

  // Returns true once after a reset if a saved debug checkpoint exists.
  bool takeLastDebug(int &out) {
    Record r;
    EEPROM.get(EEPROM_ADDR, r);

    if (!isValid(r)) {
      return false;
    }

    out = r.lastDebug;

    // Clear after reading so you don't keep seeing stale values forever.
    clearStoredDebug();
    return true;
  }

  void clearStoredDebug() {
    Record empty{};
    EEPROM.put(EEPROM_ADDR, empty);
  }

private:
  struct Record {
    uint32_t magic;
    int32_t  lastDebug;
    uint32_t checksum;
  };

  static constexpr int EEPROM_ADDR = 6000;
  static constexpr uint32_t MAGIC = 0x57444731UL; // "WDG1"

  static UnoR4Watchdog *_instance;
  FspTimer _timer;

  volatile uint32_t _lastPollMs = 0;
  volatile int32_t  _lastDebug = -1;
  volatile bool _expired = false;

  uint32_t _timeoutMs = 60000;
  uint32_t _hwTimeoutMs;
  bool _hasMCP = false;
  int _maxDelta = 0;
  int _lastInterrupt = 0;

  static uint32_t checksumFor(int32_t s) {
    uint32_t x = (uint32_t)s;
    return (x ^ 0xA5A55A5AUL ^ MAGIC);
  }

  static bool isValid(const Record &r) {
    return (r.magic == MAGIC) && (r.checksum == checksumFor(r.lastDebug));
  }


  void saveDebugToEeprom(int32_t s) {
    Record r;
    r.magic = MAGIC;
    r.lastDebug = s;
    r.checksum = checksumFor(s);
    EEPROM.put(EEPROM_ADDR, r);
  }


  void handleTimerTick() {
    // const uint32_t now = millis();
    // const uint32_t age = now - _lastPollMs;

    if (_lastInterrupt) {
      int lastDelta = millis() - _lastInterrupt;
      _maxDelta = (lastDelta > _maxDelta) ? lastDelta : _maxDelta;
    }
    _lastInterrupt = millis();

    WDT.refresh();

#if 0
    if (!_expired && age >= _timeoutMs) {
      char buf[1024];
      snprintf(buf, sizeof(buf), "Software watchdog %d", (int)_lastDebug);
      buf[sizeof(buf)-1] = 0;
      message(buf);

      mcpWriteDebugByte(250);
	  _expired = true;
      // lastDebug has already been mirrored to EEPROM by debug()
          // Persist immediately so the ISR never needs to touch EEPROM/flash.
      // saveDebugToEeprom(_lastDebug);

      // __DSB();
      // NVIC_SystemReset();
      while (true) { 
          WDT.refresh();
       }
    }
#endif
  }

  static void timerCallback(timer_callback_args_t *) {
    if (_instance != nullptr) {
      _instance->handleTimerTick();
    }
  }
};

UnoR4Watchdog *UnoR4Watchdog::_instance = nullptr;


// -----------------------------------------------------------------------------
// Global wrappers matching your requested API
// -----------------------------------------------------------------------------

