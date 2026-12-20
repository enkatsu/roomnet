// DHCPサーバ：IPアドレスを貸し出す機体
//
// DISCOVER → OFFER → REQUEST → ACK（いわゆるDORA）の往復を
// すべてシリアルに出す。パケットは自前で読み書きしている。
// リースは再起動まで保持する簡易実装（期限切れの回収はしない）。

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include "net_config.h"

static WiFiUDP udp;
static constexpr uint16_t SERVER_PORT = 67;
static constexpr uint16_t CLIENT_PORT = 68;

enum : uint8_t { DISCOVER = 1, OFFER, REQUEST, DECLINE, ACK, NAK, RELEASE, INFORM };

static const char* typeName(uint8_t t) {
  static const char* names[] = {"?", "DISCOVER", "OFFER", "REQUEST", "DECLINE",
                                "ACK", "NAK", "RELEASE", "INFORM"};
  return t <= 8 ? names[t] : "?";
}

// ---- リース表 -------------------------------------------------------------

struct Lease {
  bool    used = false;
  uint8_t mac[6];
  String  hostname;
};
static Lease leases[net::DHCP_POOL_SIZE];

static IPAddress poolIp(int i) {
  const uint8_t* s = net::DHCP_POOL_START;
  return IPAddress(s[0], s[1], s[2], s[3] + i);
}

static int findLease(const uint8_t* mac) {
  for (int i = 0; i < net::DHCP_POOL_SIZE; i++)
    if (leases[i].used && memcmp(leases[i].mac, mac, 6) == 0) return i;
  return -1;
}

static int indexOfIp(const IPAddress& a) {
  for (int i = 0; i < net::DHCP_POOL_SIZE; i++)
    if (poolIp(i) == a) return i;
  return -1;
}

static int claim(int i, const uint8_t* mac) {
  leases[i].used = true;
  memcpy(leases[i].mac, mac, 6);
  return i;
}

static int allocLease(const uint8_t* mac) {
  int i = findLease(mac);
  if (i >= 0) return i;
  for (i = 0; i < net::DHCP_POOL_SIZE; i++)
    if (!leases[i].used) return claim(i, mac);
  return -1;
}

static void printLeases() {
  Serial.println("[DHCP] リース表");
  for (int i = 0; i < net::DHCP_POOL_SIZE; i++) {
    if (!leases[i].used) continue;
    Serial.printf("       %-15s %s %s\n", poolIp(i).toString().c_str(),
                  net::macToString(leases[i].mac).c_str(), leases[i].hostname.c_str());
  }
}

// ---- パケット ---------------------------------------------------------------

// オプション部: [コード][長さ][値...] の並び。0=詰め物, 255=終端
static const uint8_t* findOption(const uint8_t* opts, int len, uint8_t code, uint8_t& outLen) {
  int i = 0;
  while (i < len) {
    uint8_t c = opts[i];
    if (c == 255) break;
    if (c == 0) { i++; continue; }
    if (i + 1 >= len) break;
    uint8_t l = opts[i + 1];
    if (i + 2 + l > len) break;
    if (c == code) { outLen = l; return opts + i + 2; }
    i += 2 + l;
  }
  return nullptr;
}

static void sendReply(const uint8_t* req, uint8_t type, const IPAddress& yiaddr) {
  uint8_t out[300];  // BOOTPの最小長
  memset(out, 0, sizeof(out));

  out[0] = 2;                          // op: 応答
  out[1] = req[1];                     // htype
  out[2] = req[2];                     // hlen
  memcpy(out + 4,  req + 4,  4);       // xid（どの問い合わせへの答えか）
  memcpy(out + 10, req + 10, 2);       // flags
  if (type != NAK) {
    for (int i = 0; i < 4; i++) out[16 + i] = yiaddr[i];  // yiaddr: あなたのIPアドレス
  }
  memcpy(out + 24, req + 24, 4);       // giaddr
  memcpy(out + 28, req + 28, 16);      // chaddr
  out[236] = 99; out[237] = 130; out[238] = 83; out[239] = 99;  // magic cookie

  int o = 240;
  auto opt = [&](uint8_t code, const uint8_t* d, uint8_t n) {
    out[o++] = code; out[o++] = n; memcpy(out + o, d, n); o += n;
  };
  opt(53, &type, 1);                   // メッセージ種別
  opt(54, net::DHCP_IP, 4);            // DHCPサーバの識別子
  if (type != NAK) {
    uint32_t t = net::DHCP_LEASE_SECONDS;
    uint8_t lease[4] = {(uint8_t)(t >> 24), (uint8_t)(t >> 16), (uint8_t)(t >> 8), (uint8_t)t};
    opt(51, lease, 4);                 // リース期間
    opt(1,  net::SUBNET, 4);           // サブネットマスク
    opt(3,  net::AP_IP, 4);            // ゲートウェイ
    opt(6,  net::DNS_IP, 4);           // DNSサーバ
  }
  out[o++] = 255;

  // まだIPアドレスを持たない相手にはブロードキャストで返す
  IPAddress ciaddr(req[12], req[13], req[14], req[15]);
  bool hasAddr = ciaddr != IPAddress(0, 0, 0, 0);
  IPAddress dest = (hasAddr && type != NAK) ? ciaddr : IPAddress(255, 255, 255, 255);

  udp.beginPacket(dest, CLIENT_PORT);
  udp.write(out, sizeof(out));
  udp.endPacket();

  Serial.printf("[DHCP] → %-8s %s に %s（宛先 %s）\n", typeName(type),
                net::macToString(req + 28).c_str(),
                type == NAK ? "拒否" : yiaddr.toString().c_str(),
                dest.toString().c_str());
}

