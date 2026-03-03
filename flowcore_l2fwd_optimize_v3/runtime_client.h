#ifndef __FLOWCORE_RUNTIME_CLIENT_H__
#define __FLOWCORE_RUNTIME_CLIENT_H__

#include <stdint.h>

#include "runtime.h"

typedef int (*fc_runtime_exchange_fn)(const uint8_t *tx_payload,
                                      uint16_t tx_len,
                                      uint8_t *rx_payload,
                                      uint16_t *rx_len,
                                      uint32_t timeout_ms,
                                      void *arg);

enum fc_runtime_transport_kind {
    FC_RUNTIME_TRANSPORT_EXCHANGE_CB = 0,
    FC_RUNTIME_TRANSPORT_DPDK = 1,
    FC_RUNTIME_TRANSPORT_UNKNOWN = 0xff,
};

struct fc_runtime_client {
    fc_runtime_exchange_fn exchange;
    void *arg;
    uint8_t transport_kind;
    uint32_t req_seq;
    uint32_t timeout_ms;
    uint16_t session_id;
    uint64_t stat_retry;
    uint64_t stat_timeout_err;
    uint64_t stat_retx_fast;
    uint64_t stat_retx_recover;
    uint64_t stat_recover_round;
    uint64_t stat_mismatch_err;
    uint64_t stat_rx_err;
    uint64_t stat_pending_busy;
    uint32_t pending_active;
    uint32_t pending_req_id;
    uint8_t pending_opcode;
};

struct fc_runtime_client_stats {
    uint64_t retry;
    uint64_t timeout_err;
    uint64_t retx_fast;
    uint64_t retx_recover;
    uint64_t recover_round;
    uint64_t mismatch_err;
    uint64_t rx_err;
    uint64_t pending_busy;
};

struct fc_runtime_remote_mem {
    uint8_t peer_ip[16];
    uint16_t session_id;
    uint64_t vaddr;
    uint32_t size;
    uint32_t region_id;
    uint16_t generation;
    uint16_t total_chunks;
    uint16_t ack_window;
};

struct fc_runtime_query_result {
    uint32_t contiguous_chunks;
    uint32_t received_chunks;
    uint32_t region_size;
    uint16_t total_chunks;
    uint16_t highest_seen_chunk;
    uint16_t epoch_id_echo;
};

struct fc_runtime_dpdk_transport;

int fc_runtime_client_init(struct fc_runtime_client *c,
                           fc_runtime_exchange_fn fn,
                           void *arg,
                           uint32_t timeout_ms);
int fc_runtime_client_init_dpdk(struct fc_runtime_client *c,
                                struct fc_runtime_dpdk_transport *dpdk,
                                uint32_t timeout_ms);
int fc_runtime_client_set_transport_kind(struct fc_runtime_client *c, uint8_t kind);
const char *fc_runtime_client_transport_name(const struct fc_runtime_client *c);

int fc_runtime_client_set_session(struct fc_runtime_client *c, uint16_t session_id);

int fc_runtime_client_remote_malloc(struct fc_runtime_client *c,
                                    const uint8_t peer_ip[16],
                                    uint32_t bytes,
                                    uint16_t ack_window,
                                    struct fc_runtime_remote_mem *out);

int fc_runtime_client_remote_write(struct fc_runtime_client *c,
                                   const struct fc_runtime_remote_mem *mem,
                                   const uint8_t *src,
                                   uint32_t len);
int fc_runtime_client_remote_write_unreliable(struct fc_runtime_client *c,
                                              const struct fc_runtime_remote_mem *mem,
                                              const uint8_t *src,
                                              uint32_t len);
int fc_runtime_client_remote_write_chunk_unreliable(struct fc_runtime_client *c,
                                                    const struct fc_runtime_remote_mem *mem,
                                                    const uint8_t *src,
                                                    uint32_t len,
                                                    uint16_t chunk_id);

int fc_runtime_client_remote_read(struct fc_runtime_client *c,
                                  const struct fc_runtime_remote_mem *mem,
                                  uint32_t offset,
                                  uint32_t len,
                                  uint8_t *out);

int fc_runtime_client_remote_free(struct fc_runtime_client *c,
                                  const struct fc_runtime_remote_mem *mem);
int fc_runtime_client_remote_commit(struct fc_runtime_client *c,
                                    const struct fc_runtime_remote_mem *mem,
                                    uint16_t epoch_id,
                                    uint16_t end_chunk,
                                    uint32_t *contiguous_chunks);
int fc_runtime_client_remote_query(struct fc_runtime_client *c,
                                   const struct fc_runtime_remote_mem *mem,
                                   struct fc_runtime_query_result *out);

int fc_runtime_client_write(struct fc_runtime_client *c,
                            const struct fc_runtime_remote_mem *mem,
                            const uint8_t *src,
                            uint32_t len);

int fc_runtime_client_read(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem,
                           uint32_t offset,
                           uint32_t len,
                           uint8_t *out);

int fc_runtime_client_free(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem);

void fc_runtime_client_get_stats(const struct fc_runtime_client *c,
                                 struct fc_runtime_client_stats *out);

#endif
