#pragma once
// ネットワーク全体の設計値。全ての役割（env）で共有する。
// 「このネットワークの取り決め」を1ファイルにまとめたもの。

#include <Arduino.h>
#include <IPAddress.h>

namespace net {

// --- 無線 -------------------------------------------------------------
constexpr const char* SSID     = "roomnet";
constexpr const char* PASSWORD = "myroomnet";  // 8文字以上
constexpr int         CHANNEL  = 6;
constexpr int         MAX_STATIONS = 10;

// --- 構成の切り替え：IPアドレスを貸し出すのは誰か -----------------------
//   true  … 3台構成（記事版）。ap の内蔵DHCPが .100〜 を貸し出し、伝えるDNSを .3 にする。
//           dhcp 機は使わない（同時に動かすとDHCPサーバが2つになり、競合する）
//   false … 5台構成。ap の内蔵DHCPを止め、自作の dhcp 機（.2）が貸し出す
constexpr bool USE_AP_BUILTIN_DHCP = true;

// --- アドレス設計 (192.168.10.0/24) -------------------------------------
//   .1         AP（無線の場。将来はゲートウェイ）
//   .2         DHCPサーバ（5台構成のときだけ）
//   .3         DNSサーバ
//   .10-.19    Webサーバなど（固定IP）
//   .100-.149  DHCPで配布
constexpr uint8_t SUBNET[4]    = {255, 255, 255, 0};
constexpr uint8_t AP_IP[4]     = {192, 168, 10, 1};
constexpr uint8_t DHCP_IP[4]   = {192, 168, 10, 2};
constexpr uint8_t DNS_IP[4]    = {192, 168, 10, 3};
constexpr uint8_t SERVER_IP[4] = {192, 168, 10, 10};

constexpr uint8_t  DHCP_POOL_START[4] = {192, 168, 10, 100};
constexpr int      DHCP_POOL_SIZE     = 50;
constexpr uint32_t DHCP_LEASE_SECONDS = 3600;

// --- イベントの集約 -----------------------------------------------------
// ap と dns は、ログの1行を server の LOG_PORT へUDPで送る。
// server はそれを自分のHTTPのログと一緒に並べ、ページに時系列で見せる。
constexpr uint16_t LOG_PORT = 5140;

// --- オンボードLED ------------------------------------------------------
// 各機体が「仕事をした瞬間」に短く光らせる。esp32dev の青LEDは GPIO2（HIGHで点灯）
constexpr uint8_t  LED_PIN      = 2;
constexpr uint32_t LED_FLASH_MS = 60;

// --- 名前解決テーブル（DNSサーバが答える） -----------------------------
constexpr const char* DOMAIN = "room";

struct HostEntry {
  const char* name;
  uint8_t     ip[4];
};

constexpr HostEntry HOSTS[] = {
  {"ap.room",     {192, 168, 10, 1}},
  {"dhcp.room",   {192, 168, 10, 2}},
  {"dns.room",    {192, 168, 10, 3}},
  {"server.room", {192, 168, 10, 10}},
};
constexpr size_t HOST_COUNT = sizeof(HOSTS) / sizeof(HOSTS[0]);

inline IPAddress ip(const uint8_t a[4]) { return IPAddress(a[0], a[1], a[2], a[3]); }

// MACアドレスを AA:BB:CC:DD:EE:FF 形式に
inline String macToString(const uint8_t* m) {
  char s[18];
  snprintf(s, sizeof(s), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(s);
}

}  // namespace net
