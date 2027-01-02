---
paths:
  - ho_relay2/ho_relay2.ino
  - ho_relay2/secrets.h.example
  - publish.py
  - ho_master1/ho_master1.ino
---

# hoRelay2 自架 broker（broker.hoban.tw，TLS＋每台專屬帳密）

1.13.0 起。設計與欄位見 `ho_relay2/readme.md`「MQTT broker 與帳號」，這裡只記會踩的坑。

## 秘密值不可進任何公開的地方

- `ho_relay2/secrets.h`（`HOBAN_MQTT_SECRET`、`HOBAN_MQTT_SHARED_PASS`）被 `.gitignore` 排除。repo 是公開的。
- 秘密值會被編進 .bin，`strings` 就挖得出來。`publish.py` 的上傳目的地（公開 repo 的 GitHub Releases、
  `make_public` 的 Firebase）都是公開網址，所以 `check_no_public_secret()` 有值時，`publish.py` 只准上傳到
  HoLuCam 後台（`/cfw/`），失敗就中止、**絕不退回** GitHub／Firebase；沒有 HoLuCam token 時在改版號之前中止。
- **`/cfw/` 也不是祕密**：不設 token、網址格式固定（`/cfw/<型號>/<型號>_v<版號>.bin`），`update:` 指令的網址
  又會經過公共 broker 明文傳送。後端已接受這個風險（`holucam_backend/.claude/rules/mqtt-device-account.md`：
  秘密值外流就換新值、發新版）。它擋的是「被 GitHub 搜尋、列出」，不是「拿不到」。
- `check_no_public_secret()` **擋不住什麼**：只看 `secrets.h` 這個檔名與三個巨集（含 `DEFAULT_WIFI_PASS`）；
  把秘密值寫死在 `.ino` 或改用別的檔名都擋不住。看不懂的寫法一律當成有值（fail-closed）。

## ACL：沒有權限的發佈不會回錯誤

broker 只讓專屬帳號寫 `hoban/<自己的 id>/status`、讀 `hoban/<自己的 id>/control`。
發到別的主題時 PubSubClient 的 `publish()` 照樣回 true（QoS 0 沒有回應），**訊息被 broker 靜默丟掉**。

- LWT 設到別的主題，連線不會被拒，但斷線時那則 LWT 會被丟掉 → 後台永遠看不到離線
- 舊版 MAC 反序的 control 主題只在公共 broker 上訂；在自架 broker 上訂閱會被拒（SUBACK 0x80）
- 隨身 WiFi 代發：只有專屬帳號（cred=own）改發 `hoban/<自己的 id>/mifi`（後端 PR #405 的協定，ACL `pattern write hoban/%u/mifi`）；
  發到舊的 `hoban/HOBAN-MIFI-.../status` 會被丟掉。後端還要求「該控制器最後一則心跳來自自架 broker」
  且 payload 的 `device_id` 等於控制器 status 的 `mifi_id` 才收。共用帳號 `device` 的 `%u` 是 device，寫不了別人的 `/mifi`，
  所以 cred=shared 時照舊發 `hoban/HOBAN-MIFI-.../status`（`device` 有 `topic write hoban/+/status`）

## 帳號被拒的判斷

**不可以在清理之後才讀 `mqttClient.state()`**：PubSubClient 2.8 的 `disconnect()` 無條件把 `_state` 寫成 -1，
而連線失敗後 `prepareMqttClient()` 一定會呼叫它。第一版就是這樣讓「被拒改用共用帳號」永遠走不到
（序列埠照印 `state=5`，看起來一切正常）。現在存在 `lastMqttConnectState`。

PubSubClient `state()`：4（`MQTT_CONNECT_BAD_CREDENTIALS`）、5（`MQTT_CONNECT_UNAUTHORIZED`）。
2026-12-12 實測 broker.hoban.tw 對錯誤帳密（專屬、共用都一樣）回 CONNACK `20 02 00 05`。
其他 state（-2 TCP/TLS 失敗、-4 逾時）是網路問題，不試共用帳號，直接換下一家。

## App 配對帶來的「自訂伺服器」

App（hoctrl `add_device_page.dart`）配對時一律送 `server`（預設 `mqttgo.io`），韌體一律設 `useCustomServer`。
判斷自訂伺服器一律用 `customServerActive()`（排除公共主機），不要直接看 `useCustomServer`。

## TLS

- 只內建 ISRG Root X1。2026-12-12 用電腦端 OpenSSL 只載 X1 驗過 broker.hoban.tw:8883
  （葉憑證 issuer 是 YE2，伺服器送出的鏈一路交叉簽到 X1）。**不要釘中繼或葉憑證**，約 60 天換一次。
- 時間不對就驗不過效期 → NTP 對時前一律不試 TLS（`isTimeReady()`）。
- 逾時三個 setter 的單位不同：`setConnectionTimeout` 毫秒、`setHandshakeTimeout` **秒**、
  PubSubClient `setSocketTimeout` 秒。改之前回 core 原始碼確認寫到哪個變數
  （見 `claim-what-it-does-not-block.md` A-16）。DNS 不受任何一個管。
- 每次連線前 `prepareMqttClient()` 會把兩個 client 都 `stop()`；TLS 失敗後也要呼叫一次，
  否則那 40 KB 會留到下一次連線才放。

## 它擋不住什麼

- 回到自架的探測只驗 TCP 8883 通不通，TLS 或帳號失敗時會多掉線一輪（約 10～30 秒）
- 連在自架共用帳號時每 10 分鐘斷線重試專屬帳號，被退役的設備會一直這樣短暫重連
- 自訂伺服器 port 8883 只信任 ISRG Root X1，其他 CA 的憑證會握手失敗後往下試預設清單

## hoMaster1（1.1.0 起）只用共用帳號

- master 要代發 `hoban/<slaveId>/status`、代訂 `hoban/<slaveId>/control`。專屬帳號的 ACL 只放行自己的主題，
  代發會被 broker 靜默丟棄，所以一律用共用帳號 `device`，不要改成專屬帳號。
- slave 30 秒沒收到心跳就放開繼電器，所以 master 的逾時比 hoRelay2 短，而且 DNS 要先單獨解析、補一次心跳再連線。
- `NetworkClientSecure` 的 `setConnectionTimeout()` 同時決定之後 `write()` 卡住多久，不設就是 30 秒。
- 不要在 `mqttCallback()` 裡直接做 TLS 連線（loopTask 堆疊只有 8 KB），斷線後交給 `loop()` 重連。
