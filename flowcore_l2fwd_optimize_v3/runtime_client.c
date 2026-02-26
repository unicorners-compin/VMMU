#include <arpa/inet.h>
#include <endian.h>
#include <string.h>

#include "runtime_client.h"

static void hdr_hton(struct fc_runtime_hdr *h)
{
    h->magic = htonl(h->magic);
    h->flags = htons(h->flags);
    h->req_id = htonl(h->req_id);
    h->status = htonl(h->status);
    h->vaddr = htobe64(h->vaddr);
    h->offset = htonl(h->offset);
    h->size = htonl(h->size);
    h->region_id = htonl(h->region_id);
    h->generation = htons(h->generation);
    h->chunk_id = htons(h->chunk_id);
    h->total_chunks = htons(h->total_chunks);
    h->data_len = htons(h->data_len);
    h->ack_window = htons(h->ack_window);
    h->session_id = htons(h->session_id);
}

static void hdr_ntoh(struct fc_runtime_hdr *h)
{
    h->magic = ntohl(h->magic);
    h->flags = ntohs(h->flags);
    h->req_id = ntohl(h->req_id);
    h->status = ntohl(h->status);
    h->vaddr = be64toh(h->vaddr);
    h->offset = ntohl(h->offset);
    h->size = ntohl(h->size);
    h->region_id = ntohl(h->region_id);
    h->generation = ntohs(h->generation);
    h->chunk_id = ntohs(h->chunk_id);
    h->total_chunks = ntohs(h->total_chunks);
    h->data_len = ntohs(h->data_len);
    h->ack_window = ntohs(h->ack_window);
    h->session_id = ntohs(h->session_id);
}

static int runtime_exchange(struct fc_runtime_client *c,
                            struct fc_runtime_hdr *req_h,
                            const uint8_t *req_data,
                            struct fc_runtime_hdr *resp_h,
                            uint8_t *resp_data,
                            int expect_resp)
{
    uint8_t tx[FC_RUNTIME_PAYLOAD_LEN];
    uint8_t rx[FC_RUNTIME_PAYLOAD_LEN];
    uint16_t rx_len = 0;
    struct fc_runtime_hdr net_h;
    int err;

    if (!c || !c->exchange || !req_h)
        return FC_RUNTIME_EINVAL;

    memset(tx, 0, sizeof(tx));
    net_h = *req_h;
    hdr_hton(&net_h);
    memcpy(tx, &net_h, sizeof(net_h));
    if (req_data)
        memcpy(tx + FC_RUNTIME_HDR_LEN, req_data, FC_RUNTIME_DATA_MAX);

    err = c->exchange(tx, FC_RUNTIME_PAYLOAD_LEN, rx, &rx_len, c->timeout_ms, c->arg);
    if (err != 0)
        return err;

    if (!expect_resp)
        return FC_RUNTIME_OK;

    if (rx_len != FC_RUNTIME_PAYLOAD_LEN)
        return FC_RUNTIME_ENOTFOUND;

    memcpy(resp_h, rx, sizeof(*resp_h));
    hdr_ntoh(resp_h);
    if (resp_data && resp_h->data_len > 0 && resp_h->data_len <= FC_RUNTIME_DATA_MAX)
        memcpy(resp_data, rx + FC_RUNTIME_HDR_LEN, resp_h->data_len);

    return (int)resp_h->status;
}

