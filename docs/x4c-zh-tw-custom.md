# OrbitInk for Xteink X4 Classic (X4C) — 繁體中文建置與驗收說明

> **狀態：本機建置 / 主機測試候選版本，尚未在實機上驗證。**
> 本文件與程式碼中沒有任何內容代表「已在真實 X4C 硬體上成功執行」。所有硬體行為
> （面板、按鍵、睡眠/喚醒、SD、電量、RTC、USB）都必須依下方「實機驗收清單」由裝置
> 擁有者自行確認。

`[env:x4c_zh_tw_custom]` 是 OrbitInk（BookOrbit 書庫/同步、繁體中文 UI、SD 封面快取、
半星評分、閱讀器）移植到 **Xteink X4 Classic** 的建置環境。原有的 X3 建置
（`x3_zh_tw_custom`）、X3 SDK 釘選（`freeink-sdk` @ `566fce3`）、X3 發佈流程與 CI
**完全不變**。

## 1. 硬體與 SDK

| 項目 | X4C（本環境） | 來源 |
|---|---|---|
| MCU | ESP32-S3，16 MB flash（DIO），8 MB octal PSRAM（`dio_opi`） | freeink-sdk `docs/xteink-x4c-support.md` |
| 面板 | 800×480；SSD1677 / UC8179 / UC8279 開機自動偵測（VER 0x70 半雙工讀取） | 同上；`freeink::applyXteinkDisplayController()` |
| 按鍵 | 8 個 GPIO 低電位按鍵：側鍵 上=GPIO0 / 下=GPIO7，電源=GPIO3，底部 左5 / 右2 / 確認8 / 返回9 | `XTEINK_X4_CLASSIC` profile |
| 觸控 / 前光 | **無 / 無** | 編譯期 `static_assert`（`src/platform/X4cBoardContract.cpp`） |
| 電量 | CW2017 @0x63（SDA39/SCL38），GPIO21 STAT（高電位=充電中） | 同上 |
| RTC | BM8563（PCF8563 相容）@0x51 | 同上 |
| SD | 原生 SDMMC 1-bit：CLK41 CMD42 D0=40；GPIO6 低電位供電 | 同上 |
| 電源軌 | GPIO1 主周邊/面板電源，開機拉高、深度睡眠期間保持高（`gpio_hold_en`） | 同上；CrossPoint 2.0.0 #3215 |
| USB | 原生 USB Serial/JTAG（`ARDUINO_USB_MODE=1`、CDC on boot）；**不啟用 USB MSC** | |

X4C 使用**第二個釘選子模組** `freeink-sdk-x4c` @
`5e94fe7480f019c89fbf691aef87523eb1b46704`（即 CrossPoint 2.0.0 使用的 freeink-sdk
版本），只有 X4C 環境連結它。X3 只連結原本的 `freeink-sdk`。

```bash
git submodule update --init freeink-sdk freeink-sdk-x4c
```

### X4C 專屬程式路徑（皆以 `ORBITINK_TARGET_X4C` 編譯期隔離）

- `HalGPIO::deviceIsX3()` 在 X4C 是 `constexpr false`：X3 的 BQ27220 電量計讀寫、
  低電量保護、容量載入器、計時器喚醒全部被編譯器移除；X3 的 C3 eFuse 修補
  （`skip_efuse_blk_check.c`）不連結；C3 的 GPIO13 斷電路徑不編譯。
- USB 是否接上：由 CW2017 / GPIO21 推斷（唯讀）。USB 供電冷開機**不會**立刻回到睡眠，
  以免燒錄後或重新插線後陷入開機迴圈（同 CrossPoint 2.0.0）。
- 復原模式按鍵：X4C 的「上」鍵是 GPIO0（ESP32-S3 開機 strap，按住會進 ROM 下載模式），
  所以 X4C 改用 **「下」側鍵 + 電源鍵** 進入 SD 韌體更新畫面；X3 仍是「上 + 電源」。
