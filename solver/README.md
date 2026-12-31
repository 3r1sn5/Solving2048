# Adversarial 2048 Solver

This directory contains the first brute-force AND-OR DFS solver described in
`../solver.txt`.

## Build

```bash
make solver
```

The default standard flag is `-std=c++2a` for compatibility with GCC 9.
You can override it explicitly, for example with `make solver STD=c++20`
when using a compiler that supports that spelling.

The executable is `solver/solver2048`. It reuses the board mechanics and the
read-only N-tuple evaluator exposed by `2048.cpp`. A raw DFS baseline remains
available, while the shipped runtime configuration enables the practical exact
TT plus D4 symmetry mode. The transposition table merges repeated `(board,
phase)` states, with separately controlled D4 symmetry canonicalization.

## RZone baseline runner

From the repository root, run:

```bash
python3 solver/tools/run_rzone_baseline.py --dry-run
python3 solver/tools/run_rzone_baseline.py
```

By default this rebuilds and freezes the solver/checker in
`result/baselinev2/bin`, then runs targets **4, 8, 16, 32** with all seven modes:

| Mode | TT | TT symmetry | RZone | RZone symmetry | Active pruning |
| --- | --- | --- | --- | --- | --- |
| `DFS` | off | off | off | off | off |
| `DFS_TT` | on | off | off | off | off |
| `DFS_TT_sym` | on | on | off | off | off |
| `DFS_RZ` | off | off | on | off | off |
| `DFS_RZ_sym` | off | off | on | on | off |
| `DFS_RZ_sym_prune` | off | off | on | on | on |
| `DFS_TT_sym_RZ_sym_prune` | on | on | on | on | on |

All **28 cases** run sequentially with opening `2@0,2@1`, full-board fallback
**enabled**, trimming **disabled**, and fresh TT/RZ caches. Fallback only applies
to modes with RZone enabled. The default per-case node limit is **100,000,000**,
matching the old suite; `--node-limit 0` removes the limit. There is no wall-time
limit. A node-limited `UNKNOWN` is recorded as `INCOMPLETE` and is not proof-checked.
A failed solve or proof check is recorded as `FAILED`. Both continue to the next
case; the runner exits nonzero if any case is incomplete or failed. Interruptions
stop the suite. Existing output directories must be empty; results are never overwritten.

To run only target 32 with TT/RZ symmetry and active pruning:

```bash
python3 solver/tools/run_rzone_baseline.py --targets 32 --modes DFS_TT_sym_RZ_sym_prune
```

To keep the runner alive after disconnecting the terminal, redirect its launcher
output **outside** the results directory (which must initially be empty):

```bash
nohup python3 -u solver/tools/run_rzone_baseline.py > result/baselinev2.runner.log 2>&1 < /dev/null &
```

The script waits for each process directly; it requires no model calls or AI
monitoring. Follow `result/baselinev2/runner.log` for case transitions and the
individual `*.log` files for solver progress. Each case produces its exact cfg,
solver log, GNU time report (CPU time and peak RSS), status JSON, and SGF.
RZone-enabled cases save `.rz`; TT-enabled cases save `.tt`. Complete solves
also produce an independent checker log/time report.
`summary.csv` and `summary.json` update after each stage, separating solver wall
time (including initialization and output), reported search time, and checker
wall time. `metadata.json` records suite status, timestamps, total wall time,
model/binary hashes, and source provenance; a source archive and working-tree
diff are saved too. `SIGINT`/`SIGTERM` during solving or checking stops the child
process group and records the interruption. The runner does not resume partial runs.

For a later trimming comparison, reuse the **same binaries** and choose a new
output directory; keep targets, modes, node limit and model identical:

```bash
python3 solver/tools/run_rzone_baseline.py --trimming \
  --binaries-dir result/baselinev2/bin --output result/trimming_comparison
```

## Defaults and configuration

By default the solver stores the complete search history as compact in-memory
records. Use `--search-only` for single-opening experiments that skip trace
storage and SGF, TT and RZone snapshot output.

In proof runs, the solver releases completed `TraceNode` objects. Their
metadata, action order, and parent/child relationships remain in fixed-size
blocks. Optional fields occupy space only when present. Record offsets and
links are 64-bit, including for unlimited searches. No environment variable or
configuration switch is needed to enable this storage.

SGF is written after search by traversing these records, without rebuilding the
object tree. Its format and the proof checker are unchanged, and search does not
spill history to disk or NAS. Batch runs release an opening's history after its
SGF is written while keeping the TT/RZ proof tables for subsequent openings.
Memory still grows with the number of history records; TT/RZ and the evaluator
have separate memory costs.

Progress reports include `trace_nodes` (including active-pruned leaves) and
`trace_bytes` (allocated history payload/link blocks, excluding live DFS work
objects and block-pointer arrays). These are not total process RSS. To measure
peak process RSS with the current configuration and no node limit:

```bash
/usr/bin/time -v ./solver/solver2048 --config solver/solver.cfg --node-limit 0
```

For C++ callers, `SearchResult::root` is a summary with no descendant objects.
Read the history through `SearchResult::compact_trace`, or export it with
`SgfWriter::write(path, result, metadata)`. The `TraceNode` writer overload is
for manually constructed trees.

Create your local configuration from the versioned example (run from the
repository root):

```bash
cp -n solver/solver.cfg.example solver/solver.cfg
```

`solver/solver.cfg` contains your experiment settings and is ignored by Git.
Keep reusable defaults in `solver/solver.cfg.example`. The example selects the
accelerated `radix_tree` lookup policy and starts with:

