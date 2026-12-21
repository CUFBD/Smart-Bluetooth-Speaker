#pragma once

#include "ipc.h"
#include <algorithm>
#include <cstring>
#include <string_view>

struct SpeakerState {
    bool connected{}, discoverable{true}, streaming{}, kws_disable_on_bt{};
    unsigned vol_pct{75};
    int play_state{}, pos_ms{}, len_ms{};
    char peer_name[64]{}, title[256]{}, artist[128]{}, album[128]{};
    char ai_status[128]{"等待唤醒"}, asr_text[512]{}, llm_text[2048]{};

    bool playing() const { return connected && (play_state == 1 || streaming); }
    bool active() const {
        const std::string_view status(ai_status);
        return playing() || status.find("聆听") != status.npos ||
               status.find("回答") != status.npos || status.find("追问") != status.npos;
    }
    int progress() const {
        if (!connected || len_ms <= 0) return 0;
        return static_cast<int>(100LL * std::clamp(pos_ms, 0, len_ms) / len_ms);
    }

    bool apply(const xz_ipc_msg_t &msg) {
        switch (msg.type) {
        case IPC_BT_STATE:
            connected = msg.connected;
            discoverable = msg.discoverable;
            streaming = msg.streaming;
            play_state = msg.arg2;
            vol_pct = std::min<unsigned>(msg.vol_pct, 100);
            assign(peer_name, field(msg.peer_name));
            if (!connected) {
                title[0] = artist[0] = album[0] = 0;
                pos_ms = len_ms = 0;
            }
            return true;
        case IPC_BT_TRACK:
            assign(title, field(msg.text));
            assign(artist, field(msg.artist));
            assign(album, field(msg.album));
            if (msg.arg2 > 0 || !connected) len_ms = msg.arg2;
            return true;
        case IPC_BT_POS:
            pos_ms = msg.arg1;
            if (msg.arg2 > 0) len_ms = msg.arg2;
            return true;
        case IPC_AI_TEXT:
            if (msg.seq == AI_TEXT_STATUS) assign(ai_status, field(msg.text));
            else if (msg.seq == AI_TEXT_ASR) {
                assign(asr_text, field(msg.text), "你：");
                llm_text[0] = 0;
            } else if (msg.seq == AI_TEXT_LLM) append(field(msg.text));
            else return false;
            return true;
        default:
            return false;
        }
    }

private:
    using View = std::string_view;

    template<size_t N> static View field(const char (&buf)[N]) {
        return {buf, strnlen(buf, N)};
    }

    template<size_t N> static void assign(char (&dst)[N], View text, View prefix = {}) {
        const size_t offset = prefix.size();
        if (offset >= N) return;
        if (offset) std::memcpy(dst, prefix.data(), offset);
        size_t n = std::min(text.size(), N - 1 - offset);
        while (n && n < text.size() && (text[n] & 0xc0) == 0x80) --n;
        if (n) std::memcpy(dst + offset, text.data(), n);
        dst[offset + n] = 0;
    }

    void append(View part) {
        if (part.empty()) return;
        constexpr View prefix = "小智：";
        View full(llm_text);
        View body = full.empty() ? full : full.substr(prefix.size());
        if (body.empty() || part.substr(0, body.size()) == body)
            assign(llm_text, part, prefix);
        else if (part.size() > body.size() || body.substr(body.size() - part.size()) != part) {
            if (full.size() + part.size() < sizeof(llm_text)) {
                std::memcpy(llm_text + full.size(), part.data(), part.size());
                llm_text[full.size() + part.size()] = 0;
            }
        }
    }
};
