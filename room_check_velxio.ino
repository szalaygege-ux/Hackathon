/*
 * ROOM CHECK - camera, connected to the Room Bomb server
 * XIAO ESP32-S3 Sense + Seeed Round Display 1.28" (GC9A01)
 *
 * The board asks the server every second which booking is running in this room.
 *  - When a booking STARTS it takes a "before" photo and shows it.
 *  - When the booking ENDS it takes an "after" photo, compares the two and shows
 *    "Clean - thank you! / Bye bye!" or "Left messy!".
 *  - Messy -> the server gives a strike to the person who booked.
 *
 * How the comparison works:
 *  1. Both photos are shrunk to 80x60 (less noise, less work).
 *  2. The brightness of the "after" photo is matched to the "before" photo,
 *     so lights or sunlight don't count as changes.
 *  3. Pixels that changed a lot are grouped into blobs.
 *  4. Big blobs = moved furniture -> ignored.
 *     Thin blobs or blobs right next to moved furniture -> ignored.
 *     Small blobs where something new appeared (more edges/detail than
 *     before) = trash.
 *  5. 2 or more pieces of trash = messy.
 */

#include <M5GFX.h>
#include <lgfx/v1/panel/Panel_GC9A01.hpp>
#include "esp_camera.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

/* ---------------- Network ---------------- */
const char *WIFI_SSID  = "Velxio-GUEST";                              // Velxio's open Wi-Fi
const char *SERVER_URL = "http://straw-street-unbraided.ngrok-free.dev";   // server link, no / at the end (http or https)
const char *ROOM_NAME  = "Study Room 1";
const char *ROOM_URL   = "Study%20Room%201";                                      // same room, with the space written as %20

/* ---------------- Display ---------------- */
class RoundDisplay : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 _gc9a01;
  lgfx::Bus_SPI      _spi;
public:
  RoundDisplay() {
    { auto c = _spi.config();
      c.spi_host = SPI2_HOST; c.spi_mode = 0; c.freq_write = 40000000; c.freq_read = 16000000;
      c.pin_sclk = 7; c.pin_mosi = 9; c.pin_miso = 8; c.pin_dc = 4;
      _spi.config(c); _gc9a01.setBus(&_spi); }
    { auto c = _gc9a01.config();
      c.pin_cs = 2; c.pin_rst = -1; c.pin_busy = -1;
      c.panel_width = 240; c.panel_height = 240;
      c.invert = true; c.rgb_order = false; c.bus_shared = true;
      _gc9a01.config(c); }
    setPanel(&_gc9a01);
  }
};
RoundDisplay tft;
const int CX = 120, CY = 120;
uint16_t C_GREEN, C_RED, C_BLUE;

/* ---------------- Settings ---------------- */
#define CAM_W   160
#define CAM_H   120
#define SW      80
#define SH      60

#define DIFF_THRESHOLD      28
#define TRASH_MIN_AREA       4
#define FURNITURE_MIN_AREA  30
#define NEAR_FURNITURE       3
#define EDGE_RATIO        1.25f
#define MESSY_MIN_ITEMS      2
#define MAX_BLOBS           40

/* Types are defined before any function: Arduino adds function prototypes
 * above the first function, so the types must already exist there. */
typedef struct { int x0, y0, x1, y1, area; uint8_t kind; } Blob;   // kind: 0 ignored, 1 trash, 2 furniture
typedef struct {
  int  trash_items;
  int  trash_area;
  int  furniture_moved;
  bool messy;
  int  n_blobs;
  Blob blobs[MAX_BLOBS];
} Inspection;

/* ---------------- Room inspection ---------------- */
static void shrink(const uint8_t *in, uint8_t *out) {
  for (int y = 0; y < SH; y++)
    for (int x = 0; x < SW; x++) {
      const uint8_t *p = in + (2 * y) * CAM_W + 2 * x;
      out[y * SW + x] = (uint8_t)((p[0] + p[1] + p[CAM_W] + p[CAM_W + 1] + 2) / 4);
    }
}

static int mean(const uint8_t *img) {
  long s = 0;
  for (int i = 0; i < SW * SH; i++) s += img[i];
  return (int)(s / (SW * SH));
}

// Amount of edges/detail inside a box: objects have many, empty floor few
static long edge_energy(const uint8_t *img, int x0, int y0, int x1, int y1) {
  long e = 0;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      if (x + 1 < SW) e += abs(img[y * SW + x + 1] - img[y * SW + x]);
      if (y + 1 < SH) e += abs(img[(y + 1) * SW + x] - img[y * SW + x]);
    }
  return e;
}

