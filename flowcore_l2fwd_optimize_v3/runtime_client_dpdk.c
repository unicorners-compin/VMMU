#include "runtime_client.h"
#include "runtime_dpdk_transport.h"

int fc_runtime_client_init_dpdk(struct fc_runtime_client *c,
                                struct fc_runtime_dpdk_transport *dpdk,
                                uint32_t timeout_ms)
{
    int err;
    if (!dpdk)
        return FC_RUNTIME_EINVAL;
    err = fc_runtime_client_init(c, fc_runtime_dpdk_exchange, dpdk, timeout_ms);
    if (err != FC_RUNTIME_OK)
        return err;
    c->transport_kind = FC_RUNTIME_TRANSPORT_DPDK;
    return FC_RUNTIME_OK;
}
