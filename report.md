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

RZ（relevance zone）儲存可供其他盤面重用的局部證明。目前仍保留三種資訊：**bit** 表示該局部圖樣已有 WIN 證明，**witness** 將 n-tuple 位址對應到最佳 certificate ID 與儲存方向，**certificate** 保存 mask、盤面內容、走法、child 與 depth 等推導資訊。初始化只預先配置可能圖樣的 bit 位址；certificate 與 witness 隨搜尋結果新增，不為所有可能圖樣預先配置完整記錄。

**本輪將每份 certificate 改成只儲存一份，並用 ProofID 直接定位。** 本節這項儲存調整的修改前基準另為 `3ccfead8`，保存在 `backup/rz-storage-before-single-copy-20261218`；該版本已包含第一版並行讀寫。修改前，去重索引的 key 與 ID hash 目錄各保存一份 certificate。現在由去重索引的穩定 entry 持有唯一一份內容，ID 目錄只保存指向 entry 的指標。目錄用 10／10／12-bit 三層分頁涵蓋非零的 32-bit ID，使用到的頁才配置，查詢不再對 ID 做 hash。

certificate 本體仍為 56 bytes，本輪尚未把 mask 與盤面欄位改成 n-tuple 位址編碼。同一圖樣可以有多份不同證明，每份已發布證明都保留自己的 ID；即使 witness 改指向較佳版本，舊版本仍可供 parent 與 SGF 引用。[證明儲存結構](solver/rzone.h) · [分頁 ID 目錄](solver/paged_directory.h)

| 同時發生的操作 | 必須處理的問題 | 目前處理方式 |
|---|---|---|
| 兩個 worker 設定同一個 64-bit word 的不同 bit | 一般的 `word \|= mask` 會先讀再寫。例如兩者都讀到 `0000`，A 算出 `0001`，B 算出 `0010`，最後一次寫入可能蓋掉另一筆命中。 | 使用 atomic `fetch_or`，兩次更新後得到 `0011`。形狀清單在初始化時建好，搜尋中以原子操作更新啟用 bit。 |
| 兩個 worker 同時發布相同證明，或競爭下一個 ID | 去重結果、ID 與證明內容必須有唯一對應，且不能讓未完成的記錄進入連續 ID 前綴。 | 去重後取得穩定 entry，以 CAS 將其指標安裝到下一個目錄 slot。其他 worker 可協助發布該 slot 勝出者的 ID，再推進連續前綴。ID 是 certificate 中唯一以 atomic 首次發布的欄位，不參與 hash／相等比較，其餘內容在 interning 後不再改動。 |
| 多份證明適用於同一圖樣，另一個 worker 正要查詢 | 讀者不能取得不配對的 ID 與方向，也不能在看到 bit 命中時查不到完整證明。 | 完成證明與 ID 發布後，把 ID 與方向合成一個值，以 CAS 更新 witness；優先採用 depth 較小者，同 depth 取較小 ID。最後才設定命中 bit 和形狀啟用 bit。 |

這個順序讓發布途中的 miss 仍可繼續搜尋，而已命中的讀者能取得完整證明與正確方向。目錄 slot 不覆寫、不回收，certificate 的指標可跨後續新增與匯出保持有效。各 worker 共用一份靜態索引和證明資料，各自持有 RZ view、寫入游標及統計。`.rz`、SGF 與 proof checker 的格式和驗證規則沿用既有設計。[RZ 發布與查詢](solver/rzone_ntuple.cpp) · [ID 查找](solver/rzone.cpp)

## 驗證結果

以下為本輪單份證明儲存調整的驗證，修改前使用 `3ccfead8` 快照，修改後使用 `feature/rz-single-copy-proof-store` 的工作目錄。先前相對 `9b7c91a1` 的並行化驗證另保存在 [第一版資料結構報告](pararell_data_structure.md)。

**並行讀寫。** 原有 TT 碰撞測試的 513 個 key 全部可查回。RZ 以 8 個 writer 與 1 個 reader 同時設定 bit、重複發布證明並競爭 witness，兩個 phase 共 352 組查詢的 ID 與方向均與 radix 相同。新增的目錄測試另檢查 7 個頁面／群組邊界，涵蓋 `UINT32_MAX`、512 筆並行新增與同一 slot 的競爭安裝；RZ 測試也確認 worker view 與匯出前後的指標穩定性。

ThreadSanitizer 在關閉 ASLR 後正常完成上述競爭測試，未回報 data race。第一次啟動遇到 `unexpected memory mapping`，該次未進入測試的失敗不作為 race 判讀依據。這些結果支持已測情境的資料一致性，並不構成所有交錯情況皆安全的形式證明。[競爭測試程式](solver/concurrency_tests.cpp) · [TSan 紀錄](result/rz_single_copy_20261218/tsan-no-aslr.log)

**完整搜尋與證明驗證。** 40 項 solver 回歸測試全部通過。另以相同開局 `2@0,2@1`、原始 8×6 網路、空 TT 與空 RZ 完整搜尋 target 16。兩版都啟用 TT／RZ symmetry、active pruning、trimming 與最多八格的靜態 n-tuple RZ。

