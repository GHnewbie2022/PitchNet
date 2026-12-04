# AI agent 直接修改 .pitchnet

範圍：agent 不經過介面、直接改軌道檔（.pitchnet）的音符資料時，怎麼讓聲音跟著改、哪些欄位可以寫、怎麼檢查。
相關：guide-fix-rules.md（決定每顆音改成多少的規則）、directions.md（自動修音的方向）。

## 為什麼要另外合成

1. 軌道檔只連結錄音（`recording`、`audioPath`），聲音只存「修過、跟錄音不同的片段」（`editPieces`）。開檔時讀錄音、把片段貼回去就播放，不會照音符重新合成；音高曲線（`pitchData`）也沿用檔案裡存的。
2. 所以只改音符數字，獨立版、外掛（Insert、ARA）都聽不到，畫面上的白線也不會動。
3. 解法（使用者決定，2026-11-19）：agent 改完後呼叫 PitchNet 本體合成，`WarpRender --apply`。它接上錄音、照音符重建音高曲線、跟原檔逐格比對、只重算有差異的音符（跟 App 裡編輯走同一條增量合成），存檔時寫回新的 `editPieces` 與 `pitchData`。
4. 不採用：agent 自己跑聲碼器（混合、接縫對齊、伸縮都要重寫，難跟 App 一致）；拿掉存好的聲音讓開檔時整首重新合成（整首變成聲碼器聲音，跟原錄音比訊噪比 -2.8 dB）；agent 手動拿掉 `renderedEdit`；改存檔格式。

## 一致性標準（使用者決定，2026-11-19、11-20 修訂）

1. 原則：agent 修改的結果要跟在 App 裡手動操作一致。「只要跟 App 有差異就不讓 agent 硬改，一致性是最高原則」。
2. 判定方式：白線（最終音高）用 `--diff` 逐格相同，而且聲音走同一套合成程式。不要求聲音逐樣本相同。
3. 原因：合成聲音跟修改歷程有關，App 自己換順序修也不會逐樣本相同（聲碼器相位從合成範圍起點累積；寫回時接縫對齊會依現有聲音轉動相位）。使用者在 App 手修 7 顆音，agent 寫入相同欄位：白線 0 格不同、頻譜差 -20 dB，使用者 A/B 試聽「聽起來沒差」。
4. 切開、合併、刪除一律走 App 的程式（NoteSplitter），agent 不自己改 JSON 做這三件事。

## 給 agent 的規則

### 規則 1：改完一定要執行 --apply

只改音符數字，播放的聲音與白線都不變（見上一節）。

### 規則 2：工作流程

1. 先複製一份當這一輪的「原檔」：`cp song.pitchnet song.before.pitchnet`。原檔不要動。
2. 照規則 3 修改另一份（「新檔」）。
3. 執行：`WarpRender 新檔.pitchnet 輸出.pitchnet --apply --before 原檔.pitchnet`
   - 工具位置：`PitchNet/out/dev/tests/WarpRender`。
   - 錄音要在軌道檔記的 `audioPath`，或跟軌道檔同名放在旁邊（.wav／.aif／.aiff／.flac），取樣率、聲道數、長度要跟存檔時相同。
   - 沒給 `--before`：印出用法、結束碼 2、不產生輸出檔。`--before` 必填是使用者的決定，避免默默漏算。
   - 讀不到檔、合成失敗、存不了：結束碼 1。
   - 成功：結束碼 0，最後一行是 `synthesized N notes, wrote 輸出檔路徑`。
4. 照規則 4 檢查。
5. 交出「輸出.pitchnet」。
6. 連續多輪時，每一輪的原檔是上一輪的輸出檔。拿最初的檔當原檔，前幾輪的音符會再合成一次，波形有細微差異（實測最大 -37.8 dBFS）。

### 規則 3：可以改什麼

1. 只改 `rest` 為 false 的音符。用 JSON 函式庫讀進整份、改完整份寫回。
2. 音高：改 `midiNote`，並把 `lastNonMacroMidiNote` 設成相同的值。單位是半音（60 = C4，可有小數）。
   - `pitchOffset` 保持 0。最終音高 = `midiNote` + `pitchOffset`，兩個都加會移兩倍。
   - `lastNonMacroMidiNote` 沒跟著改時聲音不受影響，但之後在 App 用音高中心工具會從舊音高起算，把 agent 的修改蓋掉。
   - 改回原音高：`midiNote` 設成 `originalMidiNote`（重新合成後回到錄音）。要取消修改用這個方法，不要刪音符。
