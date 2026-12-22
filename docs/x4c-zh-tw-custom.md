# OrbitInk for Xteink X4 Classic (X4C) — 繁體中文建置與驗收說明

> **狀態：本機建置 / 主機測試候選版本，尚未在實機上驗證。**
> 本文件與程式碼中沒有任何內容代表「已在真實 X4C 硬體上成功執行」。所有硬體行為
> （面板、按鍵、睡眠/喚醒、SD、電量、RTC、USB）都必須依下方「實機驗收清單」由裝置
> 擁有者自行確認。

`[env:x4c_zh_tw_custom]` 是 OrbitInk（BookOrbit 書庫/同步、繁體中文 UI、SD 封面快取、
半星評分、閱讀器）移植到 **Xteink X4 Classic** 的建置環境。

**對 X3 的影響（並非「完全不變」）**：X3 的 PlatformIO 環境設定、SDK 釘選
（`freeink-sdk` @ `566fce3`）、簽章身分、通道與網址、開機分類與 OTA 確認時機都沒有改變；
但共用程式碼有以下會進入 X3 映像的變更：

- 映像驗證：讀取執行中映像標頭失敗時改用編譯期 chip（ESP32-C3），不再略過 chip 檢查；
  加入（X3 不啟用的）板卡標記掃描程式碼。
- 當機報告：`Trap` 結構多一個架構欄位，報告只採用與本建置架構相符的紀錄；RISC-V 輸出格式不變。
- OTA 政策：已知通道由參數傳入（X3 仍為 `bookorbit-x3` / `orbitink-x3-nightly`，行為相同）。
- 結果：X3 映像 Flash 由基準 52a3695 的 5,902,225 B 增為 5,905,069 B（**+2,844 B**），RAM 不變
  （51,420 B），仍為 0x640000 槽的 90.1%。
- 工具：`.gitmodules` 多一個子模組（X3 的原始碼封存內容因此不同）；`release_x3_zh_tw.py`
  允許 `freeink-sdk-x4c` 未初始化（見 §1），其他子模組檢查不變。

## 1. 硬體與 SDK

| 項目 | X4C（本環境） | 來源 |
|---|---|---|
| MCU | ESP32-S3，16 MB flash（DIO），8 MB octal PSRAM（`dio_opi`） | freeink-sdk `docs/xteink-x4c-support.md` |
| 面板 | 800×480；SSD1677 / UC8179 / UC8279 開機自動偵測（VER 0x70 半雙工讀取） | 同上；`freeink::applyXteinkDisplayController()` |
| 按鍵 | **7 個** GPIO 低電位按鍵（6 個導覽鍵 + 電源鍵）：側鍵 上=GPIO0 / 下=GPIO7，電源=GPIO3，底部 左5 / 右2 / 確認8 / 返回9。GPIO4 在原廠映像只是一般輸入、不是按鍵（用途待確認） | `XTEINK_X4_CLASSIC` profile |
| 觸控 / 前光 | **無 / 無** | 編譯期 `static_assert`（`src/platform/X4cBoardContract.cpp`） |
| 電量 | CW2017 @0x63（SDA39/SCL38），GPIO21 STAT（高電位=充電中） | 同上 |
| RTC | BM8563（PCF8563 相容）@0x51 | 同上 |
| SD | 原生 SDMMC 1-bit：CLK41 CMD42 D0=40；GPIO6 低電位供電 | 同上 |
| 電源軌 | GPIO1 主周邊/面板電源，開機拉高、深度睡眠期間保持高（`gpio_hold_en`） | 同上；CrossPoint 2.0.0 #3215 |
| USB | 原生 USB Serial/JTAG（`ARDUINO_USB_MODE=1`、CDC on boot）；**不啟用 USB MSC** | |

