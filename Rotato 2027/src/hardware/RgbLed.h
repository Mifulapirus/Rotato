#pragma once
// =============================================================================
// RgbLed.h — Addressable RGB status LED (D2, WS2812-style, 1 pixel)
// =============================================================================
// Copyright (c) 2026 Angel Hernandez (www.thehomelab.dev)
// Non-Commercial Source-Available License — see LICENSE for full terms.
// Attribution required for ALL derivative works, including AI-generated code.
//
// The 5050 RGB LED with a built-in controller (LiteOn LTST-E563C) on
// PIN_STATUS_LED. One data wire, 24 bits per update, sent by the ESP32 RMT
// peripheral through the core's neopixelWrite() — no extra library.
//
// WHAT IT SHOWS:
//   main.cpp picks the most important robot EVENT (boot, weapon, battery low…,
//   same priority order as the blue LED — see config.h). Each event has a
//   BEHAVIOUR: an effect (solid, breathe, blink…) and a color. The behaviours
//   and the brightness are set in the web UI (Settings → Lights) and saved in
//   NVS, so they survive reboots. A fresh robot uses the defaults in RgbLed.cpp
//   (rainbow while booting).
//
// USAGE:
//   rgbLed.begin();                          // loads saved behaviours
//   rgbLed.setEvent(RgbLed::Event::IDLE);    // every loop, from the priority logic
//   rgbLed.update();                         // every loop — animates, ~50 updates/s
// =============================================================================

#include <Arduino.h>
#include <ArduinoJson.h>
#include "config.h"

class RgbLed {
public:
    // Robot events, highest priority first. Keep EVENT_KEYS in RgbLed.cpp in step.
    enum class Event : uint8_t {
        BOOT,           // power-on: ESC arming hold (and at least RGB_BOOT_MIN_MS)
        WEAPON,         // weapon spinning
        BATTERY_LOW,    // battery low / missing
        PAIRING,        // controller pairing window open
        GAMEPAD,        // game controller connected
        CONNECTED,      // browser or BLE app connected (no controller)
        IDLE,           // nobody connected
        COUNT
    };

    enum class Effect : uint8_t {
        OFF, SOLID, BREATHE, BLINK, STROBE, DOUBLE, RAINBOW,
        COUNT
    };

    struct Behaviour {
        uint8_t effect;     // Effect
        uint8_t r, g, b;    // color (ignored by OFF and RAINBOW)
    };

    void begin();

    // The event the robot is in right now (cheap — call every loop).
    void  setEvent(Event e);
    Event getEvent() const { return _event; }
    const char* activeKey() const;     // what the LED shows now, incl. a preview ("idle", …)

    // Call every loop() — animates the current behaviour.
    void update();

    // Web UI commands: {"type":"led_set"|"led_brightness"|"led_test"|"led_reset", …}.
    // Returns true when the settings changed (the caller re-broadcasts them).
    bool handleCommand(const char* type, JsonVariantConst msg);

    // {"type":"led","brightness":40,"events":{"boot":{"effect":"rainbow","color":"#ff00ff"},…}}
    void toJson(JsonDocument& doc) const;

private:
    Event     _event      = Event::BOOT;
    uint32_t  _start_ms   = 0;          // when the shown behaviour started (effects begin in phase)
    uint8_t   _brightness = 0;          // 0–100 %
    Behaviour _cfg[(int)Event::COUNT];

    int       _preview    = -1;         // event shown by "Test" (-1 = none)
    uint32_t  _previewEnd = 0;

    uint32_t  _lastTick   = 0;
    uint32_t  _lastRgb    = 0xFFFFFFFF; // last color sent (skip redundant writes)
    bool      _ok         = false;

    void loadDefaults();
    void load();
    void save() const;
    void startPreview(int ev);
    void write(uint8_t r, uint8_t g, uint8_t b);
};
