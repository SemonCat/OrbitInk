# X4C 早期 SD 韌體復原模式

> **狀態：只有主機測試與程式碼檢查，尚未在任何真實 X4C 上執行。**
> 本文沒有任何內容代表「已在實機驗證」。下方「實機測試計畫」的每一項都要由裝置擁有者自己確認。

只限 X4C（`ORBITINK_TARGET_X4C`）。X3 的「上 + 電源」復原、Safe Home（返回 + 電源）、
計時器喚醒與一般電源流程都不變。

## 1. 怎麼進入

| 開機方式 | 要按住的鍵（實體鍵，不經按鍵重新對應） |
|---|---|
| 從深度睡眠用電源鍵喚醒 | **電源 + 「下」側鍵（GPIO7）** |
| 任何重開或冷開機：插 USB、USB-JTAG/軟體/看門狗/當機/欠壓重開、接上電池 | **「下」側鍵**即可 |
| 計時器喚醒（無畫面同步） | 永不進入 |

- 必須**連續按住 1 秒**（`x4c_recovery::HOLD_MS`）。第一次取樣沒按住就照常開機，一般開機只多約 30 ms 防彈跳。
- 從不使用 GPIO0（X4C 的「上」鍵，是 ESP32-S3 下載模式 strap）。
- 卡在重開迴圈（例如設定檔、字型、快取損毀導致當機）時，一直按住「下」鍵，下一次重開就會進入。

## 2. 判斷的位置與隔離

`setup()` 中的順序：開機身分紀錄 → 電源軌保持 →（計時器喚醒另走無畫面路徑）→ Serial →
`HalSystem::begin()` → `gpio` / 電源管理 → `LowBatteryGuard::checkAtBoot()` → **復原判斷** →
（以下復原模式都不會執行）傾斜感測器、RTC、SD 掛載、電量診斷、當機報告寫入、所有設定/狀態/書庫/帳號載入與移轉、
BLE、佈景主題、SD 字型掃描、開機紀錄、首頁/閱讀器、`setup()` 結尾的 OTA 確認。

**X4C 沒有低電量保護**：`LowBatteryGuard` 只對 X3 有作用，在 X4C 上 `checkAtBoot()` 直接回傳 false，
不讀電量。復原模式與其中的 SD 安裝也都**不檢查電量**；請先充電再安裝。

進入後 `runX4cRecovery()` 不會返回：

- 只讀分割表與 otadata；只在允許安裝時才掛載 SD；只載入面板與內建字型（`setupDisplayAndBuiltinFonts()`）。
- 使用自己的迴圈：每輪先 `gpio.update()`、再一次 `activityManager.loop()`（處理推入/彈出/替換與繪製請求）、再延遲。
  沒有自動睡眠、睡眠手勢、計時器、同步、電量診斷、截圖、翻頁器。
- `ActivityManager::lockToRecovery()`：堆疊清空或 Home 手勢（唯一通往首頁的路）改為重開。
- 所有離開方式都是重開；在使用者確認並通過驗證的映像寫入之前，不寫入任何東西（flash 與 SD 檔案皆然）。

## 3. 是否允許安裝（fail closed）

`x4c_recovery::planFor()` 只在以下條件**全部**成立時允許寫入：

- 取得執行中分割區（`esp_ota_get_running_partition()` 非 null）；
- 有下一個 OTA app 槽，且與執行中的槽不同（位址也不同）；
- 成功讀到執行中槽的 otadata 狀態，且為 `VALID`、`NEW` 或 `UNDEFINED`。

| 執行中槽狀態 | 計畫 | 畫面 |
|---|---|---|
| `VALID` | 安裝 | 「Install firmware from SD card」：安裝會覆寫另一個槽（通常是上一版），**不保證能回去** |
| `NEW` / `UNDEFINED`（bootloader 看起來沒有回滾） | 安裝，附明確警告 | 「WARNING: install without rollback」：會**覆寫**另一個槽，新韌體失敗時**沒有自動回去的方法** |
| `PENDING_VERIFY` | 只能重開 | 「Unconfirmed firmware: restart only」 |
| `INVALID`、`ABORTED`、讀取失敗、無法辨識的值、沒有執行中分割區、沒有或相同的更新槽 | 拒絕 | 「Cannot install safely」：不掛載 SD、不寫入，只能重開 |

