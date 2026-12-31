# AGENTS.md

This file provides guidance to AI coding agents (Claude Code, Codex) when working with code in this repository.

## 專案概述

齁控 Arduino 韌體專案，用於 ESP32 系列開發板的動物管制遠端繼電器控制系統。支援藍牙配對、WiFi 連線、MQTT 通訊和 OTA 韌體更新。

## 硬體型號

專案包含以下硬體型號：

### hoRelay1
- **開發板**: uPesy ESP32 WROOM DevKit (Type-C)
- **硬體**: 1 路光耦隔離繼電器驅動模塊
- **GPIO 定義**:
  - BOOT 按鈕: GPIO 0
  - 第二按鈕: GPIO 14
  - 繼電器: GPIO 13
  - 內建 LED: GPIO 2

### hoRelay2
- **開發板**: ESP32-C3 Dev Module
- **特色**: 無聲繼電器
- **GPIO 定義**:
  - BOOT 按鈕: GPIO 9
  - RESET 按鈕: GPIO 1（**同時是電池電量的 ADC 輸入**，見下方「電量檢測」與 `.claude/rules/gpio1-adc-button-shared.md`）
  - 板載 LED: GPIO 3
  - 面板 LED: GPIO 0
  - 繼電器按鈕: GPIO 4 與 GPIO 7（兩支同時驅動，單一韌體通吃兩版板子）
    - PCB 絲印 341305A_P25_250814 → 實際接 GPIO 7；341305A_Y176_250318 → 實際接 GPIO 4
    - 兩支腳都在 `setup()` 第一行由 `initRelayPins()` 拉低，避免未初始化的腳浮空導致 MOS 誤導通、繼電器恆閉燒毀設備
- **開發板設定**:
  - USB CDC On Boot: Enabled
  - CPU Frequency: 160MHz (WiFi)
  - Flash Size: 4MB (32Mb)
  - Partition Scheme: Custom (使用 partitions.csv)
  - Upload Speed: 921600
  - Flash Mode: DIO

### hoBattery1
- **開發板**: ESP32-C3 SuperMini
- **用途**: 2S 鋰電電量偵測，深度睡眠每 10 分鐘回報一次（不是繼電器）
- **GPIO 定義**:
  - 電池 ADC: GPIO 3（與 hoRelay2 相同的 5 倍分壓模組 S 腳，S 對地 100nF；+ 腳不接）
  - 板載 LED: GPIO 8（低電位亮）
- **供電**: 電池經低 Iq 降壓到 3.3V 接 3V3 腳，**不可接 5V 腳**（板上 LDO 輸入上限約 6V）
- **沒有 BLE、沒有 EEPROM**：WiFi 寫死在 `ho_battery1/config.h`
- **指令必須 retained 發送**：設備大部分時間在睡，非 retained 指令收不到
- 規格：`docs/superpowers/specs/2026-09-27-hobattery1-design.md`

## 核心功能架構

### 1. 藍牙 (BLE) 配對

- **Service UUID**: `4fafc201-1fb5-459e-8fcc-c5c9c331914b`
- **Characteristic UUID**: `beb5483e-36e1-4688-b7f5-ea07361b26a8`
- **用途**: 初次配置 WiFi 設定
- **JSON 格式**:
```json
{
  "wifi": {
    "ssid": "WiFi名稱",
    "password": "WiFi密碼"
  },
  "mqtt": {
    "server": "自訂伺服器",
    "port": 1883,
    "username": "帳號（選用）",
    "password": "密碼（選用）"
  }
}
```

### 2. WiFi 管理

- **配置儲存**: EEPROM (前 64 bytes)
  - SSID: 0-31 bytes
  - Password: 32-63 bytes
  - MQTT 設定: 64+ bytes (hoRelay2)