static uint8_t  s_before[SW * SH], s_after[SW * SH], s_mask[SW * SH];
static uint16_t s_stack[SW * SH];

void inspect_room(const uint8_t *before160, const uint8_t *after160, Inspection *r) {
  memset(r, 0, sizeof(*r));

  shrink(before160, s_before);
  shrink(after160,  s_after);

  // Match brightness
  int shift = mean(s_before) - mean(s_after);
  for (int i = 0; i < SW * SH; i++) {
    int v = s_after[i] + shift;
    s_after[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
  }

  // Mark changed pixels
  for (int i = 0; i < SW * SH; i++)
    s_mask[i] = abs(s_after[i] - s_before[i]) > DIFF_THRESHOLD ? 1 : 0;

  // Group changed pixels into blobs
  for (int start = 0; start < SW * SH; start++) {
    if (s_mask[start] != 1) continue;
    Blob b = { SW, SH, 0, 0, 0, 0 };
    int sp = 0;
    s_stack[sp++] = (uint16_t)start; s_mask[start] = 2;
    while (sp) {
      int i = s_stack[--sp], x = i % SW, y = i / SW;
      b.area++;
      if (x < b.x0) b.x0 = x; if (x > b.x1) b.x1 = x;
      if (y < b.y0) b.y0 = y; if (y > b.y1) b.y1 = y;
      const int nb[4] = { i - 1, i + 1, i - SW, i + SW };
      const bool ok[4] = { x > 0, x < SW - 1, y > 0, y < SH - 1 };
      for (int k = 0; k < 4; k++)
        if (ok[k] && s_mask[nb[k]] == 1) { s_mask[nb[k]] = 2; s_stack[sp++] = (uint16_t)nb[k]; }
    }
    if (b.area >= FURNITURE_MIN_AREA) b.kind = 2;
    else if (b.area >= TRASH_MIN_AREA) b.kind = 1;
    if (b.kind && r->n_blobs < MAX_BLOBS) r->blobs[r->n_blobs++] = b;
  }

  // Decide which small blobs are trash
  for (int i = 0; i < r->n_blobs; i++) {
    Blob *b = &r->blobs[i];
    if (b->kind == 2) { r->furniture_moved++; continue; }
    int w = b->x1 - b->x0 + 1, h = b->y1 - b->y0 + 1;
    bool thin = (w < 2 || h < 2) || (b->area * 2 < w * h);
    bool near_furniture = false;
    for (int j = 0; j < r->n_blobs; j++) {
      Blob *f = &r->blobs[j];
      if (f->kind != 2) continue;
      if (b->x1 >= f->x0 - NEAR_FURNITURE && b->x0 <= f->x1 + NEAR_FURNITURE &&
          b->y1 >= f->y0 - NEAR_FURNITURE && b->y0 <= f->y1 + NEAR_FURNITURE) near_furniture = true;
    }
    int x0 = b->x0 > 0 ? b->x0 - 1 : 0, y0 = b->y0 > 0 ? b->y0 - 1 : 0;
    int x1 = b->x1 < SW - 1 ? b->x1 + 1 : b->x1, y1 = b->y1 < SH - 1 ? b->y1 + 1 : b->y1;
    long e_before = edge_energy(s_before, x0, y0, x1, y1);
    long e_after  = edge_energy(s_after,  x0, y0, x1, y1);
    bool appeared = e_after > e_before * EDGE_RATIO + 5;
    if (!thin && !near_furniture && appeared) {
      r->trash_items++; r->trash_area += b->area;
    } else {
      b->kind = 0;
    }
  }
  r->messy = r->trash_items >= MESSY_MIN_ITEMS;
}

/* ---------------- Camera (XIAO ESP32-S3 Sense, 160x120 grayscale) ---------------- */
static uint8_t ref_img[CAM_W * CAM_H];
static uint8_t after_img[CAM_W * CAM_H];
bool have_ref = false;
bool camera_ok = false;

bool camera_init() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;  c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = 15; c.pin_d1 = 17; c.pin_d2 = 18; c.pin_d3 = 16;
  c.pin_d4 = 14; c.pin_d5 = 12; c.pin_d6 = 11; c.pin_d7 = 48;
  c.pin_xclk = 10; c.pin_pclk = 13; c.pin_vsync = 38; c.pin_href = 47;
  c.pin_sccb_sda = 40; c.pin_sccb_scl = 39; c.pin_pwdn = -1; c.pin_reset = -1;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_GRAYSCALE;
  c.frame_size   = FRAMESIZE_QQVGA;
  c.fb_count = 1;
  c.fb_location = CAMERA_FB_IN_DRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  return esp_camera_init(&c) == ESP_OK;
}