```text
opening       = 2@0, 2@1 (Player to move)
winning tile  = 8
node limit    = 0 (unlimited)
TT            = enabled
TT symmetry   = enabled
persistent TT = save result/RZ/8_RZ.tt
RZone         = lookup, save result/RZ/8_RZ.rz
network       = 4x6patt
model         = models/4x6patt.w
SGF output    = result/RZ/8_RZ.sgf
```

After building, no command-line settings are required:

```bash
solver/solver2048
```

The executable loads `solver/solver.cfg` by default. Select another experiment
configuration with:

```bash
solver/solver2048 --config solver/target16.cfg
```

The cfg format is strict `key=value`, with blank lines, full-line comments, and
inline `# comments` supported. Unknown, duplicate, missing, or ill-typed keys
are errors. `rzone_active_pruning` is a backward-compatible optional key and
defaults to `false` when omitted. `rzone_trimming` and
`rzone_full_board_placement_fallback` are also optional, both defaulting to `true`
to preserve the existing behavior. Relative
model and SGF paths use the process working directory, matching the referenced
`game-solver` behavior. The complete supported file is:

```ini
winning_tile=8
node_limit=0
progress_interval=100000
use_transposition_table=true
use_tt_symmetry=true
load_tt=false
save_tt=true
tt_path=result/RZ/8_RZ.tt
use_rzone=true
rzone_lookup_policy=radix
use_rzone_symmetry=true
rzone_max_cells=16
rzone_active_pruning=false
rzone_trimming=true
rzone_full_board_placement_fallback=true
load_rz=false
save_rz=true
rz_path=result/RZ/8_RZ.rz
opening=2@0,2@1
network=4x6patt
model_path=models/4x6patt.w
sgf_path=result/RZ/8_RZ.sgf
```

The optional PCN configuration keys are:

```ini
pcn_mode=off
pcn_path=
pcn_q_band=10
```

`pcn_mode` accepts `off`, `supporting` (Q-candidate PCN ordering), or `main`
(all-action PCN ordering). `pcn_path` is required for either enabled mode and
uses the process working directory, like `model_path`. `pcn_q_band` is a finite,
non-negative percentage: `10` means 10%, `0.835` means 0.835%, and `0` keeps
only actions tied at maximum Q. Internally `pcnRelativeQBand()` divides by 100.
The band applies to supporting mode. Omitting all three keys preserves the
original solver with PCN off and a default band of 10%.

PCN loading is active in both single-opening and batch runs. The checkpoint
header selects the original 4x6 or 8x6 PCN architecture at runtime; the same
solver executable accepts either. It also records the training goal separately
from `winning_tile`, so a PCN trained for 2048 or a composite goal can order a
32 solve. Checkpoint magic, goal ID, parameter count, file length, parameter
indices and finite weights are validated. Missing or invalid models stop with
an error instead of reverting to the Q baseline.

For supporting mode, keep `network` and `model_path` for the Q network:

```ini
pcn_mode=supporting
pcn_path=models/your-model.pcn
pcn_q_band=10
```

For main mode, set `pcn_mode=main`. Q settings may be omitted, and Q weights are
not loaded or evaluated. A game's physics-only interface supplies legal moves
and terminal tests. Supporting mode requires the Q settings, and its Q
architecture is independent of the PCN architecture. `off` preserves the
original Q ordering and does not open `pcn_path`.

Inference gives an afterstate that reaches the actual `winning_tile` exact log
cost zero; other costs use `max(0, prediction)` with no upper clipping. PCN
ordering changes only the order of search, retaining all legal actions. RZone,
symmetry, TT, pruning, budgets and proof verification keep their configured
semantics. Batch runs load one PCN and reuse it across openings and proof-table
handoffs. Logs and SGFs record its mode, path, architecture, training goal ID,
FNV-1a64 content fingerprint, percent/fraction band, Q usage and sorting counters.
These fields describe provenance; independent proof verification does not load
or trust the PCN. PCN settings currently come from the cfg file, without separate
PCN command-line overrides.

The loader uses `.pcn` weights directly, not training `.state` sidecars or
original Q-network `.w` files. Build with `make solver`; the same build supports
both PCN architectures. A short integration test can be run with:

```sh
make solver-pcn-test PCN_Q_MODEL=models/4x6patt.w
```

The test target builds the solver if necessary and requires an explicit existing
4x6 Q-model path; it never downloads weights. `SOLVER_OUTPUT` accepts a custom
path, including spaces. Compiler setting and Git version changes trigger rebuilding automatically;
use `make -B solver` to force rebuilding unconditionally.
`make solver-clean` removes only the configured binary outputs, using the
sequential cleanup script; it preserves models, configs and proof files.

CLI resource flags remain optional overrides applied after cfg loading. This is
useful for one-off experiments without modifying the file.

`--node-limit 0` removes the search budget. With `--no-tt`, that is the
unlimited raw baseline. For the fixed target 8, the path-expanded search is
extremely large, so use an explicit limit for normal baseline runs.

Enable the exact transposition table with:

```bash
solver/solver2048 --winning-tile 8 --node-limit 0 --tt \
  --no-load-tt --no-save-tt
```

Enable canonical TT keys over all four rotations and four reflected rotations
with:

```bash
solver/solver2048 --winning-tile 8 --node-limit 0 --tt --tt-symmetry \
  --tt-file solver/tt/target8-symmetry.tt
```

The proof TT uses separate Player and Environment maps keyed by the raw or
canonical 64-bit board. Like RZone, it stores only proven `WIN` results derived
upward from winning terminals. Node-limit `UNKNOWN` results are never cached.
TT hits are emitted to SGF as exact Win reference leaves
pointing back to the first trace node that proved that state, or to a persistent
`(phase, key)` when loaded from disk. Set `use_transposition_table=false` and
`use_tt_symmetry=false` in a separate cfg, or use `--no-tt`, to restore the
path-expanded baseline; `--no-tt` also disables persistent load/save.

