// Cardputer Hub: Clock, Weather, Snake, Pong, 2048, Settings, Launcher shortcut.
// Target: M5Stack Cardputer ADV (M5Cardputer library).
// Navigation: ; = up   . = down   , = left   / = right   Enter = select
//             ` (Esc key) or Del = back
#include <M5Cardputer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <time.h>

M5Canvas cv(&M5Cardputer.Display);
Preferences prefs;

String wifiSsid, wifiPass, city, locName;
float lat = 0, lon = 0;
bool hasLoc = false, useF = true, tzKnown = false;
long tzOff = 0;

// ---------------------------------------------------------------- settings
void loadSettings() {
  prefs.begin("cphub", false);
  wifiSsid = prefs.getString("ssid", "");
  wifiPass = prefs.getString("pass", "");
  city = prefs.getString("city", "");
  locName = prefs.getString("loc", "");
  lat = prefs.getFloat("lat", 0);
  lon = prefs.getFloat("lon", 0);
  hasLoc = prefs.getBool("hasloc", false);
  useF = prefs.getBool("useF", true);
  tzKnown = prefs.getBool("tzk", false);
  tzOff = prefs.getLong("tz", 0);
}

void saveSettings() {
  prefs.putString("ssid", wifiSsid);
  prefs.putString("pass", wifiPass);
  prefs.putString("city", city);
  prefs.putString("loc", locName);
  prefs.putFloat("lat", lat);
  prefs.putFloat("lon", lon);
  prefs.putBool("hasloc", hasLoc);
  prefs.putBool("useF", useF);
  prefs.putBool("tzk", tzKnown);
  prefs.putLong("tz", tzOff);
}

// ---------------------------------------------------------------- input
struct Input { bool up, down, left, right, enter, back; };

// edgeOnly = true: only reports on the moment a key goes down.
// edgeOnly = false: reports keys currently held (for smooth paddle movement).
Input readInput(bool edgeOnly) {
  Input in = {};
  M5Cardputer.update();
  auto &kb = M5Cardputer.Keyboard;
  if (edgeOnly && !kb.isChange()) return in;
  if (!kb.isPressed()) return in;
  auto st = kb.keysState();
  for (char c : st.word) {
    if (c == ';') in.up = true;
    else if (c == '.') in.down = true;
    else if (c == ',') in.left = true;
    else if (c == '/') in.right = true;
    else if (c == '`') in.back = true;
  }
  if (st.enter) in.enter = true;
  if (st.del) in.back = true;
  return in;
}

// ---------------------------------------------------------------- UI helpers
void header(const String &t) {
  cv.fillSprite(TFT_BLACK);
  cv.fillRect(0, 0, 240, 14, TFT_NAVY);
  cv.setTextDatum(top_left);
  cv.setTextColor(TFT_WHITE);
  cv.setTextSize(1);
  cv.drawString(t, 4, 3);
}

void message(const String &a, const String &b = "") {
  header("Cardputer Hub");
  cv.setTextDatum(middle_center);
  cv.setTextColor(TFT_WHITE);
  cv.setTextSize(1);
  cv.drawString(a, 120, 62);
  if (b.length()) cv.drawString(b, 120, 80);
  cv.pushSprite(0, 0);
}

String orNone(const String &s) { return s.isEmpty() ? String("(not set)") : s; }

int listMenu(const char *title, String items[], int n, int &sel) {
  const int vis = 7;
  while (true) {
    int top = sel >= vis ? sel - vis + 1 : 0;
    header(title);
    cv.setTextDatum(top_left);
    for (int i = 0; i < vis && top + i < n; i++) {
      int idx = top + i;
      int y = 17 + i * 16;
      if (idx == sel) {
        cv.fillRoundRect(2, y - 1, 236, 15, 3, TFT_DARKGREEN);
        cv.setTextColor(TFT_WHITE);
      } else {
        cv.setTextColor(TFT_LIGHTGREY);
      }
      cv.setTextSize(1);
      cv.drawString(items[idx], 8, y + 3);
    }
    cv.pushSprite(0, 0);

    Input in;
    do { in = readInput(true); delay(10); }
    while (!(in.up || in.down || in.enter || in.back));
    if (in.up) sel = (sel + n - 1) % n;
    if (in.down) sel = (sel + 1) % n;
    if (in.enter) return sel;
    if (in.back) return -1;
  }
}

