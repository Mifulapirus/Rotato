// =============================================================================
// WiFiManager.cpp — Access Point + Optional Station Mode (Implementation)
// =============================================================================
// Copyright (c) 2026 Angel Hernandez (www.thehomelab.dev)
// Non-Commercial Source-Available License — see LICENSE for full terms.
// Attribution required for ALL derivative works, including AI-generated code.

#include "WiFiManager.h"
#include "NetDiscovery.h"
#include <esp_wifi.h>
#include <ArduinoJson.h>

// NVS namespace and keys for storing WiFi credentials + robot identity
static const char* NVS_NAMESPACE    = "robot_wifi";
static const char* NVS_KEY_SSID     = "ssid";
static const char* NVS_KEY_PASS     = "pass";
static const char* NVS_KEY_NAME     = "name";
static const char* NVS_KEY_AP_PASS  = "ap_pass";
static const char* NVS_KEY_AP_CH    = "ap_ch";     // 0 = auto

// Non-overlapping 2.4 GHz channels the auto mode chooses from.
static const uint8_t AP_CANDIDATES[3] = { 1, 6, 11 };

void WiFiManager::begin() {
    // Disable saving WiFi config to flash — prevents stale state from
    // a previous sketch or factory firmware from interfering.
    WiFi.persistent(false);
    WiFi.disconnect(true);   // Clear any leftover connection state
    WiFi.mode(WIFI_OFF);     // Start clean
    delay(100);

    // Build SSID now that radio is fresh (macAddress() needs the radio up)
    // We briefly bring radio up just to read MAC, then let begin() set the real mode
    WiFi.mode(WIFI_AP);      // AP mode so macAddress() is reliable on C3
    delay(100);
    _defaultName = buildSSID();  // hardware-derived "Rotato-XXXX", invariant

    // Load custom name + AP password from NVS (fall back to defaults if not set)
    // Open read-write so the namespace is created on the very first boot;
    // read-only (true) would fail with NOT_FOUND on a blank NVS partition.
    _prefs.begin(NVS_NAMESPACE, false);
    String customName = _prefs.getString(NVS_KEY_NAME, "");
    _apPassword = _prefs.getString(NVS_KEY_AP_PASS, AP_PASSWORD);
    _apChSetting = _prefs.getUChar(NVS_KEY_AP_CH, 0);
    if (_apChSetting > 13) _apChSetting = 0;
    _prefs.end();

    _apSSID = customName.isEmpty() ? _defaultName : customName;
    Serial.printf("[WiFi] Robot name  : %s (default: %s)\n", _apSSID.c_str(), _defaultName.c_str());
    Serial.printf("[WiFi] AP password : %s\n", _apPassword.c_str());

    // Try station mode first if we have saved credentials
    if (connectToSavedNetwork()) {
        _mode = RobotWiFiMode::STATION;
    } else {
        startAccessPoint();
        _mode = RobotWiFiMode::ACCESS_POINT;
    }
}

void WiFiManager::saveCredentials(const String& ssid, const String& password) {
    _prefs.begin(NVS_NAMESPACE, false);  // false = read/write mode
    _prefs.putString(NVS_KEY_SSID, ssid);
    _prefs.putString(NVS_KEY_PASS, password);
    _prefs.end();
    Serial.printf("[WiFi] Credentials saved for SSID: %s. Rebooting...\n", ssid.c_str());
    delay(500);
    ESP.restart();  // Reboot to apply new network settings
}

void WiFiManager::clearCredentials() {
    _prefs.begin(NVS_NAMESPACE, false);
    _prefs.clear();
    _prefs.end();
    Serial.println("[WiFi] Credentials cleared. Rebooting into AP mode...");
    delay(500);
    ESP.restart();
}

String WiFiManager::getIPAddress() const {
    if (_mode == RobotWiFiMode::STATION) {
        return WiFi.localIP().toString();
    }
    return String(AP_IP_ADDRESS);
}

// ── Private methods ────────────────────────────────────────────────────────────