### Search-only Loss TT

The optional Loss TT caches proven `LOSS` states for one search. It defaults
to off and requires `--search-only` and an enabled TT. The SGF format, proof
checker and Win-only snapshots remain unchanged.

With the 4x6 model installed, run these commands from the repository root
to compare the same opening and node budget.

```bash
solver/solver2048 --config solver/solver.cfg.example --search-only --winning-tile 256 --node-limit 1000000
solver/solver2048 --config solver/solver.cfg.example --search-only --winning-tile 256 --node-limit 1000000 --loss-tt
solver/solver2048 --config solver/solver.cfg.example --search-only --winning-tile 256 --node-limit 1000000 --loss-tt-unbounded
```

`--loss-tt` allocates 64 MiB total. Use `--loss-tt-mib N` instead to enable
the cache with a positive power of two in MiB. All workers share the same
allocation, split equally between Player and Environment. Each direct-mapped
slot holds a full board key using the same symmetry setting as the proof TT.
Collisions replace the previous key. Zero denotes an empty slot in bounded mode.

`--loss-tt-unbounded` keeps all distinct proven losses for the current search.
Each phase has its own append-only hash table shared by all workers. Full board
keys use the configured TT symmetry. Different keys in one bucket coexist.
The bucket count is fixed, and memory grows with the number of entries until
the search finishes or available memory runs out. Use this flag alone without
`--loss-tt` or `--loss-tt-mib`. Loss entries are never saved to disk.

The solver records a Player loss when there are no legal slides or every legal
slide loses. At an Environment node, one placement that forces a Player loss
suffices.

The regular TT hit and entry counts still describe Wins only. Loss hits and
stores are reported separately by phase. In bounded mode subtract replacements
from stores to get the occupied slot count. In unbounded mode each new key
counts once within its phase, and replacements remain zero.
Compare DFS times on the same completed subproblem to measure speedup.

### Lookup order and persistence

The lookup order is winning terminal, RZone, exact Win TT, optional Loss TT,
node limit, then expansion. An already-proven entry remains usable even when the node
budget has just been exhausted. `player_nodes` and
`environment_nodes` count every node entered by DFS, including terminal, TT,
RZone, and node-limit leaves. A sibling resolved by parent-level active pruning
is not visited and therefore is excluded, even though its proof-compatible
`RZONE_TT` leaf remains in SGF. The node limit and progress interval use this
visited-node count. New SGFs declare `node_count_semantics=visited`. With
`load_tt=true`, an
existing snapshot is loaded before search; a missing file starts with empty
tables. With `save_tt=true`, all loaded
and newly proven entries are streamed to `<tt_path>.tmp`, checksummed, and
atomically renamed after search. The file is tied to the winning tile, rules,
board encoding, and symmetry mode, but not to an opening or N-tuple model, so it
can be reused and extended by another fixed opening.

The v1 snapshot uses a 128-byte little-endian header with a required `WIN_ONLY`
feature flag, separate Player and
Environment sections, fixed 16-byte records, and a CRC64-ECMA payload checksum.
Every record has a fixed Win outcome; Player records carry an existential slide
witness, while Environment Win records have no witness. Records also preserve
the canonical/raw board key and legal-child count. Run-local trace IDs and action
values are not persisted. Incompatible or corrupt files are rejected before
their entries are published to the solver.

Persistent controls can be overridden without editing cfg:

```bash
solver/solver2048 --tt-file solver/tt/target16.tt --load-tt --save-tt
solver/solver2048 --no-load-tt --save-tt   # rebuild a snapshot from an empty TT
solver/solver2048 --load-tt --no-save-tt   # read-only use
```

RZone snapshots use parallel controls:

```bash
solver/solver2048 --rz-file solver/rz/target16.rz --load-rz --save-rz
solver/solver2048 --no-load-rz --save-rz   # rebuild from an empty RZone table
solver/solver2048 --load-rz --no-save-rz   # read-only use
```

The v1 `.rz` snapshot has a 128-byte little-endian header, child-first
32-byte certificate records, and a CRC64-ECMA payload checksum. Loading
strictly validates the complete certificate DAG before publishing any record.
`rzone_max_cells` only limits which loaded patterns enter the lookup index;
all records and IDs remain available and are preserved when the file is saved
again.

Changing `--winning-tile` or TT symmetry while persistent load/save remains
enabled requires a different compatible `--tt-file`. For a one-off mechanism
baseline that must not read or overwrite a snapshot, use both `--no-load-tt`
and `--no-save-tt`.

### RZone trimming (semantics v3)

FixedSlide construction now follows `../RZimproved.txt`: starting with the
derived preimage, try removing each constrained cell that did not participate
in a merge in the original slide, including required empty cells. Restart after
each successful removal. Every trial universally checks all non-winning
completions outside the candidate mask, including previously removed cells.
The slide must be legal and must either win anywhere or match its validated
child pattern. No verification budget or alternative slide search is used.
The cell-count limit is applied after trimming.

Generation and snapshot loading summarize each independent line's completions;
the standalone checker independently enumerates and combines reachable line
outcomes. Both verify the whole-board terminal-or-child condition, including
cross-line interactions. Lookup and active pruning still use exact masked
comparison without replay. Certificates remain immutable.

New `.rz` snapshots use semantics version 3 with the existing record layout;
versions 1 and 2 remain readable and retain their stricter FixedSlide checks.
Old readers reject version 3. Logs and SGFs report trim attempts, removed cells,
and successful lift constructions whose masks were reduced (before interning).

