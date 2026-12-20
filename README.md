# roomnet

ESP32 3台で作る、部屋の中だけで完結する小さなネットワーク。
スマホから `http://server.room/` を開くと、ページが届くまでに部屋の中で起きたこと
（IPアドレスの貸し出し、ドメイン名の問い合わせ、ページの要求）が、そのページに時系列で流れる。

外のインターネットにはつながっていない。

## 構成

| 機体 | 役割 | IPアドレス |
|---|---|---|
| ap | Wi-Fiのアクセスポイント。内蔵DHCPでIPアドレスを貸し出す | 192.168.10.1 |
| dns | ドメイン名をIPアドレスに変換する（ライブラリを使わず自作） | 192.168.10.3 |
| server | ページを返す。ap と dns から届くログを並べて見せる | 192.168.10.10 |
| スマホ / PC | クライアント | 192.168.10.100〜149 を借りる |

## 必要なもの

- ESP32 開発ボード（esp32dev）×3
- [PlatformIO](https://platformio.org/)（Arduino-ESP32 2.x）
- スマホかPC

## 書き込み

1台ずつUSBでつないで書き込む。

```sh
pio run -e ap     -t upload
pio run -e dns    -t upload
pio run -e server -t upload
```

電源は ap → dns → server の順に入れる。
server より先に起きた ap / dns の出来事は、送り先がまだいないのでページに残らない。

## 使い方

1. スマホのモバイルデータを切る（Android はプライベートDNSも切る）
2. Wi-Fi の `roomnet`（パスワード `myroomnet`）につなぐ
3. ブラウザで `http://server.room/` を開く

同時につなげるのは8台まで（Arduino-ESP32 2.x の内蔵DHCPの上限）。

ページの左の数字は、server がそのログを受け取った時刻（server の起動からの秒数）。
各機体の時計はそろっていないので、受け取った側の時計で並べている。
server は直近の50件だけを覚えている。

DNSだけを試すなら、PCから `dig @192.168.10.3 server.room` でもよい。

## 5台構成

IPアドレスの貸し出しも自作の DHCP サーバ（dhcp 機）に任せる構成も入っている。
`include/net_config.h` の次の1行を `false` にして、ap を書き込み直す。

```cpp
constexpr bool USE_AP_BUILTIN_DHCP = true;
```

dhcp（192.168.10.2）と client（ESP32 のクライアント）を加え、ap → dhcp → dns → server → client の順に起動する。
DHCP の DISCOVER → OFFER → REQUEST → ACK の往復が、dhcp のシリアルログで追える。

この構成は、まだ実機で動作を確かめていない。

## ファイル

- `include/net_config.h` — SSID、IPアドレスの設計、DNSの表。全機体で共通
- `include/roomlog.h` — ログをシリアルに出し、server へUDPで送る
- `include/blink.h` — 仕事をしたときにオンボードLEDを短く光らせる
- `src/<機体>/main.cpp` — 機体ごとのファームウェア
- `src/server/index.html` — server が返すページ。ビルド時にファームウェアへ埋め込む

## ライセンス

MIT License。詳しくは [LICENSE](LICENSE) を参照。