bool WiFiManager::connectToSavedNetwork() {
    _prefs.begin(NVS_NAMESPACE, false);  // false = read-write (creates namespace on first boot)
    String ssid = _prefs.getString(NVS_KEY_SSID, "");
    String pass = _prefs.getString(NVS_KEY_PASS, "");
    _prefs.end();

    if (ssid.isEmpty()) {
        Serial.println("[WiFi] No saved credentials. Starting in AP mode.");
        return false;
    }

    Serial.printf("[WiFi] Trying to connect to: %s\n", ssid.c_str());
    // Name shown in the router's device list (must be set before STA starts)
    WiFi.setHostname(NetDiscovery::toHostname(_apSSID).c_str());
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());

    uint32_t startTime = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (millis() - startTime > STA_CONNECT_TIMEOUT_MS) {
            Serial.println("[WiFi] Connection timed out. Falling back to AP mode.");
            WiFi.disconnect(true);
            return false;
        }
        delay(200);
        Serial.print(".");
    }

    Serial.printf("\n[WiFi] Connected! IP: %s\n", WiFi.localIP().toString().c_str());
    logLink();
    return true;
}

// Link quality to the home router (station mode) — one line on Serial.
void WiFiManager::logLink() const {
    if (WiFi.getMode() != WIFI_STA || WiFi.status() != WL_CONNECTED) return;
    wifi_ps_type_t ps = WIFI_PS_NONE;
    esp_wifi_get_ps(&ps);
    Serial.printf("[WiFi] Link: RSSI %d dBm, channel %d, BSSID %s, power save %s\n",
                  WiFi.RSSI(), WiFi.channel(), WiFi.BSSIDstr().c_str(),
                  ps == WIFI_PS_NONE ? "off" : ps == WIFI_PS_MIN_MODEM ? "modem (min)" : "modem (max)");
}

void WiFiManager::setPowerSave(bool on) {
    WiFi.setSleep(on);   // remembered by the core; applied now and whenever STA (re)starts
    if (_mode == RobotWiFiMode::STATION)
        Serial.printf("[WiFi] Power save %s.\n", on ? "on (Bluetooth running)" : "off (lowest lag)");
}

void WiFiManager::getSavedWifi(String& ssid, String& pass) const {
    Preferences p;                                 // own instance: may run on the web server task
    if (!p.begin(NVS_NAMESPACE, true)) { ssid = ""; pass = ""; return; }   // nothing saved yet
    ssid = p.getString(NVS_KEY_SSID, "");
    pass = p.getString(NVS_KEY_PASS, "");
    p.end();
}

// ── Channel survey ─────────────────────────────────────────────────────────────
// Score each candidate channel by the WiFi energy that overlaps it: a network
// d channels away (d < 5) counts (5 - d) / 5 of its signal power (mW). Strong,
// nearby networks dominate; distant weak ones barely count.
void WiFiManager::analyseScan(int n) {
    for (int k = 0; k < 3; k++) _survey[k] = { AP_CANDIDATES[k], 0, -127, 0.0f };
    for (int i = 0; i < n; i++) {
        int ch = WiFi.channel(i), rssi = WiFi.RSSI(i);
        if (WiFi.BSSIDstr(i) == WiFi.softAPmacAddress()) continue;   // ourselves
        for (int k = 0; k < 3; k++) {
            int d = abs(ch - AP_CANDIDATES[k]);
            if (d >= 5) continue;
            ChannelLoad& c = _survey[k];
            c.count++;
            if (rssi > c.best) c.best = rssi;
            c.load_mw += (5 - d) / 5.0f * powf(10.0f, rssi / 10.0f);
        }
    }
    int pick = 0;
    for (int k = 1; k < 3; k++) if (_survey[k].load_mw < _survey[pick].load_mw) pick = k;
    _surveyPick  = AP_CANDIDATES[pick];
    _haveSurvey  = true;
    _surveyAt_ms = millis();
    Serial.printf("[WiFi] Survey: %d networks heard.", n);
    for (int k = 0; k < 3; k++)
        Serial.printf("  ch%u: %u nets, best %d dBm%s", _survey[k].ch, _survey[k].count,
                      _survey[k].count ? _survey[k].best : 0, k == pick ? " ← quietest" : "");
    Serial.println();
}

