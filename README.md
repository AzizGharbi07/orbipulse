# `orbipulse` — Real-Time CCSDS Satellite Telemetry Stream Processor & Anomaly Engine (`v1.0.0`)

[![CI](https://github.com/AzizGharbi07/orbipulse/actions/workflows/ci.yml/badge.svg)](https://github.com/AzizGharbi07/orbipulse/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-3.22%2B-064F8C?logo=cmake&logoColor=white)
![Sanitizers](https://img.shields.io/badge/Sanitizers-ASan%20%7C%20UBSan%20%7C%20TSan-2ea44f)
![TimescaleDB](https://img.shields.io/badge/Storage-TimescaleDB%20PG16-FDB515?logo=timescale&logoColor=black)
![ZeroMQ](https://img.shields.io/badge/Stream-ZeroMQ-DF0000)
![Grafana](https://img.shields.io/badge/Observability-Prometheus%20%2B%20Grafana-F46800?logo=grafana&logoColor=white)

A high-performance, memory-safe **C++20 ground-segment telemetry stream processor** built for Darmstadt's aerospace & systems cluster (ESA/ESOC, EUMETSAT, exocad). Decodes big-endian **CCSDS 133.0-B-2** binary satellite frames with **CRC-16/CCITT-FALSE** validation, tracks 14-bit sequence counters with wraparound/gap/duplicate/out-of-order handling, routes frames through **lock-free cache-line-aligned SPSC ring buffers**, executes real-time rolling anomaly detection, persists idempotently into **TimescaleDB**, and streams live mission telemetry over **ZeroMQ**, **HTTP/SSE**, **Prometheus**, and **Grafana**.

---

## Problem Statement

Satellite ground-segment telemetry systems face strict reliability, latency, and correctness constraints:

1. **Corrupted & hostile wire frames:** Radio downlinks introduce bit flips, truncation, out-of-order arrivals, duplicates, and sequence counter wraparounds across `16383 -> 0` — unsafe `reinterpret_cast` parsers risk undefined behavior and silent corruption.
2. **Low-latency contention:** Mutex-guarded queues stall ingestion under bursty multi-spacecraft feeds and trigger false sharing across CPU cores.
3. **Real-time anomaly noise vs. misses:** Static thresholds miss subtle sensor drift, spikes, slew-rate violations, and frozen ("stuck") sensors, while extreme outliers poison naive rolling averages.
4. **Database & operational safety:** Replayed frames must never duplicate rows, analytics/UI consumers must use least-privilege read-only credentials, and memory/concurrency safety must be proven automatically under sanitizers in CI.

`orbipulse` addresses all four with a zero-dependency portable C++20 core (`orbipulse_core`), Linux/POSIX ZeroMQ + TimescaleDB + HTTP/SSE adapters (`orbipulse_io`), and a **6-job GitHub Actions CI pipeline** verifying **ASan/UBSan**, **TSan**, **`clang-tidy`**, **Release `-O3` benchmarks**, **live Docker Compose E2E**, and **`secgate`**.

---

## System Architecture

```mermaid
flowchart LR
    SIM["orbipulse_sim\n(ESOC-SAT-1 · EUMET-MET-2\nFault Injector)"] -->|"CCSDS Binary Frames\nZeroMQ PUB/SUB"| ING["orbipulse_engine\nIngest Loop"]
    ING -->|"Shard by (sc_id, apid)\nLock-Free SPSC Ring (4096)"| W0["Worker Shard 0..N-1\nDecode + CRC-16 + SeqTracker\n+ Rolling AnomalyDetector"]
    W0 -->|"Lock-Free SPSC\nOutput Ring (4096)"| SNK["Batch Sink Thread\n(256 items / 200ms)"]
    SNK -->|"libpq Prepared Statements\nON CONFLICT DO NOTHING\n(orbipulse_writer)"| TSDB[("TimescaleDB PG16\nHypertables + 1m Rollup")]
    API["HTTP/1.1 + SSE Server\n(:8080 · Mission Control UI)"] -->|"Read-Only Queries\n(orbipulse_ro)"| TSDB
    PROM["Prometheus\n(:9090)"] -. "Scrape /metrics" .-> API
    GRAF["Grafana\n(:3000)"] -. "Prometheus + orbipulse_ro" .-> PROM
    GRAF -. "SQL Panels" .-> TSDB
```

## Per-Frame Decoding & Anomaly Pipeline

```mermaid
flowchart TD
    RAW["Raw CCSDS Frame\n(Big-Endian, std::span)"] --> DEC{"Validate Header,\nLength, CRC-16 &\nFinite IEEE-754"}
    DEC -- "Invalid" --> ERR["Increment reason metric\nEmit packet_audit_events"]
    DEC -- "Valid" --> SEQ{"14-bit SequenceTracker\n(64-bit Sliding Bitmap)"}
    SEQ -- "Duplicate" --> DUP["Increment dup metric\nSuppress sample & anomaly"]
    SEQ -- "Gap / OOO / Stale" --> AUD["Emit audit event\nContinue evaluation"]
    SEQ -- "First / In-Order" --> DET["Per-(sc, channel) AnomalyDetector"]
    AUD --> DET
    DET --> R1["OUT_OF_LIMITS (CRITICAL)"]
    DET --> R2["ZSCORE_SPIKE (WARN > 3.5σ / CRIT > 5σ)"]
    DET --> R3["RATE_OF_CHANGE (|dx|/dt > max_slew)"]
    DET --> R4["STUCK_SENSOR (≥ 20 identical samples)"]
```

---

## Verified CI Benchmarks & Quality Gates (`v1.0.0`)

Every metric below was captured directly from GitHub Actions CI run [`51947890195`](https://github.com/AzizGharbi07/orbipulse/actions/runs/51947890195) (`ubuntu-latest`, Release `-O3`).

### Throughput & Latency Benchmarks (`orbipulse_bench`)

| Benchmark | Workload | Throughput | Latency / Notes |
| --- | --- | ---: | --- |
| **CRC-16/CCITT-FALSE** | `76 B` frame × `1,000,000` | **`522.77 MB/s`** | **`138.64 ns/frame`** |
| **CCSDS Frame Decode** | `48 B` (4 samples) × `500,000` | **`9,385,260.7 frames/s`** | `p50=175.0 ns` · `p95=179.0 ns` · **`p99=180.0 ns`** |
| **SPSC Ring Cross-Thread** | `2,000,000` items (64B aligned) | **`491.01 M ops/s`** | `4.07 ms` total |
| **Full Pipeline (`workers=1`)** | `100,000` pkt (`2` samples/pkt) | `2,113,310.2 pkt/s` (`4,226,620.3 samples/s`) | `avg_lat=1,026.8 µs` · `drops=53,895` |
| **Full Pipeline (`workers=2`)** | `100,000` pkt (`2` samples/pkt) | `2,064,626.3 pkt/s` (`4,129,252.5 samples/s`) | `avg_lat=845.7 µs` · `drops=728` |
| **Full Pipeline (`workers=4`)** | `100,000` pkt (`2` samples/pkt) | **`1,735,111.4 pkt/s`** (`3,470,222.9 samples/s`) | **`avg_lat=610.9 µs` (−40.5%)** · **`drops=0`** |

> *Under an unthrottled 100k-packet burst with 4 shards, sharding eliminates every ring-buffer drop (`drops=0`) and cuts average end-to-end queuing+processing latency by 40.5% compared to a single worker.*

### Automated Evaluation Gate (`orbipulse_eval`)

Verified identically under **Release `-O3`**, **GCC ASan/UBSan**, and **Clang TSan**:

| Metric | Result | Gate |
| --- | ---: | --- |
| **Fault Detection (`TP=16`, `FN=0`, `FP=0`)** | **`Precision=1.0000` · `Recall=1.0000` · `F1=1.0000`** | `>= 0.98` |
| **CRC-16 Corruption Rejection** | **`3/3 (100.0%)`** | `100%` |
| **Duplicate Suppression** | **`2/2 (100.0%)`** | `100%` |
| **Out-of-Order Detection** | **`1/1 (100.0%)`** | `>= 100%` |
| **Sequence Gap Detection** | **`5/1` (includes 3 CRC-dropped + 1 OOO + 1 injected gap)** | `>= 1` |
| **Ring Buffer Drops** | **`ingest=0`, `output=0`** | `0` |

### 6-Job CI Pipeline & Live E2E Proof

| CI Job | Verified Checks |
| --- | --- |
| `gcc-asan-ubsan` | `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror`, LeakSanitizer + ASan + UBSan, 15/15 Catch2 tests + 250k SPSC stress test + `orbipulse_eval` |
| `clang-tsan` | Clang ThreadSanitizer (`halt_on_error=1`), zero data races across lock-free rings & sharded workers + `orbipulse_eval` |
| `clang-tidy` | Static analysis with `bugprone-*` and `clang-analyzer-*` as errors |
| `release-benchmarks` | `-O3` `orbipulse_eval` + `orbipulse_bench` |
| `integration-e2e` | Full Docker Compose stack: `Decoded frames reached: 724`, `TimescaleDB samples=856 anomalies=127 hypertables=3`, idempotency replay **`INSERT 0 0`**, **`orbipulse_ro DELETE denied`**, Prometheus target `up`, Grafana `database: ok` |
| `security-gate` | [`AzizGharbi07/secgate@v1`](https://github.com/AzizGharbi07/secgate) (`secrets,container,openapi`): `60` files in `32 ms`, **`CRITICAL=0 HIGH=0`** (`gate_passed=true`, `MEDIUM=1 LOW=1`) |

---

## Engineering Choices & Tradeoffs

| Decision | Choice | Why / Tradeoff |
| --- | --- | --- |
| **Binary Parsing** | `std::span` + `std::bit_cast` | Strict big-endian decoding with zero `reinterpret_cast`, avoiding alignment UB and endianness bugs across x86-64/ARM64. |
| **Concurrency** | Sharded SPSC Ring Buffers | Partitioning by `(spacecraft_id, apid)` keeps each stream's sequence tracker and rolling anomaly state single-threaded with zero mutexes and cache-line-padded atomic indices (`alignas(64)`). |
| **Baseline Purity** | Outlier Isolation | `OUT_OF_LIMITS`, critical Z-score spikes, and slew violations do not update the rolling Welford baseline window so a single fault cannot mask the next anomaly. |
| **Database Discipline** | TimescaleDB + Prepared Statements | Composite PKs including the partitioning timestamp enable hypertables + `ON CONFLICT DO NOTHING` idempotency; `libpq` `PQprepare`/`PQexecPrepared` eliminates SQL injection; passwords are injected at runtime via `psql -v`. |
| **Least Privilege** | `orbipulse_writer` vs. `orbipulse_ro` | Writer holds only `SELECT, INSERT` (no `DELETE`/`DROP`); API queries and Grafana SQL panels use `orbipulse_ro` (`SELECT` only), verified in CI. |
| **Portable Core** | `orbipulse_core` vs. `orbipulse_io` | Core protocol, ring buffer, anomaly detector, metrics, eval, and benchmarks have zero external runtime deps and compile cleanly on both Windows MSVC 2022 and Linux GCC/Clang. |

---

## Quickstart

### 1. Docker Compose (Full Ground-Segment Stack)

```bash
cp .env.example .env
# Set strong passwords in .env, then start TimescaleDB, migrations, engine, sim, Prometheus & Grafana:
docker compose up -d --build
```

- **Mission Control UI (HTTP/SSE):** http://127.0.0.1:8080/
- **Prometheus Metrics & Targets:** http://127.0.0.1:9090/
- **Grafana Dashboard (`orbipulse_ro` + Prometheus):** http://127.0.0.1:3000/

### 2. Local CMake Build, Tests, Eval & Benchmarks

```bash
cmake --preset release
cmake --build --preset release --parallel
ctest --preset release
./build/release/orbipulse_eval
./build/release/orbipulse_bench
```

### 3. Sanitizer Runs (Linux GCC / Clang)

```bash
make asan   # GCC AddressSanitizer + UndefinedBehaviorSanitizer
make tsan   # Clang ThreadSanitizer
```

---

## API Endpoints (`api/openapi.yaml`)

| Method & Path | Auth | Description |
| --- | --- | --- |
| `GET /healthz` | Public | Liveness probe (`X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`) |
| `GET /readyz` | Public | Readiness probe verifying `orbipulse_ro` TimescaleDB connectivity |
| `GET /metrics` | Public | Prometheus exposition (frame/error/seq/anomaly/drop counters & latency histogram) |
| `GET /api/v1/status` | Optional Bearer | Live JSON snapshot of engine counters |
| `GET /api/v1/channels` | Optional Bearer | Configured `ESOC-SAT-1` / `EUMET-MET-2` channel catalog & limits |
| `GET /api/v1/anomalies?limit=25` | Optional Bearer | Recent detected anomalies from TimescaleDB (`orbipulse_ro`) |
| `GET /api/v1/stream` | Optional Bearer | Server-Sent Events (`text/event-stream`) live telemetry feed |
| `GET /` | Public | Built-in dark-mode Mission Control dashboard |

---

## Configured Spacecraft Channels

| Spacecraft | APID | Channel ID | Name | Engineering Limits | Max Slew Rate |
| --- | --- | --- | --- | --- | --- |
| `ESOC-SAT-1` (`0x0E5A`) / `EUMET-MET-2` (`0x0E5B`) | `0x101` (EPS) | `1001` | `eps_bus_voltage` | `[24.0, 32.0] V` | `12.0 V/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x101` (EPS) | `1002` | `eps_solar_current` | `[0.0, 18.0] A` | `25.0 A/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x102` (AOCS) | `2001` | `aocs_rw_rpm` | `[500, 5500] rpm` | `4000 rpm/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x102` (AOCS) | `2002` | `aocs_star_tracker_err` | `[0, 50] arcsec` | `80 arcsec/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x103` (Thermal) | `3001` | `thm_battery_temp` | `[-10, 45] C` | `18.0 C/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x103` (Thermal) | `3002` | `thm_optic_temp` | `[-30, 35] C` | `15.0 C/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x104` (Comms RF) | `4001` | `rf_sband_snr` | `[6.0, 35.0] dB` | `30.0 dB/s` |
| `ESOC-SAT-1` / `EUMET-MET-2` | `0x104` (Comms RF) | `4002` | `rf_pa_temp` | `[-15, 65] C` | `20.0 C/s` |

## License

[MIT](LICENSE)
