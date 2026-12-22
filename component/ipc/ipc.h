#ifndef IPC_H
#define IPC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XZ_SOCK_UI "/tmp/xz_ui.sock"
#define XZ_SOCK_AI "/tmp/xz_ai.sock"
#define XZ_SOCK_BT "/tmp/xz_bt.sock"

typedef enum {
    XZ_EP_NONE = 0,
    XZ_EP_UI   = 1,
    XZ_EP_AI   = 2,
    XZ_EP_BT   = 3,
} xz_ep_t;

typedef enum {
    IPC_SYS_SYNC_REQ = 1,   /* 启动/热重启时请求对端重播当前状态快照 */
    IPC_BT_STATE,           /* app_bt -> UI & AI: 连接/可发现/播放态/音频流/音量/手机名 */
    IPC_BT_TRACK,           /* app_bt -> UI & AI: 标题(歌词或歌名)/歌手/专辑/总时长 */
    IPC_BT_POS,             /* app_bt -> UI: 当前进度毫秒与总时长毫秒 */
    IPC_BT_CMD,             /* UI/AI  -> app_bt: 播放/暂停/上下曲/音量/断开/可发现 */
    IPC_AI_FOCUS_ACQUIRE,   /* app_ai -> app_bt: 申请音频焦点 (seq, arg2=PID, 旧版为0) */
    IPC_BT_FOCUS_ACK,       /* app_bt -> app_ai: 确认已降低音乐音量 (seq, arg1=was_playing) */
    IPC_AI_FOCUS_RELEASE,   /* app_ai -> app_bt: 归还焦点 (seq, arg1=xz_focus_policy_t) */
    IPC_UI_MANUAL_WAKE,     /* UI     -> app_ai: 屏幕一键唤醒或打断当前播报 */
    IPC_UI_KWS_MODE,        /* UI     -> app_ai: arg1=1 放歌期关闭离线唤醒; 0 严格词表 */
    IPC_AI_TEXT,            /* app_ai -> UI: seq=xz_ai_text_sub_t, text=内容 */
    IPC_SYS_HW_SYNC,        /* app_ai -> UI: arg1=vol_pct(-1不改), arg2=bri_pct(-1不改) */
    IPC_AI_FOCUS_KEEPALIVE, /* app_ai -> app_bt: 保活，避免长回复被 60s 焦点看门狗误释放 */
} xz_ipc_type_t;

typedef enum {
    BT_CMD_PLAY = 1,
    BT_CMD_PAUSE,
    BT_CMD_NEXT,
    BT_CMD_PREV,
    BT_CMD_VOL_UP,
    BT_CMD_VOL_DOWN,
    BT_CMD_DISCONNECT,
    BT_CMD_SET_DISC_ON,
    BT_CMD_SET_DISC_OFF,
} xz_bt_cmd_t;

typedef enum {
    FOCUS_RESUME_AUTO = 0,
    FOCUS_STAY_PAUSED = 1,
    FOCUS_FORCE_PLAY  = 2,
} xz_focus_policy_t;

typedef enum {
    AI_TEXT_STATUS = 0,
    AI_TEXT_ASR    = 1,
    AI_TEXT_LLM    = 2,
} xz_ai_text_sub_t;

/* 单一扁平数据报载荷 (~1.3KB，栈上零分配、天然消息边界无粘包) */
typedef struct {
    uint32_t type;          /* xz_ipc_type_t */
    uint32_t sender;        /* xz_ep_t */
    uint32_t seq;           /* 焦点序号 或 xz_ai_text_sub_t */
    int32_t  arg1;          /* cmd / policy / was_playing / pos_ms / vol_pct / disable_on_bt */
    int32_t  arg2;          /* len_ms / bri_pct / play_state */
    uint8_t  connected;
    uint8_t  discoverable;
    uint8_t  streaming;
    uint8_t  vol_pct;
    char     peer_name[64];
    char     artist[128];
    char     album[128];
    char     text[1024];    /* 曲目title/实时歌词 或 AI状态/识别/回复文本 */
} xz_ipc_msg_t;

int  xz_ipc_init(xz_ep_t self_ep);
/* Stop and join the single receiver before destroying its borrowed fd. */
void xz_ipc_destroy(void);
int  xz_ipc_fd(void);
int  xz_ipc_send(xz_ep_t dst, const xz_ipc_msg_t *msg);
void xz_ipc_broadcast_others(const xz_ipc_msg_t *msg);
int  xz_ipc_recv(xz_ipc_msg_t *out);
int  xz_ipc_poll_recv(xz_ipc_msg_t *out, int timeout_ms);
void xz_ipc_request_sync(void);
void xz_ipc_send_bt_cmd(xz_bt_cmd_t cmd);

/* 保持与原 app_ai 调用点直接兼容的便捷接口 */
int  ipc_init(void);
void ipc_destroy(void);
void ipc_send_status_to_ui(const char *status);
void ipc_send_asr_result_to_ui(const char *text);
void ipc_send_llm_reply_to_ui(const char *text, const char *emotion);

#ifdef __cplusplus
}
#endif

#endif /* IPC_H */