| Winning tile | 搜尋條件 | 修改前 visited nodes | 修改後 visited nodes | 兩版結果 | 兩版 proof checker |
|---|---|---:|---:|---|---|
| 16 | 無 node limit | 220,463 | 220,463 | WIN | VERIFIED |

兩版的 `.tt` 與 `.rz` 逐位元組相同；SGF 排除輸出路徑與耗時後，SHA-256 也相同。這組結果確認儲存調整保留了搜尋結果、證明 ID、引用關係與現有 checker 的驗證行為。[搜尋比對結果](result/rz_single_copy_20261218/integration.json)

**記憶體配置。** 載入同一份含 10,387 筆證明的 target-32 快照，將 `rzone_max_cells` 設為 3，以縮小 bitmap、隔離證明儲存成本。兩版仍保留全部證明與 ID，只限制進入 lookup 索引的圖樣。量測透過 C++ 配置計數取得載入後仍存活的請求 bytes，包含小型 bitmap、索引與證明資料，不包含 allocator 標頭，也不是程序 RSS。

| 指標 | 修改前 | 修改後 |
|---|---:|---:|
| 存活配置量 | 3,566,176 bytes（3.40 MiB） | 2,230,168 bytes（2.13 MiB） |
| certificate 本體大小 | 56 bytes | 56 bytes |

本測試減少 **1,336,008 bytes，約 1.27 MiB／37.5%**；節省來自移除第二份 certificate 與 ID hash 目錄，而非壓縮 certificate 欄位。兩版重寫的快照均與原檔逐位元組相同，析構後本測試追蹤的配置均已釋放。完整八格 bitmap 本身仍約占 20.56 GiB，因此不能將 37.5% 解讀為完整 solver 記憶體的降幅。[記憶體量測](result/rz_single_copy_20261218/memory.json) · [量測程式](result/rz_single_copy_20261218/memory_probe.cpp)

**平行壓力測試。** 在 RLG99 的 20 個實體核心／40 個邏輯 CPU 上，以 1、8、20、40 個 worker 各重複三次。修改前測三種負載共 36 組；修改後加上從空表重建證明的批次，共 48 組，合計 **84 組全部通過內建一致性檢查**。一般負載每組目標執行 1 秒，證明重建則使用固定的 64 次 DAG 重放。每個版本內交錯 worker 數，前後版本依序執行；計時排除執行緒建立、bitmap 初始化、檔案 I/O 與驗證。

下表為吞吐量中位數，單位為百萬次／秒，欄位以「修改前 → 修改後」表示。混合負載為 90% lookup 加上 10% 對既有證明的重複推導；集中發布則反覆發布相同八份證明。

| 負載 | 1 worker | 8 workers | 20 workers | 40 workers |
|---|---:|---:|---:|---:|
| RZ lookup | 0.322 → 0.341 | 1.664 → 1.572 | 2.688 → 2.624 | 2.964 → 2.383 |
| 混合 lookup／重複推導 | 0.220 → 0.220 | 1.097 → 1.109 | 1.541 → 1.513 | 1.587 → 1.381 |
| 集中重複發布 | 0.200 → 0.206 | 0.894 → 0.857 | 1.102 → 1.170 | 1.209 → 1.336 |

量測時核心並非獨占，測試開始與結束的 1 分鐘 load 分別約為 72 與 88。前後數字有升有降，多數設定的前後量測範圍重疊，**目前不能據此宣稱穩定加速，也不能單憑下降就將原因歸於新儲存結構**。CAS、atomic 更新、cache line 競爭與記憶體配置的成本仍然存在。[吞吐量與波動範圍](result/rz_single_copy_20261218/performance_comparison.csv)

從空表重建的 12 組批次，每組均新增 21,168 份證明；排除 ID 配發順序差異後，所有快照的證明內容與 child 依賴關係均與舊版參考快照一致。重放過程會略過無法僅從 masked board 重建的圖樣及其依賴，因此遍歷次數不能當成新增證明數。固定負載的修改前後快照也逐位元組相同。

固定負載在預備階段與 radix 逐筆對照，計時中每次 lookup 都比對預先取得的答案。重建批次則在 worker 停止後重讀快照，檢查全部局部推導，再抽樣與 radix 核對 ID 和方向。完整 SGF 來源驗證由前述 target-16 搜尋另行完成。[完整驗證結果](result/rz_single_copy_20261218/validation.json) · [新版壓測原始數據](result/rz_single_copy_20261218/stress_after/trials.csv) · [重現工具](solver/tools/run_concurrency_stress.py)

## 接入平行 DFS 的條件

每個 worker 須使用自己的 TT 寫入游標和 RZ view。分享的查詢與新增操作不需要鎖住整張表；索引的一次性初始化與記憶體配置仍可能用到同步。整表快照、移交及記憶體回收須等所有 worker 停止後才執行。本版的 RZ 並行支援限於靜態 n-tuple。多 worker DFS 的搜尋次序、實際加速比，以及跨 worker 的 proof checker，屬於後續驗證範圍。