void WiFiManager::startSurvey() {
    if (_surveyRunning) return;
    // Arduino turns STA on for the scan if needed (the hotspot keeps running).
    if (WiFi.scanNetworks(true, true) == WIFI_SCAN_FAILED) {
        Serial.println("[WiFi] Survey scan failed to start.");
        return;
    }
    _surveyRunning = true;
}

bool WiFiManager::pollSurvey() {
    if (!_surveyRunning) return false;
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return false;
    _surveyRunning = false;
    if (n >= 0) analyseScan(n);
    WiFi.scanDelete();
    if (_mode == RobotWiFiMode::ACCESS_POINT) WiFi.enableSTA(false);   // back to plain AP
    return n >= 0;
}

void WiFiManager::surveyJson(String& out) const {
    JsonDocument doc;
    doc["type"]     = "wifi_survey";
    doc["scanning"] = _surveyRunning;
    doc["have"]     = _haveSurvey;
    if (_haveSurvey) {
        doc["pick"] = _surveyPick;
        doc["ageS"] = (millis() - _surveyAt_ms) / 1000;
        JsonArray arr = doc["channels"].to<JsonArray>();
        for (const ChannelLoad& c : _survey) {
            JsonObject o = arr.add<JsonObject>();
            o["ch"]    = c.ch;
            o["n"]     = c.count;
            if (c.count) o["best"] = c.best;
            // Overlapping energy in dBm (null = nothing heard)
            if (c.load_mw > 0) o["load"] = roundf(10.0f * log10f(c.load_mw));
        }
    }
    serializeJson(doc, out);
}

bool WiFiManager::saveApChannel(uint8_t ch) {
    if (ch > 13) return false;
    _prefs.begin(NVS_NAMESPACE, false);
    _prefs.putUChar(NVS_KEY_AP_CH, ch);
    _prefs.end();
    _apChSetting = ch;
    Serial.printf("[WiFi] Hotspot channel set to %s.\n", ch ? String(ch).c_str() : "auto");
    return _mode == RobotWiFiMode::ACCESS_POINT && ch != _apCh;   // restart needed?
}

void WiFiManager::startAccessPoint() {
    Serial.println("[WiFi] Starting Access Point...");

    // Channel: fixed, or the quietest of 1 / 6 / 11 from a quick survey (~2 s).
    uint8_t channel = _apChSetting;
    if (channel == 0) {
        WiFi.mode(WIFI_STA);
        delay(100);
        int n = WiFi.scanNetworks(false, true);
        if (n >= 0) analyseScan(n);
        WiFi.scanDelete();
        channel = _haveSurvey ? _surveyPick : 1;
        Serial.printf("[WiFi] Auto channel → %u\n", channel);
    }

    WiFi.mode(WIFI_AP);
    delay(100);  // Let the radio settle after mode switch

    bool ok = WiFi.softAP(_apSSID.c_str(), _apPassword.c_str(), channel);
    _apCh = WiFi.channel();
    delay(500);  // Allow AP to fully initialize before reading config

    // 20 MHz channel (HT20). The default 40 MHz (HT40) spreads the hotspot over
    // channels ~1–9, where it collides with neighbouring WiFi and every 2.4 GHz
    // Bluetooth device nearby: pings jumped to 0.5–1.7 s and pages loaded
    // slowly. The robot only needs a few Mbit/s, so HT20 costs nothing.
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);

    if (!ok) {
        // softAP() returned false — radio or config problem
        Serial.println("[WiFi] ERROR: softAP() failed! AP was NOT created.");
        Serial.println("[WiFi]        Check that the password is >= 8 characters.");
        return;
    }

    IPAddress apIP = WiFi.softAPIP();
    Serial.println("[WiFi] ────────────────────────────────────────");
    Serial.printf( "[WiFi]  AP SSID     : %s\n", _apSSID.c_str());
    Serial.printf( "[WiFi]  AP Password : %s\n", _apPassword.c_str());
    Serial.printf( "[WiFi]  AP IP       : %s\n", apIP.toString().c_str());
    Serial.printf( "[WiFi]  Channel     : %d\n", WiFi.channel());
    Serial.printf( "[WiFi]  MAC (AP)    : %s\n", WiFi.softAPmacAddress().c_str());
    Serial.printf( "[WiFi]  TX Power    : %.2f dBm\n", WiFi.getTxPower() * 0.25f);
    Serial.println("[WiFi] ────────────────────────────────────────");
    Serial.println("[WiFi] Open a browser and go to: http://" + apIP.toString());
}

