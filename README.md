# `orbipulse` — Real-Time CCSDS Satellite Telemetry Stream Processor & Anomaly Engine

[![CI](https://github.com/AzizGharbi07/orbipulse/actions/workflows/ci.yml/badge.svg)](https://github.com/AzizGharbi07/orbipulse/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-3.22%2B-064F8C?logo=cmake&logoColor=white)
![Sanitizers](https://img.shields.io/badge/Sanitizers-ASan%20%7C%20UBSan%20%7C%20TSan-2ea44f)

A modern **C++20** ground-segment telemetry processor targeting Darmstadt's aerospace & systems cluster (ESA/ESOC, EUMETSAT, exocad). Decodes big-endian **CCSDS 133.0-B-2** binary satellite frames with **CRC-16/CCITT-FALSE**, tracks 14-bit sequence counters with wraparound/gap/duplicate/out-of-order handling, streams frames through **lock-free cache-line-aligned SPSC ring buffers**, runs real-time rolling anomaly detection, persists telemetry to **TimescaleDB**, and visualizes live streams via **HTTP/SSE**, **Prometheus**, and **Grafana**.

> **Status:** M1 bootstrap (`v0.1.0`). Protocol, lock-free pipeline, anomaly engine, ZeroMQ/TimescaleDB stack, and `v1.0.0` benchmarks are tracked in [GitHub Milestones](https://github.com/AzizGharbi07/orbipulse/milestones).

## Build & Test

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```
