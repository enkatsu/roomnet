// Webサーバ：固定IPで待ち受け、HTMLとJSONを返す
//
// あわせて、ap と dns から UDP（LOG_PORT）で届くログの1行と、自分のHTTPの出来事を
// 1本の時系列（リングバッファ）に並べ、ページから見られるようにする。
// ページを開いた人は、自分の端末が「IPアドレスを借り → 名前解決し → ページを取りに来た」流れを
// そのページの上で見ることになる。

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>
#include "net_config.h"
#include "roomlog.h"
#include "blink.h"

static WebServer http(80);
static WiFiUDP   logUdp;
static Blink     led;
static uint32_t  requestCount = 0;

// --- イベントの時系列 ----------------------------------------------------
//
// 時刻は「server が受け取った時点の millis（server の起動からの経過）」で記録する。
// 各機体の millis はそれぞれの電源投入からの経過時間で、互いにそろっていない。
// 部屋の中には時計を合わせる仕組み（NTP）も、合わせる先の時刻もないので、
// 機体ごとの時刻を持ち寄っても並べられない。そこで受け取った側（server）の時計1本で並べる。
// その代わり、UDPの到着が遅れたり順番が入れ替わったりすれば、そのまま記録される。
struct Event {
  uint32_t seq;   // 連番（1から）
  uint32_t ms;    // server が受け取った時点の millis
  char     role[roomlog::ROLE_MAX];
  char     text[roomlog::TEXT_MAX];
};

static constexpr size_t EVENT_CAP = 50;
static Event    events[EVENT_CAP];
static uint32_t nextSeq = 1;  // 次に振る連番

static void addEvent(const char* role, const char* text) {
  Event& e = events[(nextSeq - 1) % EVENT_CAP];
  e.seq = nextSeq++;
  e.ms  = millis();
  strlcpy(e.role, role, sizeof(e.role));
  strlcpy(e.text, text, sizeof(e.text));
  roomlog::trimUtf8(e.text);
}

// ap / dns から届いた「役割<TAB>本文」を取り込む
static void receiveLogs() {
  int len;
  while ((len = logUdp.parsePacket()) > 0) {
    char buf[roomlog::ROLE_MAX + roomlog::TEXT_MAX + 2];
    int n = logUdp.read(buf, sizeof(buf) - 1);
    logUdp.flush();
    if (n <= 0) continue;
    buf[n] = '\0';
    char* tab = strchr(buf, '\t');
    if (!tab) {
      addEvent("?", buf);
    } else {
      *tab = '\0';
      addEvent(buf, tab + 1);
    }
  }
}

static String jsonEscape(const char* s) {
  String out;
  for (; *s; s++) {
    char c = *s;
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (static_cast<uint8_t>(c) < 0x20) {
      char u[8];
      snprintf(u, sizeof(u), "\\u%04x", c);
      out += u;
    } else {
      out += c;
    }
  }
  return out;
}

// --- HTTP -----------------------------------------------------------------

// HTTPの出来事を記録する。/api/log へのポーリングは記録しない（500msごとに来るので時系列が埋まってしまう）
static void logRequest(const String& path, int status) {
  requestCount++;
  String client = http.client().remoteIP().toString();
  Serial.printf("[HTTP] #%lu %s が %s を要求、応答は %d\n", (unsigned long)requestCount, client.c_str(),
                path.c_str(), status);
  char text[roomlog::TEXT_MAX];
  snprintf(text, sizeof(text), "%s が %s を要求、応答は %d", client.c_str(), path.c_str(), status);
  addEvent("server", text);
  led.trigger();
}

// ページ本体は src/server/index.html。ビルド時にファームへ埋め込まれる（platformio.ini の board_build.embed_txtfiles）。
// 埋め込まれたファイルは、パスの / と . を _ にした名前の記号で参照でき、末尾に \0 が付く
extern const char PAGE[] asm("_binary_src_server_index_html_start");

static void handleRoot() {
  String me = http.client().remoteIP().toString();
  logRequest("/", 200);
  String html;
  html.reserve(6000);
  html += PAGE;
  html.replace("%ME%", me);  // 閲覧者のIP
  http.send(200, "text/html; charset=utf-8", html);
}

static void handleStatus() {
  logRequest("/api/status", 200);
  String json = "{\"host\":\"server.room\",\"uptime_s\":" + String(millis() / 1000) +
                ",\"requests\":" + String(requestCount) +
                ",\"rssi\":" + String(WiFi.RSSI()) + "}";
  http.send(200, "application/json", json);
}

// GET /api/log?since=N … 連番N以降のイベントを古い順に返す（記録しない）
//   {"now":ミリ秒, "next":次の連番, "events":[{"seq":..,"ms":..,"role":"..","text":".."}, ...]}
// next を次の since に渡せば、続きだけが返る
static void handleLog() {
  uint32_t since = http.hasArg("since") ? strtoul(http.arg("since").c_str(), nullptr, 10) : 0;
  uint32_t oldest = nextSeq > EVENT_CAP ? nextSeq - EVENT_CAP : 1;
  if (since < oldest) since = oldest;

  String json;
  json.reserve(1024);
  json += "{\"now\":" + String(millis()) + ",\"next\":" + String(nextSeq) + ",\"events\":[";
  bool first = true;
  for (uint32_t s = since; s < nextSeq; s++) {
    const Event& e = events[(s - 1) % EVENT_CAP];
    if (!first) json += ',';
    first = false;
    json += "{\"seq\":" + String(e.seq) + ",\"ms\":" + String(e.ms) + ",\"role\":\"" +
            jsonEscape(e.role) + "\",\"text\":\"" + jsonEscape(e.text) + "\"}";
  }
  json += "]}";
  http.send(200, "application/json; charset=utf-8", json);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== roomnet / server ===");
  led.begin();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  // 固定IP。ゲートウェイはAP、DNSはDNS機
  WiFi.config(net::ip(net::SERVER_IP), net::ip(net::AP_IP),
              net::ip(net::SUBNET), net::ip(net::DNS_IP));
  WiFi.begin(net::SSID, net::PASSWORD);

  Serial.print("接続中");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\nIP: %s\n", WiFi.localIP().toString().c_str());

  http.on("/", handleRoot);
  http.on("/api/status", handleStatus);
  http.on("/api/log", handleLog);
  http.onNotFound([] {
    logRequest(http.uri(), 404);
    http.send(404, "text/plain", "not found");
  });
  http.begin();
  logUdp.begin(net::LOG_PORT);
  Serial.printf("HTTP: ポート80で待機中 / ログ受信: UDP %u\n", net::LOG_PORT);
  addEvent("server", "起動した。HTTP 80 とログ受信 UDP を開いた");
}

void loop() {
  http.handleClient();
  receiveLogs();
  led.update();
  delay(1);
}
