// AP：無線の「場」をつくる機体
//
// ESP32のSoftAPは標準でDHCPサーバを内蔵している。net_config.h の USE_AP_BUILTIN_DHCP で扱いを切り替える。
//   false（5台構成）… 内蔵DHCPを止める。IPアドレスを貸し出す役は dhcp 機に任せ、
//                     この機体は「誰がこの場に入ってきたか／出ていったか」だけを見る。
//   true （3台構成）… 内蔵DHCPを使う。ただし既定のままだと
//                     ・配る範囲が AP_IP+1 から（.2〜）になり、固定IPの .2 / .3 / .10 とぶつかる
//                     ・配るDNSが ap 自身（.1）になる（ap はDNSに答えない）
//                     ので、範囲を .100〜、DNSを dns 機（.3）に設定し直す。
//
// どちらの構成でも、今の ap はルーターではない（全員が同じサブネットにいるので、IPの転送は起きない）。

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_netif_sta_list.h>
#include "net_config.h"
#include "roomlog.h"
#include "blink.h"

static Blink led;
static uint32_t leaseMinutes = net::DHCP_LEASE_SECONDS / 60;  // 内蔵DHCPから読み戻した実際の貸出期間

// 割り当てられたIPから、相手のMACを探す。
// Arduino-ESP32 2.x（ESP-IDF 4.4）の ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED は IP しか持っていない
// （MACが入るのは IDF 5.x から）。そこで、参加中の端末一覧と内蔵DHCPのリース表を突き合わせて引く。
static bool findMacByIp(uint32_t ip, uint8_t mac[6]) {
  wifi_sta_list_t wifiList;
  esp_netif_sta_list_t netifList;
  if (esp_wifi_ap_get_sta_list(&wifiList) != ESP_OK) return false;
  if (esp_netif_get_sta_list(&wifiList, &netifList) != ESP_OK) return false;
  for (int i = 0; i < netifList.num; i++) {
    if (netifList.sta[i].ip.addr == ip) {
      memcpy(mac, netifList.sta[i].mac, 6);
      return true;
    }
  }
  return false;
}

static void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  switch (event) {
    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
      roomlog::printf("Wi-Fi に参加: %s", net::macToString(info.wifi_ap_staconnected.mac).c_str());
      led.trigger();
      break;
    case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
      roomlog::printf("Wi-Fi から離脱: %s", net::macToString(info.wifi_ap_stadisconnected.mac).c_str());
      break;
    case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED: {
      // 内蔵DHCPがIPアドレスを貸し出したとき（USE_AP_BUILTIN_DHCP = true のときだけ起きる）。
      // DHCPのアドレスは「もらう」のではなく期限付きで借りるもの（lease）なので、期限も一緒に出す
      uint32_t addr = info.wifi_ap_staipassigned.ip.addr;
      IPAddress ip(addr);
      uint8_t mac[6];
      if (findMacByIp(addr, mac)) {
        roomlog::printf("DHCP で %s を %s に貸し出し（%lu分）", ip.toString().c_str(), net::macToString(mac).c_str(),
                        (unsigned long)leaseMinutes);
      } else {
        roomlog::printf("DHCP で %s を貸し出し（%lu分。相手のMACは引けなかった）", ip.toString().c_str(),
                        (unsigned long)leaseMinutes);
      }
      led.trigger();
      break;
    }
    default:
      break;
  }
}

static void stopBuiltInDhcp(esp_netif_t* ap) {
  esp_err_t e = esp_netif_dhcps_stop(ap);
  Serial.printf("[AP] 内蔵DHCPサーバを停止: %s\n", esp_err_to_name(e));
}

