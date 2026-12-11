# PCN training

The maintained trainer uses Sampled TD. It supports pure PCN self-play,
Q-assisted self-play, and curriculum continuation through one CLI and one
shared implementation. For PCN-assisted solving, see [the solver configuration](../solver/README.md).
This trainer does not invoke solving.

## Build

From the repository root:

```sh
make pcn-train
make pcn-train8x6
```

These produce `bin/pcn-train` (4x6) and `bin/pcn-train8x6`. Both use the same
training sources; `PROOF_COST_8X6` selects the eight-pattern network. Existing
`PCLN0001` `.pcn` files are unchanged. Goal IDs and architecture checks are
preserved, including the existing composite-goal IDs. Architecture metadata
comes from the executable rather than a hard-coded `4x6` string.

## Train and continue

```sh
# Blank pure PCN, target 32, three million new games.
bin/pcn-train train --config proof_cost/examples/selfplay.cfg --output models/new-pure32

# Q-assisted target 2048: Q selects candidates, PCN selects within the band.
bin/pcn-train train --config proof_cost/examples/q_assisted.cfg --output models/new-q2048

# Extend this same stage from three million to thirty million games.
bin/pcn-train resume --state models/new-pure32/final.state --games 30000000 --output models/pure32-30m

# New curriculum stage, retaining weights and continuing the seed/epsilon index.
bin/pcn-train curriculum --state models/stage512/final.state --goal 1024 --games 3000000 --failure-power 1400 --output models/stage1024

# Composite goals use distinct tiles, not total mass.
bin/pcn-train curriculum --state models/stage1024-512/final.state --config proof_cost/examples/curriculum.cfg --output models/stage1024-512-256
```

Each output directory must be new. `--games` is the total number of games in
the current stage, not the number to add. `resume` retains stage counters and
learning settings. Only the total, checkpoint schedule, log interval and
evaluation counts may change. `curriculum` resets stage counters, loads the
parent weights, and sets `seed_offset = parent.seed_offset + parent.completed_games`.
Changing learning settings deliberately belongs to a new curriculum stage.
The offset uses games actually completed at the selected checkpoint, including
when that checkpoint is partway through a longer planned stage.

For 8x6, use the 8x6 executable and, in Q-assisted mode, the corresponding
8x6 Q model (`--q-model models/8x6patt.w`). There is no implicit conversion
between 4x6 and 8x6 checkpoints.

### Existing checkpoints without metadata

Old `.pcn` files can start a curriculum stage directly. The source goal and
seed offset must be explicit because the weight format does not contain the
training history:

```sh
bin/pcn-train curriculum --input models/old512.pcn --source-goal 512 --seed-offset 3000000 --goal 1024 --games 3000000 --failure-power 1400 --output models/imported-1024
```

To resume the same old stage, use `resume --input ... --source-goal ...` and
also supply `--completed-games`, `--wins`, `--updates`, `--seed-offset` and the
original learning settings. Subsequent checkpoints have automatic state
sidecars. Counters or failure costs cannot be inferred from old weights.

## Settings

Config files use `key=value`; blank lines and lines beginning with `#` are
ignored. Command-line flags override config values. Unknown or duplicate
settings fail explicitly. Paths in a config are relative to the current
working directory. CLI names use hyphens, config keys use underscores.

| Setting | Default / meaning |
| --- | --- |
| `goal` | `32`; single tiles 32 through 2048, or a supported composite below |
| `policy` | `pure` or `qband` |
| `q_model` | Original Q-network weights; required only for Q assistance |
| `q_band` | `0.1`, meaning `(Qmax-Q)/max(1,abs(Qmax)) <= 0.1` |
| `exploration_scope` | `candidates` for Q assistance; pure PCN always explores all legal moves |
| `alpha` | `0.01`; any finite rate in `(0,1]` |
| `failure_power` | `60`, representing `F=10^60`; `1400` represents `10^1400` without computing that number |
| `initial_log_cost` | `ln(1000)` for blank weights |
| `epsilon_start`, `epsilon_end` | `0.1`, `0.01` |
| `epsilon_decay_games` | `750000`, using the global seed/epsilon index across stages |
| `seed` | Existing sampled training seed domain, configurable |
| `seed_offset` | `0` for a new blank model; derived automatically for state-based curriculum |
| `environment` | `uniform` position/tile pairs, or `natural90_10` |
| `opening` | `random` or `fixed` two-tile starts |
| `checkpoint_interval` | `1000000`; `0` disables periodic saves, with initial and final saves retained |
| `checkpoints` | Additional comma-separated stage game counts |
| `log_interval` | `1000` |
| `validation_games`, `test_games` | `500`, `10000` per environment; `0` disables the corresponding evaluation |

Training and deployment thresholds are separate settings. This CLI sets only
the training band. Historical target-32 Q-assisted runs used about 0.835% and
exploration over all legal moves; `examples/legacy_q32.cfg` selects that behavior
explicitly. New Q-assisted settings use a 10% band and candidate-only exploration.
These profiles must not be silently interchanged when reproducing results.