注意：讀取失敗包含 otadata 沒有這個槽的紀錄的情況（例如用 USB 燒錄、otadata 空白的裝置），這時復原模式**拒絕安裝**。
這類裝置請改用正常開機後「設定」中的 SD 韌體更新，或其他自行負責的復原方式。

### PENDING_VERIFY

只有支援回滾的 bootloader 才會把新映像標成 `PENDING_VERIFY`（第一次開機、尚未確認）。另一個槽是 bootloader
可能回滾的目標，寫入它會毀掉這個可能的退路，所以不允許安裝，只提供重開。重開**可能**回到另一個槽，但**只有在**
bootloader 支援回滾、而且那個槽裡是有效映像時才會；本韌體不保證。復原模式本身**永遠不會**確認映像
（`setup()` 結尾的確認不會被執行），X4C 的 `verifyRollbackLater()` 也讓 Arduino 不會在 `setup()` 前就確認。

## 4. 畫面與操作

先要**放開所有按鍵**才接受輸入（開機按住的鍵、關閉選檔器的那一下都不會被當成選擇）。

| 畫面 | 確認 | 返回 |
|---|---|---|
| 安裝 / 無回滾警告（SD 已掛載） | 開啟既有 SD 韌體更新流程 | 重開 |
| 找不到 SD 卡 | 重開 | 重開 |
| 未確認韌體、拒絕 | 重開 | 重開 |

安裝沿用 `SdFirmwareUpdateActivity`（一般模式，非 staged、非 recoveryMode）：選檔器只顯示 `.bin`
（PickFirmware 模式沒有刪除、改名或寫檔；長按刪除只存在於書籍模式）→ 完整映像驗證
（magic、chip、區段、checksum、SHA、**x4c 板卡標記**、大小）→ 裝置上再確認一次 → 寫入時再驗證一次 →
寫入下一個槽並切換 otadata → 重開。取消、驗證失敗、拒絕確認都回到復原畫面（需重新放開按鍵）。

復原畫面只用英文：內建字型沒有中文字形，而復原模式刻意不讀 SD 字型與設定。標題用的
`tr(STR_RECOVERY_MODE)`、`tr(STR_SELECT)` 都在 `english.yaml`（語言未載入時就是英文）。

## 5. 與 CrossPoint 2.1.0 的比較（`/tmp/openclaw/oi-1215-all/cp21/src21`）

| | CrossPoint 2.1.0 | 本實作 |
|---|---|---|
| 觸發 | 只有電源鍵喚醒；`mappedInputManager.isPressed(Down)` 取樣一次，無按住時間 | 電源喚醒（電源 + 下）與所有重開/冷開機（下）；連續 1 秒 |
| 判斷之後 | 掛載 SD、寫當機報告、載入 APP_STATE / SETTINGS 與其他 store、時區、SD 字型（含 UI 字型） | 都不執行 |
| 執行環境 | 一般 `loop()`（自動睡眠、電源鍵睡眠等照常） | 專用迴圈，無睡眠、計時器、同步、寫入 |
| 取消 | 重新開啟選檔器，無法離開（只能等睡眠或斷電） | 回到復原畫面；返回 = 重開 |
| OTA 確認 | 沒有延後確認（Arduino 預設在 `setup()` 前確認） | 延到正常開機結尾；復原模式從不確認 |
| 槽狀態檢查 | 不檢查，可能覆寫回滾目標 | fail closed（見 §3）；PENDING_VERIFY 只重開 |
| 映像驗證 | CrossPoint 自己的流程（本次未逐項比對） | 既有共用驗證器 + x4c 板卡標記（未改動） |

## 6. 限制

- **Bootloader 能力未知**：原廠 X4C bootloader 是否支援回滾必須在實機確認；本韌體不更動 bootloader、分割表或 eFuse。
  任何情況都**不保證**能回到上一版。
- **沒有低電量保護**（見 §2）；寫入中斷電時 otadata 尚未切換，理論上仍從原本的槽開機，但未在實機驗證。
- otadata 讀不到（含 USB 燒錄後空白）時拒絕安裝，見 §3。
- 判斷之前的程式（全域建構子、`HalSystem::begin()`、`gpio`/電源管理初始化）若當機或卡住，
  復原模式無法介入；只能靠 bootloader 回滾（若有）或 USB 燒錄（風險見 `docs/x4c-zh-tw-custom.md` §6）。
