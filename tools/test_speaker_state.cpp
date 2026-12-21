// g++ -std=c++17 -Icomponent/ipc tools/test_speaker_state.cpp -o /tmp/test_speaker_state
#include "../app/ui/speaker_state.hpp"
#include <cassert>

int main() {
    SpeakerState state;
    xz_ipc_msg_t msg{};
    assert(!state.active() && !state.progress());
    msg.type = IPC_BT_STATE;
    msg.connected = msg.streaming = 1;
    assert(state.apply(msg) && state.playing());
    msg.type = IPC_BT_POS;
    msg.arg1 = 250;
    msg.arg2 = 1000;
    assert(state.apply(msg) && state.progress() == 25);
    msg.arg1 = INT32_MAX;
    assert(state.apply(msg) && state.progress() == 100);
    msg.type = IPC_BT_TRACK;
    std::memset(msg.text, 'x', sizeof(msg.text));
    std::memcpy(msg.text + 254, "歌", 3);
    assert(state.apply(msg) && std::strlen(state.title) == 254);
    msg.type = IPC_BT_STATE;
    msg.connected = 0;
    assert(state.apply(msg) && !state.active() && !state.title[0] && !state.progress());

    msg.type = IPC_AI_TEXT;
    msg.seq = AI_TEXT_LLM;
    for (const auto *part : {"你", "你好", "好", "呀"}) {
        std::strcpy(msg.text, part);
        assert(state.apply(msg));
    }
    assert(!std::strcmp(state.llm_text, "小智：你好呀"));
    msg.seq = AI_TEXT_ASR;
    std::strcpy(msg.text, "暂停");
    assert(state.apply(msg) && !state.llm_text[0]);
    assert(!std::strcmp(state.asr_text, "你：暂停"));
    msg.seq = AI_TEXT_STATUS;
    std::strcpy(msg.text, "正在聆听");
    assert(state.apply(msg) && state.active());
}