- **AP 模式**: 當 WiFi 未連線時自動啟動
  - 提供 Web 介面進行設定
  - 同時啟動 BLE 配對模式
  - ⚠ **這一條只適用 hoRelay1。hoRelay2 沒有 AP 模式**（連 `WebServer.h` 都沒 include）：
    它的 `bleConfigMode` 只在 `setup()` 讀到「EEPROM 沒存 SSID」時才設為 true，
    `loop()` 裡沒有任何 fallback。SSID 被改掉或 AP 永久消失時，唯一的復原手段是實體長按 5 秒。
    詳見 `.claude/rules/wifi-mqtt-reconnect-antipatterns.md` 的「已知未處理」

### 3. MQTT 通訊架構

#### 多伺服器策略

hoRelay2（1.13.0 起）的預設清單 + 自訂伺服器：

1. **broker.hoban.tw:8883**（自架，TLS，每台專屬帳密；被拒改共用帳號 `device`）
2. **mqttgo.io:1883**（台灣 MQTT Go，明文）
3. **broker.emqx.io:1883**（EMQX 公共，明文）

- 專屬帳號＝device id，密碼由韌體用 `secrets.h` 的秘密值以 HMAC 推導；`secrets.h` 不進版控，
  **含秘密值的 .bin 只准上傳到 HoLuCam 後台 `/cfw/`**（`publish.py` 會擋 GitHub／Firebase）。細節見 `ho_relay2/readme.md`「MQTT broker 與帳號」
  與 `.claude/rules/mqtt-selfhosted-tls.md`
- 自架 broker 的 ACL：只能寫 `hoban/<自己的 id>/status` 與 `hoban/<自己的 id>/mifi`、讀 `hoban/<自己的 id>/control`，
  沒權限的發佈會被**靜默丟棄**；LWT 也必須設在自己的 status 主題
- 1.12.x 以前（與 hoRelay1／hoRelay3）仍是舊清單，只連公共 broker；
  `mqtt.eclipseprojects.io`、`broker.hivemq.com` 已從 hoRelay2 移除（一個不回應、一個握手約 9 秒）

#### 智慧連線機制

hoRelay2（`smartConnectStep()`，每次只試一次連線，間隔 10 秒）：

1. **優先順序**：自訂伺服器（如有設定，且不是公共 broker 主機；App 配對預設帶 mqttgo.io，不算）→ 自架 broker（專屬 → 共用）→ 公共 broker 依序
2. 自架 broker 要「有秘密值、NTP 已對時、free heap ≥ 60 KB」才試，不合格零成本跳過
3. 連在公共 broker 或自架共用帳號時，每 10 分鐘試著回到「自架＋專屬」

#### MQTT 主題架構

```
狀態發布: hoban/{device_id}/status
控制訂閱: hoban/{device_id}/control
```

#### 控制指令

| 指令 | 功能 |
|------|------|
| `status` | 請求設備狀態回報 |
| `ON` | 觸發繼電器動作（脈衝 1 秒） |
| `LOCATE` | 面板燈閃爍 7 秒定位，不動繼電器；沒有專用回覆（hoRelay2 1.14.0 起，用 `retain=false` 送） |
| `reset` | 重置設備配置 |
| `update:{JSON}` | 韌體更新 |
| `ON@<unix 毫秒>`、`update@<unix 毫秒>:{JSON}` | 同上，但超過 3 秒才送到就不執行並回報 `command_expired`（hoRelay2 1.15.0 起；狀態帶 `cmd_ts: true` 才可以送，舊韌體不認得） |

#### 狀態回報