// 内蔵DHCPの設定を、この部屋の取り決め（net_config.h）に合わせる。
// DHCPサーバのオプションは「止まっている間」しか変更できない（動作中だと ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED）。
// そのため 止める → 設定 → 再開 の順に行う。
static void configureBuiltInDhcp(esp_netif_t* ap) {
  esp_err_t e = esp_netif_dhcps_stop(ap);
  Serial.printf("[AP] 内蔵DHCPを設定のため一時停止: %s\n", esp_err_to_name(e));

  // 1) 配る範囲：DHCP_POOL_START から DHCP_POOL_SIZE 個
  IPAddress first = net::ip(net::DHCP_POOL_START);
  IPAddress last(first[0], first[1], first[2], first[3] + net::DHCP_POOL_SIZE - 1);
  dhcps_lease_t lease;
  lease.enable = true;
  lease.start_ip.addr = static_cast<uint32_t>(first);
  lease.end_ip.addr   = static_cast<uint32_t>(last);
  e = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS, &lease, sizeof(lease));
  Serial.printf("[AP]   配布範囲 %s 〜 %s: %s\n", first.toString().c_str(), last.toString().c_str(),
                esp_err_to_name(e));

  // 2) 貸出期間（内蔵DHCPは分単位で持つ）
  dhcps_time_t minutes = net::DHCP_LEASE_SECONDS / 60;
  e = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &minutes, sizeof(minutes));
  Serial.printf("[AP]   貸出期間 %lu 分: %s\n", (unsigned long)minutes, esp_err_to_name(e));

  // 3) 配るDNS：dns 機（.3）。DHCPサーバとして動く netif では、MAIN のDNSが配布用に使われる
  esp_netif_dns_info_t dns = {};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = static_cast<uint32_t>(net::ip(net::DNS_IP));
  e = esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns);
  Serial.printf("[AP]   配るDNSを %s に: %s\n", net::ip(net::DNS_IP).toString().c_str(), esp_err_to_name(e));

  // 4) DHCPの応答にDNSの欄（option 6）を入れる
  dhcps_offer_t offerDns = OFFER_DNS;
  e = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offerDns, sizeof(offerDns));
  Serial.printf("[AP]   DNSの欄を応答に含める: %s\n", esp_err_to_name(e));

  e = esp_netif_dhcps_start(ap);
  Serial.printf("[AP] 内蔵DHCPを再開: %s\n", esp_err_to_name(e));

  // 実際に効いている値を読み戻して確認する
  dhcps_lease_t now = {};
  if (esp_netif_dhcps_option(ap, ESP_NETIF_OP_GET, ESP_NETIF_REQUESTED_IP_ADDRESS, &now, sizeof(now)) == ESP_OK) {
    Serial.printf("[AP]   確認: 配布範囲 %s 〜 %s\n", IPAddress(now.start_ip.addr).toString().c_str(),
                  IPAddress(now.end_ip.addr).toString().c_str());
  }
  dhcps_time_t minutesNow = 0;
  if (esp_netif_dhcps_option(ap, ESP_NETIF_OP_GET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &minutesNow, sizeof(minutesNow)) == ESP_OK) {
    leaseMinutes = minutesNow;
    Serial.printf("[AP]   確認: 貸出期間 %lu 分\n", (unsigned long)minutesNow);
  }
  esp_netif_dns_info_t dnsNow = {};
  if (esp_netif_get_dns_info(ap, ESP_NETIF_DNS_MAIN, &dnsNow) == ESP_OK) {
    Serial.printf("[AP]   確認: 配るDNS %s\n", IPAddress(dnsNow.ip.u_addr.ip4.addr).toString().c_str());
  }
}

static void printStations() {
  wifi_sta_list_t list;
  if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) return;
  Serial.printf("[AP] 現在 %d 台が参加中\n", list.num);
  for (int i = 0; i < list.num; i++) {
    Serial.printf("     %s  RSSI %d dBm\n",
                  net::macToString(list.sta[i].mac).c_str(), list.sta[i].rssi);
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== roomnet / ap ===");
  Serial.printf("構成: %s\n", net::USE_AP_BUILTIN_DHCP ? "3台（ap の内蔵DHCPが配る）"
                                                       : "5台（dhcp 機が配る）");

  led.begin();
  roomlog::begin("ap");

  WiFi.onEvent(onWifiEvent);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(net::ip(net::AP_IP), net::ip(net::AP_IP), net::ip(net::SUBNET));
  WiFi.softAP(net::SSID, net::PASSWORD, net::CHANNEL, 0, net::MAX_STATIONS);

  esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (!ap) {
    Serial.println("[AP] APのnetifが見つからない");
  } else if (net::USE_AP_BUILTIN_DHCP) {
    configureBuiltInDhcp(ap);
  } else {
    stopBuiltInDhcp(ap);
  }

  Serial.printf("SSID: %s / ch %d\n", net::SSID, net::CHANNEL);
  Serial.printf("IP:   %s\n", WiFi.softAPIP().toString().c_str());
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= 30000) {
    last = millis();
    printStations();
  }
  roomlog::flush();
  led.update();
  delay(1);
}
