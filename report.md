# 2048 Solver 平行化第一階段：TT 與靜態 n-tuple RZ 的並行讀寫

本階段的目標是讓多個搜尋 worker 能重用彼此已證明的結果。**TT 現在可以同時查詢或新增完整盤面的 WIN 記錄；靜態 n-tuple RZ 可以同時發布與查詢局部盤面的證明。** 兩者均已接入現有 solver。DFS 目前仍以單一 worker 執行，方便分別驗證兩件事：資料結構在競爭下能否維持正確，以及換掉資料結構後，原本的搜尋能否得到相同結果。

以下以提交 `9b7c91a1` 為修改前基準。舊版原本以單執行緒運作；以下列出的風險，指把舊版直接交給多個 worker 共用時可能發生的情況。

## TT：兩個 worker 同時寫入同一個 bucket

TT（transposition table）記錄已證明為 WIN 的完整盤面，Player 與 Environment 各有一張表。舊版使用 C++ 的 `std::unordered_map`。不同盤面被 hash 到同一個 bucket 很正常，單執行緒可以靠完整盤面 key 區分。要處理的問題是，多個 worker 同時對同一張表執行查詢與插入時，新增節點或擴充表格（rehash）會修改其他 worker 正在讀取的內部結構，造成 data race。

新版固定 bucket 數量，每個 bucket 使用一條只新增節點的單向 linked list。假設 A 和 B 要把兩個不同盤面放進同一個 bucket，兩者一開始看到的表頭都是 H。

1. A 和 B 各自在自己的記憶體區塊寫好盤面 key、完整 WIN 記錄及指向 H 的連結。這時其他 worker 仍可從 H 正常查詢。
2. A 用 CAS（compare-and-swap）更新表頭。這個操作只有在「目前表頭仍等於 H」時才會成功。A 成功後，B 若也嘗試用 H 替換表頭，就會失敗。
3. B 檢查 A 剛加入的記錄。若完整 key 相同，直接沿用 A 的 WIN；若 key 不同，就把自己的節點接到 A 前面再重試。最後兩個不同盤面都查得到，同一盤面只保留一筆。

查詢端讀到新表頭時，節點內容已完整可見。搜尋期間不刪除或重用已發布的節點，因此 worker 正沿著舊表頭查詢時，其連結仍然有效。[TT 實作](solver/append_table.h) · [solver 的查詢與寫入](solver/search.cpp)

## RZ：一個命中必須能對應到可用的證明

RZ（relevance zone）儲存可供其他盤面重用的局部證明。靜態 n-tuple 已事先決定每個圖樣對應的 bit 位址，但搜尋中仍須寫入三種資訊：該圖樣已命中的 **bit**、支持此命中的 **certificate**，以及指出 certificate ID 與對稱方向的 **witness**。只保護 bit，仍不足以讓 solver 安全地依據命中進行 pruning。

| 同時發生的操作 | 舊版直接平行化時的問題 | 新版處理方式 |
|---|---|---|
| 兩個 worker 設定同一個 64-bit word 的不同 bit | 一般的 `word \|= mask` 會先讀再寫。例如兩者都讀到 `0000`，A 算出 `0001`，B 算出 `0010`，最後一次寫入可能蓋掉另一筆命中。 | 使用 atomic `fetch_or`，兩次更新後得到 `0011`。形狀清單在初始化時建好，搜尋中也只更新形狀的啟用 bit，免去一邊遍歷、一邊擴充清單的競爭。 |
| 兩個 worker 同時發布 certificate | 舊版先檢查是否重複，再以目前數量加一分配 ID。兩個 worker 可能一起判斷為新記錄，或對不同證明算出相同 ID，使後續引用失去唯一對應。 | 先依完整 certificate 內容去重，再將新 certificate 登記到唯一的連續 ID。競爭同一個 ID 時，其他 worker 可以協助完成先占到該 ID 的記錄，再為自己的證明取得下一個 ID。 |
| 多份證明適用於同一圖樣，另一個 worker 正要查詢 | 舊版直接改寫 witness。若讀寫交錯，讀者可能取得不配對的 ID 與方向，或看到命中時還無法取得支持該命中的證明。 | 先發布完整 certificate，再把 ID 與方向合成一個值，以 CAS 更新 witness；優先採用 depth 較小者，同 depth 取較小 ID。最後才設定命中 bit 和形狀啟用 bit。 |

這個順序對 solver 很重要。若讀者在發布途中尚未看到命中，仍可繼續搜尋該分支；一旦看到命中，就能查回已發布的 certificate 與其對應方向，供 pruning 使用。各 worker 共用一份靜態索引和證明資料，各自持有 RZ view、寫入游標及統計。[RZ 發布與查詢](solver/rzone_ntuple.cpp) · [certificate 結構](solver/rzone.h)

## 驗證結果

**並行讀寫。** 測試以 8 個 writer 搭配 1 個 reader，連續通過 10 輪。TT 刻意只留一個 bucket，讓所有 key 碰撞，並讓 8 個 writer 同時嘗試插入同一個 key。結束後 513 個不同 key 全部可查回，讀者也檢查了記錄內容。RZ 則同時寫同一個 word、重複發布 certificate，並競爭同一位址的 witness。結束後將快照載入單執行緒 radix 作為對照，兩個 phase 共 352 組查詢的 certificate ID 與方向全部相同。ThreadSanitizer 對刻意使用兩個 thread 修改同一普通整數的對照程式回報 data race，對新版完成的競爭測試未回報 data race。這是對已測讀寫情境的實證。[競爭測試程式](solver/concurrency_tests.cpp)

**搜尋結果。** 原有 40 項 solver 回歸測試全部通過。另以相同開局 `2@0,2@1`、原始 8×6 網路、空 TT 與空 RZ 比對修改前後版本。兩版都啟用 symmetry、active pruning 及最多八格的靜態 n-tuple RZ。

| Winning tile | 搜尋條件 | 原版 visited nodes | 新版 visited nodes | 兩版結果 |
|---|---|---:|---:|---|
| 16 | 完整搜尋 | 220,463 | 220,463 | WIN |
| 32 | node limit 1,000,000 | 1,000,632 | 1,000,632 | UNKNOWN，達到預算 |

兩組的 TT、RZ 命中數均與原版相同。搜尋結束後，RZ 快照逐位元組一致，TT 依 phase 將完整記錄排序後也一致。Target 16 驗證了完整搜尋；target 32 目前驗證到相同預算下的搜尋前段。[完整數據與重現指令](pararell_data_structure.md)

## 接入平行 DFS 的條件

每個 worker 須使用自己的 TT 寫入游標和 RZ view。分享的查詢與新增操作不需要鎖住整張表；索引的一次性初始化與記憶體配置仍可能用到同步。整表快照、移交及記憶體回收須等所有 worker 停止後才執行。本版的 RZ 並行支援限於靜態 n-tuple。多 worker DFS 的搜尋次序、實際加速比，以及跨 worker 的 proof checker，屬於後續驗證範圍。