- **頻率**: 每 15 秒
- **格式**: JSON
- **內容**:
  - `device_id`: 設備識別碼
  - `status`: online/offline/updating
  - `firmware_version`: 韌體版本
  - `wifi`: WiFi 資訊（SSID, IP, RSSI）
  - `mqtt`: MQTT 連線資訊
  - `device`: 設備資訊（`relay`；hoRelay2 1.13.0 起有 `free_heap`）
  - `server`: 實際連上的 broker
  - `cred`: hoRelay2 1.13.0 起，`own`（自架＋專屬）／`shared`（自架＋共用）／`public`（公共或自訂），**App 端要容忍缺席**
  - `cmd_ts`: hoRelay2 1.15.0 起為 true，表示認得帶時間的指令
  - `battery`: 電量（hoRelay2 且焊了分壓模組才有，**App 端必須容忍這個物件缺席**）
    - `mv`: 電池電壓（毫伏）
    - `percent`: 電量百分比，走 2S 鋰電放電曲線查表，非線性換算
    - `valid`: 讀值是否有效；還沒量到第一筆時為 false
  - `mifi_id`: 透過哪台隨身 WiFi 上網（如 `HOBAN-MIFI-F8160CB4BC5F`），hoRelay2 讀得到分享器電量才有，
    **App 端必須容忍缺席**。分享器資料不在這裡，見下方「隨身 WiFi（分享器）」

#### 隨身 WiFi（分享器）是獨立設備（hoRelay2 1.11.1 起，ID 格式與版本欄位 1.11.3 起）

控制器連著 ASR 方案、reqproc 方案（M603SX，1.12.0 起）或 hbapi 方案（HB5410I，不用登入）MiFi（對 WiFi 閘道讀管理頁，帳密 admin/admin）時，代分享器發布狀態：

- **Topic**: `hoban/HOBAN-MIFI-{BSSID 大寫去冒號}/status`，例如 `hoban/HOBAN-MIFI-F8160CB4BC5F/status`（ID 全部大寫）
- **約 60 秒一則、不是 retained**：沒有 LWT，retained 會讓離線很久的電量看起來像即時資料。
  收到就代表剛剛有控制器讀到；幾分鐘沒收到就視為離線
- **欄位**: `device_id`、`model`（`"MiFi"`）、`version`（分享器自己的韌體）、`status`、`ssid`、`ip`（分享器 IP）、`mac`、
  `battery{bat, level, percent, power_in, charge}`、`valid`、`age`、`via`（代為回報的控制器 ID）、`via_version`（該控制器韌體）、
  `rssi`（該控制器收到的訊號）
  - `bat`: 0 無電池／1 有
  - `level`: 分享器原始字串，依機種是分段（JZ10_ZHONGXING：`">20"`）、數字（MF808_HP：`"70"`）或格數（M603SX：`"3/4"`）
  - `percent`: 整數 0～100，**訂閱端要容忍缺席**。`level` 是純數字時照抄；M603SX 是格數 × 25 的概略值；分段值不帶
  - `power_in`: 原樣轉發 `Battery_charging`，各機種定義不同（MF808_HP 出現規格外的 3），**不要拿來判斷充電**
  - `charge`: 0 未充電／1 充電中／2 已充滿（判斷充電狀態看這個）
  - `bat` 為 0（沒有電池）時 `battery` 只有 `bat`，其他欄位都不帶
- `cell`（目前只有 hbapi 機種有，**訂閱端要容忍缺席**）：`mode`（如 `"LTE"`、`"No Service"`）、`operator`（電信業者）、`signal`（訊號格數）、`sim`（1 = 正常）、`internet`（1 = 已連網）
  - `valid`: 連續讀取失敗 3 次轉 false；`age`: 距上次讀到的秒數
- 同一台分享器下有多台控制器時，每台都會發到同一個 topic
- **hoRelay2 1.13.0 起，用專屬帳號連自架 broker（cred=own）時改發 `hoban/<控制器 id>/mifi`**（payload 相同；ACL 不准寫別的 id），其他照舊
- 流程、陷阱與限制見 `ho_relay2/readme.md` 1.10.x～1.11.1 與 `.claude/rules/mifi-asr-login-quirks.md`

### 4. OTA 韌體更新