X4C 使用**第二個釘選子模組** `freeink-sdk-x4c` @
`f588436f25c226d4d9e9de53ab042d1871a885ac`（即 CrossPoint 2.1.0 使用的 freeink-sdk
版本；先前為 2.0.0 的 `5e94fe7`），只有 X4C 環境連結它。板卡腳位、分割表與電量計設定與 `5e94fe7`
相同；面板 SPI 由 10 MHz 改為 16 MHz（SDK 預設）。X3 只連結原本的 `freeink-sdk`。

```bash
git submodule update --init --recursive     # 兩個 SDK 與其內嵌子模組（lucide 圖示）
```

CI（`.github/workflows/orbitink.yml`）以 `submodules: recursive` 取出，兩個 SDK 都會初始化。
只建置 X3 時可以不初始化 `freeink-sdk-x4c`：X3 環境與 X3 發佈腳本不會讀它，
`release_x3_zh_tw.py` 只對這個子模組（含其內嵌子模組）容許「未初始化」；若已取出，
仍必須正好是記錄的 commit。需要 X4C SDK 文件的測試在它未取出時會略過。

### X4C 專屬程式路徑（皆以 `ORBITINK_TARGET_X4C` 編譯期隔離）

- `HalGPIO::deviceIsX3()` 在 X4C 是 `constexpr false`：X3 的 BQ27220 電量計讀寫、
  低電量保護、容量載入器全部被編譯器移除。計時器喚醒（閱讀進度同步模式的重試與定期同步）在 X4C 另外啟用，
  只在即時、唯讀地讀 CW2017（MODE、VERSION 與兩次電壓）都通過時才設定；計時器喚醒時 GPIO1、面板 RESET 與
SD 電源開關先以睡眠時的電位接手再解除保持（`lib/hal/X4cTimerWake.cpp`，見 `docs/reading-sync-modes.md`）；X3 的 C3 eFuse 修補
  （`skip_efuse_blk_check.c`）不連結；C3 的 GPIO13 斷電路徑不編譯。
- USB 是否接上：由 CW2017 / GPIO21 推斷（唯讀）。USB 供電冷開機**不會**立刻回到睡眠，
  以免燒錄後或重新插線後陷入開機迴圈（同 CrossPoint 2.0.0）。
- 復原模式按鍵：X4C 的「上」鍵是 GPIO0（ESP32-S3 開機 strap，按住會進 ROM 下載模式），
  所以 X4C 改用「下」側鍵（GPIO7）：電源喚醒時按住 **電源 + 下**，任何重開/冷開機時按住 **下**，連續 1 秒。
  判斷在 SD/設定/字型/診斷之前（X4C 沒有低電量保護，復原也不檢查電量），進入隔離的復原迴圈；
  槽狀態不確定時一律拒絕寫入（見 `docs/x4c-sd-recovery.md`）；X3 仍是「上 + 電源」。
- 電源鍵喚醒的按鍵判斷（`src/util/WakeChordSettle.h`）。通過按住時間檢查後，X4C 不再固定刷新按鍵 500 ms，
  改為兩次相隔至少 10 ms 的 `gpio.update()`（SDK 防彈跳 5 ms，短按即可喚醒時快取可能是舊的，兩次足以提交）。
  沒按實體返回鍵、沒按重新對應的返回鍵、也沒有防彈跳未完成時就直接判斷，否則照舊等滿 500 ms（從第一次取樣起算）。
  Safe Home 仍只認實體返回鍵，重新對應的返回只讓閱讀器喚醒改回首頁。**返回鍵要從按電源鍵起就按住**，
  快速判斷之後才按下的返回不會被看到（舊的 500 ms 有機會接住）。X3 另有三次讀取的判斷，見 `docs/x3-sleep-wake.md`。
  主機測試在 `test/x4c_recovery` 的 `WakeSettle`（確定性時鐘與 SDK 防彈跳模型），未經實機量測。
