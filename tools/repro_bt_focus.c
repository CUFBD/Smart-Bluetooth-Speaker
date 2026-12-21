/* Linux host reproducer. Build with -ffunction-sections -fdata-sections -Wl,--gc-sections
 * and -Wl,--wrap=open as in docs/phase1-stability.md. No board required. */
#define main unused_app_bt_main
#include "../app_bt/main.c"
#undef main

/* Do not let the production GPIO writer touch host hardware. */
int __wrap_open(const char *path, int flags, ...) { (void)path; (void)flags; return -1; }
int xz_ipc_send(xz_ep_t dst, const xz_ipc_msg_t *msg) { (void)dst; (void)msg; return 0; }
void xz_ipc_broadcast_others(const xz_ipc_msg_t *msg) { (void)msg; }
void app_bt_audio_set_discoverable(bool on) { (void)on; }
static bool ducked;
void app_bt_audio_set_ducked(bool active) { ducked = active; }
bool app_bt_audio_is_connected(void) { return true; }

static unsigned int actions[APP_BT_CTRL_DISCONNECT + 1];

int app_bt_audio_ctrl(app_bt_ctrl_t cmd)
{
    if (cmd < APP_BT_CTRL_PLAY || cmd > APP_BT_CTRL_DISCONNECT)
        abort();
    actions[cmd]++;
    return 0;
}

static int run_case(const char *name, int playing, int next, int pause,
                    xz_focus_policy_t policy, unsigned int expected_play,
                    unsigned int expected_next)
{
    g_bt.connected = 1;
    memset(actions, 0, sizeof(actions));
    g_bt.streaming = playing;
    g_bt.play_state = playing ? BT_PLAYSTATE_PLAYING : 2;
    handle_focus_acquire(1);
    if (!ducked || actions[APP_BT_CTRL_PAUSE]) return 1;
    if (next)
        handle_bt_cmd(BT_CMD_NEXT);
    if (pause)
        handle_bt_cmd(BT_CMD_PAUSE);
    if (actions[APP_BT_CTRL_PAUSE] != (unsigned)pause) return 1;
    handle_focus_release(policy);
    int fail = ducked || actions[APP_BT_CTRL_PLAY] != expected_play ||
               actions[APP_BT_CTRL_NEXT] != expected_next ||
               actions[APP_BT_CTRL_PREV] != 0;
    printf("%s %s: release PLAY=%u NEXT=%u (expected PLAY=%u NEXT=%u)\n",
           fail ? "FAIL" : "PASS", name, actions[APP_BT_CTRL_PLAY],
           actions[APP_BT_CTRL_NEXT], expected_play, expected_next);
    return fail;
}

int main(void)
{
    int failures = 0;
    failures += run_case("continuous music", 1, 0, 0, FOCUS_RESUME_AUTO, 0, 0);
    failures += run_case("already paused", 0, 0, 0, FOCUS_RESUME_AUTO, 0, 0);
    failures += run_case("next only", 1, 1, 0, FOCUS_RESUME_AUTO, 0, 1);
    failures += run_case("pause only", 1, 0, 1, FOCUS_STAY_PAUSED, 0, 0);
    failures += run_case("next then pause", 1, 1, 1, FOCUS_STAY_PAUSED, 0, 0);
    return failures != 0;
}