- **觸發方式**: MQTT 指令或 Web 介面
- **更新指令格式**（MQTT 主題 `hoban/{device_id}/control`，內容為 `update:` 加上這段 JSON）:
```json
{
  "version": "<新版本號>",
  "url": "https://example.com/firmware.bin",
  "md5": "<韌體 .bin 的 MD5，32 個十六進位字元>"
}
```
- **`md5` 是必填**：設備下載走 `setInsecure()` 不驗 TLS 憑證，而 `Update.end()`
  在沒設定 MD5 時只認映像檔開頭的 `0xE9`，內容壞掉照樣會被接受並切換啟動分區 →
  設備開不起來。而繼電器板的 MOS gate 沒有下拉電阻，開不起來等同**繼電器恆閉合**。
  韌體收不到合法 MD5 會直接拒絕並回報 `update_rejected_no_md5`。
- **更新過程**: LED 快速閃爍（200ms 間隔）
- **更新狀態**: 透過 MQTT 發布更新進度

### 5. LED 狀態指示

hoRelay2 的實際行為（`blinkLED()`）：

| 狀態 | 判斷條件 | LED 行為 |
|------|----------|----------|
| BLE 配對模式（含長按清除設定後） | `bleConfigMode` | 快閃 200ms（`PAIRING_BLINK`），**不熄燈** |
| WiFi 未連接 | `WiFi.status() != WL_CONNECTED` | 快閃 300ms（`QUICK_BLINK`），30 秒後熄燈省電 |
| WiFi 已連、MQTT 未連 | — | 一長二短 |
| WiFi 與 MQTT 都已連上 | — | 熄燈 |
| 定位中（收到 `LOCATE`） | `panelLocateActive`，且 WiFi 與 MQTT 都已連上 | 只有面板燈每 250ms 切換亮滅，7 秒後熄燈 |
| 長按重置確認中 | `isBlinking`（在 `loop()` 直接控腳，繞過 `blinkLED()`） | 閃爍 250ms（`BLINK_INTERVAL`），確認後長亮 0.7 秒 |

配對模式 200ms 與 WiFi 未連接 300ms 刻意取不同值，肉眼可分辨兩種狀態。

hoRelay2 的 `isUpdating` **不會**影響 LED（韌體更新中沿用當下的連線狀態閃法）；
「韌體更新中 200ms 快閃」是 hoRelay1 的行為。

### 6. Web 管理介面

- **啟動條件**: AP 模式或已連接 WiFi
- **網址**: 設備 IP (預設 192.168.4.1 於 AP 模式)
- **功能**:
  - 顯示設備資訊（Device ID、韌體版本）
  - 顯示網路狀態（SSID、IP）
  - 顯示 MQTT 狀態（伺服器、主題、連線狀態）
  - WiFi 設定
  - WiFi 設定清除
  - 繼電器控制（開門按鈕）
- **UI**: Bootstrap 5.3.3

## 開發環境設定

### Arduino IDE 設定

1. **安裝 ESP32 開發板支援**:
   - 在偏好設定中新增 Board Manager URL
   - 安裝 ESP32 by Espressif Systems

2. **必要函式庫**:
   - `WiFi.h` (內建)
   - `WebServer.h` (ESP32 WROOM) / 無需 (ESP32-C3)
   - `EEPROM.h` (內建)
   - `PubSubClient` (MQTT)
   - `BLEDevice.h` (內建)
   - `ArduinoJson` (第三方)
   - `Update.h` (內建)
   - `HTTPClient.h` (內建)
   - `WiFiClientSecure.h` (內建)

### 編譯與上傳

```bash
# 使用 Arduino IDE 或 Arduino CLI

# 選擇正確的開發板
# hoRelay1: ESP32 Dev Module
# hoRelay2: ESP32C3 Dev Module

# 設定上傳速度: 921600 (hoRelay2) / 115200 (hoRelay1)

# 編譯（有進度條，已內建完整 FQBN；arduino-cli 本身沒有進度條）
tools/compile_progress.sh ho_relay2
# 原始指令：
# arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,CPUFreq=160,FlashMode=dio,FlashSize=4M,PartitionScheme=custom,UploadSpeed=921600" ho_relay2
arduino-cli upload -v -p COM3 --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,CPUFreq=160,FlashMode=dio,FlashSize=4M,PartitionScheme=custom,UploadSpeed=921600" ho_relay2
```