- 深度睡眠前：卸載 SDMMC 卡並讓匯流排浮接（避免反向供電），GPIO6 關閉、GPIO1 保持。
- 開機分類：X4C 的 `ESP_RST_POWERON`（例如接上 USB、滿電、充電偵測讀成「未充電」）**一律開機**，
  不再當成「按住電源鍵」而回到睡眠；真正從深度睡眠被電源鍵喚醒（EXT1/GPIO）仍要通過按住時間檢查。
  X3 的分類不變（`lib/hal/WakeupPolicy.h`，主機測試逐一比對舊邏輯）。
- OTA 確認時機：Arduino 3.3.x 的 `initArduino()` 預設會在 `setup()` **之前**就把
  PENDING_VERIFY 映像標成有效。X4C 以 C 連結的強符號 `verifyRollbackLater()` 回傳 true
  （`src/platform/X4cOtaRollback.cpp`），改由 `setup()` 結尾（非當機重開時）確認；
  打包腳本會檢查 ELF 中它是強符號。X3 維持 Arduino 預設（未改變其開機語意）。
- 當機報告（Xtensa）：記錄 PC / EXCCAUSE / EXCVADDR / A0 / SP、`Backtrace: PC:SP …`
  （可直接給 `idf.py monitor` / `addr2line` 解碼）與原始堆疊；flash core dump 摘要也改用
  Xtensa 暫存器名稱。panic 攔截只編進 X4C（Sticky 仍是原本的直通）。X3 的 RISC-V 報告格式不變。
- BookOrbit 原始縮圖（400×600，常為 progressive JPEG、超過 96 KiB）：X3 與 X4C 允許
  最多 256 KiB；合併的 C3 X4 建置維持 96 KiB。
- PSRAM：S3 預建 Arduino 函式庫已啟用 `CONFIG_SPIRAM_USE_MALLOC`，超過 4 KiB 的配置
  （字型 arena、封面解碼緩衝）優先放在 PSRAM，PSRAM 不存在或用盡時自動退回內部 RAM
  （`CONFIG_SPIRAM_IGNORE_NOTFOUND=1`）。字型快取的容量門檻沿用原值、以內部 RAM 計算，
  屬保守設定；開機紀錄會印出 `PSRAM: present/ABSENT`。
- SD `.cpfont` 的 PSRAM 用途（只在 X4C、開機偵測到 PSRAM 時啟用，`lib/EpdFont/SdFontPsram.h`）：
  每個樣式超過 4,096 個區間（最多 8,192）的字型查表只放在 PSRAM，配置失敗就不載入，不退回內部 RAM；
  KaiPixel 四個樣式與各大小共用一份 73.5 KB 的表。另有跨頁字形快取（`SdGlyphCache.h`）：
  閱讀大小 1 MiB、介面大小 192 KiB，全部合計不超過 2 MiB，且只在 PSRAM 最大可用區塊另留 2 MiB 時配置；
  連網、睡眠畫面與字典前釋放，之後重新建立。細節見 `docs/zh-tw-hq-font.md`。X3 不受影響。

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
- `partitions_x4c.csv` 只用來描述建置目標（連結期大小上限）。SDK 文件只列出各分割區的起始位址；
  spiffs（0x14000）與 coredump（0x1C000）的大小是由相鄰位址推算的。
- **不要用 USB 整片燒錄**：`pio run -e x4c_zh_tw_custom -t upload`（以及 `erase`、`erase_upload`、
  `uploadfs`、`uploadfsota`，還有內部會要求 upload 的 `pio test` / `pio debug`）會寫入 Arduino
  bootloader、`partitions_x4c.csv` 分割區表與 app，**不是** app-only。`scripts/x4c_upload_guard.py`
  會在建置前直接拒絕這些目標（GDB 也不會自動載入：`debug_load_mode = manual`）。只有已確認裝置
  **未鎖定**且能自行復原的開發者，才可設定
  `ORBITINK_X4C_ALLOW_USB_FLASH=i-accept-replacing-bootloader-and-partition-table` 自行承擔風險；
  本專案不會設定它，也從未執行過 USB 燒錄。

## 3. 建置