int fc_runtime_client_init(struct fc_runtime_client *c,
                           fc_runtime_exchange_fn fn,
                           void *arg,
                           uint32_t timeout_ms)
{
    if (!c || !fn)
        return FC_RUNTIME_EINVAL;
    memset(c, 0, sizeof(*c));
    c->exchange = fn;
    c->arg = arg;
    c->timeout_ms = timeout_ms == 0 ? 100 : timeout_ms;
    c->req_seq = 1;
    c->session_id = 1;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_set_session(struct fc_runtime_client *c, uint16_t session_id)
{
    if (!c || session_id == 0)
        return FC_RUNTIME_EINVAL;
    c->session_id = session_id;
    c->req_seq = 1;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_remote_malloc(struct fc_runtime_client *c,
                                    const uint8_t peer_ip[16],
                                    uint32_t bytes,
                                    uint16_t ack_window,
                                    struct fc_runtime_remote_mem *out)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !peer_ip || !out || bytes == 0)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_REMOTE_MALLOC;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = c->req_seq++;
    req.session_id = c->session_id;
    memcpy(req.peer_ip, peer_ip, 16);
    req.size = bytes;
    req.ack_window = ack_window == 0 ? 64 : ack_window;

    err = runtime_exchange(c, &req, NULL, &resp, NULL, 1);
    if (err != FC_RUNTIME_OK)
        return err;

    memset(out, 0, sizeof(*out));
    memcpy(out->peer_ip, peer_ip, 16);
    out->session_id = c->session_id;
    out->vaddr = resp.vaddr;
    out->size = resp.size;
    out->region_id = resp.region_id;
    out->generation = resp.generation;
    out->total_chunks = resp.total_chunks;
    out->ack_window = resp.ack_window == 0 ? req.ack_window : resp.ack_window;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_write(struct fc_runtime_client *c,
                            const struct fc_runtime_remote_mem *mem,
                            const uint8_t *src,
                            uint32_t len)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    uint8_t chunk[FC_RUNTIME_DATA_MAX];
    uint32_t off = 0;
    uint16_t chunk_id = 0;
    uint16_t total_chunks;
    uint16_t win;
    int need_ack;
    int err;

    if (!c || !mem || !src || len == 0)
        return FC_RUNTIME_EINVAL;
    if (len > mem->size)
        return FC_RUNTIME_ERANGE;

    total_chunks = (uint16_t)((len + FC_RUNTIME_DATA_MAX - 1) / FC_RUNTIME_DATA_MAX);
    win = mem->ack_window == 0 ? 64 : mem->ack_window;

    while (off < len) {
        uint32_t n = len - off;
        if (n > FC_RUNTIME_DATA_MAX)
            n = FC_RUNTIME_DATA_MAX;

        memset(&req, 0, sizeof(req));
        req.magic = FC_RUNTIME_MAGIC;
        req.version = FC_RUNTIME_VERSION;
        req.opcode = FC_RUNTIME_OP_WRITE;
        req.req_id = c->req_seq++;
        req.session_id = mem->session_id;
        memcpy(req.peer_ip, mem->peer_ip, 16);
        req.vaddr = mem->vaddr;
        req.offset = off;
        req.size = mem->size;
        req.region_id = mem->region_id;
        req.generation = mem->generation;
        req.chunk_id = chunk_id;
        req.total_chunks = total_chunks;
        req.data_len = (uint16_t)n;
        req.ack_window = win;

        need_ack = (((chunk_id + 1u) % win) == 0u) || (off + n == len);
        if (need_ack)
            req.flags |= FC_RUNTIME_F_ACK;

        memset(chunk, 0, sizeof(chunk));
        memcpy(chunk, src + off, n);

        if (need_ack) {
            err = runtime_exchange(c, &req, chunk, &resp, NULL, 1);
            if (err != FC_RUNTIME_OK)
                return err;
        } else {
            err = runtime_exchange(c, &req, chunk, NULL, NULL, 0);
            if (err != FC_RUNTIME_OK)
                return err;
        }

        off += n;
        chunk_id++;
    }

    return FC_RUNTIME_OK;
}

int fc_runtime_client_read(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem,
                           uint32_t offset,
                           uint32_t len,
                           uint8_t *out)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem || !out || len == 0 || len > FC_RUNTIME_DATA_MAX)
        return FC_RUNTIME_EINVAL;
    if (offset > mem->size || len > mem->size - offset)
        return FC_RUNTIME_ERANGE;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_READ;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = c->req_seq++;
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.offset = offset;
    req.size = len;
    req.region_id = mem->region_id;
    req.generation = mem->generation;

    err = runtime_exchange(c, &req, NULL, &resp, out, 1);
    if (err != FC_RUNTIME_OK)
        return err;
    if (resp.data_len != len)
        return FC_RUNTIME_ERANGE;
    return FC_RUNTIME_OK;
}

int fc_runtime_client_free(struct fc_runtime_client *c,
                           const struct fc_runtime_remote_mem *mem)
{
    struct fc_runtime_hdr req;
    struct fc_runtime_hdr resp;
    int err;

    if (!c || !mem)
        return FC_RUNTIME_EINVAL;

    memset(&req, 0, sizeof(req));
    req.magic = FC_RUNTIME_MAGIC;
    req.version = FC_RUNTIME_VERSION;
    req.opcode = FC_RUNTIME_OP_FREE;
    req.flags = FC_RUNTIME_F_ACK;
    req.req_id = c->req_seq++;
    req.session_id = mem->session_id;
    memcpy(req.peer_ip, mem->peer_ip, 16);
    req.vaddr = mem->vaddr;
    req.size = mem->size;
    req.region_id = mem->region_id;
    req.generation = mem->generation;

    err = runtime_exchange(c, &req, NULL, &resp, NULL, 1);
    if (err != FC_RUNTIME_OK)
        return err;
    return FC_RUNTIME_OK;
}