String textInput(const String &title, String val, bool mask = false) {
  while (true) {
    header(title);
    cv.setTextDatum(top_left);
    cv.setTextColor(TFT_WHITE);
    cv.setTextSize(1);
    String shown = val;
    if (mask) { shown = ""; for (size_t i = 0; i < val.length(); i++) shown += '*'; }
    if (shown.length() > 36) shown = shown.substring(shown.length() - 36);
    cv.drawString(shown + "_", 6, 40);
    cv.setTextColor(TFT_DARKGREY);
    cv.drawString("Enter = OK    Del = erase", 6, 110);
    cv.pushSprite(0, 0);

    M5Cardputer.update();
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
      auto st = M5Cardputer.Keyboard.keysState();
      for (char c : st.word) val += c;
      if (st.del && val.length()) val.remove(val.length() - 1);
      if (st.enter) return val;
    }
    delay(20);
  }
}

// ---------------------------------------------------------------- network
bool connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  if (wifiSsid.isEmpty()) {
    message("No Wi-Fi set", "Settings > Wi-Fi name");
    delay(1500);
    return false;
  }
  message("Connecting...", wifiSsid);
  WiFi.mode(WIFI_STA);
  WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 12000) delay(200);
  if (WiFi.status() == WL_CONNECTED) return true;
  message("Wi-Fi failed", "Check name / password");
  delay(1500);
  return false;
}

String httpGet(const String &url) {
  WiFiClientSecure c;
  c.setInsecure();
  HTTPClient h;
  h.setTimeout(8000);
  if (!h.begin(c, url)) return "";
  int code = h.GET();
  String body = (code == 200) ? h.getString() : String("");
  h.end();
  return body;
}

String urlEncode(const String &s) {
  String o;
  const char *hex = "0123456789ABCDEF";
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
  }
  return o;
}

