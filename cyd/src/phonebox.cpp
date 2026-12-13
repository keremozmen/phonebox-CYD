#include "phonebox.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <ctype.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

namespace {
constexpr size_t MAX_BODY = 48 * 1024;
constexpr char COOKIE[] = "__Host-phonebox-browser=";
struct Settings {
    String ssid, password, host, fingerprint, session;
    uint16_t port = 8766;
};
Settings cfg;
Snapshot current;
SemaphoreHandle_t lock;
QueueHandle_t commands;
struct Command { char path[256]; };
Preferences prefs;
String configVersion, serialLine;
bool serialOverflow = false;
uint32_t lastConfig = 0;

template<size_t N> void copyText(char (&dest)[N], const char *src) {
    snprintf(dest, N, "%s", src ? src : "");
}
void publish(const Snapshot &s) {
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t rev = current.revision + 1;
    current = s;
    current.revision = rev;
    xSemaphoreGive(lock);
}
void status(const char *msg, bool online = false) {
    Snapshot s = phoneBoxSnapshot(); s.online = online; copyText(s.status, msg); publish(s);
}
bool validHost(const String &s) {
    IPAddress ip;
    if (!ip.fromString(s)) return false;
    return ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
        (ip[0] == 192 && ip[1] == 168) || (ip[0] == 100 && ip[1] >= 64 && ip[1] <= 127);
}
bool validPin(const String &s) {
    if (s.length() != 64) return false;
    for (size_t i = 0; i < s.length(); ++i) if (!isxdigit((unsigned char)s[i])) return false;
    return true;
}
bool safeSession(const String &s) {
    if (!s.length() || s.length() > 256) return false;
    for (size_t i = 0; i < s.length(); ++i) {
        unsigned char c = s[i];
        if (!isalnum(c) && c != '-' && c != '_' && c != '+' && c != '/' && c != '=') return false;
    }
    return true;
}
bool readSettings(JsonObjectConst d, Settings &out) {
    out.ssid = d["ssid"] | ""; out.password = d["password"] | "";
    out.host = d["host"] | ""; out.fingerprint = d["fingerprint"] | "";
    out.session = d["session"] | "";
    int port = d["port"] | 8766;
    if (port < 1 || port > 65535) return false;
    out.port = port; out.fingerprint.toLowerCase();
    return out.ssid.length() && out.ssid.length() <= 32 && out.password.length() <= 64 &&
        validHost(out.host) && validPin(out.fingerprint) && (!out.session.length() || safeSession(out.session));
}
bool saveSettings() {
    JsonDocument d;
    d["ssid"] = cfg.ssid; d["password"] = cfg.password; d["host"] = cfg.host;
    d["port"] = cfg.port; d["fingerprint"] = cfg.fingerprint; d["session"] = cfg.session;
    String json; serializeJson(d, json);
    return prefs.putString("settings", json) > 0;
}
void loadSettings() {
    JsonDocument d;
    String raw = prefs.getString("settings", "");
    if (!deserializeJson(d, raw)) {
        Settings tmp;
        if (readSettings(d.as<JsonObjectConst>(), tmp) && safeSession(tmp.session)) cfg = tmp;
    }
}
bool pinMatches(WiFiClientSecure &client) {
    uint8_t digest[32];
    if (!client.getFingerprintSHA256(digest)) return false;
    unsigned int mismatch = 0;
    for (int i = 0; i < 32; i++) {
        char pair[3] = {cfg.fingerprint[2*i], cfg.fingerprint[2*i+1], 0};
        mismatch |= digest[i] ^ (uint8_t)strtoul(pair, nullptr, 16);
    }
    return mismatch == 0;
}
// The agent uses a self-signed leaf without a hostname SAN. Trust ONLY
// its full SHA-256 fingerprint, obtained independently over the local PC.
// No HTTP bytes (including credentials) are written until this check passes.
int readByte(WiFiClientSecure &c, uint32_t until) {
    while ((int32_t)(until - millis()) > 0) {
        if (c.available()) return c.read();
        if (!c.connected()) return -1;
        vTaskDelay(1);
    }
    return -1;
}
bool line(WiFiClientSecure &c, String &out, uint32_t until) {
    out = "";
    for (;;) {
        int b = readByte(c, until);
        if (b < 0 || out.length() >= 2048) return false;
        if (b == '\n') return true;
        if (b != '\r') out += (char)b;
    }
}
bool appendBytes(WiFiClientSecure &c, String &out, size_t count, uint32_t until) {
    if (count > MAX_BODY - out.length() || !out.reserve(out.length() + count)) return false;
    while (count--) {
        int b = readByte(c, until);
        if (b < 0 || !out.concat((char)b)) return false;
    }
    return true;
}
struct Response { int code = -1; String body, session; };
Response request(const char *method, const String &path, const String &body = "", bool pairing = false) {
    Response r;
    if (WiFi.status() != WL_CONNECTED || !validPin(cfg.fingerprint) ||
        (!pairing && !safeSession(cfg.session))) return r;
    WiFiClientSecure client;
    client.setInsecure(); // custom certificate pin validation, BEFORE sending any request
    client.setHandshakeTimeout(5);
    client.setTimeout(5);
    IPAddress ip; if (!ip.fromString(cfg.host)) return r;
    if (!client.connect(ip, cfg.port, 5000)) return r;
    if (!pinMatches(client)) { r.code = -2; client.stop(); return r; }
    const String host = cfg.host + ":" + String(cfg.port);
    String req = String(method) + " " + path + " HTTP/1.0\r\nHost: " + host +
        "\r\nOrigin: https://" + host + "\r\nX-PhoneBox-Panel: 1\r\nAccept: application/json\r\nConnection: close\r\n";
    if (!pairing) req += String("Cookie: ") + COOKIE + cfg.session + "\r\n";
    if (strcmp(method, "POST") == 0) req += "Content-Type: application/json\r\nContent-Length: " + String(body.length()) + "\r\n";
    req += "\r\n"; req += body;
    if (client.write((const uint8_t*)req.c_str(), req.length()) != req.length()) return r;
    uint32_t deadline = millis() + 8000;
    String h;
    if (!line(client, h, deadline) || !h.startsWith("HTTP/1.")) return r;
    int code = h.substring(9,12).toInt();
    long length = -1; bool chunked = false, ended = false;
    for (int i = 0; i < 64; ++i) {
        if (!line(client, h, deadline)) return r;
        if (!h.length()) { ended = true; break; }
        int colon = h.indexOf(':');
        if (colon < 1) continue;
        String key = h.substring(0, colon); key.toLowerCase();
        String value = h.substring(colon+1); value.trim();
        if (key == "content-length") length = value.toInt();
        if (key == "transfer-encoding") { value.toLowerCase(); chunked = value.indexOf("chunked") >= 0; }
        if (key == "set-cookie" && pairing && value.startsWith(COOKIE)) {
            int end = value.indexOf(';');
            r.session = value.substring(strlen(COOKIE), end < 0 ? value.length() : end);
        }
    }
    if (!ended || length > (long)MAX_BODY) return r;
    if (chunked) {
        for (;;) {
            if (!line(client, h, deadline)) return r;
            char *end = nullptr;
            unsigned long n = strtoul(h.c_str(), &end, 16);
            if (end == h.c_str() || (*end && *end != ';')) return r;
            if (!n) break;
            if (!appendBytes(client, r.body, n, deadline) || !line(client, h, deadline) || h.length()) return r;
        }
    } else if (length >= 0) {
        if (!appendBytes(client, r.body, length, deadline)) return r;
    } else {
        // HTTP/1.0 without a length is close-delimited.
        while (client.connected() || client.available()) {
            int b = readByte(client, deadline);
            if (b < 0) { if (client.connected()) return r; break; }
            if (r.body.length() >= MAX_BODY || !r.body.concat((char)b)) return r;
        }
    }
    r.code = code;
    client.stop();
    return r;
}
int percent(JsonVariantConst x) {
    if (x.isNull() || !x.is<float>()) return -1;
    return constrain((int)roundf(x.as<float>()), 0, 100);
}
int temperature(JsonVariantConst x) {
    return x.is<float>() ? (int)roundf(x.as<float>()) : -1;
}
bool connectWifi(uint32_t timeout) {
    if (WiFi.status() == WL_CONNECTED) return true;
    WiFi.begin(cfg.ssid.c_str(), cfg.password.c_str());
    uint32_t until = millis() + timeout;
    while (WiFi.status() != WL_CONNECTED && (int32_t)(until - millis()) > 0) vTaskDelay(pdMS_TO_TICKS(100));
    return WiFi.status() == WL_CONNECTED;
}
void resetRuntime() {
    configVersion = ""; lastConfig = 0;
    xQueueReset(commands); publish(Snapshot{});
}
bool provision(const String &raw) {
    JsonDocument doc;
    if (deserializeJson(doc, raw)) return false;
    if (doc["clear"] == true) {
        prefs.remove("settings"); cfg = Settings{}; WiFi.disconnect(); resetRuntime();
        status("Use USB setup"); Serial.println("PB: CLEARED"); return true;
    }
    Settings next;
    String code = doc["code"] | "";
    if (!readSettings(doc.as<JsonObjectConst>(), next) || !code.length() || code.length() > 16) return false;
    next.session = "";
    Settings previous = cfg;
    cfg = next;
    WiFi.disconnect(); resetRuntime(); status("Connecting to Wi-Fi");
    if (!connectWifi(18000)) {
        cfg = previous; WiFi.disconnect(); status("Wi-Fi setup failed");
        Serial.println("PB: WIFI_FAILED"); return true;
    }
    JsonDocument body; body["code"] = code; body["name"] = "PhoneBox CYD";
    String json; serializeJson(body, json);
    status("Pairing with agent");
    Response r = request("POST", "/api/pair/browser", json, true);
    if (r.code != 200 || !safeSession(r.session)) {
        cfg = previous; WiFi.disconnect(); status(r.code == -2 ? "TLS fingerprint mismatch" : "Pairing failed");
        Serial.printf("PB: PAIR_FAILED %d\n", r.code); return true;
    }
    cfg.session = r.session;
    if (!saveSettings()) { status("Storage failed"); Serial.println("PB: STORAGE_FAILED"); return true; }
    status("Paired"); Serial.println("PB: PAIRED"); return true;
}
void serialSetup() {
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            if (!serialOverflow && serialLine.length() && !provision(serialLine)) Serial.println("PB: INVALID_SETUP");
            if (serialOverflow) Serial.println("PB: INVALID_SETUP");
            serialLine = ""; serialOverflow = false;
        } else if (!serialOverflow) {
            if (serialLine.length() >= 1024) { serialLine = ""; serialOverflow = true; }
            else serialLine += c;
        }
    }
}
void refreshConfig(const String &version) {
    Response r = request("GET", "/api/config");
    if (r.code != 200) return;
    JsonDocument filter, d;
    filter["config"]["shortcuts"][0]["id"] = true;
    filter["config"]["shortcuts"][0]["label"] = true;
    if (deserializeJson(d, r.body, DeserializationOption::Filter(filter))) return;
    JsonArrayConst shortcuts = d["config"]["shortcuts"].as<JsonArrayConst>();
    if (shortcuts.isNull()) return;
    Snapshot s = phoneBoxSnapshot(); s.count = 0;
    for (JsonObjectConst item : shortcuts) {
        const char *id = item["id"] | "", *label = item["label"] | "";
        if (!*id || strlen(id) >= sizeof(s.shortcuts[0].id)) continue;
        copyText(s.shortcuts[s.count].id, id); copyText(s.shortcuts[s.count].label, *label ? label : id);
        if (++s.count == MAX_SHORTCUTS) break;
    }
    publish(s); configVersion = version; lastConfig = millis();
}
void poll() {
    Response r = request("GET", "/api/state");
    if (r.code != 200) {
        status(r.code == -2 ? "TLS fingerprint mismatch" : r.code == 401 ? "Pair again over USB" : r.code == 403 ? "Agent access refused" : "Agent unavailable");
        xQueueReset(commands); return;
    }
    JsonDocument filter, d;
    filter["host"] = true; filter["cfgVersion"] = true;
    for (const char *key : {"cpu", "cpuTemp", "ramUsedGb", "ramTotalGb"}) filter["pc"][key] = true;
    filter["pc"]["gpu"]["util"] = true; filter["pc"]["gpu"]["temp"] = true;
    filter["audio"]["volume"] = true; filter["audio"]["muted"] = true;
    if (deserializeJson(d, r.body, DeserializationOption::Filter(filter)) || !d["pc"].is<JsonObject>()) { status("Unexpected agent response"); return; }
    Snapshot s = phoneBoxSnapshot();
    s.online = true; copyText(s.status, "Connected"); copyText(s.host, d["host"] | "PhoneBox");
    s.cpu = percent(d["pc"]["cpu"]); s.cpuTemp = temperature(d["pc"]["cpuTemp"]);
    s.gpu = percent(d["pc"]["gpu"]["util"]); s.gpuTemp = temperature(d["pc"]["gpu"]["temp"]);
    float total = d["pc"]["ramTotalGb"] | 0.0f;
    s.ram = total > 0 ? constrain((int)roundf(100 * (d["pc"]["ramUsedGb"] | 0.0f) / total), 0, 100) : -1;
    s.volume = percent(d["audio"]["volume"]); s.muted = d["audio"]["muted"] | false;
    publish(s);
    String version = d["cfgVersion"] | "";
    // Release the state body before fetching another response on a small heap.
    r.body = "";
    static uint32_t lastMedia = 0;
    if (!lastMedia || millis() - lastMedia >= 4000) {
        lastMedia = millis();
        Response media = request("GET", "/api/media");
        if (media.code == 200) {
            JsonDocument m;
            if (!deserializeJson(m, media.body)) {
                s = phoneBoxSnapshot();
                copyText(s.track, m["media"]["title"] | ""); copyText(s.artist, m["media"]["artist"] | "");
                s.playing = m["media"]["playing"] | false; publish(s);
            }
        }
    }
    if (!lastConfig || configVersion != version || millis() - lastConfig >= 60000) refreshConfig(version);
}
void worker(void *) {
    prefs.begin("phonebox", false);
    loadSettings(); WiFi.mode(WIFI_STA); WiFi.persistent(false); WiFi.setAutoReconnect(true);
    uint32_t nextPoll = 0;
    for (;;) {
        serialSetup();
        if (!cfg.ssid.length()) { status("Use USB setup"); vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        if (WiFi.status() != WL_CONNECTED) {
            status("Connecting to Wi-Fi"); xQueueReset(commands);
            if (!connectWifi(5000)) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        }
        Command cmd;
        if (xQueueReceive(commands, &cmd, 0) == pdTRUE) {
            Response r = request("POST", cmd.path);
            if (r.code < 200 || r.code >= 300) {
                status(r.code == -2 ? "TLS fingerprint mismatch" : "Command failed", r.code >= 400 && r.code != 401 && r.code != 403);
            }
            nextPoll = millis() + 400;
        }
        if ((int32_t)(millis() - nextPoll) >= 0) { poll(); nextPoll = millis() + 2000; }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}
} // namespace
Snapshot phoneBoxSnapshot() {
    xSemaphoreTake(lock, portMAX_DELAY); Snapshot s = current; xSemaphoreGive(lock); return s;
}
void startPhoneBox() {
    lock = xSemaphoreCreateMutex(); commands = xQueueCreate(4, sizeof(Command));
    configASSERT(lock && commands);
    xTaskCreatePinnedToCore(worker, "phonebox", 16384, nullptr, 1, nullptr, 0);
}
bool phoneBoxCommand(const char *path) {
    if (!phoneBoxSnapshot().online || strlen(path) >= sizeof(Command::path)) return false;
    Command c{}; strcpy(c.path, path); return xQueueSend(commands, &c, 0) == pdTRUE;
}
String shortcutPath(const char *id) {
    String out = "/api/run/";
    for (const unsigned char *p = (const unsigned char*)id; *p; ++p) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out += (char)*p;
        else { char encoded[4]; snprintf(encoded, sizeof(encoded), "%%%02X", *p); out += encoded; }
    }
    return out;
}
