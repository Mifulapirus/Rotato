#pragma once
// =============================================================================
// WiFiManager.h — Access Point + Optional Station Mode
// =============================================================================
// Copyright (c) 2026 Angel Hernandez (www.thehomelab.dev)
// Non-Commercial Source-Available License — see LICENSE for full terms.
// Attribution required for ALL derivative works, including AI-generated code.
//
// Manages WiFi connectivity for the robot controller.
//
// DEFAULT BEHAVIOR (Access Point mode):
//   The robot creates its own WiFi hotspot on boot.
//   SSID: "Rotato-XXXX" (last 4 chars of MAC address, unique per robot)
//   Password: defined in config.h
//   Robot IP: 192.168.4.1
//
// OPTIONAL STATION MODE:
//   If the user enters home WiFi credentials via the web UI, they are saved
//   to flash memory (using Arduino's Preferences / ESP32 NVS storage).
//   On the next boot, the robot will try to connect to that network first.
//   If it can't connect within STA_CONNECT_TIMEOUT_MS, it falls back to AP mode.
//
// WHY NVS (Non-Volatile Storage)?
//   NVS stores small key-value pairs that survive power cycles.
//   Think of it like EEPROM but more reliable and flexible.
// =============================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include "config.h"

enum class RobotWiFiMode {
    ACCESS_POINT,   // Robot is its own hotspot
    STATION         // Robot connected to existing WiFi network
};

class WiFiManager {
public:
    // Initialize WiFi. Tries STA if saved credentials exist, otherwise starts AP.
    void begin();

    // Save new WiFi credentials to NVS and reboot into STA mode.
    void saveCredentials(const String& ssid, const String& password);

    // Clear saved credentials AND custom robot name/AP password, return to defaults.
    void clearCredentials();

    // ── Robot identity ───────────────────────────────────────────────────────
    // Save a custom robot name to NVS. Reboots to apply (SSID + BLE advert change).
    // Name must NOT match "Rotato-XXXX" (4 hex chars) — those are reserved defaults.
    // Returns false and does NOT reboot if the name is forbidden or too short.
    bool saveRobotName(const String& name);

    // Reset the robot name to the hardware default ("Rotato-XXXX") and reboot.
    void clearRobotName();

    // Returns the hardware-derived default name ("Rotato-XXXX") — never custom.
    String getDefaultName() const { return _defaultName; }

    // Returns the current active robot name (custom override, or hardware default).
    String getRobotName() const { return _apSSID; }

    // ── AP password ──────────────────────────────────────────────────────────
    // Change the Access Point password stored in NVS. Reboots to apply.
    // Pass must be >= 8 characters (WPA2 minimum).
    bool saveApPassword(const String& pass);

    // Save any combination of settings with ONE reboot (the Network tab's
    // Save & reboot). Empty strings mean "leave unchanged"; resetName = go back
    // to the default name. Validates everything first: returns false and saves
    // nothing if the name is reserved/too long or the AP password isn't 8-63.
    bool saveSettings(const String& ssid, const String& pass,
                      const String& name, bool resetName, const String& apPass);

    // Returns the currently active AP password (custom or compiled-in default).
    String getApPassword() const { return _apPassword; }

    // Home WiFi saved in NVS (empty strings if none) — for "show password" in the UI.
    void getSavedWifi(String& ssid, String& pass) const;

    // Station mode: print RSSI / channel / power-save to Serial (no-op in AP mode).
    void logLink() const;

    // WiFi modem sleep (station mode). Off = lowest lag on a home network, but
    // ESP-IDF requires it ON while Bluetooth runs (the chip aborts otherwise),
    // so call setPowerSave(true) BEFORE starting Bluetooth.
    void setPowerSave(bool on);

    // Returns the current WiFi mode (ACCESS_POINT or STATION)
    RobotWiFiMode getMode() const { return _mode; }

    // Returns the robot's current IP address as a string
    String getIPAddress() const;

    // Returns the full AP SSID (e.g. "Rotato-A3F2")
    String getSSID() const { return _apSSID; }

    // ── Hotspot channel ──────────────────────────────────────────────────────
    // Setting: 0 = auto (survey at boot, pick the quietest of 1 / 6 / 11) or a
    // fixed channel 1–13. Saved in NVS; used the next time the hotspot starts.
    uint8_t getApChannelSetting() const { return _apChSetting; }
    uint8_t getApChannel() const        { return _apCh; }     // in use (0 = no hotspot)
    // Save the setting. Returns true if the hotspot must restart to apply it.
    bool    saveApChannel(uint8_t ch);

    // Channel survey (what the robot hears on 1 / 6 / 11), for Settings → Network.
    // startSurvey() begins a background scan (the link pauses ~2 s);
    // pollSurvey() — call from loop() — returns true once new results are in.
    void startSurvey();
    bool pollSurvey();
    bool surveyRunning() const { return _surveyRunning; }
    void surveyJson(String& out) const;   // {"type":"wifi_survey",…}

private:
    RobotWiFiMode _mode = RobotWiFiMode::ACCESS_POINT;
    String      _apSSID;       // active SSID (custom name or default)
    String      _defaultName;  // hardware-derived "Rotato-XXXX", never changes
    String      _apPassword;   // active AP password (custom or AP_PASSWORD)
    Preferences _prefs;        // NVS storage handle

    struct ChannelLoad { uint8_t ch; uint8_t count; int8_t best; float load_mw; };
    uint8_t     _apChSetting = 0;        // 0 = auto
    uint8_t     _apCh        = 0;        // channel the hotspot runs on
    uint8_t     _surveyPick  = 0;        // quietest channel in the last survey
    ChannelLoad _survey[3]   = {};       // channels 1 / 6 / 11
    bool        _haveSurvey  = false;
    bool        _surveyRunning = false;
    uint32_t    _surveyAt_ms = 0;

    // Fold the current scan results (WiFi.SSID(i)…) into _survey / _surveyPick.
    void analyseScan(int n);

    // Try to connect to saved WiFi network. Returns true if successful.
    bool connectToSavedNetwork();

    // Start the robot's own Access Point hotspot
    void startAccessPoint();

    // Generate unique SSID using last 4 chars of MAC address
    String buildSSID();
};
