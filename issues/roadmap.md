# Issue Roadmap

## Epic A: Runtime Protocol
- A1: Define frozen wire header v1 (`64B`) and compatibility rules.
- A2: Session model (`session_id`, req ordering, replay window).
- A3: Implement remote_malloc/free lifecycle with generation safety.
- A4: Implement write/read semantics with `IPv6:vaddr` addressing.

## Epic B: Sliding Window Transport
- B1: Sender window manager and inflight map.
- B2: Receiver ACK policy (window ACK + complete ACK).
- B3: Retransmission timer and backoff strategy.
- B4: Reorder/duplicate handling via chunk bitmap.

## Epic C: Performance
- C1: AVX512 path validation and fallback benchmarking.
- C2: Batch TX/RX optimization and queue tuning.
- C3: Memory pool sizing and NUMA-aware placement.
- C4: Perf test suite (throughput, p95/p99 latency).

## Epic D: Security
- D1: Peer allowlist and interface binding policy.
- D2: HMAC auth for control packets.
- D3: Replay defense (`session_id + req_id + window`).
- D4: Bounds-check and fuzz tests for parser/runtime.

## Epic E: Host Doorbell Integration
- E1: Doorbell UNIX socket protocol and idempotency.
- E2: Host agent reference implementation.
- E3: Completion semantics and duplicate suppression.

## Epic F: Reliability & Ops
- F1: Fault injection tests (loss/reorder/dup/jitter).
- F2: Metrics and structured logs schema.
- F3: SLO dashboard and alert thresholds.
- F4: 24h soak and leak/stability validation.