bool capture(uint8_t *img) {
  if (!camera_ok) return false;
  bool got = false;
  for (int k = 0; k < 2; k++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) continue;
    if (k == 1 && fb->len >= (size_t)(CAM_W * CAM_H)) { memcpy(img, fb->buf, CAM_W * CAM_H); got = true; }
    esp_camera_fb_return(fb);
  }
  if (!got) Serial.println("[camera] no picture");
  return got;
}

/* ---------------- Server ---------------- */
WiFiClientSecure tls;      // for https:// links
WiFiClient       plain;    // for http://  links

// Open a connection with or without encryption, depending on the link
bool http_begin(HTTPClient &http, const String &url) {
  if (url.startsWith("https://")) return http.begin(tls, url);
  return http.begin(plain, url);
}

String json_str(const String &j, const char *key) {
  String k = String("\"") + key + "\"";
  int i = j.indexOf(k); if (i < 0) return "";
  i = j.indexOf(':', i); if (i < 0) return "";
  i++; while (i < (int)j.length() && j[i] == ' ') i++;
  if (j[i] != '"') return "";
  int e = j.indexOf('"', i + 1);
  return j.substring(i + 1, e);
}

float json_num(const String &j, const char *key) {
  String k = String("\"") + key + "\"";
  int i = j.indexOf(k); if (i < 0) return 0;
  i = j.indexOf(':', i); if (i < 0) return 0;
  return j.substring(i + 1).toFloat();
}

String server_get(const String &path) {
  HTTPClient http;
  http_begin(http, String(SERVER_URL) + "/api/rooms/" + ROOM_URL + path);
  http.addHeader("ngrok-skip-browser-warning", "1");
  int code = http.GET();
  String body = code == 200 ? http.getString() : "";
  if (code != 200) Serial.printf("[server] GET %s failed: %d\n", path.c_str(), code);
  http.end();
  return body;
}

String server_post(const String &path, const String &body) {
  HTTPClient http;
  http_begin(http, String(SERVER_URL) + "/api/rooms/" + ROOM_URL + path);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("ngrok-skip-browser-warning", "1");
  int code = http.POST(body);
  String reply = http.getString();
  Serial.printf("[server] POST %s -> %d %s\n", path.c_str(), code, reply.c_str());
  http.end();
  return reply;
}

/* ---------------- Drawing ---------------- */
void text_at(const String &s, int y, uint16_t fg, uint16_t bg, const lgfx::IFont *f) {
  tft.setTextDatum(middle_center);
  tft.setTextColor(fg, bg);
  tft.setFont(f);
  tft.drawString(s, CX, y);
}

void draw_photo(const uint8_t *img, int x0, int y0, const Inspection *r) {
  static uint16_t line[CAM_W];
  for (int y = 0; y < CAM_H; y++) {
    for (int x = 0; x < CAM_W; x++) { uint8_t g = img[y * CAM_W + x]; line[x] = tft.color565(g, g, g); }
    tft.pushImage(x0, y0 + y, CAM_W, 1, (const lgfx::rgb565_t *)line);
  }
  if (!r) return;
  for (int i = 0; i < r->n_blobs; i++) {
    const Blob &b = r->blobs[i];
    if (b.kind == 0) continue;
    uint16_t col = (b.kind == 1) ? TFT_RED : TFT_YELLOW;
    int bx = x0 + b.x0 * 2 - 2, by = y0 + b.y0 * 2 - 2;
    int bw = (b.x1 - b.x0 + 1) * 2 + 4, bh = (b.y1 - b.y0 + 1) * 2 + 4;
    tft.drawRect(bx, by, bw, bh, col);
    tft.drawRect(bx + 1, by + 1, bw - 2, bh - 2, col);
  }
}

// A short white flash, like a camera taking a picture
void flash() {
  tft.fillScreen(TFT_WHITE);
  delay(120);
}

void screen_idle() {
  tft.fillScreen(TFT_BLACK);
  text_at(ROOM_NAME, 110, TFT_WHITE, TFT_BLACK, &fonts::FreeSansBold12pt7b);
}

void screen_message(const char *line1, const char *line2) {
  tft.fillScreen(C_BLUE);
  text_at(line1, 110, TFT_WHITE, C_BLUE, &fonts::FreeSansBold9pt7b);
  text_at(line2, 135, TFT_WHITE, C_BLUE, &fonts::FreeSans9pt7b);
}