// "City" or "City, Region" (region matches state/country text)
bool geocode() {
  String name = city, region = "";
  int comma = city.indexOf(',');
  if (comma >= 0) { name = city.substring(0, comma); region = city.substring(comma + 1); }
  name.trim(); region.trim(); region.toLowerCase();
  String body = httpGet("https://geocoding-api.open-meteo.com/v1/search?count=10&language=en&name=" + urlEncode(name));
  if (body.isEmpty()) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  for (JsonObject r : doc["results"].as<JsonArray>()) {
    String a1 = r["admin1"] | "";
    String co = r["country"] | "";
    String hay = a1 + " " + co;
    hay.toLowerCase();
    if (region.isEmpty() || hay.indexOf(region) >= 0) {
      lat = r["latitude"];
      lon = r["longitude"];
      locName = String(r["name"] | "");
      if (!a1.isEmpty()) locName += ", " + a1;
      hasLoc = true;
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------- weather
struct WeatherData {
  bool ok = false;
  float t = 0, wind = 0;
  int code = 0, hum = 0;
  String day[3];
  int dcode[3] = {0, 0, 0};
  float hi[3] = {0, 0, 0}, lo[3] = {0, 0, 0};
} W;

const char *wmo(int c) {
  if (c == 0) return "Clear";
  if (c <= 2) return "Partly cloudy";
  if (c == 3) return "Overcast";
  if (c == 45 || c == 48) return "Fog";
  if (c >= 51 && c <= 57) return "Drizzle";
  if (c >= 61 && c <= 67) return "Rain";
  if (c >= 71 && c <= 77) return "Snow";
  if (c >= 80 && c <= 82) return "Showers";
  if (c == 85 || c == 86) return "Snow showers";
  if (c >= 95) return "Thunderstorm";
  return "Unknown";
}

bool fetchWeather() {
  if (!hasLoc) { message("No location set", "Settings > City"); delay(1500); return false; }
  if (!connectWiFi()) return false;
  message("Fetching weather...");
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(lat, 4) +
               "&longitude=" + String(lon, 4) +
               "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m" +
               "&daily=weather_code,temperature_2m_max,temperature_2m_min&forecast_days=3&timezone=auto" +
               (useF ? "&temperature_unit=fahrenheit&wind_speed_unit=mph" : "");
  String body = httpGet(url);
  JsonDocument doc;
  if (body.isEmpty() || deserializeJson(doc, body)) {
    message("Weather failed", "Try again (Enter)");
    delay(1500);
    return false;
  }
  W.t = doc["current"]["temperature_2m"] | 0.0f;
  W.hum = doc["current"]["relative_humidity_2m"] | 0;
  W.code = doc["current"]["weather_code"] | 0;
  W.wind = doc["current"]["wind_speed_10m"] | 0.0f;
  for (int i = 0; i < 3; i++) {
    String d = doc["daily"]["time"][i] | "";
    W.day[i] = d.length() >= 10 ? d.substring(5) : d;
    W.dcode[i] = doc["daily"]["weather_code"][i] | 0;
    W.hi[i] = doc["daily"]["temperature_2m_max"][i] | 0.0f;
    W.lo[i] = doc["daily"]["temperature_2m_min"][i] | 0.0f;
  }
  tzOff = doc["utc_offset_seconds"] | 0L;
  tzKnown = true;
  prefs.putLong("tz", tzOff);
  prefs.putBool("tzk", true);
  W.ok = true;
  return true;
}

void drawWeather() {
  header(locName.isEmpty() ? String("Weather") : locName);
  cv.setTextDatum(top_left);
  cv.setTextColor(TFT_WHITE);
  if (!W.ok) {
    cv.setTextSize(1);
    cv.drawString("No data. Press Enter to refresh.", 6, 50);
    cv.pushSprite(0, 0);
    return;
  }
  cv.setTextSize(3);
  cv.drawString(String((int)roundf(W.t)) + (useF ? "F" : "C"), 6, 20);
  cv.setTextSize(1);
  cv.setTextColor(TFT_CYAN);
  cv.drawString(wmo(W.code), 100, 24);
  cv.setTextColor(TFT_LIGHTGREY);
  cv.drawString("Humidity " + String(W.hum) + "%   Wind " + String((int)roundf(W.wind)) + (useF ? " mph" : " km/h"), 6, 52);
  for (int i = 0; i < 3; i++) {
    int y = 72 + i * 16;
    cv.setTextColor(TFT_YELLOW);
    cv.drawString(W.day[i], 6, y);
    cv.setTextColor(TFT_WHITE);
    cv.drawString(wmo(W.dcode[i]), 60, y);
    cv.drawString(String((int)roundf(W.hi[i])) + " / " + String((int)roundf(W.lo[i])), 180, y);
  }
  cv.setTextColor(TFT_DARKGREY);
  cv.drawString("Enter=refresh  Del=back", 6, 124);
  cv.pushSprite(0, 0);
}

void weatherScreen() {
  fetchWeather();
  drawWeather();
  while (true) {
    Input in = readInput(true);
    if (in.back) return;
    if (in.enter) { fetchWeather(); drawWeather(); }
    delay(20);
  }
}

// ---------------------------------------------------------------- clock
void clockScreen() {
  if (!connectWiFi()) return;
  if (!tzKnown && hasLoc) fetchWeather();
  message("Syncing time...");
  configTime(tzOff, 0, "pool.ntp.org", "time.nist.gov");
  struct tm t;
  uint32_t s = millis();
  while (!getLocalTime(&t, 500) && millis() - s < 8000) {}
  int lastSec = -1;
  while (true) {
    Input in = readInput(true);
    if (in.back) return;
    if (getLocalTime(&t, 100) && t.tm_sec != lastSec) {
      lastSec = t.tm_sec;
      int h12 = t.tm_hour % 12;
      if (h12 == 0) h12 = 12;
      char hm[8], sec[4], date[32];
      snprintf(hm, sizeof(hm), "%d:%02d", h12, t.tm_min);
      snprintf(sec, sizeof(sec), "%02d", t.tm_sec);
      strftime(date, sizeof(date), "%a %b %d %Y", &t);
      header(locName.isEmpty() ? String("Clock") : locName);
      cv.setTextDatum(middle_center);
      cv.setTextColor(TFT_WHITE);
      cv.setTextSize(5);
      cv.drawString(hm, 108, 56);
      cv.setTextSize(2);
      cv.setTextColor(TFT_CYAN);
      cv.drawString(sec, 214, 66);
      cv.drawString(t.tm_hour < 12 ? "AM" : "PM", 214, 44);
      cv.setTextColor(TFT_YELLOW);
      cv.drawString(date, 120, 106);
      cv.pushSprite(0, 0);
    }
    delay(30);
  }
}

// ---------------------------------------------------------------- Snake
void snakeGame() {
  const int C = 6, GW = 40, GH = 20, OY = 15;
  while (true) {
    int hs = prefs.getInt("hsSnake", 0);
    static int sx[GW * GH], sy[GW * GH];
    int len = 3, dx = 1, dy = 0, ndx = 1, ndy = 0, score = 0, fx = 0, fy = 0;
    for (int i = 0; i < len; i++) { sx[i] = 10 - i; sy[i] = 10; }
    auto placeFood = [&]() {
      bool ok;
      do {
        fx = random(GW); fy = random(GH); ok = true;
        for (int i = 0; i < len; i++) if (sx[i] == fx && sy[i] == fy) { ok = false; break; }
      } while (!ok);
    };
    auto draw = [&]() {
      cv.fillSprite(TFT_BLACK);
      cv.fillRect(0, 0, 240, 14, TFT_NAVY);
      cv.setTextDatum(top_left);
      cv.setTextColor(TFT_WHITE);
      cv.setTextSize(1);
      cv.drawString("Snake  Score " + String(score) + "  Best " + String(hs), 4, 3);
      cv.drawRect(0, OY - 1, 240, GH * C + 2, TFT_DARKGREY);
      cv.fillRect(fx * C, OY + fy * C, C, C, TFT_RED);
      for (int i = 0; i < len; i++)
        cv.fillRect(sx[i] * C, OY + sy[i] * C, C - 1, C - 1, i == 0 ? TFT_YELLOW : TFT_GREEN);
      cv.pushSprite(0, 0);
    };
    placeFood();
    draw();
    uint32_t last = millis();
    bool dead = false;
    while (!dead) {
      Input in = readInput(true);
      if (in.back) return;
      if (in.up && dy == 0) { ndx = 0; ndy = -1; }
      else if (in.down && dy == 0) { ndx = 0; ndy = 1; }
      else if (in.left && dx == 0) { ndx = -1; ndy = 0; }
      else if (in.right && dx == 0) { ndx = 1; ndy = 0; }
      if (millis() - last >= 110) {
        last = millis();
        dx = ndx; dy = ndy;
        int nx = sx[0] + dx, ny = sy[0] + dy;
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) dead = true;
        for (int i = 0; i < len && !dead; i++) if (sx[i] == nx && sy[i] == ny) dead = true;
        if (!dead) {
          bool eat = (nx == fx && ny == fy);
          if (eat && len < GW * GH) len++;
          for (int i = len - 1; i > 0; i--) { sx[i] = sx[i - 1]; sy[i] = sy[i - 1]; }
          sx[0] = nx; sy[0] = ny;
          if (eat) { score++; placeFood(); }
        }
        draw();
      }
      delay(5);
    }
    if (score > hs) { hs = score; prefs.putInt("hsSnake", hs); }
    cv.setTextDatum(middle_center);
    cv.setTextColor(TFT_WHITE);
    cv.setTextSize(2);
    cv.drawString("Game over", 120, 55);
    cv.setTextSize(1);
    cv.drawString("Score " + String(score) + "   Best " + String(hs), 120, 80);
    cv.drawString("Enter = retry   Del = menu", 120, 100);
    cv.pushSprite(0, 0);
    while (true) {
      Input in = readInput(true);
      if (in.back) return;
      if (in.enter) break;
      delay(20);
    }
  }
}

// ---------------------------------------------------------------- Pong
void pongGame() {
  const int PH = 26;
  float py = 54, ay = 54, bx = 118, by = 67, vx = 2.5f, vy = 1.5f;
  int ps = 0, as = 0;
  uint32_t last = millis();
  auto serve = [&](bool toPlayer) {
    bx = 118; by = 67;
    vx = toPlayer ? -2.5f : 2.5f;
    vy = random(-15, 16) / 10.0f;
  };
  while (true) {
    Input in = readInput(false);
    if (in.back) return;
    if (in.up) py -= 3;
    if (in.down) py += 3;
    py = constrain(py, 0.0f, 135.0f - PH);

    float c = ay + PH / 2.0f;
    if (by > c + 3) ay += 2; else if (by < c - 3) ay -= 2;
    ay = constrain(ay, 0.0f, 135.0f - PH);

    bx += vx; by += vy;
    if (by <= 0) { by = 0; vy = -vy; }
    if (by >= 131) { by = 131; vy = -vy; }
    if (vx < 0 && bx <= 12 && bx >= 4 && by + 4 >= py && by <= py + PH) {
      vx = -vx * 1.05f; vy += ((by + 2) - (py + PH / 2.0f)) / 10.0f; bx = 12;
    }
    if (vx > 0 && bx + 4 >= 228 && bx + 4 <= 236 && by + 4 >= ay && by <= ay + PH) {
      vx = -vx * 1.05f; vy += ((by + 2) - (ay + PH / 2.0f)) / 10.0f; bx = 224;
    }
    vx = constrain(vx, -6.0f, 6.0f);
    vy = constrain(vy, -4.0f, 4.0f);
    if (bx < -4) { as++; serve(false); }
    if (bx > 240) { ps++; serve(true); }

    cv.fillSprite(TFT_BLACK);
    for (int y = 0; y < 135; y += 10) cv.fillRect(119, y, 2, 5, TFT_DARKGREY);
    cv.fillRect(8, (int)py, 4, PH, TFT_GREEN);
    cv.fillRect(228, (int)ay, 4, PH, TFT_RED);
    cv.fillRect((int)bx, (int)by, 4, 4, TFT_WHITE);
    cv.setTextDatum(top_center);
    cv.setTextColor(TFT_WHITE);
    cv.setTextSize(2);
    cv.drawString(String(ps), 90, 4);
    cv.drawString(String(as), 150, 4);
    cv.pushSprite(0, 0);

    while (millis() - last < 16) {}
    last = millis();
  }
}

// ---------------------------------------------------------------- 2048
static int B[4][4];

void addTile() {
  int cells[16][2], n = 0;
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) if (!B[r][c]) { cells[n][0] = r; cells[n][1] = c; n++; }
  if (!n) return;
  int k = random(n);
  B[cells[k][0]][cells[k][1]] = (random(10) == 0) ? 4 : 2;
}

// dir: 0 up, 1 down, 2 left, 3 right
bool moveBoard(int dir, int &score) {
  bool changed = false;
  for (int i = 0; i < 4; i++) {
    int line[4];
    for (int j = 0; j < 4; j++) {
      if (dir == 2) line[j] = B[i][j];
      else if (dir == 3) line[j] = B[i][3 - j];
      else if (dir == 0) line[j] = B[j][i];
      else line[j] = B[3 - j][i];
    }
    int tmp[4], n = 0;
    for (int j = 0; j < 4; j++) if (line[j]) tmp[n++] = line[j];
    int out[4] = {0, 0, 0, 0}, m = 0;
    for (int j = 0; j < n; j++) {
      if (j + 1 < n && tmp[j] == tmp[j + 1]) { out[m++] = tmp[j] * 2; score += tmp[j] * 2; j++; }
      else out[m++] = tmp[j];
    }
    for (int j = 0; j < 4; j++) {
      int *cell;
      if (dir == 2) cell = &B[i][j];
      else if (dir == 3) cell = &B[i][3 - j];
      else if (dir == 0) cell = &B[j][i];
      else cell = &B[3 - j][i];
      if (*cell != out[j]) changed = true;
      *cell = out[j];
    }
  }
  return changed;
}

bool canMove() {
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
    if (!B[r][c]) return true;
    if (r < 3 && B[r][c] == B[r + 1][c]) return true;
    if (c < 3 && B[r][c] == B[r][c + 1]) return true;
  }
  return false;
}