static void handleDhcp() {
  int len = udp.parsePacket();
  if (len <= 0) return;

  uint8_t in[576];
  if (len > (int)sizeof(in)) { udp.flush(); return; }
  udp.read(in, len);
  if (len < 240 || in[0] != 1) return;
  if (in[236] != 99 || in[237] != 130 || in[238] != 83 || in[239] != 99) return;

  const uint8_t* opts = in + 240;
  int optLen = len - 240;
  uint8_t l;

  const uint8_t* p = findOption(opts, optLen, 53, l);
  if (!p || l != 1) return;
  uint8_t type = p[0];
  const uint8_t* mac = in + 28;

  String host;
  p = findOption(opts, optLen, 12, l);
  if (p) for (int i = 0; i < l; i++) host += (char)p[i];

  Serial.printf("[DHCP] ← %-8s %s %s\n", typeName(type),
                net::macToString(mac).c_str(), host.c_str());

  switch (type) {
    case DISCOVER: {
      int i = allocLease(mac);
      if (i < 0) { Serial.println("[DHCP]   貸し出せるIPアドレスが残っていない"); return; }
      if (host.length()) leases[i].hostname = host;
      sendReply(in, OFFER, poolIp(i));
      break;
    }
    case REQUEST: {
      p = findOption(opts, optLen, 54, l);
      if (p && l == 4 && IPAddress(p[0], p[1], p[2], p[3]) != net::ip(net::DHCP_IP)) {
        Serial.println("[DHCP]   この相手は別のDHCPサーバを選んだ");
        return;
      }
      IPAddress want;
      p = findOption(opts, optLen, 50, l);
      if (p && l == 4) want = IPAddress(p[0], p[1], p[2], p[3]);
      else             want = IPAddress(in[12], in[13], in[14], in[15]);

      int i = findLease(mac);
      if (!(i >= 0 && poolIp(i) == want)) {
        int j = indexOfIp(want);
        i = (j >= 0 && !leases[j].used) ? claim(j, mac) : -1;
      }
      if (i >= 0) {
        if (host.length()) leases[i].hostname = host;
        sendReply(in, ACK, poolIp(i));
        printLeases();
      } else {
        sendReply(in, NAK, IPAddress());
      }
      break;
    }
    case RELEASE: {
      int i = findLease(mac);
      if (i >= 0) {
        leases[i].used = false;
        Serial.printf("[DHCP]   %s を返却された\n", poolIp(i).toString().c_str());
      }
      break;
    }
    case DECLINE:
      Serial.println("[DHCP]   相手が「そのIPアドレスは使われている」と言っている（衝突）");
      break;
    default:
      break;
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== roomnet / dhcp ===");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  // DHCPサーバ自身は、もちろん固定IP
  WiFi.config(net::ip(net::DHCP_IP), net::ip(net::AP_IP),
              net::ip(net::SUBNET), net::ip(net::DNS_IP));
  WiFi.begin(net::SSID, net::PASSWORD);
  Serial.print("接続中");
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.printf("\nIP: %s\n", WiFi.localIP().toString().c_str());

  udp.begin(SERVER_PORT);
  Serial.printf("DHCP: UDP 67 で待機中（配布範囲 %s から %d 個）\n",
                poolIp(0).toString().c_str(), net::DHCP_POOL_SIZE);
}

void loop() {
  handleDhcp();
  delay(1);
}
