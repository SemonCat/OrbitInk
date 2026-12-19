# OrbitInk

BookOrbit firmware for Xteink X3。

這是 CrossFade／CrossPoint 衍生韌體，也整合 CrossInk v1.6.1 基底；
保留各上游作者的 LICENSE、NOTICE 及元件授權。本版本僅供 Xteink X3，
請勿安裝到 X4 或其他機型。
Xteink X4 Classic（X4C）另有獨立的建置與簽章身分（尚未實機驗證），
X3 與 X4C 的映像彼此不能安裝，見 `docs/x4c-zh-tw-custom.md`。

設定 → 系統 → 更新頻道可選「穩定版」或「每夜版（實驗性）」，
預設穩定版，選項會儲存在 SD 設定。選擇頻道不會自動下載或刷寫；
仍須執行檢查更新並在裝置確認。每夜版可能不穩定，請先備份。
本每夜版與 1.4.0 穩定版一樣內嵌 OrbitInk Kai，空白 SD 卡也能顯示繁中介面與中文書，
切換前不需要先準備 SD 字型。每夜版 4002 與更早的每夜版不含內嵌字型；手動安裝這些舊版前，
SD 須已有下方七個字型，否則介面會先改回英文。
切回較舊的穩定版會另外顯示降版確認，預設取消。

無線更新使用既有 P-256 金鑰驗證簽章，下載後核對大小與 SHA-256，
通過檢查才寫入非使用中的分割區。也可使用網頁手動上傳 .bin，
上傳與取消不會刷寫，實際安裝另需裝置確認。
更新保留 SD 上的書籍、閱讀紀錄、設定及字型。
未宣稱安全開機、硬體防降版、通用回復能力或已完成實機刷寫驗收；
回復能力取決於裝置 bootloader，斷電仍有風險。
既有 TLS 連線未驗證伺服器憑證，下載真實性依賴簽章及雜湊。

此公開套件**不含七個選用的 SD 中文字型**。現有使用者可保留 SD
`/fonts` 中原已安裝的 GuanKiapTsingKhai 14、18、20、22、24、26、28pt
字型；完整的 SD 字型仍優先於內嵌字型。本套件不會安裝或刪除它們，
本專案也不另行散布這些 SD 字型檔。

內嵌字型 OrbitInk Kai 是 Tony Huang 的 GuanKiapTsingKhai 1.20 版經修改並改名的版本
（原字型保留「原俠」與「GuanKiap」字型名稱），依 SIL Open Font License 1.1 散布，
不得單獨販售。授權與著作權聲明見同一版本的 `OrbitInkKai-OFL.txt`（也在 `orbitink.zip` 中）。
字型資料取自公開的 1.4.0 X3 映像並核對 SHA-256，重現步驟見 `corresponding-source.tar.gz` 的
`project/docs/zh-tw-embedded-font.md`；字型資料本身不在原始碼中。

原始碼根目錄的 MIT 授權不涵蓋所有連結元件。wolfSSL 隨附 GPLv2／
GPLv2-or-later 或商業授權條款；本開源交付保留其實際 COPYING、
LICENSING 及必要對應原始碼，不以根目錄 MIT 取代元件條款。
整合後的韌體二進位以 GPLv3 散布，採用 wolfSSL 的「或任何較新版本」
選項，以相容連結的 Apache-2.0 元件；實際 GPLv3 條文見
`licenses/project/LICENSES/COPYING.GPL3`。各原始檔仍保留自己的授權。
內建字型亦保留各自實際授權。對應原始碼及授權文件在
`corresponding-source.tar.gz` 與 `orbitink.zip` 的 `licenses/` 中。
它們包含此二進位所用建置輸入，沒有私人 Git 歷史或簽章私鑰。
SDK 圖示來源 Lucide（ISC 授權）另見同版本的 `lucide-icons.tar.gz`，
其授權也在 `licenses/freeink-sdk/libs/assets/Icons/lucide/LICENSE`。

建置：@BUILD@
來源提交：@HEAD@
韌體 SHA-256：@SHA256@

穩定版僅在 Edison 明確要求發版時建立。每夜版由受信任 main 推送產生，
不會取代穩定版 latest。原 BookOrbit-X3 build 1 仍可下載；
重新命名後保留舊網址重新導向，相容性須由發佈者匿名下載驗證。
