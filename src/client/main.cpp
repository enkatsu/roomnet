// クライアント：名前解決して、HTTPで取りに行く
// 「名前解決 → 接続 → 要求 → 応答」を一段ずつ時間を測りながらログに出す

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include "net_config.h"

static constexpr const char* TARGET_HOST = "server.room";
static constexpr const char* TARGET_PATH = "/api/status";
static constexpr uint32_t    INTERVAL_MS = 10000;
static constexpr int         LED_PIN     = 2;  // esp32dev のオンボードLED

static void blink(int times, int ms) {
  for (int i = 0; i < times; i++) {
    digitalWrite(LED_PIN, HIGH); delay(ms);
    digitalWrite(LED_PIN, LOW);  delay(ms);
  }
}

static void fetchOnce() {
  Serial.println("----");

  // 1. 名前解決
  IPAddress addr;
  uint32_t t0 = millis();
  if (!WiFi.hostByName(TARGET_HOST, addr)) {
    Serial.printf("[DNS]  %s を解決できない\n", TARGET_HOST);
    blink(3, 80);
    return;
  }
  uint32_t t1 = millis();
  Serial.printf("[DNS]  %s -> %s (%lu ms)\n", TARGET_HOST, addr.toString().c_str(),
                (unsigned long)(t1 - t0));

  // 2. HTTP
  WiFiClient tcp;
  HTTPClient req;
  req.begin(tcp, addr.toString(), 80, TARGET_PATH);
  int code = req.GET();
  uint32_t t2 = millis();

  if (code > 0) {
    Serial.printf("[HTTP] GET %s -> %d (%lu ms)\n", TARGET_PATH, code,
                  (unsigned long)(t2 - t1));
    Serial.printf("[BODY] %s\n", req.getString().c_str());
    blink(1, 200);
  } else {
    Serial.printf("[HTTP] 失敗: %s\n", req.errorToString(code).c_str());
    blink(2, 80);
  }
  req.end();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== roomnet / client ===");
  pinMode(LED_PIN, OUTPUT);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(net::SSID, net::PASSWORD);  // DHCPでIPアドレスを借りる

  Serial.print("接続中");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\nDHCPで受け取った設定\n");
  Serial.printf("  IP:      %s\n", WiFi.localIP().toString().c_str());
  Serial.printf("  Gateway: %s\n", WiFi.gatewayIP().toString().c_str());
  Serial.printf("  DNS:     %s\n", WiFi.dnsIP().toString().c_str());

  // DHCPがDNSを配らなかった場合の保険
  if (WiFi.dnsIP() == IPAddress(0, 0, 0, 0)) {
    Serial.println("  DNSが配られなかったのでDNS機を手動指定");
    WiFi.config(WiFi.localIP(), WiFi.gatewayIP(), WiFi.subnetMask(),
                net::ip(net::DNS_IP));
  }
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= INTERVAL_MS || last == 0) {
    last = millis();
    if (WiFi.status() == WL_CONNECTED) fetchOnce();
    else Serial.println("[WiFi] 切断中");
  }
  delay(10);
}