uint16_t tileColor(int v) {
  static const uint8_t pal[12][3] = {
    {60, 60, 60}, {238, 228, 218}, {237, 224, 200}, {242, 177, 121}, {245, 149, 99},
    {246, 124, 95}, {246, 94, 59}, {237, 207, 114}, {237, 204, 97}, {237, 200, 80},
    {237, 197, 63}, {237, 194, 46}};
  int lv = 0;
  while (v > 1) { v >>= 1; lv++; }
  if (lv > 11) lv = 11;
  return cv.color565(pal[lv][0], pal[lv][1], pal[lv][2]);
}

void game2048() {
  while (true) {
    int hs = prefs.getInt("hs2048", 0), score = 0;
    memset(B, 0, sizeof(B));
    addTile(); addTile();
    bool over = false;
    while (!over) {
      cv.fillSprite(TFT_BLACK);
      for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        int x = 8 + c * 31, y = 5 + r * 31, v = B[r][c];
        cv.fillRoundRect(x, y, 29, 29, 3, tileColor(v));
        if (v) {
          cv.setTextDatum(middle_center);
          cv.setTextColor(v <= 4 ? TFT_BLACK : TFT_WHITE);
          cv.setTextSize(v < 100 ? 2 : 1);
          cv.drawString(String(v), x + 14, y + 15);
        }
      }
      cv.setTextDatum(top_left);
      cv.setTextColor(TFT_WHITE);
      cv.setTextSize(1);
      cv.drawString("2048", 150, 8);
      cv.drawString("Score", 150, 32);
      cv.drawString(String(score), 150, 44);
      cv.drawString("Best", 150, 62);
      cv.drawString(String(max(hs, score)), 150, 74);
      cv.setTextColor(TFT_DARKGREY);
      cv.drawString("; . , /  move", 150, 100);
      cv.drawString("Del = menu", 150, 112);
      cv.pushSprite(0, 0);

      Input in;
      do { in = readInput(true); delay(10); }
      while (!(in.up || in.down || in.left || in.right || in.back));
      if (in.back) { if (score > hs) prefs.putInt("hs2048", score); return; }
      int dir = in.up ? 0 : in.down ? 1 : in.left ? 2 : 3;
      if (moveBoard(dir, score)) addTile();
      if (!canMove()) over = true;
    }
    if (score > hs) { hs = score; prefs.putInt("hs2048", hs); }
    cv.setTextDatum(middle_center);
    cv.setTextColor(TFT_WHITE);
    cv.setTextSize(2);
    cv.drawString("No moves left", 120, 55);
    cv.setTextSize(1);
    cv.drawString("Score " + String(score) + "   Best " + String(hs), 120, 80);
    cv.drawString("Enter = retry   Del = menu", 120, 100);
    cv.pushSprite(0, 0);
    while (true) {
      Input in = readInput(true);
      if (in.back) return;
      if (in.enter) break;
      delay(20);
    }
  }
}