- 深度睡眠前：卸載 SDMMC 卡並讓匯流排浮接（避免反向供電），GPIO6 關閉、GPIO1 保持。
- 當機報告（Xtensa）：記錄 PC / EXCCAUSE / EXCVADDR / A0 / SP、`Backtrace: PC:SP …`
  （可直接給 `idf.py monitor` / `addr2line` 解碼）與原始堆疊；flash core dump 摘要也改用
  Xtensa 暫存器名稱。X3 的 RISC-V 報告格式逐字不變。
- BookOrbit 原始縮圖（400×600，常為 progressive JPEG、超過 96 KiB）：X3 與 X4C 允許
  最多 256 KiB；合併的 C3 X4 建置維持 96 KiB。
- PSRAM：S3 預建 Arduino 函式庫已啟用 `CONFIG_SPIRAM_USE_MALLOC`，超過 4 KiB 的配置
  （字型 arena、封面解碼緩衝）優先放在 PSRAM，PSRAM 不存在或用盡時自動退回內部 RAM
  （`CONFIG_SPIRAM_IGNORE_NOTFOUND=1`）。字型快取的容量門檻沿用原值、以內部 RAM 計算，
  屬保守設定；開機紀錄會印出 `PSRAM: present/ABSENT`。

## 2. 分割區：X4C 原廠配置與通用配置不同

| 分割區 | X4C 原廠（`partitions_x4c.csv`） | 通用 CrossPoint / X3（`partitions.csv`） |
|---|---|---|
| app0 | 0x10000，0x7E0000 | 0x10000，0x640000 |
| app1 | **0x7F0000**，0x7E0000 | **0x650000**，0x640000 |
| spiffs | 0xFD0000，0x14000 | 0xC90000，0x360000 |
| coredump | 0xFE4000，0x1C000 | 0xFF0000，0x10000 |

- 本韌體**只交付 app 映像（app-only）**：不含 bootloader、不含分割區表，也沒有任何
  程式路徑會寫入分割區表或 bootloader。
- SD / 網頁 / OTA 更新一律寫入裝置**執行中**分割區表回報的下一個 OTA 槽
  （`esp_ota_get_next_update_partition()`）與 `otadata`，大小上限即該槽大小；
  程式中沒有寫死任何偏移量（由 `scripts/test_release_x4c_target.py` 檢查）。
- 打包腳本把映像上限定為 **0x640000**，讓同一個 `firmware.bin` 在原廠配置
  （0x7E0000 槽）與曾用 USB 刷入通用 CrossPoint 配置（0x640000 槽）的裝置上都放得下。
  目前映像約 5.8 MB（約上限的 88%）。
- `partitions_x4c.csv` 只用來描述建置目標（連結期大小上限）。

## 3. 建置

```bash
# 主機需要 PlatformIO 6.1.x；第一次會下載 Xtensa 工具鏈與 S3 預建函式庫
pio run -e x4c_zh_tw_custom
# 原本的 X3 建置不受影響
pio run -e x3_zh_tw_custom
```

本環境刻意**不**使用 `extends = base`：pioarduino 只要環境「有」`custom_sdkconfig`
（繼承或空值都算）就會重建整個 Arduino 核心；X4C 直接使用預建 S3 函式庫（已含
`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=1` 與 SPIRAM）。若中斷的建置留下
`.dummy CMakeLists.txt sdkconfig.* managed_components dependencies.lock`，請刪除後重建。

## 4. 可重現的本機打包與驗證（不簽章、不上傳）

```bash
git status            # 必須乾淨；release 會拒絕 dirty 樹
python3 scripts/release_x4c_zh_tw.py --pio "$(command -v pio)" --reproduce
```

輸出：`dist/x4c/orbitink-x4c-zh-tw-v<版本>-<短 SHA>.tar.gz`（只含 `firmware.bin` 與
`CHECKSUMS.sha256`）與 `dist/x4c/last-release.json`。腳本會失敗即停（fail closed）地檢查：

