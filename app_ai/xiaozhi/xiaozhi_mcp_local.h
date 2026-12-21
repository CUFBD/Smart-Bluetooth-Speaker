#ifndef XIAOZHI_MCP_LOCAL_H
#define XIAOZHI_MCP_LOCAL_H

#include "cJSON.h"
#include "ipc.h"
#include "xiaozhi_client.h"

#ifdef __cplusplus
extern "C" {
#endif

void xiaozhi_mcp_update_bt_state(const xz_ipc_msg_t *msg);
void xiaozhi_mcp_update_bt_track(const xz_ipc_msg_t *msg);
void xiaozhi_mcp_handle_message(xiaozhi_client_t *client, cJSON *json);

#ifdef __cplusplus
}
#endif

#endif /* XIAOZHI_MCP_LOCAL_H */
