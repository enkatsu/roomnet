#pragma once
// オンボードLEDを「仕事をした瞬間」に短く光らせる。
// delay で待つと、その間DNSやHTTPの処理が止まってしまうので、
// trigger() で点灯を予約し、loop() から呼ぶ update() で millis を見て消す。
// trigger() は WiFi のイベント処理（別タスク）から呼んでもよい。

#include <Arduino.h>
#include "net_config.h"

class Blink {
 public:
  void begin() {
    pinMode(net::LED_PIN, OUTPUT);
    digitalWrite(net::LED_PIN, LOW);
  }

  void trigger() { pending_ = true; }

  void update() {
    uint32_t now = millis();
    if (pending_) {
      pending_ = false;
      digitalWrite(net::LED_PIN, HIGH);
      on_    = true;
      onAt_  = now;
    }
    if (on_ && now - onAt_ >= net::LED_FLASH_MS) {
      digitalWrite(net::LED_PIN, LOW);
      on_ = false;
    }
  }

 private:
  volatile bool pending_ = false;
  bool          on_      = false;
  uint32_t      onAt_    = 0;
};