```bash
# 主機需要 PlatformIO 6.1.x；第一次會下載 Xtensa 工具鏈與 S3 預建函式庫
pio run -e x4c_zh_tw_custom
# 原本的 X3 建置不受影響
pio run -e x3_zh_tw_custom
```

**繁體中文字型（一般映像的前置條件，與 X3 相同）**：一般映像（自行建置的映像，以及 build 4002 與更早的每夜版）只帶繁中 UI 翻譯與預設偏好。七個 SD 字型
`/fonts/GuanKiapTsingKhai/GuanKiapTsingKhai_{14,18,20,22,24,26,28}.cpfont` 必須在開機前已放在 SD 卡上，
才會套用一次性的繁中移轉；缺少任一大小時 UI 維持英文，並在下次開機重試。本專案**不散布**這些 SD 字型檔，
請沿用 X3 既有 SD 卡上的同一組檔案（見 `docs/x3-zh-tw-custom.md`）。
另有內嵌字型版本（OrbitInk Kai），空白 SD 卡也能顯示繁中；SD 上的字型檔仍優先，
見 `docs/zh-tw-embedded-font.md`。1.4.0 穩定版與 build 4002 之後的 CI 每夜版都是內嵌版：每夜版以
`release_x4c_zh_tw.py --nightly-kai` 連結從公開 1.4.0 X3 映像取出、核對過 SHA-256 的同一份字型資料
（`scripts/orbitink_kai.py`），發布時附 `licenses/OrbitInkKai-OFL.txt` 的 OFL 授權與保留字型名稱聲明。
每夜版 4002 與更早的版本，以及不加該選項的建置，仍是不含字型、需要上述 SD 字型的一般映像。
X4C 內嵌版的閱讀字型改為 2 位元灰階覆蓋（文字反鋸齒開啟時筆畫邊緣有灰階；黑白頁面與原本 1 位元逐像素相同），
預設 20 pt、行距 1.35 倍；仍是舊預設（28 pt、反鋸齒關、標準行距、由設定檔自動選用的內嵌字型）的既有裝置
會在第一次開機時轉換一次，任何使用者自訂都保留、不再重套。UI 與 X3 不變。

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

1. 工作樹、兩個子模組皆乾淨，`freeink-sdk-x4c` 正是 `f588436`，建置期間 HEAD / 設定不變；
2. 映像的 ESP app descriptor 等於建置起點 HEAD 的 `git describe`（不可為 `-dirty`），
   且映像內**恰好一個** `CrossFade-HEAD:<完整 HEAD>`；
3. ESP32-S3 chip_id（0x0009）、大小 ≤ 0x640000、恰好一個簽章身分
   `CrossFade-OTA/<orbitink-x4c|orbitink-x4c-nightly>/x4c-zh-TW/build=N`、
   **恰好一個**板卡標記 `CROSSPOINT-BOARD-V1:x4c;`、不含任何 X3 身分；
4. ELF：一個強符號 `esp_app_desc`、沒有 C3 eFuse 修補、Xtensa 當機擷取已連結、
   `verifyRollbackLater` 為強符號（OTA 確認延到 `setup()` 結尾）；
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
| stable manifest（下一版韌體起） | `…/OrbitInk/releases/latest/download/manifest.json` | `…/OrbitInk/releases/latest/download/manifest-x4c.json`（與 X3 同一個 Latest 版本） |
| stable manifest（已安裝的 1.4.0 與更早版本） | `…/BookOrbit-X3/releases/latest/download/manifest.json` | `…/OrbitInk/releases/download/x4c-stable/manifest.json`（持續同步的相容鏡像） |
| nightly manifest（下一版韌體起） | `…/OrbitInk/releases/download/nightly/manifest.json` | `…/OrbitInk/releases/download/nightly/manifest-x4c.json` |
| nightly manifest（已安裝的 1.4.0） | 同上 | `…/OrbitInk/releases/download/x4c-nightly/manifest.json`（與 `manifest-x4c.json` 位元組相同） |
| 韌體 URL 前綴 | `…/BookOrbit-X3/releases/download/` | `…/OrbitInk/releases/download/` |
| 公鑰 | 既有 `OtaPublicKey.h` | 同一把既有公鑰 |
| chip_id | 0x0005（ESP32-C3） | 0x0009（ESP32-S3） |
| 板卡標記 | 無（維持原本只比對 chip） | 必須恰好為 `x4c` |

