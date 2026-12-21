// =============================================================================
// RgbLed.cpp — Addressable RGB status LED (Implementation)
// =============================================================================
// Copyright (c) 2026 Angel Hernandez (www.thehomelab.dev)
// Non-Commercial Source-Available License — see LICENSE for full terms.
// Attribution required for ALL derivative works, including AI-generated code.

#include "RgbLed.h"
#include <Preferences.h>

static constexpr uint32_t TICK_MS        = 20;     // ~50 updates/s
static constexpr uint32_t PREVIEW_MS     = 4000;   // "Test" shows a behaviour this long
static constexpr uint8_t  CFG_VERSION    = 1;      // bump when the saved layout changes
static const char*        NVS_NS         = "rgbled";

// Names used by the web UI and the JSON messages (order = the enums).
static const char* const EVENT_KEYS[]  = { "boot", "weapon", "battery", "pairing", "gamepad", "connected", "idle" };
static const char* const EFFECT_KEYS[] = { "off", "solid", "breathe", "blink", "strobe", "double", "rainbow" };
static_assert(sizeof(EVENT_KEYS)  / sizeof(EVENT_KEYS[0])  == (int)RgbLed::Event::COUNT,  "EVENT_KEYS");
static_assert(sizeof(EFFECT_KEYS) / sizeof(EFFECT_KEYS[0]) == (int)RgbLed::Effect::COUNT, "EFFECT_KEYS");

// Saved in NVS as one blob.
struct SavedCfg {
    uint8_t version;
    uint8_t brightness;
    RgbLed::Behaviour b[(int)RgbLed::Event::COUNT];
};

// ── Defaults (fresh robot, or "Reset to defaults") ──────────────────────────
void RgbLed::loadDefaults() {
    using E = Effect;
    _brightness = RGB_LED_BRIGHTNESS_DEFAULT;
    _cfg[(int)Event::BOOT]        = { (uint8_t)E::RAINBOW, 255,   0, 255 };
    _cfg[(int)Event::WEAPON]      = { (uint8_t)E::STROBE,  255,   0,   0 };   // red strobe
    _cfg[(int)Event::BATTERY_LOW] = { (uint8_t)E::DOUBLE,  255,  90,   0 };   // orange double blink
    _cfg[(int)Event::PAIRING]     = { (uint8_t)E::BLINK,     0,  80, 255 };   // blue blink
    _cfg[(int)Event::GAMEPAD]     = { (uint8_t)E::SOLID,   150,   0, 255 };   // purple
    _cfg[(int)Event::CONNECTED]   = { (uint8_t)E::SOLID,     0, 255,  60 };   // green
    _cfg[(int)Event::IDLE]        = { (uint8_t)E::BREATHE,   0, 200, 255 };   // cyan breathe
}

void RgbLed::load() {
    loadDefaults();
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;             // nothing saved yet — fresh robot
    SavedCfg c;
    if (p.getBytesLength("cfg") == sizeof(c) && p.getBytes("cfg", &c, sizeof(c)) == sizeof(c)
        && c.version == CFG_VERSION) {
        _brightness = min<uint8_t>(c.brightness, 100);
        for (int i = 0; i < (int)Event::COUNT; i++)
            if (c.b[i].effect < (uint8_t)Effect::COUNT) _cfg[i] = c.b[i];
    }
    p.end();
}

void RgbLed::save() const {
    SavedCfg c;
    c.version    = CFG_VERSION;
    c.brightness = _brightness;
    memcpy(c.b, _cfg, sizeof(c.b));
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putBytes("cfg", &c, sizeof(c));
    p.end();
}

// ── Public API ──────────────────────────────────────────────────────────────
void RgbLed::begin() {
#ifdef HAS_RGB_LED
    load();
    _ok       = true;
    _event    = Event::BOOT;
    _start_ms = millis();
    write(0, 0, 0);   // the LED powers up random/white on some parts — clear it
    Serial.printf("[RGB] Status LED on GPIO%d, brightness %u%%.\n", PIN_STATUS_LED, _brightness);
#endif
}

void RgbLed::setEvent(Event e) {
    if (e == _event) return;
    _event = e;
    if (_preview < 0) _start_ms = millis();   // new behaviour starts at its beginning
}

const char* RgbLed::activeKey() const {
    return EVENT_KEYS[_preview >= 0 ? _preview : (int)_event];
}

void RgbLed::startPreview(int ev) {
    _preview    = ev;
    _previewEnd = millis() + PREVIEW_MS;
    _start_ms   = millis();
}

// Hue (0–1535) → fully saturated color.
static void wheel(uint16_t h, uint8_t& r, uint8_t& g, uint8_t& b) {
    uint8_t x = h & 0xFF;
    switch (h >> 8) {
        case 0:  r = 255;     g = x;       b = 0;       break;
        case 1:  r = 255 - x; g = 255;     b = 0;       break;
        case 2:  r = 0;       g = 255;     b = x;       break;
        case 3:  r = 0;       g = 255 - x; b = 255;     break;
        case 4:  r = x;       g = 0;       b = 255;     break;
        default: r = 255;     g = 0;       b = 255 - x; break;
    }
}