1. 工作樹、兩個子模組皆乾淨，`freeink-sdk-x4c` 正是 `5e94fe7`，建置期間 HEAD / 設定不變；
2. 映像的 ESP app descriptor 等於建置起點 HEAD 的 `git describe`（不可為 `-dirty`），
   且映像內**恰好一個** `CrossFade-HEAD:<完整 HEAD>`；
3. ESP32-S3 chip_id（0x0009）、大小 ≤ 0x640000、恰好一個簽章身分
   `CrossFade-OTA/<orbitink-x4c|orbitink-x4c-nightly>/x4c-zh-TW/build=N`、
   **恰好一個**板卡標記 `CROSSPOINT-BOARD-V1:x4c;`、不含任何 X3 身分；
4. ELF：一個強符號 `esp_app_desc`、沒有 C3 eFuse 修補、Xtensa 當機擷取已連結；
5. `--reproduce`：清除後再建一次，`firmware.bin` 必須逐位元組相同。

真實映像交叉測試（用正式的 C++ 驗證器，X4C 預設值）：

```bash
python3 scripts/check_x4c_images.py \
  --test-bin <host-build>/firmware_update/FirmwareUpdateX4cTest \
  --x4c .pio/build/x4c_zh_tw_custom/firmware.bin \
  --upstream <CrossPoint 2.0.0 x4c firmware.bin> --x3 <X3 firmware.bin>
```

會接受：本映像（各種分塊、標記被切開的每個位置）、上游 CrossPoint 2.0.0 X4C 映像；
會拒絕：X3 映像（BAD_CHIP）、同為 S3 但標記為其他板卡或沒有標記的重新封裝映像
（BAD_BOARD）、截斷或損毀映像。

## 5. 更新通道與跨裝置保護

| 項目 | X3 | X4C |
|---|---|---|
| 簽章 target | `x3-zh-TW` | `x4c-zh-TW` |
| stable 通道 | `bookorbit-x3` | `orbitink-x4c` |
| nightly 通道 | `orbitink-x3-nightly` | `orbitink-x4c-nightly` |
| stable manifest | `…/BookOrbit-X3/releases/latest/download/manifest.json` | `…/OrbitInk/releases/download/x4c-stable/manifest.json`（**提議，尚未發佈**） |
| nightly manifest | `…/OrbitInk/releases/download/nightly/manifest.json` | `…/OrbitInk/releases/download/x4c-nightly/manifest.json`（**提議，尚未發佈**） |
| 韌體 URL 前綴 | `…/BookOrbit-X3/releases/download/` | `…/OrbitInk/releases/download/` |
| 公鑰 | 既有 `OtaPublicKey.h` | 同一把既有公鑰 |
| chip_id | 0x0005（ESP32-C3） | 0x0009（ESP32-S3） |
| 板卡標記 | 無（維持原本只比對 chip） | 必須恰好為 `x4c` |

- 簽章格式（`crossfade-ota-v1`）、驗章、build 遞增規則、通道切換確認、回滾/復原流程
  **都未放寬**。X4C 只在既有檢查之上**增加**板卡標記檢查。
- 兩個自訂建置都把預期 chip 固定為編譯期 `CONFIG_IDF_FIRMWARE_CHIP_ID`：讀取執行中映像
  標頭失敗時，**不會**退化成「任何 chip」，因此不會讓另一種架構（C3↔S3）的映像通過。
- SD 更新、網頁上傳、OTA 下載、套用前的重新檢查全部共用同一個串流驗證器，因此都會拒絕：
  X3 映像、其他 S3 板卡（X4 Pro、Sticky…）映像、沒有板卡標記的映像，以及
  target/通道不是 X4C 的 manifest（即使簽章有效）。
- 簽署（parent 擁有）：
  `scripts/make_ota_manifest.py sign --firmware firmware.bin --key <金鑰> --tag orbitink-x4c-b<N> --out manifest.json`
  ——target、通道、build、版本皆從映像讀出；X4C 映像必須是 S3、帶 `x4c` 標記，
  且 URL 只能在 `SemonCat/OrbitInk` 之下。本工作**沒有**使用任何真實金鑰，也**沒有**發佈任何 feed。