- 簽章格式（`crossfade-ota-v1`）、驗章、build 遞增規則、通道切換確認、回滾/復原流程
  **都未放寬**。X4C 只在既有檢查之上**增加**板卡標記檢查。
- 兩種機型共用同一個 Latest 版本，各讀自己的 manifest 檔（同 CrossPoint 2.1 的 `OtaUpdater.cpp`），
  不會改讀另一機型的檔案。Latest 上的 `firmware.bin` 只給 X3；X4C 的簽章網址仍指向自己的
  `orbitink-x4c-b<N>` 版本。發佈步驟與 `x4c-stable` 鏡像的維護方式見
  `docs/contributing/orbitink-channels.md`。

**SD / 網頁安裝與簽章 OTA 的差別**

| | SD 卡 / 網頁上傳（手動） | 線上 OTA |
|---|---|---|
| 需要簽章 manifest | **否** | **是**（既有公鑰驗 ECDSA P-256） |
| 檢查 target / 通道 / build 遞增 | 否 | 是（`x4c-zh-TW`、X4C 通道、同通道必須更新的 build） |
| 映像檢查（magic、chip、區段、checksum、SHA、**板卡標記**、大小 ≤ 執行中的下一個槽） | 是 | 是（另比對 manifest 的大小與 SHA-256） |
| 裝置上的確認畫面 | 是 | 是 |
| 寫入位置 | 執行中分割區表的下一個 OTA 槽 + `otadata` | 同左 |

因此手動安裝可以裝上**任何**通過映像檢查、且帶 `x4c` 標記的映像（包括未簽章的本機建置或上游
CrossPoint X4C 映像），這是刻意保留的復原/回到原版途徑；簽章只約束線上更新。X4 Pro 映像會把
GPIO8/9 當前光 PWM 輸出，正好是 X4C 的確認/返回鍵——板卡標記會拒絕它，請勿嘗試繞過。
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

- 本專案**不提供、也不實作**任何解鎖、繞過鎖定、寫 eFuse 或修改 bootloader 的功能，
  也不提供任何解鎖步驟。USB 燒錄目標預設被拒絕（§2）。
- 不確定是否鎖定時，請先參考上游 CrossPoint 的說明並自行判斷；風險由裝置擁有者承擔。
- 本韌體只交付 app 映像；裝置上執行的 bootloader 是否支援回滾，必須在實機確認，
  不能假設。若 bootloader 支援：新映像第一次開機若在 `setup()` 結束前當機、重開或進入睡眠，
  下一次開機會回到上一個槽；若不支援，則不會自動回復。本專案對 bootloader 行為不做任何保證。

## 7. 實機驗收清單（裝置擁有者執行；目前全部「未驗證」）

請保留序列埠紀錄（USB Serial/JTAG，115200）。

1. 開機紀錄：`Hardware detect: X4C`、`PSRAM: present …`、面板偵測行
   （`[XTDET] X4C: VER probe id=.. -> UC8179/UC8279` 或保留 SSD1677）。
2. 畫面：全刷 / 快刷 / 灰階正常、方向正確、沒有殘影異常。
3. 7 個按鍵：側鍵翻頁上/下、底部左/右/確認/返回、電源短按/長按；確認 GPIO4 不是按鍵。
4. 睡眠/喚醒：電源鍵喚醒；**拔除 USB 後**睡眠再喚醒仍正常（GPIO1 保持）；睡眠電流若可量測請記錄。
   滿電時接上 USB 冷開機（或電池重新接上）應直接開機、不會立刻睡回去。
   從按電源鍵起就按住返回 → Safe Home，按住重新對應的返回 → 回首頁而非閱讀器，不按鍵的喚醒不應再多等約半秒。
