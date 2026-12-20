// DNSサーバ：ドメイン名をIPアドレスに変換する機体
// パケットの構造を読むための実装なので、ライブラリを使わず自前で書いている。

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include "net_config.h"
#include "roomlog.h"
#include "blink.h"

static WiFiUDP dnsUdp;
static constexpr uint16_t DNS_PORT = 53;
static constexpr uint32_t DNS_TTL  = 60;
static Blink led;

// 問い合わせの種類（QTYPE）を読める名前に。スマホは A のほかに AAAA や HTTPS も聞いてくる
static String typeName(uint16_t qtype) {
  switch (qtype) {
    case 1:  return "A";
    case 28: return "AAAA";
    case 65: return "HTTPS";
    default: return "type " + String(qtype);
  }
}

static bool lookup(const String& name, IPAddress& out) {
  for (size_t i = 0; i < net::HOST_COUNT; i++) {
    if (name.equalsIgnoreCase(net::HOSTS[i].name)) {
      out = net::ip(net::HOSTS[i].ip);
      return true;
    }
  }
  return false;
}

// 最小限のDNS応答。1問だけの標準問い合わせに、Aレコードで答える。
// パケットの構造を読むための実装なので、あえて自前で書いている。
static void handleDns() {
  int len = dnsUdp.parsePacket();
  if (len <= 0) return;

  uint8_t buf[512 + 16];
  if (len > 512) { dnsUdp.flush(); return; }
  dnsUdp.read(buf, len);
  if (len < 12) return;

  bool     isQuery = (buf[2] & 0x80) == 0;
  uint8_t  opcode  = (buf[2] >> 3) & 0x0F;
  uint16_t qdcount = (buf[4] << 8) | buf[5];
  if (!isQuery || opcode != 0 || qdcount != 1) return;

  // 質問部の名前を読む: [長さ][文字列][長さ][文字列]...[0]
  int pos = 12;
  String name;
  while (pos < len && buf[pos] != 0) {
    uint8_t labelLen = buf[pos++];
    if ((labelLen & 0xC0) || pos + labelLen > len) return;
    if (name.length()) name += '.';
    for (int i = 0; i < labelLen; i++) name += (char)tolower(buf[pos + i]);
    pos += labelLen;
  }
  if (pos + 5 > len) return;
  pos++;  // 名前の終端 0
  uint16_t qtype  = (buf[pos] << 8) | buf[pos + 1];
  uint16_t qclass = (buf[pos + 2] << 8) | buf[pos + 3];
  int qEnd = pos + 4;

  IPAddress answer;
  bool known  = lookup(name, answer);
  bool answerA = known && qtype == 1 && qclass == 1;

  // ヘッダを応答用に書き換える（質問部はそのまま流用）
  buf[2] = 0x84 | (buf[2] & 0x01);    // QR=1(応答), AA=1(権威あり), RDはそのまま
  buf[3] = known ? 0x00 : 0x03;       // RCODE: 0=NOERROR, 3=NXDOMAIN
  buf[4] = 0; buf[5] = 1;             // QDCOUNT
  buf[6] = 0; buf[7] = answerA ? 1 : 0;  // ANCOUNT
  buf[8] = buf[9] = buf[10] = buf[11] = 0;

  int out = qEnd;  // 追加レコード(EDNS等)は捨てる
  if (answerA) {
    const uint8_t rr[] = {
      0xC0, 0x0C,                       // 名前: 質問部(offset 12)へのポインタ
      0x00, 0x01,                       // TYPE A
      0x00, 0x01,                       // CLASS IN
      (uint8_t)(DNS_TTL >> 24), (uint8_t)(DNS_TTL >> 16),
      (uint8_t)(DNS_TTL >> 8),  (uint8_t)DNS_TTL,
      0x00, 0x04,                       // RDLENGTH
      answer[0], answer[1], answer[2], answer[3],
    };
    memcpy(buf + out, rr, sizeof(rr));
    out += sizeof(rr);
  }

  dnsUdp.beginPacket(dnsUdp.remoteIP(), dnsUdp.remotePort());
  dnsUdp.write(buf, out);
  dnsUdp.endPacket();

  // .room 以外のドメイン名（connectivitycheck.gstatic.com など、スマホがインターネット接続の確認に使うもの）には、
  // 権威あり(AA=1)の NXDOMAIN ＝「そのドメインは存在しない」と言い切って答える。
  // 「知らない」(REFUSED / SERVFAIL) ではなく「存在しない」。この部屋では外のインターネットは存在しないことになっている。
  // その記録は省略せずに残す
  roomlog::printf("%s が %s (%s) を問い合わせ、応答は %s",
                  dnsUdp.remoteIP().toString().c_str(), name.c_str(), typeName(qtype).c_str(),
                  answerA ? answer.toString().c_str()
                          : (known ? "空（その種類の記録はない）" : "存在しないドメイン（NXDOMAIN）"));
  led.trigger();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== roomnet / dns ===");
  led.begin();
  roomlog::begin("dns");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.config(net::ip(net::DNS_IP), net::ip(net::AP_IP),
              net::ip(net::SUBNET), net::ip(net::DNS_IP));
  WiFi.begin(net::SSID, net::PASSWORD);
  Serial.print("接続中");
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.printf("\nIP: %s\n", WiFi.localIP().toString().c_str());

  dnsUdp.begin(DNS_PORT);
  roomlog::printf("%s で UDP 53 の待機を始めた", WiFi.localIP().toString().c_str());
  for (size_t i = 0; i < net::HOST_COUNT; i++) {
    Serial.printf("      %-14s -> %s\n", net::HOSTS[i].name,
                  net::ip(net::HOSTS[i].ip).toString().c_str());
  }
}

void loop() {
  handleDns();
  roomlog::flush();
  led.update();
  delay(1);
}