## 6. ⚠️ USB 鎖定裝置警告

部分從第三方通路（例如 AliExpress）購買的 Xteink 裝置**出廠即鎖定 USB 燒錄**。
在 USB 鎖定的裝置上刷入任何其他韌體，可能**永久變磚**，或**永遠卡在該韌體且無法復原**；
一旦 USB 燒錄重新被鎖，唯一回頭的路就是 OTA，而若該韌體的 OTA 無法使用就沒有退路。
（內容依 CrossPoint 2.0.0 README「USB-locked devices」整理。）

- 本專案**不提供、也不實作**任何解鎖、繞過鎖定、寫 eFuse 或修改 bootloader 的功能。
- 不確定是否鎖定時，請先參考上游 CrossPoint 的說明並自行判斷；風險由裝置擁有者承擔。
- 本韌體只交付 app 映像；裝置上執行的 bootloader 是否支援回滾，必須在實機確認，
  不能假設。

## 7. 實機驗收清單（裝置擁有者執行；目前全部「未驗證」）

請保留序列埠紀錄（USB Serial/JTAG，115200）。

1. 開機紀錄：`Hardware detect: X4C`、`PSRAM: present …`、面板偵測行
   （`[XTDET] X4C: VER probe id=.. -> UC8179/UC8279` 或保留 SSD1677）。
2. 畫面：全刷 / 快刷 / 灰階正常、方向正確、沒有殘影異常。
3. 8 個按鍵：側鍵翻頁上/下、底部左/右/確認/返回、電源短按/長按。
4. 睡眠/喚醒：電源鍵喚醒；**拔除 USB 後**睡眠再喚醒仍正常（GPIO1 保持）；睡眠電流若可量測請記錄。
5. SD：開機掛載、讀書、寫入進度、睡眠後重新掛載；含中文長檔名。
6. 電量：百分比合理、充電時 USB 狀態與充電圖示正確。
7. RTC：設定時間後經睡眠與重新開機仍保持。
8. 繁體中文 UI 與字型移轉、BookOrbit 設定/書庫/同步、SD 封面快取、半星評分、閱讀與進度。
9. 更新安全：SD 放入 X3 映像與其他板卡映像，皆應被拒絕（「無效的韌體」）；
   放入本映像應可進入確認畫面（可取消）。
10. 復原模式：「下」側鍵 + 電源鍵進入 SD 韌體更新畫面。
11. 當機報告：如遇當機，SD 上 `/crash_report.txt` 應含 EXCCAUSE、PC 與 Backtrace。

## 8. 已知限制 / 殘餘風險

- 尚未在任何真實 X4C 上執行；面板方向、GPIO4 用途、STAT 極性在 SDK 文件中仍標示為待確認。
- X3 專用的低電量保護（BQ27220）不適用於 X4C；X4C 目前沒有對應的低電量強制睡眠，
  僅顯示電量。CW2017 的 80 位元組電池參數由 SDK 在不一致時寫入（SDK 的正常行為）。
- 讀取式閒置省電（ActivityManager 的 X3 快速輪詢）只在 X3 啟用。
- `x4c-stable` / `x4c-nightly` 端點與 CI 尚未建立；CI 仍只建置 X3。

## 9. 來源與授權

- 參考上游 CrossPoint 2.0.0（commit `42d58daaabcf469a2e5e1ba871714fb9dcf51d29`，MIT）：
  `[env:x4c]` 設定、`FirmwareBoardTag` 板卡標記方案、`setup()` 中的面板偵測順序、
  深度睡眠的 GPIO1 保持（#3215）、USB 供電開機不睡眠、X4C 復原鍵改用「下」鍵、
  睡眠前 SD `shutdown()`、USB 鎖定警告內容。
- Free-Ink/freeink-sdk `5e94fe7`（MIT）：X4C 板卡 profile、面板偵測、驅動程式與文件。
- 詳見根目錄 `NOTICE`。