5. SD：開機掛載、讀書、寫入進度、睡眠後重新掛載；含中文長檔名。
6. 電量：百分比合理、充電時 USB 狀態與充電圖示正確。
7. RTC：設定時間後經睡眠與重新開機仍保持。
8. 繁體中文 UI 與字型移轉、BookOrbit 設定/書庫/同步、SD 封面快取、半星評分、閱讀與進度。
9. 更新安全：SD 放入 X3 映像與其他板卡映像，皆應被拒絕（「無效的韌體檔案」）；
   放入本映像應可進入確認畫面（可取消）。
10. 復原模式：電源 + 下（睡眠喚醒）或按住下（重開）1 秒進入復原畫面；逐項依 `docs/x4c-sd-recovery.md` §8。
11. 當機報告：如遇當機，SD 上 `/crash_report.txt` 應含 EXCCAUSE、PC 與 Backtrace。
12. OTA 確認：安裝後第一次開機進入首頁後，該槽不應再是 PENDING_VERIFY；若 bootloader 支援回滾，
    在第一次開機完成前斷電，下一次應回到舊版（僅在可復原的裝置上測試）。

## 8. 已知限制 / 殘餘風險

- 尚未在任何真實 X4C 上執行；面板方向、GPIO4 用途、STAT 極性在 SDK 文件中仍標示為待確認。
- X3 專用的低電量保護（BQ27220）不適用於 X4C；X4C 目前沒有對應的低電量強制睡眠，
  僅顯示電量。CW2017 的 80 位元組電池參數由 SDK 在不一致時寫入（SDK 的正常行為）。
- 電池容量與電量百分比：依原廠產品說明，X4 Classic 電池為 **920 mAh**（X3 為 650 mAh）。X4C 顯示的百分比是
  CW2017 電量計晶片自己算出的 SOC（暫存器 0x04 的整數百分比），韌體不做任何換算或縮放。釘選 SDK（`f588436`）
  寫入的 80 位元組 BATINFO 電池參數，依 `freeink-sdk-x4c/libs/hardware/BatteryMonitor/src/BatteryMonitor.cpp`
  的註解，是從 **X4 Pro** 原廠韌體取出、針對 X4 Pro 電芯的參數；官方 CrossPoint 2.1.0 X4C 映像與 OrbitInk
  使用的參數位元組相同（已比對確認）。這組參數**未經證實**適用於 X4 Classic 的電芯，因此百分比的準確度
  （尤其低電量區段）屬於未驗證項目；本專案沒有修改電池參數，也不做數值校正。
- 讀取式閒置省電（ActivityManager 的 X3 快速輪詢）只在 X3 啟用。
- CI 的每夜版同時建置 X3 與 X4C（同一提交、同一 build 編號，X4C 在獨立 job 中建置），兩者都成功才一起發佈，
  見 `docs/contributing/orbitink-channels.md` 的「Paired nightly」。build 4002 之後的兩款每夜版都內嵌 OrbitInk Kai。X4C 穩定版仍由維護者另行簽章，再用
  `orbitink_ci.py stage-latest` 與 X3 配對後手動發佈。

## 9. 來源與授權

- 參考上游 CrossPoint 2.0.0（commit `42d58daaabcf469a2e5e1ba871714fb9dcf51d29`，MIT）：
  `[env:x4c]` 設定、`FirmwareBoardTag` 板卡標記方案、`setup()` 中的面板偵測順序、
  深度睡眠的 GPIO1 保持（#3215）、USB 供電開機不睡眠、X4C 復原鍵改用「下」鍵、
  睡眠前 SD `shutdown()`、USB 鎖定警告內容。
- Free-Ink/freeink-sdk `f588436`（MIT，CrossPoint 2.1.0 釘選版本）：X4C 板卡 profile、面板偵測、驅動程式（含閱讀頁一次波形文字反鋸齒）與文件。
- 詳見根目錄 `NOTICE`。
