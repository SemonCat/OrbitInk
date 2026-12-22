# OrbitInk

OrbitInk 是 Xteink X3 與 Xteink X4 Classic（X4C）的電子書韌體。它把你自己架設的 BookOrbit
書庫帶到閱讀器上，同步閱讀進度，顯示閱讀狀態與評分。SD 卡上的書和已下載的書不需要網路也能讀。
介面以繁體中文為主。

OrbitInk 衍生自 [CrossFade](https://github.com/Chuckthe5th/crossfade) 與
[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)，並整合
[CrossInk](https://github.com/uxjulia/CrossInk) 的部分功能。本專案與 Xteink 及各上游專案沒有隸屬關係。

> 刷寫韌體有風險。安裝前請先讀完[安裝與更新](#安裝與更新)與 [USB 鎖定警告](#usb-鎖定警告)。

## 支援機型

| | Xteink X3 | Xteink X4 Classic（X4C） |
|---|---|---|
| 晶片 | ESP32-C3 | ESP32-S3，8 MB PSRAM |
| 穩定版下載 | [Latest](https://github.com/SemonCat/OrbitInk/releases/latest) 的 `OrbitInk-<版本>-x3.bin` | 同一個 [Latest](https://github.com/SemonCat/OrbitInk/releases/latest) 的 `OrbitInk-<版本>-x4c.bin` |
| 線上更新來源（下一版韌體起） | Latest 的 `manifest.json` | Latest 的 `manifest-x4c.json` |
| 線上更新來源（已安裝的 1.4.0 與更早版本） | 舊網址 `SemonCat/BookOrbit-X3` 的 Latest `manifest.json`，指向同一個版本 | [x4c-stable](https://github.com/SemonCat/OrbitInk/releases/tag/x4c-stable) 中的 `manifest.json`，持續與 `manifest-x4c.json` 同步 |
| 每夜版（實驗性） | [nightly](https://github.com/SemonCat/OrbitInk/releases/tag/nightly) 的 `manifest.json` | 與 X3 同時發佈、同一個 build 編號。1.4.0 查詢 [x4c-nightly](https://github.com/SemonCat/OrbitInk/releases/tag/x4c-nightly) 的 `manifest.json`，下一版韌體起查詢 nightly 的 `manifest-x4c.json`，兩者內容相同 |
| 電量計 | BQ27220 | CW2017 |
| 建置環境 | `x3_zh_tw_custom` | `x4c_zh_tw_custom` |

- 不支援標準版 Xteink X4、X4 Pro 或其他機型。請不要把 OrbitInk 安裝到這些裝置上。
- X3 與 X4C 的映像不能互換。韌體寫入前會檢查晶片，X4C 另外檢查板卡標記，所以會拒絕另一種機型的映像。
- Latest 上沒有機型名稱的 `firmware.bin` 與 `manifest.json` 只屬於 X3，保留給舊版 X3 與既有簽章網址使用。
  X4C 請下載檔名含 `x4c` 的檔案。

## 功能

- **BookOrbit 書庫。** 依全部書籍、作者、系列、書庫、收藏與智慧清單瀏覽，可以搜尋、排序並依閱讀狀態篩選。
  可以下載單本、勾選多本，或下載整個清單。書庫顯示 BookOrbit 的閱讀狀態與半星評分。
- **閱讀進度同步。** 閱讀進度會與 BookOrbit 同步，也可以手動立即同步。伺服器的位置與本機不同時，
  可以設定要跳到 BookOrbit 的位置、每次詢問，或停在原處。「閱讀進度同步模式」可選省電、智慧（預設）或積極，
  決定睡眠中是否重試或定期同步，以及長時間睡眠後回到書中是否比對一次；積極模式可另外開啟 02:00-08:00 暫停定期同步，
  詳見[閱讀進度同步模式](docs/reading-sync-modes.md)。
- **封面。** 首頁與書庫直接顯示書本內附的封面。縮圖快取在 SD 卡上，損壞的縮圖會自動重建。
- **離線閱讀。** 已下載的書和自行放進 SD 卡的書都不需要網路。書庫目錄會保留一份離線快照。
- **閱讀與介面。** 多種首頁主題、介面字型選擇、按鍵設定分組、跳至百分比、書籤、閱讀統計與藍牙翻頁器。

## 繁體中文字型

1.4.0 的兩款穩定版映像（在 Latest 發布頁下載）與 build 4002 至 4501 的 X3／X4C 每夜版均內嵌完整的 OrbitInk Kai，
與 1.4.0 穩定版完全相同的字型資料。這些內嵌映像在空白 SD 卡上也能直接顯示繁中介面與中文書。

build 4501 之後的每夜版只內嵌 OrbitInk Kai 的介面字集：從同一份字型取出介面固定文字用到的 899 個字形，
約 58 KB（完整字型約 1.09 MB），字形與完整字型逐點相同。閱讀中文書需要完整字型
`OrbitInkKai-a6dffac61a87.oief`，放在 SD 卡的 `/fonts/OrbitInkKai/`，或由
[orbitink-fonts-base-v1](https://github.com/SemonCat/OrbitInk/releases/tag/orbitink-fonts-base-v1) 發布頁下載，
詳見[高畫質字型說明](docs/zh-tw-hq-font.md)（英文）。

- X3 預設使用 28 pt 的 1 位元字形，文字反鋸齒關閉。
- X4C 預設使用 20 pt 的四階灰階字形，文字反鋸齒開啟，行距 1.35 倍。
- 為了騰出空間，內建的 Noto Serif 與 Noto Sans 不含斜體與粗斜體，斜體文字以正體顯示。
- SD 卡上有完整的 GuanKiapTsingKhai 字型時，內嵌映像仍優先使用 SD 字型。

每夜版 4002 與更早的每夜版，以及自行建置的一般映像，不含中文字型。使用這些映像時，開機前要先把 GuanKiapTsingKhai 的
14、18、20、22、24、26、28 pt 七個 `.cpfont` 檔放進 SD 卡的 `/fonts/GuanKiapTsingKhai/`，
才會套用繁中介面與閱讀字型。缺少任何一個尺寸時介面維持英文，下次開機再試。
本專案不散布這些字型檔，更新韌體也不會刪除它們。

1.4.0 穩定版的 `OrbitInk-1.4.0-x3.bin`（與 Latest 上的 X3 `firmware.bin` 相同）和 `OrbitInk-1.4.0-x4c.bin`
是維護者另行建置並逐一審查的內嵌映像，發布頁另附
`OrbitInkKai-OFL.txt` 與字型說明。4002 之後的每夜版由 CI 從這個公開的 X3 1.4.0 映像取出同一份字型資料，
先核對整個檔案與字型的 SHA-256；4501 之後再依 `scripts/orbitink_kai_ui.json` 釘選的字集切出介面字集並核對其 SHA-256，
確認繁中介面字串的每個字都有字形才建置；簽章前與發佈前也會再確認映像內只含一份介面字集、不含完整字型。
每夜版發布頁同樣附 `OrbitInkKai-OFL.txt`，`orbitink.zip`／`orbitink-x4c.zip` 與 `corresponding-source.tar.gz`
也附授權、字型來源紀錄和重現步驟；字型資料本身不放進原始碼。

從內嵌映像換回不含字型的映像（例如 4002 與更早的每夜版，或自行建置的一般映像）時，如果 SD 卡沒有完整字型，
介面會先切回英文。詳見[內嵌字型說明](docs/zh-tw-embedded-font.md)（英文）。

OrbitInk Kai 是 Tony Huang 的 [GuanKiapTsingKhai](https://github.com/tonyhuan/GuanKiapTsingKhai) 1.20
經修改並改名的版本，依 SIL Open Font License 1.1 授權。

## 語言

中文字型可用後，韌體會在開機時改用繁體中文介面與閱讀字型。這只套用一次，之後你的選擇都會保留。
要改用英文或其他語言，請到「設定 → 系統 → 語言」。X4C 的復原畫面只有英文。

## 設定 BookOrbit

OrbitInk 的書庫與閱讀進度同步需要你自己的 BookOrbit 伺服器，以及它的網址、使用者名稱和密碼。
設定與下載需要 Wi-Fi。

1. 在首頁選「設定 BookOrbit」，或到「設定 → 系統 → BookOrbit 同步」。
2. 選「用網頁設定」，用同一網路的手機或電腦開啟畫面上的網址，填好 BookOrbit 區塊後按 **Save BookOrbit**，
   再按裝置上的「離開」。
3. 也可以選「在本機設定」用螢幕鍵盤輸入，或選「稍後再說」之後再設定。
4. 完成後就能在書庫中瀏覽、下載書籍並開始閱讀。

- 回報問題前，請先從截圖、序列埠紀錄與設定檔中移除伺服器網址、帳號和密碼。
- 韌體目前的 HTTPS 連線不驗證伺服器憑證。請只在信任的網路使用，也不要與其他服務共用這組密碼。

## 安裝與更新

**已安裝 OrbitInk 的裝置**，先到「設定 → 系統 → 更新頻道」選「穩定版」，再到「設定 → 系統 → 檢查更新」。

首次安裝時，裝置上目前的韌體必須已經能安裝 app 映像，例如提供 SD 卡韌體更新或網頁上傳。
以下步驟不包含從原廠韌體以 USB 刷寫。

### 開始之前

- 備份整張 SD 卡，包括書籍、`/fonts` 與 `.crosspoint` 資料夾。
- 先充飽電，或接上電源再安裝。X4C 沒有 X3 的低電量保護，復原模式也不檢查電量。
- 只安裝對應機型的 app 映像（`OrbitInk-<版本>-x3.bin` 或 `OrbitInk-<版本>-x4c.bin`）。不要使用包含 bootloader 或分割區表的完整 flash 映像。
- 安裝期間不要斷電、拔出 SD 卡或強制重開。
- 手動下載的檔案請與該版本附帶的 `OrbitInk-<版本>-SHA256SUMS`（或 `SHA256SUMS`）比對。手動安裝會檢查映像格式與機型，但不會確認映像的來源。

### 線上更新

「檢查更新」會以韌體內建的公鑰驗證更新清單的簽章，只接受機型與頻道相符、且 build 比同一頻道目前版本新的更新。
下載後會再核對大小與 SHA-256，安裝前會要求你在裝置上確認。

X3 與 X4C 現在共用同一個 Latest 版本，各自讀取自己的更新清單，讀不到時不會改用另一機型的檔案。
已安裝的 1.4.0 與更早版本繼續使用原本內建的網址，這些網址會持續保留；新的網址從下一版韌體開始使用。
裝置只和同機型、同頻道的版本比較 build 編號。穩定版的 build 編號兩種機型各自獨立（目前 X3 為 3501、X4C 為 3）；
每夜版的兩種機型則使用同一個 build 編號。

X3 與 X4C 都可以選每夜版（實驗性）。每夜版由 main 的每次程式變更自動產生，兩種機型同時發佈，可能不穩定。
build 4002 至 4501 的每夜版與 1.4.0 穩定版一樣內嵌完整的 OrbitInk Kai。4501 之後的每夜版只內嵌介面字集，
閱讀中文書所需的完整字型見上方〈繁體中文字型〉。

1. 先備份 SD 卡並充飽電。
2. 到「設定 → 系統 → 更新頻道」選「每夜版（實驗性）」。
3. 到「設定 → 系統 → 檢查更新」，畫面顯示有新版本後，在裝置上確認安裝。
4. 想回到穩定版時，把更新頻道改回「穩定版」再檢查更新。較舊的穩定版會另外顯示降版確認，預設為取消。
   1.4.0 穩定版也內嵌字型，空白 SD 卡仍能顯示繁中。

> **每夜版 4002 與更早的版本不含內嵌字型。** 線上更新只會提供 build 編號比目前更新的每夜版。
> 若以 SD 卡或網頁上傳手動安裝 4002 或更早的每夜版，SD 卡的 `/fonts/GuanKiapTsingKhai/`
> 必須有 14、18、20、22、24、26、28 pt 七個 `.cpfont` 檔，否則介面會先改回英文，中文書也會缺字
> （見[繁體中文字型](#繁體中文字型)）。改回內嵌字型的版本後，空白 SD 卡就能再顯示繁中。

選擇頻道本身不會下載或安裝任何東西。每夜版的映像也可以從對應的 `orbitink-b<N>`（X3）或
`orbitink-x4c-b<N>`（X4C）發布頁下載 `firmware.bin`，以 SD 卡或網頁上傳安裝。

### SD 卡安裝

1. 依[支援機型](#支援機型)表格下載對應機型的映像，並與 `OrbitInk-<版本>-SHA256SUMS` 比對。
2. 把檔案複製到 SD 卡根目錄。
3. 在「設定 → 系統 → SD 卡韌體更新」選取檔案，在裝置上確認後安裝。

### 網頁上傳

1. 在裝置上開啟「檔案傳輸」，用同一網路的手機或電腦開啟畫面上的網址。
2. 進入網頁的 Firmware 頁面，上傳對應機型的映像。
3. 核對網頁顯示的 SHA-256，送出安裝後在裝置上確認。預設選項是取消。

### 發生問題時

- 線上更新的下載中斷時，可以改用 SD 卡安裝或網頁上傳。這兩種方式不需要裝置自己連到 GitHub。
- X4C 有早期復原模式。重開或冷開機時按住「下」側鍵 1 秒，或從睡眠喚醒時按住電源鍵與「下」側鍵 1 秒，
  就能從 SD 卡選擇 `.bin` 安裝。復原模式只在韌體槽狀態安全時允許安裝，不保證一定能救回裝置。
  詳見 [X4C 復原模式](docs/x4c-sd-recovery.md)。
- 能否自動回到上一版，取決於裝置上的 bootloader 是否支援回滾。本專案不更動 bootloader，也不保證一定能回復。
- 安裝時斷電仍可能讓裝置無法開機。

### USB 鎖定警告

部分從第三方通路購買的 Xteink 裝置出廠就鎖定 USB 燒錄。在這類裝置上刷入其他韌體，
可能讓裝置永久無法使用，或卡在該韌體無法回復。

- 本專案不提供解鎖、USB 燒錄或網頁刷機流程。
- 不確定裝置是否鎖定時，請先閱讀
  [CrossPoint Reader 的 USB 鎖定裝置說明](https://github.com/crosspoint-reader/crosspoint-reader/blob/2.1.0/README.md#usb-locked-devices-xteink-unlocker)。
  解鎖工具只從官方來源取得，風險由你自行承擔。

## 電量

- **X3** 使用 BQ27220 電量計。電量低時會暫停背景同步、提前儲存閱讀進度並提示充電，電壓過低時直接進入睡眠。
- 「閱讀進度同步模式」選省電時，睡眠中不會為同步喚醒；智慧只在上傳失敗時最多重試 3 次。X3 依低電量保護、
  X4C 依即時讀取的電量計電壓決定是否在背景連網；X4C 的計時器喚醒尚未在實機量測。
- **X4C** 沒有 X3 的低電量保護，請及早充電。顯示的百分比由 CW2017 電量計自行計算，SDK 寫入的電池參數取自
  X4 Pro，尚未證實適用 X4 Classic 的 920 mAh 電池，低電量時的百分比可能不準。

## 自行建置

CI 使用 Python 3.12 與 PlatformIO 6.1.18。

```bash
git clone --recursive https://github.com/SemonCat/OrbitInk.git
cd OrbitInk
python3 -m pip install platformio==6.1.18 -r requirements.txt
pio run -e x3_zh_tw_custom
pio run -e x4c_zh_tw_custom
```

- 已經 clone 過的話，執行 `git submodule update --init --recursive` 取得兩個釘選的 SDK。
- 自行建置的映像沒有簽章，只能用 SD 卡或網頁上傳安裝。
- 上面的指令建置不含 OrbitInk Kai 的一般映像。要重現每夜版的內嵌字型，用 `python3 scripts/orbitink_kai.py fetch`
  從釘選的公開 1.4.0 映像取出字型資料，再用 `python3 scripts/orbitink_kai.py subset` 切出釘選的介面字集，
  步驟見[內嵌字型說明](docs/zh-tw-embedded-font.md#nightly-after-4501-the-ui-subset)。
- 修改繁中翻譯或介面固定字串而用到新字時，執行 `python3 scripts/orbitink_kai.py subset --base <完整字型> --out-dir <目錄> --refresh`
  更新 `scripts/orbitink_kai_ui.json` 並一起提交，否則每夜版建置會停止。
- 不要對 X4C 使用 `-t upload` 或其他 USB 燒錄目標，建置腳本會拒絕。
- 主機模擬器可用 `pio run -e simulator_x3_zh_tw` 建置，需要 SDL2。

CI 在建置前會執行下列測試。送出變更前也請在本機執行。

```bash
python3 -m unittest discover -s scripts -p 'test_*ota*.py'
python3 -m unittest discover -s scripts -p 'test_release*.py'
python3 -m unittest discover -s scripts -p 'test_orbitink*.py'
cmake -S test -B /tmp/orbitink-host
cmake --build /tmp/orbitink-host -j 2
ctest --test-dir /tmp/orbitink-host --output-on-failure
```

## 參與開發

- main 分支受保護。推送到 main 的程式變更會以同一個提交與 build 編號建置 X3 與 X4C 每夜版，
  兩者都建置並驗證成功後才一起發佈，不會只發佈其中一種機型。
- 穩定版必須同時備妥各自簽章的 X3 與 X4C 映像，由維護者以 `python3 scripts/orbitink_ci.py stage-latest`
  驗證配對後手動發佈。自動流程不發佈穩定版，所以手動觸發的穩定版在通過擁有者與 `RELEASE` 檢查後、
  配置 build 編號之前就會被拒絕，不會建置、簽章，也不會推進 Latest。
- 提交程式變更後，要用 `python3 scripts/orbitink_ci.py notes-hash` 重新產生 `docs/release-notes.md`
  第一行的來源雜湊。條列維持 1 到 4 點簡短說明。
- 發版、頻道與簽章規則見下方文件中的 OrbitInk 更新頻道與 CI。

## 文件

- [內嵌字型](docs/zh-tw-embedded-font.md)（英文）
- [X4C 早期 SD 復原模式](docs/x4c-sd-recovery.md)
- [X3 睡眠封面與電源鍵喚醒](docs/x3-sleep-wake.md)
- [CrossPoint 2.1 介面改進](docs/crosspoint-2.1-ux.md)（英文）
- [OrbitInk 更新頻道與 CI](docs/contributing/orbitink-channels.md)（英文）

歷史技術筆記記錄開發當時的狀態，部分內容可能已過時。

- [X4C 移植與建置筆記](docs/x4c-zh-tw-custom.md)
- [X3 繁中設定檔](docs/x3-zh-tw-custom.md)（英文）
- [X3 線上更新與網頁上傳](docs/contributing/x3-ota.md)（英文）
- [X3 線上更新中斷後的復原](docs/contributing/x3-ota-recovery.md)（英文）

## 致謝

- [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)，Dave Allie 與貢獻者，OrbitInk 的基礎。
- [CrossFade](https://github.com/Chuckthe5th/crossfade)，Chuckthe5th 的 CrossPoint 分支，帶來封面書庫、系列分組與多種主題。
- [CrossInk](https://github.com/uxjulia/CrossInk)，Lyra Carousel 主題與閱讀選單分頁的來源。
- [YACP](https://github.com/Sichroteph/YACP)，Dashboard 主題的視覺設計參考。
- [Free-Ink freeink-sdk](https://github.com/Free-Ink/freeink-sdk)，X3 與 X4C 的硬體支援。
- [GuanKiapTsingKhai](https://github.com/tonyhuan/GuanKiapTsingKhai)，Tony Huang，OrbitInk Kai 的來源字型。
- NimBLE-Arduino、FreeType、wolfSSL 等元件。完整來源與修改說明見 [NOTICE](NOTICE)。

## 授權

- OrbitInk 自己的修改採 MIT 授權，並保留上游的著作權聲明，見 [LICENSE](LICENSE) 與 [NOTICE](NOTICE)。
- 韌體連結了 wolfSSL，因此整個韌體二進位依 GNU GPL 第 3 版散布，全文見
  [LICENSES/COPYING.GPL3](LICENSES/COPYING.GPL3)。各原始檔仍保留各自的授權。
- OrbitInk Kai 依 SIL Open Font License 1.1 授權，見 [licenses/OrbitInkKai-OFL.txt](licenses/OrbitInkKai-OFL.txt)。
- CI 發布的版本附有對應原始碼與授權文件。SDK 內嵌的 Lucide 圖示（ISC）另以 `lucide-icons.tar.gz` 與授權一起附上。
  內嵌 OrbitInk Kai 的每夜版另附 `OrbitInkKai-OFL.txt`，發布說明也註明字型來源與授權。