/* ---------------- Booking start / end ---------------- */
int      cur_id = 0;            // booking we are following (0 = none)
String   cur_user;
bool     before_taken = false;
uint32_t idle_at = 0;           // when to go back to the idle screen

void booking_started() {
  if (!capture(ref_img)) return;
  have_ref = true;
  before_taken = true;
  Serial.printf("[check] booking %d of %s started - 'before' photo taken\n", cur_id, cur_user.c_str());
  flash();
  tft.fillScreen(C_BLUE);
  draw_photo(ref_img, CX - CAM_W / 2, 40, nullptr);
  text_at("Before", 190, TFT_WHITE, C_BLUE, &fonts::FreeSansBold12pt7b);
  idle_at = millis() + 10000;
}

void booking_ended(int id, const String &user) {
  if (!before_taken || !capture(after_img)) return;
  Inspection r;
  inspect_room(ref_img, after_img, &r);
  Serial.printf("[check] booking %d of %s ended - trash: %d, moved furniture: %d -> %s\n",
                id, user.c_str(), r.trash_items, r.furniture_moved, r.messy ? "MESSY" : "clean");

  String reply = server_post("/inspection", String("{\"booking_id\":") + id +
                             ",\"messy\":" + (r.messy ? "true" : "false") +
                             ",\"trash_items\":" + r.trash_items + "}");
  if (reply.indexOf("\"used\":false") >= 0) {         // nobody came (no-show): nothing to check
    screen_idle();
    return;
  }

  flash();
  uint16_t bg = r.messy ? C_RED : C_GREEN;
  tft.fillScreen(bg);
  if (r.messy) {
    for (int i = 0; i < r.n_blobs; i++) if (r.blobs[i].kind == 2) r.blobs[i].kind = 0;   // only show trash boxes
    draw_photo(after_img, CX - CAM_W / 2, 40, &r);
    text_at("Left messy!", 182, TFT_WHITE, bg, &fonts::FreeSansBold9pt7b);
    String who = json_str(reply, "user");
    int strikes = (int)json_num(reply, "strikes"), max_s = (int)json_num(reply, "max_strikes");
    if (who.length()) text_at("Strike for " + who + " (" + strikes + "/" + max_s + ")", 204, TFT_WHITE, bg, &fonts::FreeSans9pt7b);
  } else {
    draw_photo(after_img, CX - CAM_W / 2, 40, nullptr);
    text_at("Clean - thank you!", 182, TFT_WHITE, bg, &fonts::FreeSansBold9pt7b);
    text_at("Bye bye!", 204, TFT_WHITE, bg, &fonts::FreeSans9pt7b);
  }
  idle_at = millis() + 15000;
}

// Ask the server what is happening in the room
void poll_server() {
  String j = server_get("/camera");
  if (!j.length()) return;
  int id = (int)json_num(j, "booking_id");

  if (cur_id && id != cur_id) {             // our booking is over (ended, left early or no-show)
    booking_ended(cur_id, cur_user);
    cur_id = 0; before_taken = false;
  }
  if (id && id != cur_id) {                 // a new booking shows up
    cur_id = id; cur_user = json_str(j, "user"); before_taken = false;
    Serial.printf("[check] next booking: %d (%s)\n", cur_id, cur_user.c_str());
  }
  if (cur_id && !before_taken && json_num(j, "starts_in") <= 0)   // it just started
    booking_started();
}

/* ---------------- Setup & loop ---------------- */
void setup() {
  Serial.begin(115200);
  pinMode(43, OUTPUT); digitalWrite(43, HIGH);

  tft.init();
  C_GREEN = tft.color565(46, 160, 67);
  C_RED   = tft.color565(210, 45, 45);
  C_BLUE  = tft.color565(30, 60, 110);

  camera_ok = camera_init();
  if (!camera_ok) {
    Serial.println("[camera] init FAILED");
    screen_message("Camera not found", "Check the camera");
    return;
  }
  Serial.println("[camera] ready");

  screen_message("Connecting...", WIFI_SSID);
  tls.setInsecure();
  WiFi.begin(WIFI_SSID, "");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(250);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[wifi] FAILED");
    screen_message("No Wi-Fi", WIFI_SSID);
    return;
  }
  Serial.println("[wifi] connected");
  screen_idle();
}

void loop() {
  if (!camera_ok || WiFi.status() != WL_CONNECTED) { delay(1000); return; }

  static uint32_t last_poll = 0;
  if (millis() - last_poll >= 1000) { last_poll = millis(); poll_server(); }
  if (idle_at && millis() > idle_at) { idle_at = 0; screen_idle(); }
  delay(20);
}