void RgbLed::update() {
    if (!_ok) return;
    uint32_t now = millis();
    if (now - _lastTick < TICK_MS) return;
    _lastTick = now;

    if (_preview >= 0 && (int32_t)(now - _previewEnd) >= 0) {
        _preview  = -1;
        _start_ms = now;
    }
    const Behaviour& bh = _cfg[_preview >= 0 ? _preview : (int)_event];
    uint32_t t = now - _start_ms;

    uint8_t r = bh.r, g = bh.g, b = bh.b;
    float level = 1.0f;                                  // 0–1 multiplier on the color
    switch ((Effect)bh.effect) {
        case Effect::OFF:     level = 0; break;
        case Effect::SOLID:   break;
        case Effect::BREATHE: {                          // 2.5 s smooth in/out, never fully dark
            float s = 0.5f - 0.5f * cosf(2.0f * PI * (t % 2500) / 2500.0f);
            level = 0.06f + 0.94f * s * s;
            break;
        }
        case Effect::BLINK:   level = (t % 1000) < 500 ? 1 : 0; break;
        case Effect::STROBE:  level = (t % 100)  < 50  ? 1 : 0; break;
        case Effect::DOUBLE: {                           // two quick flashes every second
            uint32_t p = t % 1000;
            level = (p < 100 || (p >= 200 && p < 300)) ? 1 : 0;
            break;
        }
        case Effect::RAINBOW: wheel((uint16_t)((t % 3000) * 1536 / 3000), r, g, b); break;
        default:              level = 0; break;
    }

    float k = level * _brightness / 100.0f;
    write((uint8_t)(r * k + 0.5f), (uint8_t)(g * k + 0.5f), (uint8_t)(b * k + 0.5f));
}

void RgbLed::write(uint8_t r, uint8_t g, uint8_t b) {
#ifdef HAS_RGB_LED
    uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    if (rgb == _lastRgb) return;
    _lastRgb = rgb;
    // neopixelWrite() sends G,R,B — the WS2812 order. RGB_LED_ORDER_RGB swaps
    // red and green for parts that expect R,G,B.
  #ifdef RGB_LED_ORDER_RGB
    neopixelWrite(PIN_STATUS_LED, g, r, b);
  #else
    neopixelWrite(PIN_STATUS_LED, r, g, b);
  #endif
#endif
}

// ── Web UI ──────────────────────────────────────────────────────────────────
static int findKey(const char* const* keys, int n, const char* s) {
    if (!s) return -1;
    for (int i = 0; i < n; i++) if (strcmp(keys[i], s) == 0) return i;
    return -1;
}

bool RgbLed::handleCommand(const char* type, JsonVariantConst msg) {
    // {"type":"led_set","event":"idle","effect":"breathe","color":"#00c8ff"}
    if (strcmp(type, "led_set") == 0) {
        int ev = findKey(EVENT_KEYS,  (int)Event::COUNT,  msg["event"]);
        int ef = findKey(EFFECT_KEYS, (int)Effect::COUNT, msg["effect"]);
        if (ev < 0 || ef < 0) return false;
        Behaviour& bh = _cfg[ev];
        bh.effect = (uint8_t)ef;
        const char* col = msg["color"] | "";
        if (col[0] == '#' && strlen(col) == 7) {
            uint32_t v = strtoul(col + 1, nullptr, 16);
            bh.r = v >> 16; bh.g = v >> 8; bh.b = v;
        }
        save();
        startPreview(ev);                 // show the change right away
        Serial.printf("[RGB] %s → %s %s\n", EVENT_KEYS[ev], EFFECT_KEYS[ef], col);
        return true;
    }
    // {"type":"led_brightness","value":40}
    if (strcmp(type, "led_brightness") == 0) {
        _brightness = (uint8_t)constrain((int)(msg["value"] | (int)_brightness), 0, 100);
        save();
        return true;
    }
    // {"type":"led_test","event":"boot"}
    if (strcmp(type, "led_test") == 0) {
        int ev = findKey(EVENT_KEYS, (int)Event::COUNT, msg["event"]);
        if (ev >= 0) startPreview(ev);
        return false;
    }
    // {"type":"led_reset"}
    if (strcmp(type, "led_reset") == 0) {
        loadDefaults();
        save();
        startPreview((int)Event::BOOT);
        Serial.println("[RGB] Behaviours reset to defaults.");
        return true;
    }
    // {"type":"led_get"} — the caller just re-broadcasts
    return strcmp(type, "led_get") == 0;
}

void RgbLed::toJson(JsonDocument& doc) const {
    doc["type"]       = "led";
    doc["brightness"] = _brightness;
    JsonObject evs = doc["events"].to<JsonObject>();
    for (int i = 0; i < (int)Event::COUNT; i++) {
        char col[8];
        snprintf(col, sizeof(col), "#%02x%02x%02x", _cfg[i].r, _cfg[i].g, _cfg[i].b);
        JsonObject o = evs[EVENT_KEYS[i]].to<JsonObject>();
        o["effect"] = EFFECT_KEYS[_cfg[i].effect];
        o["color"]  = col;
    }
}