Supported composite goals are `1024+256`, `1024+512`, `1024+512+256`,
`1024+512+512`, and `1024+1024`. They retain the previous curriculum semantics:
a 2048 tile satisfies every composite, and two 1024 tiles also satisfy the
three-tile goals. For example, total mass 1792 alone does not satisfy
`1024+512+256`.

## Learning rule

The network predicts natural-log cost `L`. A successful afterstate has known
cost 1 (`L=0`) and is not fitted as an ordinary training sample. A dead Player
state has cost `F`. For the actual sampled spawn with probability `p`, set
`B=1/p`. Each nonterminal afterstate target is:

- Nonterminal continuation: `Y = 1 + B * (1 + exp(L_next))`.
- Failed continuation: `Y = 1 + B * F`.

All targets use the episode's frozen weights and the actual next behavior
action, including exploration. After collecting targets, updates run backward:
`L += alpha * (ln(Y) - L)`, distributed over tuple weights with shared-feature
multiplicity normalization. `gamma=1`, one-step TD (`lambda=0`). Stable log
addition avoids expanding costs such as `10^1400` into floating-point values.

There is no game-step cutoff, output upper cap, or update clipping. Action
selection uses `max(0, raw_prediction)` while bootstrapping uses the raw next
prediction, matching the later sampled trainers. Nonfinite predictions or
absolute predictions above `1e6` stop with an error rather than becoming a
failed-game label. The last complete checkpoint remains usable.

## Output and interruption

- `settings.cfg`: complete effective settings, including architecture and origin.
- `training.csv`: stage totals and block behavior/cost diagnostics.
- `evaluation.csv`: fixed-seed validation/test results under uniform and 90/10
  environments, alternating fixed and random openings. Evaluation does not update weights.
- `checkpoint-N.pcn` and `.pcn.state`: original-format weights and a versioned
  state sidecar containing counters, settings, seed offset, source and goal.
- `latest.state`: the last complete checkpoint; `final.state` is also written
  on successful completion. State checkpoint paths are relative to the sidecar.
- `summary.cfg`: final counters and `COMPLETE` or `INTERRUPTED` status.

Checkpoint files and sidecars are published via temporary files. An FNV-1a64
checksum detects an accidentally mismatched weight/state pair; Q-assisted
states also bind the Q-model contents. SIGINT/SIGTERM requests an episode-boundary
checkpoint and exits with status 2, including during validation or final testing.
Interrupted evaluation rows contain the actual completed game count and an
`INTERRUPTED` status; evaluation never changes model weights. If all training
games are already complete, `resume --state ... --games N` with the same total
reruns evaluation without adding training games. An error mid-episode does not publish its
partially updated weights as a resumable checkpoint.

## Validation

```sh
# Core/network/gameplay and training tests for both architectures; no Q weights needed.
make pcn-test

# CLI checks include pure self-play, Q assistance, resume and curriculum.
make pcn-cli-test PCN_Q_MODEL=models/4x6patt.w
make pcn-cli-test8x6 PCN8_Q_MODEL=models/8x6patt.w
make solver-pcn-test PCN_Q_MODEL=models/4x6patt.w

# Run all three CLI checks together.
make pcn-integration-test PCN_Q_MODEL=models/4x6patt.w PCN8_Q_MODEL=models/8x6patt.w
```

`pcn-core-test` / `pcn-core-test8x6` select network, log-update and gameplay
checks. `pcn-training-test` / `pcn-training-test8x6` select training tests.
The CLI checks use short runs in `/tmp`, compare uninterrupted and resumed
weights byte for byte, and exercise curriculum, Q-assisted training, legacy
checkpoints, settings, interruption and metadata validation. External Q-model
paths are explicit; these targets fail if a required file is absent and never
download weights. To run only a pure training CLI check without Q weights, use
`python3 proof_cost/tests/test_training_cli.py --binary bin/pcn-train`.

Builds track source/header timestamps and a restatted `BUILD_SETTINGS` file
(default `bin/.build-settings.json`). Changed compiler settings or the generated
Git version label trigger a rebuild; identical settings preserve incremental
builds. Use `make -B <target>` for an unconditional rebuild. Output variables
such as `PCN_OUTPUT`, `PCN8_OUTPUT`, `PCN_TEST_OUTPUT` and `SOLVER_OUTPUT` accept
relative or absolute paths, including spaces. Quote the complete assignment:

```sh
make pcn-train 'PCN_OUTPUT=/tmp/pcn build/pcn-train'
```

`make pcn-clean` removes only the configured PCN training/test binaries;
`make solver-clean` removes only the configured solver/checker/viewer binaries.
Both use a sequential file-deletion script, never remove directories, and
leave model/checkpoint files and local experiment archives in place. When
custom output paths were used, pass the same output variables to the clean
target. The original TDL2048 `make clean` remains a separate upstream command.
Legacy training sources and per-experiment controllers are local history;
the formal trainer and its tests have no dependency on `experiments/`.

Experimental solving adapters, data-collection tools, trajectory observers and
old update implementations are kept only in the local ignored experiment
archive. Use the official solver's PCN config for deployments, automatic
architecture detection and cross-goal models without an upper cost cap.
