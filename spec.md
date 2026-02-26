# VMMU Spec

## 1. Vision
Build a production-grade Flowcore Remote Memory Transport (RMT) over SRv6/DPDK that provides RDMA-like one-sided memory operations while preserving existing L2 forwarding behavior.

## 2. Product Goals
- Provide four core remote memory operations: `remote_malloc`, `write`, `read`, `free`.
- Keep wire format fixed at `1088B`: `64B control header + 1024B payload`.
- Ensure high-throughput data path with aligned `1024B` writes and AVX512 acceleration.
- Operate reliably under packet loss, reordering, duplication, and jitter.
- Be safe-by-default for production networks (authn/authz, replay protection, memory safety).

## 3. Non-Goals
- Full RoCE/iWARP verbs compatibility.
- NIC hardware offload dependency.
- Replacement of existing IPv4/IPv6/SRv6 forwarding control plane.

## 4. System Context
- `fc10` acts as sender client.
- `fc11` acts as remote runtime memory server.
- Runtime executes inside Flowcore (`l2fwd-plugin-host`) containers.
- Doorbell notifies host user-space service after complete region write.

## 5. Core Data Model
- `session_id`: identifies transport session between peers.
- `region_id + generation`: unique remote memory handle lifecycle.
- `peer_ip(128b) + vaddr(64b)`: logical target address form.
- `chunk_id + total_chunks`: chunked transfer index model.
- `ack_window`: sliding window ACK cadence.

## 6. Protocol Requirements
- Mandatory opcodes: `remote_malloc(1)`, `write(2)`, `read(3)`, `free(4)`.
- All messages carry fixed-size runtime control header in first `64B`.
- `write` payload must stay in data area only (`1024B` max per packet).
- `remote_malloc/free` must use `IPv6:vaddr` form in control metadata.
- `write` supports out-of-order delivery and duplicate suppression.
- `complete` ACK is emitted only when region is fully assembled.

## 7. Reliability & Flow Control
- Sliding window transport with cumulative and periodic ACK.
- Sender retransmission on timeout and duplicate-ACK signals.
- Receiver bitmap-based chunk tracking per region.
- Configurable retry budget and backoff policy.

## 8. Security Requirements
- Peer allowlist (IPv6 + interface scope).
- Control packet authentication (HMAC-based).
- Replay protection (`session_id + req_id + window`).
- Strict bounds checking on all memory operations.

## 9. Performance Targets (initial)
- Sustained throughput: line-rate constrained by NIC/CPU, with <10% protocol overhead.
- p99 write completion latency target: <= 2x baseline SRv6 forwarding latency under nominal load.
- Zero-copy is optional; aligned AVX512 copy for `1024B` chunks is required.

## 10. Observability
- Metrics: throughput, RTT, loss, retransmit count, reorder depth, duplicate count, completion latency, doorbell latency, memory watermarks.
- Structured logs must include: `session_id`, `region_id`, `generation`, `req_id`, `chunk_id`.

## 11. Milestones
- M1: Protocol + runtime correctness in container e2e loopback.
- M2: fc10 -> fc11 real link with sliding window and completion path.
- M3: reliability hardening under fault injection.
- M4: security hardening + SLO dashboard.
- M5: production readiness review.

## 12. Definition of Done
- All P0 issues closed.
- Soak test >= 24h no crash/no leak.
- Fault-injection test suite passing.
- Security checklist passing.
- Release notes and runbook published.
