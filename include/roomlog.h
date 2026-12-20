#pragma once
// ログの1行を、シリアルに出すと同時に server へUDPで送る。
//
// 送る形式（1パケット = 1行、UTF-8）:
//     役割 <TAB> 日本語の本文
//     例) "dns\t192.168.10.101 が server.room (A) を問い合わせ、応答は 192.168.10.10"
//
// WiFi のイベント処理は loop() とは別のタスクで動くため、そこから直接UDPを送らず、
// いったんキューに積んで loop() の flush() でまとめて送る。
// 届かなくても（server が止まっていても）再送はしない。ログはベストエフォート。

#include <Arduino.h>
#include <WiFiUdp.h>
#include <stdarg.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "net_config.h"

namespace roomlog {

constexpr size_t TEXT_MAX  = 200;  // 本文の最大バイト数（終端込み）
constexpr size_t ROLE_MAX  = 12;
constexpr int    QUEUE_LEN = 16;

struct Line {
  char text[TEXT_MAX];
};

// UTF-8 の途中で切れていたら、文字の境目まで戻して終端する
inline void trimUtf8(char* s) {
  size_t n = strlen(s);
  if (n == 0) return;
  size_t i = n;
  // 末尾から、継続バイト(10xxxxxx)でない先頭バイトを探す
  while (i > 0 && (static_cast<uint8_t>(s[i - 1]) & 0xC0) == 0x80) i--;
  if (i == 0) { s[0] = '\0'; return; }
  uint8_t lead = static_cast<uint8_t>(s[i - 1]);
  size_t need = (lead >= 0xF0) ? 4 : (lead >= 0xE0) ? 3 : (lead >= 0xC0) ? 2 : 1;
  if (n - (i - 1) < need) s[i - 1] = '\0';
}

static char          s_role[ROLE_MAX]   = "?";
static char          s_prefix[ROLE_MAX + 2] = "[?]";
static QueueHandle_t s_queue = nullptr;
static WiFiUDP       s_udp;

inline void begin(const char* role) {
  strlcpy(s_role, role, sizeof(s_role));
  snprintf(s_prefix, sizeof(s_prefix), "[%s]", role);
  for (char* p = s_prefix; *p; p++) *p = toupper(*p);
  s_queue = xQueueCreate(QUEUE_LEN, sizeof(Line));
}

// シリアルに出し、server へ送るためにキューへ積む（どのタスクから呼んでもよい）
inline void printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void printf(const char* fmt, ...) {
  Line line;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line.text, sizeof(line.text), fmt, ap);
  va_end(ap);
  trimUtf8(line.text);
  Serial.printf("%s %s\n", s_prefix, line.text);
  if (s_queue) xQueueSend(s_queue, &line, 0);  // いっぱいなら捨てる
}

// loop() から呼ぶ。たまった行を server へ送る
inline void flush() {
  if (!s_queue) return;
  Line line;
  while (xQueueReceive(s_queue, &line, 0) == pdTRUE) {
    s_udp.beginPacket(net::ip(net::SERVER_IP), net::LOG_PORT);
    s_udp.write(reinterpret_cast<const uint8_t*>(s_role), strlen(s_role));
    s_udp.write('\t');
    s_udp.write(reinterpret_cast<const uint8_t*>(line.text), strlen(line.text));
    s_udp.endPacket();
  }
}

}  // namespace roomlog
