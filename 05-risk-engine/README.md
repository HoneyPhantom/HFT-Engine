# Phase 05: Pre-Trade Risk Engine & Portfolio State (`05-risk-engine`)

Deterministic sequential pre-trade risk firewall with kill switches, price collars, per-strategy integer token-bucket rate limiters, open-exposure position limits, and in-memory PnL/drawdown accounting.

---

## Components & Architecture

| Component | Header / Source | Responsibility |
| :--- | :--- | :--- |
| **`RiskEngine`** | [`risk_engine.hpp`](include/hft/risk/risk_engine.hpp) / [`risk_engine.cpp`](src/risk_engine.cpp) | Sequential `evaluate()` pipeline, `on_exec_report()`, `on_market_update()`, kill switch, and circuit breaker management. |
| **`MarketView` & `RiskConfig`** | [`risk_rules.hpp`](include/hft/risk/risk_rules.hpp) | Lightweight market-reference projection (`from_snapshot<Depth>()`) and configurable limits (`max_price_collar_pct`, `max_daily_loss`, `max_drawdown`, `max_order_notional`, `max_gross_notional`, `max_order_qty`, `max_abs_position`, `max_market_age_ns`, `max_orders_per_sec`). |
| **`DeterministicTokenBucket`** | [`token_bucket.hpp`](include/hft/risk/token_bucket.hpp) | Exact scaled integer nanosecond (`kScale = 1e9`) rate limiter avoiding floating-point drift on hot-path burst checks. |
| **`PortfolioState` & `RiskDecision`** | [`common/risk_types.hpp`](../common/include/hft/common/risk_types.hpp) | Realized/unrealized PnL, net position, session high-water drawdown, and explicit approval/clamping/rejection reason codes. |

---

## Sequential Pre-Trade Validation Flow

1. **Global Halts & Kill Switches**: Blocks orders immediately when kill switch or daily loss/drawdown circuit breaker is active (with optional cancel bypass via `allow_cancels_during_halt`).
2. **Market Reference, Stale Feed & Price Collar**: Enforces valid BBO/last trade (`require_market_ref`), checks market age (`max_market_age_ns`), and validates order price within `max_price_collar_pct` (fat-finger sanity).
3. **Token-Bucket Rate Limiter**: Looks up cache-aligned `StrategyLimiterSlot` (`alignas(64)`, up to `kMaxStrategySlots = 256`) and throttles bursts exceeding `max_orders_per_sec`.
4. **Sizing, Notional & Open-Exposure Position Limits**: Reserves OMS `open_buy_qty` / `open_sell_qty` alongside `portfolio_.net_position` against `max_order_qty`, `max_order_notional`, `max_gross_notional`, and `max_abs_position` (supports optional `allow_qty_clamping`).

---

## Benchmarks & Tests

Measured in Release build (`bench_risk_engine`):

```text
[RiskEngine Evaluate Throughput] 18.27 M checks/sec (approved=2000000, 0.109 s)
[RiskEngine::evaluate] n=2000000 | min=0 ns | mean=34.22 ns | p50=42 | p90=42 | p99=83 | p99.9=83 | p99.99=1167 | p99.999=4835 | max=18000 ns
```

### Run Standalone
```bash
ctest --test-dir build-release -R test_risk_engine --output-on-failure
./build-release/05-risk-engine/bench_risk_engine
```
