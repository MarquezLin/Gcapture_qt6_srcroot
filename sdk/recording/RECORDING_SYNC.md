# 錄影同步：FFmpeg filter graph

GVFG SDK → 應用端 buffer → FfmpegVideoRecorder → libavfilter → encoder → muxer。

- GVFG video 輸入使用 timeline_pts_ns，單位為相對共同錄影起點的奈秒。不要分別對 audio/video 使用 STARTPTS，否則會抹掉兩者原始偏移。
- 既有 DirectShow 呼叫者可繼續使用 encoder ticks 的 pts；未提供 audio timestamp 時，以連續 sample 計數產生輸入時間。
- Video 經既有像素轉換後進入 buffer → fps → buffersink；固定輸出 FPS，由 FFmpeg 決定丟／補 frame。應用端不再先把 GVFG timestamp 量化為 FPS ticks 並淘汰重複 tick。
- Audio 進入 abuffer → aresample → aformat → abuffersink。aresample 使用 async=sample_rate/200（約 0.5%）、min_comp=0.005、min_hard_comp=0.250、comp_duration=1；FFmpeg 管理漂移、補靜音與重疊裁切。
- 預設保留第一包 audio 的時間偏移。GVFG 錄影 UI 可設定 −500～+500 ms（預設 0），正值延後、負值提前，保存後下次錄影生效。以 FFmpeg asetpts 平移，再交給 aresample；負值另用 first_pts=0 裁掉錄影起點前的 samples。Live A/V Sync 不受影響；filter 不會分析嘴型或聲音內容。
- buffersink 組成 AAC encoder 所需的 sample 數。Stop 先送 filter EOF、排空 lookahead／resampling 尾端，再排空 encoder、寫 trailer。最後不足一個 AAC frame 的部分由 buffersink 補零。
- 分段僅重建 container，filter 與 encoder 時間軸保持連續；既有 keyframe 切檔與 storage/error policy 保留。
- Capture buffer 容量、輸入檢查與 I/O 錯誤仍由應用端管理；超過 10 秒的單次 audio 正向缺口會拒絕，避免異常 timestamp 合成大量靜音。
- recordingFrames_/recordingDroppedFrames_ 是應用端交付／拒絕統計，不包含 fps filter 內部的複製／淘汰張數。

## 商用發佈

新增依賴 avfilter import library 與 avfilter DLL。使用 FFmpeg 內建 fps／aresample，未引入 GPL-only filter 或 x264／x265。這不是整包授權審核；參見 ../../docs/FFMPEG_RELEASE.md。

## 驗證

本次驗證使用共同時間軸合成閃白與 beep，實際執行 recorder、filter、編碼、寫檔及重新開啟。測試完成後，依要求移除一次性測試程式與暫存產物，保留以下結果紀錄。模式：normal、offset、gaps、overlap、duplicates、fractional、video、legacy、segments、drift、drift_negative；漂移模式以不等待的方式送入 180 秒資料，正負 4000 ppm。

測試輸出仍應由 ffprobe 檢查 PTS 單調性、幀率、尾端、偏移、分段，並解碼聲光事件比對內容偏差。這不等於實際硬體跑滿 180 秒或數小時，也不驗證 SDK delivery timestamp 與來源擷取時間一致。

### 本次結果（2026-11-04）

- MSVC Release：capture_ffmpeg_recorder、gcapture.dll、qt6_viewer.exe 建置成功。
- 11 種合成模式成功寫檔與重新開啟；ffprobe 檢查所有模式 DTS 單調遞增，兩段影片解碼成功且總共保留 121 張 video frames。
- 解碼後量測閃白／beep：一般、缺口、重複 tick、舊介面約 0.042 ms；起始偏移模式約 0.625 ms；29.97 FPS 約 3.96 ms。這些是合成檔案內容的量測值，不代表實體擷取精度。
- 正負 4000 ppm，各 180 秒媒體輸入，174 對聲光事件最大偏差分別約 10.34／9.73 ms。沒有按真實時間等待 180 秒。
- 重疊模式驗證 DTS 與裁切後時長；不宣稱重新標記過時間的聲音內容仍對齊原 video。
- 未執行實體來源長時間擷取、live 輸出聲光測試或最終 release ZIP 出貨驗證。


## 錄影音訊時間補償（2026-11-05）

- GVFG 錄影設定的 Recording audio offset：−500～+500 ms、預設 0、步進 10 ms。正值延後音訊，負值提前；錄影中禁止修改，設定保存在 GIGABYTE/GIGA_Utility 的 recording/gvfgAudioOffsetMs。
- 開始錄影時複製設定，經共用 recorder 的 audio_offset_ms 交給 FFmpeg asetpts；DirectShow 呼叫者維持預設 0，UI 僅在 GVFG 模式顯示。
- 不是 thread sleep，不更動 SDK 原始 timestamp，也不影響 live view。負值在 aresample 設 first_pts=0，裁除錄影開始前的音訊。
- 以實際 recorder 編碼合成音訊，原始 1 秒 beep 在 −500、−100、0、+100、+500 ms 設定下，解碼事件分別約為 0.50004、0.90004、1.00004、1.09938、1.49938 秒。屬合成檔案驗證，未代表硬體嘴型偏移已校正。一次性測試程式及產物已移除。

## 完成視窗的整次錄影統計（2026-11-09）

- Recorder 僅記錄本次成功開啟的輸出檔案，包含後續分段，不掃描同名檔案。停止並等待所有檔案結尾處理完成後，UI 加總實際檔案大小。
- session avg bit rate = 全部分段 bytes × 8 ÷ 1000 ÷ 已寫入影音的共同媒體時間跨度（秒）；媒體時間由成功寫入 packet 的 PTS 與 duration 計算，於分段時間重設前取值，忽略負向 encoder priming。不是只用第一段大小，也不使用含停止處理耗時的電腦牆鐘時間。
- 完成視窗另顯示分段數、總大小與媒體長度。缺檔時總大小及 bitrate 顯示 N/A，結尾處理失敗時 bitrate 顯示 N/A。Capture FPS 原有計算未在本次變更範圍。
- 合成 5 秒 A/V、每 2 秒分段：3 段、媒體長度 5,000,000,000 ns、總大小 13,891 bytes、平均 22.2256 kbps（靜態影像與靜音）。確認不計入預先存在的 record_999.mp4、重複 close 保留統計、重新 open 清除上一輪統計。相關 UI／source 與 recorder 編譯通過；一次性測試程式與產物已移除。