### 燒錄（建議用 flash.ps1）

```powershell
.\flash.ps1 -Model 2 -Upload                  # 編譯並燒錄 hoRelay2：自動偵測 COM 埠、顯示寫入進度、燒完自動硬重置，最後列出韌體版本與設備編號
.\flash.ps1 -Model 2 -Upload -SkipCompile     # 沿用上次編譯結果直接燒（量產多張板）
.\flash.ps1 -Upload -Port COM9                # 手動指定埠
```

手動用 arduino-cli 燒錄時要加 `-v` 才看得到進度，埠號先用 `arduino-cli board list` 查（COM 埠每次插拔可能變）：

```bash
arduino-cli upload -v -p COM3 --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,CPUFreq=160,FlashMode=dio,FlashSize=4M,PartitionScheme=custom,UploadSpeed=921600" ho_relay2
```

### hoRelay2 特殊設定

由於使用自訂分區表，需要在 Arduino IDE 中：
1. 將 `partitions.csv` 放在專案目錄
2. 選擇 "Custom" Partition Scheme
3. 或在 `arduino-cli` 中指定分區表

## 設備 ID 生成

設備 ID 格式: `hoban-{MAC_ADDRESS}`

範例: `hoban-a0b1c2d3e4f5`

使用 ESP32 的 eFuse MAC 地址生成唯一識別碼。

## 重要注意事項

### 變數命名慣例
- 結果變數使用 `res` 而非 `result`

### MQTT 認證
- **公共 broker**: 無帳密
- **自架 broker（hoRelay2）**: 帳號＝device id、密碼由 `secrets.h` 秘密值推導；共用帳號密碼也在 `secrets.h`
- **自訂伺服器**: 透過 BLE 或 Web 介面配置，儲存在 EEPROM（hoRelay2 1.13.0 起帳密各 64 bytes，位址表見 `ho_relay2/readme.md`）

### 記憶體管理
- 使用 `StaticJsonDocument` 而非 `DynamicJsonDocument` 以避免記憶體碎片
- JSON 文件大小通常設為 200 bytes

### 長按重置功能

hoRelay2（BOOT GPIO 9 或 RESET GPIO 1 任一顆，總共按住 5 秒）：
- 按住滿 3 秒（`LONG_PRESS_TIME`）→ LED 以 250ms 週期閃爍（`BLINK_INTERVAL`）
- 閃爍期間**持續按住**再 2 秒（`BLINK_CONFIRM_TIME`）→ LED 長亮 0.7 秒（`CONFIRM_SOLID_TIME`）→ 清除 EEPROM 並重啟
- 中途放開即取消，計時歸零
- WiFi 連線等待期間共用 `waitForResetConfirm()`，行為與正常運作時一致
  （1.7.0 之前另有 `interruptibleDelay()` 也共用它，該函式已隨 WiFi 重連重寫一併移除）

hoRelay1 / hoRelay3 仍為舊行為（長按 3 秒 → 閃爍 3 秒 → 確認重置）。

hoRelay2 另有**開機按鈕自檢**（`checkStuckButtons()`）：開機取樣 500ms，整段都是 LOW 的腳
判定為短路／未接，本次開機停用其重置功能。防止一顆壞按鈕造成「開機即清除設定 → 重啟 →
再清除」的無限迴圈（2026-08-14 實際發生過，RESET 按鈕 GPIO 1 內部短路）。
副作用：「按住按鈕再上電」會被擋掉，放開後重新上電即恢復。
詳見 `.claude/rules/button-pin-stuck-low.md`。

### hoRelay2 開機瞬間繼電器短暫通電（硬體限制）

上電時繼電器會短暫通電再斷掉，**這是硬體限制、韌體無法根治**，不要再嘗試用軟體解決。

