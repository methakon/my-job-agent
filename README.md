# C++ Autonomous Adaptive Trading Agent (`cpp-trading-agent`)

A C++20 quantitative options paper-trading engine with a closed-loop **self-learning → validation → execution** pipeline:

1. **Cold-Start Exploratory Mode (`EXPLORATORY_PAPER`)** — Begins with single-lot provisional paper trades when market regime (`UP`/`DOWN`) and contract metadata are fresh and wallet/fee bounds hold.
2. **Cooldown Re-Exploration** — Denies immediate re-entry after non-positive provisional outcomes (`NONPOSITIVE_PROVISIONAL_EVIDENCE`), while allowing controlled single-lot re-exploration probes after an elapsed cooldown (`exploration_cooldown_ms`, 30 minutes in `NativePaperEngine`) so early losses do not permanently deadlock a context.
3. **Chronological Walk-Forward Out-of-Sample Validation (`validate_empirical_model`)** — Evaluates historical outcomes chronologically by training only on prefix `[0..i-1]` and scoring realized log-wealth growth on held-out sample `[i]`. Empirical multi-lot sizing activates **only** when out-of-sample trades (`>= 2`, total `>= 6`) achieve strictly positive cumulative OOS log-growth.
4. **Empirical Log-Growth Sizing & Path-Conditioned Exit (`allocate`, `assess_continuation`)** — Optimizes integer lot sizing over concave log-wealth growth net of entry/exit order and turnover fees, and evaluates live position continuation using MFE/MAE excursion-weighted incremental outcomes.

## Quick Start (Zero DB / Broker Keys Required)

### Build
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
```

### Pre-Train Initial Self-Learning Priors (`--train-bootstrap`)
```bash
./build/cpp-trading-agent --train-bootstrap
```
Trains 240 chronological episodes across 6 option contexts (`NIFTY`, `BANKNIFTY`, `SENSEX`) and validates each with `validate_empirical_model` into `data/bootstrap_empirical_priors.tsv` (`5/6` positive-edge contexts OOS-activated; negative-edge `NIFTY~CE~FLAT~DTE1` control stays blocked). `DbPaperStore` loads these priors automatically on initial setup when live DB history has `< 6` rows.

### Run Offline Self-Learning Demo
```bash
./build/cpp-trading-agent --demo-replay
```
Demonstrates all three phases end-to-end using `NativePaperEngine` and an in-memory `PaperStore`:
- **Phase 1:** Cold-start exploratory 1-lot entry (`open_qty=25`)
- **Phase 2a/2b:** Immediate denial after 2 losses (`NONPOSITIVE_PROVISIONAL_EVIDENCE`), followed by 1-lot recovery after the 30-minute cooldown
- **Phase 3:** Walk-forward OOS validation activating multi-lot empirical log-growth sizing (`open_qty=975`)

### Run DB-Free Unit & Regression Tests
```bash
ctest --test-dir build -R "Roadmap_Auth|Native_" --output-on-failure
```

## Key Source Files
- `src/engine/adaptive_policy.hpp`, `src/engine/adaptive_policy.cpp` — Empirical log-growth allocator, cooldown re-exploration, path-conditioned continuation, and walk-forward OOS validator
- `src/engine/native_paper_engine.hpp`, `src/engine/native_paper_engine.cpp` — Tick-level paper trading engine, regime tracking, MFE/MAE path accumulation, and supervision
- `src/engine/native_paper_runtime.cpp`, `src/roadmap/native_paper_store.cpp` — Live runtime & MySQL `PaperStore` adapter with `empirical_model_active` wired to `validate_empirical_model`
- `src/main.cpp` — CLI entrypoint including `--demo-replay`
- `tests/adaptive_policy_tests.cpp`, `tests/native_paper_engine_tests.cpp` — Unit and end-to-end regression tests