// ---------------------------------------------------------------- settings
void settingsMenu() {
  int sel = 0;
  while (true) {
    String it[5] = {
      "Wi-Fi name: " + orNone(wifiSsid),
      String("Wi-Fi password: ") + (wifiPass.isEmpty() ? "(none)" : "****"),
      "City: " + orNone(city),
      String("Units: ") + (useF ? "F / mph" : "C / km/h"),
      "Back"};
    int r = listMenu("Settings", it, 5, sel);
    if (r < 0 || r == 4) return;
    if (r == 0) { wifiSsid = textInput("Wi-Fi name", wifiSsid); WiFi.disconnect(); }
    else if (r == 1) { wifiPass = textInput("Wi-Fi password", wifiPass, true); WiFi.disconnect(); }
    else if (r == 2) {
      city = textInput("City  (e.g. Paris  or  Springfield, Illinois)", city);
      hasLoc = false; tzKnown = false; W.ok = false;
      if (!city.isEmpty() && connectWiFi()) {
        message("Looking up city...");
        if (geocode()) { message("Found:", locName); }
        else message("City not found", "Try City, Region");
        delay(1500);
      }
    }
    else if (r == 3) { useF = !useF; W.ok = false; }
    saveSettings();
  }
}

// ---------------------------------------------------------------- launcher
// Reboots into the factory partition, which is where M5Launcher lives if it
// was installed normally. From there you can pick Bruce (or any other .bin).
void launchLauncher() {
  header("Launcher / Bruce");
  cv.setTextDatum(top_left);
  cv.setTextColor(TFT_WHITE);
  cv.setTextSize(1);
  cv.drawString("Reboot into M5Launcher?", 6, 30);
  cv.drawString("Pick Bruce from its menu.", 6, 46);
  cv.setTextColor(TFT_DARKGREY);
  cv.drawString("Enter = reboot   Del = cancel", 6, 100);
  cv.pushSprite(0, 0);
  while (true) {
    Input in = readInput(true);
    if (in.back) return;
    if (in.enter) break;
    delay(20);
  }
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
  if (p && esp_ota_set_boot_partition(p) == ESP_OK) {
    message("Rebooting...");
    delay(500);
    ESP.restart();
  } else {
    message("No launcher found", "Install M5Launcher first");
    delay(2500);
  }
}

// ---------------------------------------------------------------- main
void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(1);
  M5Cardputer.Display.setBrightness(120);
  cv.setColorDepth(16);
  cv.createSprite(240, 135);
  randomSeed(esp_random());
  loadSettings();
}

void loop() {
  static int sel = 0;
  String items[7] = {"Clock", "Weather", "Snake", "Pong", "2048", "Settings", "Bruce / M5Launcher"};
  int r = listMenu("Cardputer Hub", items, 7, sel);
  switch (r) {
    case 0: clockScreen(); break;
    case 1: weatherScreen(); break;
    case 2: snakeGame(); break;
    case 3: pongGame(); break;
    case 4: game2048(); break;
    case 5: settingsMenu(); break;
    case 6: launchLauncher(); break;
    default: break;
  }
}