- **成因**: GPIO 4/7 是 ESP32-C3 的 JTAG 腳（MTMS/MTDO），reset 後由 ROM 配置、不保證為低電位；上電到第一行使用者程式之間約 200~500ms 的空窗，韌體管不到
- **已做的緩解**: `initRelayPins()` 放在 `setup()` 第一行（早於 `Serial.begin()`），把窗口壓到只剩 ROM 空窗。**修改 `setup()` 時務必保持它在第一行**
- **根治方式**: 需硬體在 MOS gate 對地加 10kΩ 下拉電阻，下一版 layout 補上
- 詳見 `ho_relay2/readme.md` 的「已知硬體限制」章節

### Web 介面開發
- 使用 Bootstrap CDN (5.3.3)
- 所有 HTML 在程式碼中生成（避免使用 SPIFFS）
- 支援繁體中文（使用 UTF-8）

## Flutter App 整合

此韌體與 Flutter App (`hoctrl`) 配合使用：

- **BLE 配對**: App 透過 BLE 傳送 WiFi 設定
- **MQTT 控制**: App 訂閱相同的 MQTT 主題進行控制
- **多伺服器**: 韌體與 App 的 broker 清單要同步（hoRelay2 1.13.0 改清單後，App 端 `multi_mqtt_service.dart` 另案處理）
- **狀態同步**: 透過 MQTT 訊息實時同步設備狀態

## 版本號規則（強制）

**任何 `.ino` 韌體檔有修改，同一次修改就必須提升該檔的 `firmwareVersion`**，不可沿用舊版本號。

- `ho_relay2/ho_relay2.ino` → `const char* firmwareVersion`（檔案開頭附近）
- `ho_relay1/ho_relay1.ino`、`ho_relay3/ho_relay3.ino`、`ho_master1/ho_master1.ino`、`ho_battery1/ho_battery1.ino` → 同名常數
- `ho_slave1/ho_slave1.ino` → 改 `HO_SLAVE_FW_MAJOR/MINOR/PATCH` 巨集

遞增原則（語意化版本）：
- 修 bug、微調行為 → PATCH
- 新增功能、新 MQTT 指令／欄位 → MINOR
- 破壞與 App／既有設備的相容性 → MAJOR

版本號是 OTA 判斷是否需要更新、以及 App 顯示設備韌體版本的唯一依據；沒升版的韌體上傳後設備不會更新。

**本文件不記錄任何具體版本號。** 目前版本一律以各專案的 `.ino` 常數為準，
變更記錄寫在各專案的 `readme.md`。寫進這裡只會過時，然後誤導下一個人。
（`publish.py` 發佈時會自動把 `.ino` 的版本號加 1 並寫回，不需要手動改。）

## 版本發佈流程

1. 更新 `firmwareVersion` 常數（見上方「版本號規則（強制）」）
2. 更新 `readme.md` 版本記錄
3. 編譯韌體
4. 測試功能
5. 上傳 `.bin` 檔案到伺服器（供 OTA 使用）
6. 透過 MQTT 或 App 觸發更新

## 除錯技巧

- 使用 Serial Monitor (115200 baud)
- 查看 MQTT 連線狀態訊息
- 檢查 LED 閃爍模式判斷設備狀態
- 使用 MQTT 客戶端工具（如 MQTT Explorer）監聽主題
- 檢查 Web 介面的設備資訊頁面

## 常見問題

1. **WiFi 無法連線**:
   - 長按 BOOT 重置設定
   - 使用 AP 模式重新配置

2. **MQTT 無法連線**:
   - 檢查伺服器列表
   - 確認網路防火牆設定
   - 系統會自動切換伺服器

3. **BLE 無法配對**:
   - 確認 `CONFIG_BT_ENABLED` 已啟用
   - 重啟設備
   - 檢查 BLE Service UUID

4. **韌體更新失敗**:
   - 確認下載 URL 可訪問
   - 檢查記憶體空間
   - 使用正確的分區表 (hoRelay2)
