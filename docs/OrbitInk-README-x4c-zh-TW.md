# OrbitInk for Xteink X4 Classic（X4C）

BookOrbit firmware for Xteink X4 Classic。

這是 CrossFade／CrossPoint 衍生韌體，也整合 CrossInk v1.6.1 基底；
保留各上游作者的 LICENSE、NOTICE 及元件授權。本版本僅供 Xteink X4 Classic（ESP32-S3），
請勿安裝到 X3、標準版 X4、X4 Pro 或其他機型；韌體會檢查晶片與 `x4c` 板卡標記並拒絕其他機型的映像。
這是只含 app 的映像，不含 bootloader 或分割區表，請勿用 USB 整片燒錄。

設定 → 系統 → 更新頻道可選「穩定版」或「每夜版（實驗性）」，
預設穩定版。選擇頻道不會自動下載或刷寫；仍須執行檢查更新並在裝置確認。
每夜版可能不穩定，請先備份 SD 卡。切回較舊的穩定版會另外顯示降版確認，預設取消。

無線更新使用既有 P-256 金鑰驗證簽章，只接受 target `x4c-zh-TW` 與 X4C 頻道，
下載後核對大小與 SHA-256，通過檢查才寫入裝置執行中分割區表的下一個 OTA 槽。
也可使用 SD 卡韌體更新或網頁上傳手動安裝 `firmware.bin`，實際安裝另需裝置確認。
更新保留 SD 上的書籍、閱讀紀錄、設定及字型。尚未完成實機刷寫驗收；
回復能力取決於裝置 bootloader，斷電仍有風險。
既有 TLS 連線未驗證伺服器憑證，下載真實性依賴簽章及雜湊。

本每夜版與 1.4.0 穩定版一樣內嵌 OrbitInk Kai（閱讀字型 20 pt、四階灰階、行距 1.35 倍），
空白 SD 卡也能顯示繁中介面與中文書，從內嵌穩定版切換過來不需要先準備 SD 字型。
此公開套件**不含七個選用的 SD 中文字型**；SD 上完整的 GuanKiapTsingKhai 字型仍優先使用。
每夜版 4002 與更早的每夜版不含內嵌字型：手動安裝這些舊版前，SD `/fonts/GuanKiapTsingKhai/`
必須有 14、18、20、22、24、26、28 pt 七個字型檔，否則介面會先改回英文。復原模式只有英文介面，
與字型無關。

高畫質中文字型改為 KaiPixel（同一款原俠正楷預先點陣化，10 至 28 pt 共十種大小），
從 `orbitink-fonts-v2` 下載，共約 329 MiB。記憶卡需先有這些空間再加 4 MiB 才會連線；
下載與逐檔驗證需要不少時間，請保持充電。仍使用內嵌預設字型的新裝置，以及閱讀字型是
先前自動套用的 KaiVector 的裝置，會在下一次冷開機進入主畫面時顯示一次下載大小；已儲存 Wi-Fi 時，
10 秒內未按返回就自動連線下載，按確認立即開始，按返回略過；沒有已儲存的 Wi-Fi 則等待確認，不會自行掃描。
不會在閱讀器喚醒時出現；之後可隨時從「設定 → 閱讀 → 高畫質中文字型」下載或重試，
中斷的檔案會接續下載。自己選擇的字型與其他設定都保留，KaiVector 檔案不會刪除。
KaiPixel 最大 28 pt；原本設為 30 pt 以上的大小，只在 KaiPixel 成功載入後才改為 28 pt。
KaiPixel 需要 PSRAM 才能載入：自動套用的會改回原本的 KaiVector 或內嵌字型；
自己選的 KaiPixel 暫時以內嵌字型閱讀，設定保留，下次開機再試。

內嵌字型 OrbitInk Kai 是 Tony Huang 的 GuanKiapTsingKhai 1.20 版經修改並改名的版本
（原字型保留「原俠」與「GuanKiap」字型名稱），依 SIL Open Font License 1.1 散布，
不得單獨販售。授權與著作權聲明見同一版本的 `OrbitInkKai-OFL.txt`（也在 `orbitink-x4c.zip` 中）。
字型資料取自公開的 1.4.0 X3 映像並核對 SHA-256，重現步驟見 `corresponding-source.tar.gz` 的
`project/docs/zh-tw-embedded-font.md`；字型資料本身不在原始碼中。

原始碼根目錄的 MIT 授權不涵蓋所有連結元件。wolfSSL 隨附 GPLv2／
GPLv2-or-later 或商業授權條款；本開源交付保留其實際 COPYING、
LICENSING 及必要對應原始碼。整合後的韌體二進位以 GPLv3 散布，
實際 GPLv3 條文見 `licenses/project/LICENSES/COPYING.GPL3`。各原始檔仍保留自己的授權。
對應原始碼及授權文件在 `corresponding-source.tar.gz` 與 `orbitink-x4c.zip` 的 `licenses/` 中，
包含此二進位所用的專案、`freeink-sdk-x4c` SDK、相依函式庫與建置設定，
沒有私人 Git 歷史或簽章私鑰。SDK 圖示來源 Lucide（ISC 授權）另見同版本的 `lucide-icons.tar.gz`，
其授權也在 `licenses/freeink-sdk-x4c/libs/assets/Icons/lucide/LICENSE`。
向量字型使用 FreeType：Portions of this software are copyright © 2024 The FreeType Project
(www.freetype.org). All rights reserved. 條款見 `licenses/` 中的 `FTL.TXT`。
連結的 ESP32-S3 預建函式庫對應 ESP-IDF `87912cd291` 與 esp32-arduino-lib-builder `8cabf2c`。

建置：@BUILD@
來源提交：@HEAD@
韌體 SHA-256：@SHA256@

每夜版由受信任 main 推送產生，與同一提交、同一 build 編號的 X3 每夜版一起發佈，
不會取代穩定版 latest。