### First RZone implementation

`use_rzone=true` enables certificate generation and lookup; `use_rzone=false`
disables both, including active pruning and RZone snapshot loading/saving.
The CLI overrides are `--rzone` and `--no-rzone`. The optional cfg key `rzone_lookup_policy` accepts `radix` (default) or `nTuple`.
The static n-tuple index requires `use_rzone_symmetry=true` and a winning tile
up to 2048. It uses connected masks up to `min(rzone_max_cells, 8)`. With eight
cells, the two phase bitmaps together take 20.56 GiB plus certificate storage.
Each bitmap encodes ranks 0 through 11. Loading an existing snapshot preserves
all validated certificates and indexes only patterns representable by the selected policy.
Batch openings reuse the index with their certificates.
SGFs still record the effective mode and policy for proof/viewer compatibility.

The shared static table stores a 16-byte `CompactRZoneProof` for each actual
proof, in its append-only identity index. Its root pattern is encoded by a
37-bit n-tuple address and a three-bit original-to-representative orientation;
the remaining fields retain phase, rule kind, slide, 32-bit child ID and 32-bit
depth. Mask and masked board are reconstructed from the address, terminal
position from the singleton mask, and winning tile from the table. The shared
read-only shape catalog uses 147,472 bytes on the tested platform. No proof
metadata is allocated for unused patterns and no decoded certificate cache is
retained. `find(ID)` returns an owned, expanded certificate value.

A lazy 10/10/12-bit paged directory maps every nonzero 32-bit ProofID directly
to its stable identity entry. Helpers publish that entry's atomic ID before
advancing the contiguous ID prefix; the compact proof itself is immutable.
Different proofs of the same pattern keep separate IDs and children. A sparse
address-to-best map holds atomic `(depth, ProofID)` pairs for lookup; updating
the best proof does not discard older versions referenced by parents or SGFs.
Lookup checks eight transformed boards and recovers the winning query-to-stored
orientation from the selected compact proof, preserving depth/ID/transform
tie-breaking without decoding every candidate.

The codec uses the full eight-cell address layout even when the lookup bitmap
is smaller. Snapshot dependencies outside that domain (disconnected masks,
more than eight cells, or ranks above 11) share deduplicated roots in a sparse
fallback store built during quiescent loading. Runtime publication remains
restricted to indexable patterns. The `.rz`/SGF/checker formats, original
coordinates, proof IDs and child-before-parent ordering are unchanged; export
expands compact records on demand. Reference lookup policies still use full
certificate records.

The internal `RZoneMode::Generate` remains available to C++ tests. It derives
certificates without looking them up, allowing tests to measure generation
without changing the baseline search. Internal tests also exercise the reference lookup policies.

With RZone enabled, the solver checks the in-memory RZone table before the exact TT. A
matching partial board pattern returns a Win proof leaf without replay and
without generating that node's actions. Certificates are built by
three local rules: a one-cell winning terminal, a fixed winning Player slide
whose source preimage is sufficient to determine the relevant output, and an
Environment universal-placement step whose relevant cells are all non-empty.
The last condition guarantees every legal 2/4 placement stays outside the
zone. `rzone_max_cells` bounds accepted certificates; certificate depth is
recorded for diagnostics and tie-breaking but does not limit derivation.

`rzone_trimming=false` skips trimming when generating FixedSlide certificates,
retaining the original slide preimage mask. `rzone_full_board_placement_fallback=false`
disables generation of full-board Environment certificates when universal placement
lifting fails. These switches are independent of active pruning and apply to both
normal solves and internal generation-only tests. They have no effect when RZone is disabled.
Both settings are recorded in the console output and SGF root metadata.

The switches control new certificate generation; valid certificates loaded from
`.rz` files or reused between batch openings remain usable. For controlled
comparisons, use `load_tt=false`, `load_rz=false`, and a fresh single-opening solve
for each setting combination.

The internal `FullScan` policy preserves the original lookup: scan every
indexed mask and choose the globally smallest-cell certificate, then shortest
depth and oldest ID. `smallest_first` groups masks by cell count, checks groups
from one to sixteen cells, completes the depth/ID/transform tie-break within
the first matching cell-count group, and then returns. It guarantees minimum
cell count because every smaller group has already missed. Each indexed mask also stores its pre-expanded
64-bit nibble mask, so lookup performs one AND instead of rebuilding it from
sixteen cells.

The lookup index has separate Player and Environment buckets and mask lists.
Each ordered mask entry directly references its phase's pattern bucket, avoiding
an outer mask hash lookup on every test. These references survive mask-map
rehashing and batch proof handoff; loading a `.rz` snapshot rebuilds the index.
Certificate IDs, match tie-breaking, and the persistent format are unchanged.
`RZone unique masks` still counts distinct masks across both phases once;
mask-test and candidate counters now count only work in the queried phase.

Normal solves use a path-compressed radix index instead of enumerating masks. Keys contain sixteen
tile-rank symbols and a distinct wildcard symbol, so a constrained empty cell
does not match an occupied cell. Separate roots cover each phase and cell count;
queries follow both the exact-symbol and wildcard edges. Compressed prefixes
are checked with a masked comparison, and subtree depth/ID bounds skip branches
that cannot improve the deterministic cells/depth/ID/transform result.

