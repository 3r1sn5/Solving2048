# 第一版平行資料結構

## 本輪範圍

DFS 仍使用單一 worker。先讓 Player TT、Environment TT 與靜態 n-tuple RZ 的資料儲存可以被多個 worker 共用。每個 worker 持有自己的寫入游標、查詢統計與 RZ view；radix、DFS trace、取消搜尋與跨 worker 的 proof checker 留待後續處理。

## TT

- 每個 phase 有自己的固定 bucket 數量。以混合後的完整盤面 key 選 bucket，沿單向鏈比對完整 key。bucket 頁在第一次使用時配置。
- 節點從 worker 專用的區塊取出，區塊歸 table 所有。寫入者先填好 entry 與 next，再以 CAS 公開表頭。讀者以 acquire 讀取表頭。
- CAS 失敗時，只檢查其他 worker 剛插入的前綴。同 key 保留第一筆 WIN，不同 key 可共存在同一條鏈。記錄 worker 的查詢數、鏈上 key 比對數與 CAS 重試數。
- 搜尋中維持節點位址。移轉、快照、把 entry 標成 persistent、回收空間都在 worker 停止後進行。原子操作的範圍是索引查詢與發布，配置新記憶體仍依賴系統 allocator。

## 靜態 RZ

- 保留已測試的 12 進位編碼、兩個 phase、連通形狀與最多八格的限制。每個 worker 的 view 共用一份 bitmap、witness 和 certificate store，獨立累計統計。
- certificate 先按完整身分去重，再取得連續 ID。競爭同一個新 ID 時，worker 可以協助完成已占用該 ID 的記錄。父 certificate 只能使用已公開的子 certificate。舊快照載入時沿原順序重建 ID，包含只作為依賴而不進入索引的記錄。
- 每個位址的最佳 witness 以 CAS 更新，排序維持 depth、certificate ID。先公開可讀的 certificate 和 witness，再用 atomic fetch_or 將 bitmap 的 bit 設為 1。形狀啟用資訊也用原子 bit 更新。讀者看到舊狀態可以繼續搜尋，看到命中時必須能查回正確的 certificate 和對稱方向。
- 單一 view 由單一 worker 操作；共享的是底層資料。建立新的 view、讀取或寫出整份快照及批次 handoff，各有明確的生命週期。公開的記錄不會在其他 worker 查詢時回收。

## 驗證

1. 用小 bucket 數刻意使不同 key 相撞，同時讓多個 writer 插入相同 key，讀者檢查完整 payload。驗證唯一性、可達性與插入競爭。
2. 多個 RZ view 同時設定同一個 64-bit word 的不同 bit、發表相同 certificate，並對同一位址提出競爭 witness。檢查 phase、ID、方向、最優 witness、無遺失的 bit，以及 join 後的快照。
3. 在 ThreadSanitizer 下執行碰撞測試，另以獨立、有意缺少同步的微型程式驗證偵測器能發現 data race。
4. 執行原有 solver 回歸測試，以相同的 8×6、開局、TT、symmetry、active pruning、靜態 RZ 設定完整解 target 16，並和原版的結果、visited nodes、RZ/TT hits 比對。TT 檔案的記錄走訪順序可能改變，使用邏輯內容做比較。

## 驗證設定與結果

以 `9b7c91a1` 為基準，初始盤面為 `2@0,2@1`，Player 先手，使用原始 `8x6patt.w`。兩版都從空的 TT、RZ 開始，啟用 TT symmetry、RZ symmetry、active pruning、trimming、full-board placement fallback，並使用最多八格的靜態 n-tuple lookup。下表的節點為 player 與 environment 的 visited nodes 總和。

| Winning tile | Node limit | 原版 → 新版結果 | 原版 → 新版 visited nodes | Player / environment TT hits（兩版相同） | Player / environment RZ hits（兩版相同） |
|---|---:|---|---:|---:|---:|
| 16 | 無上限 | WIN → WIN | 220,463 → 220,463 | 9,365 / 34,170 | 153,643 / 16,103 |
| 32 | 1,000,000 | UNKNOWN → UNKNOWN | 1,000,632 → 1,000,632 | 22,795 / 70,895 | 396,144 / 145,352 |

兩組各自的 RZ 快照內容均與原版逐位元組相同。TT 分別按 phase 排序後比較所有完整記錄，兩組也都相同。32 測試的兩版各記錄了 593 次 node-limit cutoff，因此這組結果用於比較搜尋前段；完整 WIN 回歸使用 target 16。

### 重現競爭測試

- `make solver-test` 執行原有 40 項回歸。
- `make solver-concurrency-test` 使用八個 writer 和一個 reader。TT 讓 writer 在同一個空 bucket 上同步開始發布，最後檢查 513 個不同 key。RZ 檢查兩個 phase 共 352 份 certificate，並以 radix 比對每個查詢的 ID 和 transform。
- 以下指令在專案根目錄建立獨立的 ThreadSanitizer 測試執行檔。陽性對照另用兩個 thread 各對同一個普通整數執行一次 `++`，均在遞增後才 join。ThreadSanitizer 對該對照回報 data race，對完成的資料結構競爭測試未回報 data race。這項結論限於測過的 interleaving。

```sh
g++ -std=c++2a -O1 -g -fsanitize=thread -fno-omit-frame-pointer -fno-pie -no-pie \
    -pthread -DMOPORGIC_NO_MAIN -I. solver/concurrency_tests.cpp solver/rzone.cpp \
    solver/rzone_ntuple.cpp solver/rz_file.cpp solver/game_api.cpp 2048.cpp \
    -o /tmp/solver-concurrency-tsan
TSAN_OPTIONS=halt_on_error=1 /tmp/solver-concurrency-tsan
```

RLG99 上 GCC 11 的 ThreadSanitizer 有時會在 main 之前因 `unexpected memory mapping` 結束。這類啟動失敗需單獨記錄，只有測試正常結束的執行才能用來判讀資料結構。

正式工作目錄中的版本通過 40 項回歸，同一個新版執行檔另連續通過 10 輪競爭測試。以 `setarch x86_64 -R /tmp/solver-concurrency-tsan` 重跑有 instrumentation 的版本時正常結束，513 個 TT key 與 352 組 RZ 比對皆通過。本輪只量測共享資料結構的正確性與單執行緒搜尋結果，DFS 的平行加速比仍待後續量測。
