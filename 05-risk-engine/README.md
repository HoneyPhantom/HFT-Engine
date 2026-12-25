# Phase 05: Pre-Trade Risk Engine & Portfolio State (`05-risk-engine`)

Deterministic sequential pre-trade risk firewall with kill switches, price collars, per-strategy integer token-bucket rate limiters, open-exposure position limits, and in-memory PnL/drawdown accounting.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`RiskEngine`** | [`risk_engine.hpp`](include/hft/risk/risk_engine.hpp) / [`risk_engine.cpp`](src/risk_engine.cpp) | Sequential `evaluate()` pipeline, `on_exec_report()`, `on_market_update()`, kill switch, and circuit breaker management. |
| **`MarketView` & `RiskConfig`** | [`risk_rules.hpp`](include/hft/risk/risk_rules.hpp) | Market-reference projection (`from_snapshot<Depth>()`) and configurable limits (`max_price_collar_pct`, `max_daily_loss`, `max_drawdown`, `max_order_notional`, `max_gross_notional`, `max_order_qty`, `max_abs_position`, `max_market_age_ns`, `max_orders_per_sec`). |
| **`DeterministicTokenBucket`** | [`token_bucket.hpp`](include/hft/risk/token_bucket.hpp) | Exact scaled integer nanosecond (`kScale = 1e9`) rate limiter initialized directly via member initializer list. |
| **`PortfolioState` & `RiskDecision`** | [`common/risk_types.hpp`](../common/include/hft/common/risk_types.hpp) | Realized/unrealized PnL, net position, session high-water drawdown (`64B`), and `32B` approval/clamping/rejection decision POD. |

---

## Key Optimizations & Improvements

1. **O(1) Last-Strategy Limiter Cache (`acquire_rate_limit_slot`)**: Caches `(last_strategy_id_, last_limiter_)` to skip hashing and probing the `16 KB` (`256 × 64B`) `strategy_limiters_` table on repeated strategy IDs.
2. **Precomputed `kInvPriceScale` & Flat-Position Short-Circuit**: `on_market_update()` multiplies by `1.0 / kPriceScale` instead of dividing and skips `recompute_mark_and_check_breakers()` when `net_position == 0`.
3. **Member Initializer Lists & Cleanup**: `RiskEngine` initializes `portfolio_{.peak_equity = starting_equity}` and `DeterministicTokenBucket` initializes scaled capacities in initializer lists; removed unused `is_kill_switch_active()` and `to_string()` helpers.
4. **Unthrottled Benchmarks**: `bench_risk_engine` uses `pin_thread(..., kHotRealtime, 0, 0)`.

---

## Benchmarks & Tests

Measured in Release build (`bench_risk_engine`, `n = 2,000,000`):

```text
[RiskEngine Evaluate Throughput] 21.26 M checks/sec (approved=2000000, 0.094 s)
[RiskEngine::evaluate] n=2000000 | min=0 ns | mean=29.20 ns | p50=42 | p90=42 | p99=42 | p99.9=42 | p99.99=167 | p99.999=9375 | max=104417 ns
```

*(Up from `18.27 M/s`, `34.22 ns` mean, and `83 ns` `p99`.)*

### Run Standalone
```bash
ctest --test-dir build-release -R test_risk_engine --output-on-failure
./build-release/05-risk-engine/bench_risk_engine
```