All certificates remain immutable and retain their original IDs. The hash
publication index is retained for certificate interning; only radix mode builds
the additional tree. Snapshot loading rebuilds it, and batch handoff moves it
using integer node links. The `.rz` format and proof checker are unchanged.
Radix logs/SGFs report index nodes, visited nodes, prefix rejections, and rank-bound
prunes; `lookup_masks_tested` is zero in this mode. Candidate and pattern-match
counts measure visited matching leaves, not all certificates in a hash bucket.
The internal `SmallestFirst` policy remains available as a test reference.

Use `solver/tools/run_radix_experiment.py` to run a fresh-cache experiment with
an explicit binary, model, target, and new output directory. This tool now uses
the default radix policy and no longer accepts `--policy`. It records
search wall time separately from process wall time, `/usr/bin/time` resource
usage, binary/model hashes, and TT/RZ/normalized-SGF hashes. Pass `--checker` to
independently verify the resulting proof. `--node-limit 0` is a full solve.

Measured on 2026-10-02 against the previously optimized `smallest_first` hash
lookup (`d6ae3e1`), using `4x6patt`, opening `2@0,2@1`, empty initial tables,
TT/RZone symmetry, trimming, active pruning, and no node limit:

| Target | Hash search wall time | Radix search wall time | Speedup | Time reduction |
| --- | ---: | ---: | ---: | ---: |
| 8 (one smoke run each) | 0.016097 s | 0.009141 s | 1.76x | 43.2% |
| 16 (median of three each) | 6.633044 s | 3.574828 s | 1.86x | 46.1% |
| 32 (one complete run each) | 11584.708759 s | 4409.460449 s | 2.63x | 61.9% |

Both target-32 runs returned WIN after 46,288,089 visited nodes. Peak process
RSS increased from 22.26 GiB to 28.66 GiB (+28.8%). Process wall time including
startup/output was 11763.34 s versus 4567.26 s; the table reports search only.
The two single-threaded target-32 processes overlapped on the same 32-physical-core
host; small-target runs alternated policies. These are measurements of this
opening/model, not a guarantee for other openings or targets.

All paired runs produced byte-identical TT/RZ files and identical SGF hashes
after excluding output paths, timing, lookup policy, and index-only counters.
All 28 solver tests and focused AddressSanitizer tests passed (LeakSanitizer
disabled under ptrace). Targets 8/16 and a two-opening target-8 batch passed the
independent proof checker. Target 32 was validated against the complete hash
control's proof/trace output, without a separate proof-checker run. Local raw
logs, configs, binary/model hashes, and `summary.json`/`comparison.csv` are in
`result/radix_lookup_20261002` in the original workspace.

`use_rzone_symmetry=true` (or `--rzone-symmetry`) computes all eight D4 versions
of the candidate board and searches the existing one-copy index. The returned
transform maps the current board into the stored certificate orientation;
Player slide witnesses are mapped back before use. Parent lifting is performed
in that same stored orientation, so `.rz` v1 needs no new edge field and lookup
still performs no certificate replay. The SGF records the certificate ID and
numeric `rzone_transform`; a nonzero transform identifies a symmetry hit and is
independently validated by the proof checker. Use
`--no-rzone-symmetry` for the exact-orientation baseline.

`rzone_active_pruning=true` (or `--rzone-active-pruning`) lets an expanded
Environment AND node reuse a Player-Win certificate as soon as one child
produces it. The solver directly tests that specific certificate against every
remaining placement sibling instead of making each sibling scan the full
RZone index. A match becomes the same lightweight `RZONE_TT` Win leaf as a
normal lookup, in the original placement order, so the current SGF proof and
proof checker behavior are unchanged. The optimization requires
`use_rzone=true`; use `--no-rzone-active-pruning` for the passive-lookup
baseline.

Placement diagnostics are printed in the final solver summary and saved in the
SGF root metadata (with a `rzone_` prefix):

- `placement_lift_blocked` is split into mutually exclusive first-failure
  reasons: `placement_lift_blocked_invalid_child`, `_mask_empty`,
  `_parent_mismatch`, `_no_placements`, `_placement_mismatch`, and `_publish`.
  These suffixes all follow `placement_lift_blocked`. Their sum equals the
  blocked total; successes plus blocked equals attempts. `_mask_empty` means
  the child mask includes any cell empty in the parent, including a newly
  placed tile's cell or a required empty cell. This check precedes parent
  pattern comparison and placement enumeration. Counts are lift attempts,
  not distinct certificates or Environment nodes.
- `environment_all_win_nodes` counts expanded Environment nodes whose children
  all resolve to Win, including siblings resolved by active pruning.
  `environment_all_win_without_rzone` counts the subset still lacking a parent
  RZone certificate after lifting. Divide the latter by the former to measure
  the fraction of completed AND proofs that cannot propagate an RZone. This
  includes cases with missing child certificates (for example, exact TT hits).
  Terminal/cache-hit Environment nodes, Loss/Unknown nodes, and runs with
  RZone disabled are excluded. Both generation and lookup modes count these
  nodes. Statistics describe the current solve, even when caches are loaded.
- Missing-parent proofs are further partitioned into
  `environment_no_rzone_all_children_rzone`,
  `environment_no_rzone_some_children_rzone`, and
  `environment_no_rzone_no_children_rzone`. Their sum equals
  `environment_all_win_without_rzone`. These count directly attached child
  certificates, including active-pruned leaves; they do not recover certificates
  through TT source references or perform extra RZone lookups.
  `environment_no_rzone_multiple_child_rzones` is a subset of the all-children
  category with more than one `(certificate ID, transform)` pair. Different
  identities do not necessarily mean different masks or logically distinct proofs.
  Divide the all-children category by missing-parent nodes for its share of the
  bottleneck, or by all-Win Environment nodes for its share of all completed AND
  proofs. These are candidates for proof composition, not guaranteed new reusable
  certificates: composition still needs a sound parent pattern and full placement
  coverage over every completion of that pattern.