- 卡住不重開的當機（沒有看門狗）需要先讓裝置重開，按住「下」才有用。
- 復原模式不寫當機報告：從當機重開進入後再重開，那次的當機資訊就不會留在 SD 上。
- 復原模式不會自動睡眠，長按電源鍵也不會睡眠：放著不動會持續耗電，請完成或按返回重開。「下」鍵若卡住，每次開機都會進入。
- 只有英文畫面；中文檔名可能顯示不完整（請用英文檔名）。

## 7. 主機測試

```bash
cmake -S test -B build/test && cmake --build build/test --target X4cRecoveryTest
build/test/x4c_recovery/X4cRecoveryTest
```

`test/x4c_recovery` 直接使用正式的 `src/util/X4cRecoveryPolicy.h`：按住判斷與誤觸、otadata 對應、
fail closed（逐一列舉執行中分割區有無 × 更新槽有無 × 每種狀態，只有三種組合可安裝）、PENDING_VERIFY、
無回滾警告畫面、無 SD、取消/失敗/拒絕後需重新放開、只有安裝畫面能開選檔器。另外比對真實原始碼：
判斷之前與復原路徑上（含選檔器、SD 更新、flasher）都沒有任何讀取設定/狀態/store/SD 字型/當機報告的呼叫
（損毀的 store 與字型不會被讀到；這是原始碼可達性檢查，並未實際執行讀取器）、選檔器與 SD 更新沒有刪除/改名/寫檔、
專用迴圈的呼叫順序、`tr()` 字串都存在於英文翻譯、畫面文字不承諾能回去或有電量保護、不讀 GPIO0、無法回到首頁。
這些是主機測試，不能代表 ESP-IDF、面板或按鍵在實機上的行為。

## 8. 安全的實機測試計畫（裝置擁有者執行；目前全部「未驗證」）

先確認裝置**未鎖定 USB**、已做完整 flash 備份、**電量充足**，並保留 USB Serial/JTAG 紀錄（115200）。順序由低風險到高風險：

1. 一般開機（不按鍵）、電源喚醒、Safe Home（返回 + 電源）、插 USB 開機：行為與之前相同，開機時間無明顯增加。
2. 誤觸：深度睡眠中只按住「下」再輕按電源 → 回到睡眠或正常開機，不進入復原；按住「下」不到 1 秒 → 正常開機。
3. 電源 + 下 喚醒 → 紀錄 `X4C recovery: slot=… next=… state=… read=… plan=… card=…`，記下 `state` 與 `read`。
   `plan=0`/`1` 應顯示安裝或無回滾警告畫面，`plan=3` 應顯示「Cannot install safely」。按住期間按其他鍵無反應。
4. 放開後按返回 → 重開、正常開機，設定與書庫不變；SD 上沒有新檔案或修改。
5. 拔掉 SD → 進入復原 → 安裝類計畫顯示「No SD card found」；確認/返回都只重開。
6. 確認 → 選檔器 → 返回到根目錄再返回 → 回到復原畫面；選一個損毀或 X3 的 `.bin` → 失敗訊息 → 返回 → 回到復原畫面；
   在選檔器長按確認不會出現刪除。
7. 選有效的 X4C 映像 → 確認畫面按取消 → 回到復原畫面；flash 沒有被寫入（重開後仍是原版本）。
8. 插 USB 時按住「下」、或在序列埠觸發重開時按住「下」→ 進入復原；確認 GPIO0 從未需要被按住。
9. （可選，只在可用 USB 復原的裝置上）安裝新映像後的第一次開機按住「下」→ 若 `state=2`（PENDING_VERIFY）
   應出現「Unconfirmed firmware: restart only」且無法開選檔器；重開後記錄實際開啟的是哪一版。若從未出現，
   可能是 bootloader 不支援回滾，記錄下來即可。
10. 最後才做真正安裝：選有效映像並確認 → 寫入完成後重開 → 進入首頁後記錄該槽的 otadata 狀態。