3. 傾斜：`tiltLeft`、`tiltRight`、`tiltPivot`、`frozenTilt`。檔案最上層的 `tiltKeepsCentre` 要維持 true（傾斜不移動音符中心）。
4. 以上 6 個欄位是驗證過可以直接寫的。依據：使用者在 App 手修第一句 7 顆音（含傾斜），agent 寫入相同的值，白線 0 格不同。
5. 其他欄位都不要直接改：
   - `startFrame`、`endFrame`、`rest`、`originalMidiNote`：音高曲線會變、但 --apply 不合成，畫面跟聲音不一致。
   - `volumeDb`、`formantShift`：--apply 會合成，但不做。使用者的理由：只有音準有可對照的依據，這兩項沒有可量化的判斷標準。
   - `vibrato`、`pitchDrift`、`smoothLeftFrames`、`smoothRightFrames`、`bakedDeltaPitch`：--apply 會合成，但直接寫 JSON 的結果沒跟 App 操作比對過。`--guide-fix` 會寫 `pitchDrift`，那是透過 App 自己的程式設定。（未做：比對，見 todo.md）
   - `originalDeltaPitch`、`f0Values`、`analysisSpans`、`srcStartFrame`、`srcEndFrame`、`sourceAmplitude`、`macroPitchCenter`、邊界小數（`startOffset` 等）：對合成沒影響，但 App 切開音符時會讀，改壞了之後的操作會出錯。
6. 不要自己改 JSON 來切開、合併、刪除、新增音符。實測：agent 按格數切開後改右半音高，白線跟 App 版相同，但聲音差最多 -49 dBFS（App 切開時在切點做平滑、兩半各自重算中心）。App 合併會回到分析時的音高，兩半的修改都丟掉。App 沒有新增音符的功能。

### 規則 4：找音符與檢查結果

1. 時間換算：`startFrame`／`endFrame` 的單位是格，1 格 = 512 樣本、44100 Hz（分析用的取樣率，跟錄音本身的取樣率無關）。秒數 = 格數 × 512 ÷ 44100。
2. --apply 的輸出應符合：
   - `changed frames [起,迄)` 落在改過的音符範圍，前後各多幾格是音高曲線的過渡。
   - `note @起始格 offset …` 列出的就是改過的音符。
   - `synthesized N notes` 的 N 等於改過的音符數。
   - 最後一顆音符之後的空白格也可能被列為不同，不影響結果。
3. 再執行 `WarpRender 原檔.pitchnet 輸出.pitchnet --diff`：每段差異一行 `differs frames [起,迄) max X cents`，最後一行 `notes A -> B, total N frames, max X cents`。移 n 個半音的音符，最大差距約 n × 100 cents。
4. 不符合時不要交出輸出檔；回報指令、完整輸出、改過的音符。

### 規則 5：適用範圍

1. 獨立版、Cubase 14 的 Insert 與 ARA 都驗證過：打開輸出檔，改過的音符顯示並播出新音高。
2. ARA 匯出跟原錄音相減，只有改過的音符不同，其餘約 -130 dB。改過的音符缺 21.5 kHz 以上（聲碼器只跑 44.1 kHz）；使用者決定不做分頻補高頻。
3. 用 ARA 打開軌道檔會覆蓋那個片段原有的修音資料。

## --apply 怎麼決定重算哪些音符

1. 新舊兩檔各自重建音高曲線，逐格比最終音高、音符音量、共振峰。音高差 0.1 cents 以下當作相同（重建的浮點誤差，實測最大 0.015）。
2. 蓋到差異格的音符，只要目前有修改或帶 `renderedEdit` 就重算。所以「App 修過又被 agent 改」「改回原音高」都會抓到。
3. 比的是每一格，音符切成幾段不影響判斷。

## 限制

1. 刪除已合成過的音符：--apply 合成 0 顆，播放的仍是舊的修改。使用者決定刪除後要立即回到原錄音。（未做，見 todo.md）
2. `--app-op` 是測試用指令，存檔不合成；切開／合併／刪除的結果還沒整理成 agent 可用的正式流程。（未做，見 todo.md）
3. 有聲音卻沒有音符的段落，agent 沒辦法補音符。（未做，見 todo.md）

## 測試開關與工具

指令格式都是 `WarpRender <輸入> <輸出> <模式> …`。

1. `--apply --before <原檔>`：見規則 2。
2. `--diff`：`WarpRender <前> <後> --diff`，只比對不寫檔。
3. `--rebuild`：照音符重建音高曲線後存檔，不合成。
4. `--app-op`：呼叫 App 自己的操作，存檔不合成。找不到音符或操作失敗結束碼 1。
   - `split <音符起始格> <切點格>`
   - `merge <音符起始格>`（跟緊接的下一顆合併）
   - `delete <音符起始格>`
   - `engine <音符起始格> auto|highs|fry|r3`（合成方式選單）
   - `lock <音符起始格>`（鎖定／解鎖）
   - `key <主音 0～11> [<格>:<主音>,…]`（調性確認與轉調點）
5. `--guide-fix <guide.mid> [軌號]`：見 guide-fix-rules.md。
6. `--snap-midi <guide.mid> [軌號]`：App 的 MIDI 參考雙擊吸附套用到所有音符。整音符吸附會把滑音起頭拉平，試聽後不採用。
7. `--reopen [錄音]`：照 App 開檔的流程開一次再存。