Existing complete SGFs containing the original Environment diagnostic totals can
be recounted without solving again:

```bash
g++ -std=c++17 -O2 solver/tools/sgf_rzone_diagnostics.cpp -o /tmp/sgf_rzone_diagnostics
/tmp/sgf_rzone_diagnostics path/to/solve.sgf > child_rzone_coverage.json
```

The utility streams the tree in depth-sized memory, includes active-pruned leaves,
and rejects a recount that disagrees with the original all-Win/missing-parent
totals. It accepts the complete tree layout emitted by `SgfWriter`; it does not
replay moves or independently verify the proof.

RZone stores only Player-view Win proofs. The exact Win TT can cover states
whose RZone derivation stops. RZone
certificates can be loaded, extended, and atomically saved as a `.rz` snapshot.
SGF binds the child-first record prefix used by its solve, so another opening
may append certificates without invalidating the older SGF.

At each Player node, legal slides are searched in descending action value:

```text
action value = immediate slide reward + V(afterstate)
```

The N-tuple evaluator returns only `V(afterstate)`; the solver adds the reward
reported by the shared slide API, matching the original 2048 agent's action
evaluation. Direction opcode (`up`, `right`, `down`, `left`) is the stable
tie-break. This heuristic changes DFS order only; Win/Loss still comes solely
from the complete AND-OR proof.

The solver supports `network=4x6patt` and `network=8x6patt`. Set `model_path`
to the matching weights (`models/4x6patt.w` or `models/8x6patt.w`); changing
only the weight file does not change the evaluator's feature layout. One
process uses one network/model pair. The experiment runner accepts
`--network 8x6patt` and selects `models/8x6patt.w` unless `--model` is supplied.

With `--tt-symmetry`, both store and lookup compute the minimum raw board among
all eight D4 versions and perform one hash-table operation using that canonical
key. Actions are stored in canonical orientation and mapped back on a hit, so
Player directions and Environment placement positions remain correct for the
current board. `--no-tt-symmetry` retains the exact-orientation TT as the
mechanism baseline. The solver reports exact-orientation and symmetry-derived
hits separately. `--tt-symmetry` without `--tt` is rejected.

Run `solver/solver2048 --help` for all options.

## Multi-opening batch mode

Place ordered openings in a text file, one `tile@position,tile@position`
specification per line:

```text
2@0,2@1
2@0,2@5
2@0,4@1
```

Then solve the complete sequence with one command:

```bash
solver/solver2048 \
  --config solver/solver.cfg \
  --openings-file openings.txt \
  --output-dir result/target32-multi \
  --verify
```

For a short sequence, repeat `--opening` instead of using a file:

```bash
solver/solver2048 --config solver/solver.cfg \
  --opening 2@0,2@1 --opening 2@0,2@5 \
  --output-dir result/target32-multi
```

Batch mode follows `use_transposition_table` in the cfg. It starts with empty
proof tables, keeps the enabled TT/RZone tables in memory between openings, and
writes only their final snapshots (`proof.tt` and/or `proof.rz`). Each opening gets an
ordered `sgf/000001.sgf` file. `proof_sequence.txt` binds those SGFs to the
final artifacts, while `batch_status.txt` records per-opening outcome, nodes,
time, and cumulative record counts. Existing managed output files are never
overwritten; resume/checkpoint support is intentionally deferred.
The single-run-only `opening` and `sgf_path` keys may be omitted from a config
used with `--openings-file` or `--opening`; TT/RZone paths and load/save flags
are also replaced by the batch-managed files below `--output-dir`.

For an RZone-only batch, set:

```ini
use_transposition_table=false
use_rzone=true
rzone_active_pruning=true
```

In batch mode, disabling TT also disables its symmetry/load/save options;
`use_tt_symmetry`, `load_tt`, `save_tt`, and `tt_path` may be left unchanged or
omitted. No TT file is read or written, and the sequence manifest omits `tt=`.
Both `--verify` and the standalone checker accept these sequences.
The cfg key is `use_transposition_table`, not `TT`.

Only a `WIN` opening is committed to the sequence. A non-Win result writes its
diagnostic SGF, stops the batch, and publishes neither final artifacts nor a
sequence manifest. `--verify` releases the Solver tables after saving and runs
the same ordered source-table verification as the standalone checker.

The generated sequence can also be checked later with:

```bash
solver/proof_checker --sequence result/target32-multi/proof_sequence.txt
```

The original no-argument/config-driven single-opening mode is unchanged.


## Arbitrary initial boards and phases

`opening` accepts 1–16 nonzero power-of-two tiles (2 through 32768).
`initial_phase=player` is the default; use `environment` when the board is an
immediate slide result that still needs a placement. `--initial-phase` overrides
this setting for all roots in a native batch. General initial states use SGF
`IB[packed-board-hex]IP[player|environment]`; the checker reads both this setup
and the legacy two-placement prefix. Existing viewers may only understand the
legacy prefix.

## Proof checker

Build the first logical proof checker with:

```bash
make proof-checker
```

Verify a completed SGF/TT pair with:

```bash
solver/proof_checker \
  --sgf result/RZ/8_RZ.sgf \
  --tt result/RZ/8_RZ.tt \
  --rz result/RZ/8_RZ.rz
```

For an append/reuse chain, pass every SGF in chronological order and supply
the final TT/RZone snapshots:

```bash
solver/proof_checker \
  --sgf result/opening-001.sgf \
  --sgf result/opening-002.sgf \
  --sgf result/opening-003.sgf \
  --tt result/final.tt \
  --rz result/final.rz
```