// ── Robot identity ─────────────────────────────────────────────────────────────

// "Rotato-XXXX" (4 hex digits) is reserved for the hardware default names.
static bool isReservedName(const String& name) {
    if (name.length() != 11 || !name.startsWith("Rotato-")) return false;
    for (uint8_t i = 7; i < 11; i++)
        if (!isxdigit((unsigned char)name[i])) return false;
    return true;
}

bool WiFiManager::saveSettings(const String& ssid, const String& pass,
                               const String& name, bool resetName, const String& apPass) {
    if (name.length() && (name.length() > 32 || isReservedName(name))) {
        Serial.println("[WiFi] saveSettings: name rejected.");
        return false;
    }
    if (apPass.length() && (apPass.length() < 8 || apPass.length() > 63)) {
        Serial.println("[WiFi] saveSettings: AP password must be 8-63 characters.");
        return false;
    }
    if (!ssid.length() && !name.length() && !resetName && !apPass.length()) return false;

    _prefs.begin(NVS_NAMESPACE, false);
    if (ssid.length()) {
        _prefs.putString(NVS_KEY_SSID, ssid);
        _prefs.putString(NVS_KEY_PASS, pass);
    }
    if (name.length())   _prefs.putString(NVS_KEY_NAME, name);
    else if (resetName)  _prefs.remove(NVS_KEY_NAME);
    if (apPass.length()) _prefs.putString(NVS_KEY_AP_PASS, apPass);
    _prefs.end();

    Serial.printf("[WiFi] Saved:%s%s%s%s. Rebooting...\n",
                  ssid.length() ? " WiFi" : "", name.length() ? " name" : "",
                  resetName && !name.length() ? " default-name" : "", apPass.length() ? " AP-password" : "");
    delay(500);
    ESP.restart();
    return true;
}

bool WiFiManager::saveRobotName(const String& name) {
    // Validate: not empty, not too long, not reserved "Rotato-XXXX" pattern
    if (name.isEmpty() || name.length() > 32) return false;
    if (name.length() == 11 && name.startsWith("Rotato-")) {
        bool hexOk = true;
        for (uint8_t i = 7; i < 11; i++) {
            if (!isxdigit((unsigned char)name[i])) { hexOk = false; break; }
        }
        if (hexOk) {
            Serial.println("[WiFi] saveRobotName: rejected reserved default-format name.");
            return false;
        }
    }
    _prefs.begin(NVS_NAMESPACE, false);
    _prefs.putString(NVS_KEY_NAME, name);
    _prefs.end();
    Serial.printf("[WiFi] Robot name saved: %s. Rebooting...\n", name.c_str());
    delay(500);
    ESP.restart();
    return true;  // unreachable but satisfies compiler
}

void WiFiManager::clearRobotName() {
    _prefs.begin(NVS_NAMESPACE, false);
    _prefs.remove(NVS_KEY_NAME);
    _prefs.end();
    Serial.println("[WiFi] Robot name cleared. Rebooting...");
    delay(500);
    ESP.restart();
}

bool WiFiManager::saveApPassword(const String& pass) {
    if (pass.length() < 8 || pass.length() > 63) {
        Serial.println("[WiFi] saveApPassword: password must be 8-63 characters.");
        return false;
    }
    _prefs.begin(NVS_NAMESPACE, false);
    _prefs.putString(NVS_KEY_AP_PASS, pass);
    _prefs.end();
    Serial.printf("[WiFi] AP password saved. Rebooting...\n");
    delay(500);
    ESP.restart();
    return true;
}

String WiFiManager::buildSSID() {
    // Use the SoftAP MAC address (more stable than station MAC on C3)
    uint8_t mac[6];
    WiFi.softAPmacAddress(mac);
    Serial.printf("[WiFi] Full MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    char suffix[5];
    snprintf(suffix, sizeof(suffix), "%02X%02X", mac[4], mac[5]);
    return String(AP_SSID_PREFIX) + String(suffix);
}