Omit `--tt` when every SGF has TT disabled, including multi-opening sequences.
An SGF that enables TT still requires the final TT snapshot. `--sequence` reads
these paths from the manifest, where `tt=` is optional for TT-disabled proofs.

The checker reopens all supplied files and independently validates the supplied binary
formats, checksums, and RZone certificate semantics. It streams the entire SGF
DFS trace, independently replays every slide and placement, and verifies
terminal classification, phase alternation, AND/OR backup,
short-circuit/skipped actions, and every retained TT/RZone leaf. A node becomes
a reusable proof source only after its complete subtree and backup rule pass.
Trace-local TT leaves must reference an already completed source with the same
canonical board and phase; their Player witness comes from that verified SGF
source rather than from the TT record. Every bound TT key and RZone certificate
must have a corresponding verified SGF source. RZone binary loading still
independently checks each certificate's child-first derivation and universal
pattern semantics once. The normal checker no longer replays a second logical
proof DAG from the root. It does not load the N-tuple network or call the Solver
DFS.

New SGFs bind the exact TT snapshot by format version, CRC64, byte size, and
Player/Environment record counts. RZone binding instead uses format/semantics
versions plus a record-prefix count and checksum. A later `.rz` containing that
same prefix is valid, enabling append-only cross-opening reuse; SGF certificate
IDs cannot exceed the bound prefix. Older SGFs without RZone data continue to
verify without `--rz`. In multi-opening mode, each SGF is replayed exactly once.
Trace-local TT references may use only completed sources in the current SGF;
persistent TT/RZone references may use only sources established by earlier
SGFs. Declared loaded-entry counts must equal the accumulated earlier sources,
while the checker derives newly verified states directly from each trace. The
last SGF with TT enabled is bound exactly to the supplied final TT checksum and counts. Earlier
TT snapshots need not remain on disk or carry a checksum because TT
serialization is not prefix-stable. Every RZone
manifest is checked directly against the supplied final append-only prefix.
The final TT and RZone must be fully covered by the ordered SGF sequence.

## Results

All outcomes use the Player perspective:

- `WIN`: Player has a slide strategy that reaches the target against every
  legal Environment placement.
- `LOSS`: Environment has a placement strategy that prevents the target.
- `UNKNOWN`: the node limit prevented a complete proof.

The SGF records every visited DFS child. Actions not called because an AND/OR
node already had a decisive result are recorded separately as `Skipped`.
With TT enabled, a repeated state is recorded as a `TRANSPOSITION_TABLE`
reference leaf rather than duplicating its proven subtree. A trace-local hit
uses `tt_source_node_id`; a persistent hit omits that run-local reference.
Node IDs are implicit DFS-preorder positions. The checker reconstructs the
phase, board, canonical TT key, transform, terminal reason, child count, and
slide reward instead of storing those values in every SGF node. RZone nodes
retain only their certificate ID and transform; the remaining certificate
data comes from the bound `.rz` file.

## Viewer

Open `solver/viewer/index.html` in a browser and choose the generated SGF file.
The left half displays the expanded portion of the search as an SVG node-link
graph; click a node to inspect it, use `+`/`-` to expand or collapse it, and
use the expand-all control to reveal the complete retained proof tree. Graph
nodes show their global DFS visit order; the inspector separately reports the
sibling order and whether the node was resolved by `TERMINAL`, `TT`,
`BACKPROPAGATION`, or `NODE_LIMIT`. Drag or scroll over the graph to pan and
zoom. The right half reconstructs the board from the opening and the selected
SGF action path. This
first version intentionally loads the complete file in browser memory and does
not include the multi-GB indexed viewer. Expand-all work is yielded in batches
and reports progress, but a very large SVG can still require several GB of
memory. The viewer asks for confirmation above 50,000 visible nodes; hiding
`Skipped` stubs substantially reduces the graph when only the actual DFS trace
matters.

### RZone viewer

The RZone viewer uses the validated C++ `.rz` reader and a disposable JSON
export rather than duplicating the persistent binary parser in JavaScript.
Build the exporter and create a table-only view with:

```bash
make rz-viewer-export
solver/rz_viewer_export \
  --rz result/APTest/32_RZ_Pruning.rz \
  --output result/APTest/32_RZ_Pruning.viewer.json
```

Add `--sgf PATH` (repeatable) to associate certificates with their search
nodes, candidate boards, outcomes, transforms, and per-run RZone statistics.
For a multi-opening batch, use the generated sequence directly:

```bash
solver/rz_viewer_export \
  --sequence result/32_multi/proof_sequence.txt \
  --output result/32_multi/rzone_viewer.json
```

Open `solver/rz_viewer/index.html` and load or drop the JSON. The viewer shows
the complete-table kind/phase/cell distributions, an exact certificate reuse
ranking, filterable certificate records, 4x4 RZone overlays, recursive proof
chains, and SGF occurrences. With SGFs, referenced certificates, the 1,000
most-used certificates, and their child closure are exported by default so a
large `.rz` does not automatically expand into a much larger JSON file;
table-wide statistics still cover every record. Change the reuse ranking bound
with `--top-hits N`, or pass `--all-certificates` when the full table browser is
required.
For very large SGFs, `--hits-only` keeps only `solved_by=RZONE_TT`
occurrences and their proof chains while preserving the full-table statistics.
Occurrence details are deterministically reservoir-sampled to 50,000 records
by default. The exporter still scans the complete SGF and stores exact global
and per-certificate `solved_by=RZONE_TT` hit counts, so sampling does not affect
the **Top reused** ranking. Ordinary lookup hits and active-pruning hits share
that SGF marker and are therefore combined. Use `--max-occurrences N` to
change the browser payload limit, or `0` to explicitly request an unbounded
export.

### Scalable indexed search-tree viewer

`solver/tree_viewer` keeps the complete SGF search tree logically expanded but
loads and paints only the current DFS-order/depth viewport. It avoids loading a
multi-GB SGF into JavaScript or creating one SVG element per node. Build an
atomic fixed-record index and start its local backend with:

```bash
make tree-viewer-index
solver/tree_viewer_index \
  --sgf result/APTest/32_RZ_Pruning.sgf \
  --rz result/APTest/32_RZ_Pruning.rz \
  --tt result/APTest/32_RZ_Pruning.tt \
  --output result/APTest/32_RZ_Pruning.tree-index
python3 solver/tree_viewer/server.py serve \
  --index result/APTest/32_RZ_Pruning.tree-index \
  --port 8080
```

Open `http://127.0.0.1:8080/`. The Canvas view starts with the complete DFS
trajectory, switches between aggregate/sampled and exact nodes as it zooms,
and requires no branch-expansion clicks. Selecting a node retrieves its board,
RZone overlay and proof chain, root path, and same-SGF TT source. See
`solver/tree_viewer/README.md` for the index format, performance measurements,
and current persistent-TT/composite-RZone limitations.

## Tests

```bash
make solver-test
```

The suite includes the complete unlimited target-8 search with TT enabled. The
far larger unlimited raw DFS baseline (`--no-tt`) remains an opt-in benchmark.

### Shared TT and static RZone stress benchmark

```bash
make solver-concurrency-test
python3 solver/tools/run_concurrency_stress.py \
  --output result/concurrency_stress \
  --snapshot result/rzone_ntuple_v1_20261201/target32/32_NTuple8_connected_TT.rz
```

The output directory must be new. The runner builds `solver-concurrency-bench`,
pins workers to distinct physical cores before using SMT siblings, and measures
1/2/4/8/16/20/40 workers three times each. Use `--threads` to fit a smaller host.
The complete eight-cell bitmap needs about 20.56 GiB before proof storage.

TT workloads use the production `AppendTable` with the same payload fields as
`TranspositionEntry`: read-only queries with 90% hits, 90% queries plus 10%
duplicate insertions, the same mix on 32 hot keys per phase, and a fixed total
of 2,097,152 unique insertions into empty tables. RZone workloads use the real
target-32 proof snapshot: checked lookups, 90% lookups plus 10% duplicate proof
lifting, publication on eight hot proofs, and a fixed total of 64 child-first
proof DAG replays across eight orientations into an initially empty table.
Replay can reject patterns that cannot be reconstructed from their masked
boards; `rejected` counts these and dependency skips separately from published
operations. Each new RZone trial preserves identical semantic proof identities
across worker counts, independently of assigned numeric IDs.

Timing excludes thread creation, fixture setup, bitmap allocation, snapshot I/O
and proof audits. `trials.csv` contains raw measurements; `summary.csv` reports
median throughput, ranges, speedup, CPU utilization and available retry counters.
TT retry counters cover bucket-head publication, not allocator/page CAS; RZone
CAS retry counts are not instrumented. Every timed lookup checks its result.
RZone setup compares the whole query fixture with radix; after each growth run,
the saved snapshot is revalidated and sampled queries must match radix in ID
and transform. This checks local RZone proof obligations and index behavior,
not the full SGF source audit. Source/binary hashes, source archives, affinity,
topology and host load accompany the results. This measures shared data
structures; DFS remains single-worker.
The standalone concurrency test also checks page/group boundaries through
`UINT32_MAX`, competing installs into one directory slot, concurrent page
allocation, stable directory entry pointers, and retained expanded certificate
values across worker views, later publication and export. Solver regressions
also cover codec round trips across every supported mask and eight orientations,
multiple proofs per pattern, and byte-identical legacy snapshot rewrites.

### Continuing a batch from an existing proof sequence

`--seed-sequence PATH` loads that manifest's enabled TT/RZ snapshots once,
then searches only the new openings passed via `--openings-file` or `--opening`.
The output directory must have no existing batch artifacts. Seed files are
read-only inputs, and all seed SGFs are prepended to the final proof sequence.
The first new opening records the loaded proof counts and persistent sources;
subsequent openings adopt the accumulated tables as in an ordinary batch.

Use a complete, previously verified seed sequence. Its target, TT mode, and
TT symmetry (when enabled) must match the new batch. Its TT/RZ file presence
must match the configured modes; RZone-only seeds need no TT file. Switching
TT on or off midway through an existing sequence is rejected.
RZ seed bindings must use the current writer semantics (v3); legacy snapshots
remain usable in single runs but are not migrated by this continuation option.
The loaded snapshots must match the final seed SGF's artifact bindings. An
opening with the same board and phase already present in the seed is rejected; list only the remaining ones.
`--verify` checks the entire combined sequence, including all seed SGFs, against
the final snapshots. Seed compatibility checks alone do not reverify its proof.
Without `--seed-sequence`, batch still starts from empty tables; single-run
`load_tt`/`load_rz` settings do not select a batch seed.

Example:

```bash
solver/solver2048 --config run.cfg --seed-sequence seed_sequence.txt \
  --openings-file remaining.txt --output-dir result/continued --verify
```

Run `python3 solver/tools/test_seeded_batch.py` after `make solver proof-checker`
to check TT/RZone, TT-only, RZone-only and trace-only continuation, proof lineage,
immutable inputs, and incompatible seed rejection. Use `--solver` and `--checker`
to test binaries built at other paths.
