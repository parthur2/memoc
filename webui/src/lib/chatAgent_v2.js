// webui/src/lib/chatAgent_v2.js —— 新 Agent 架构的 webview 接入点
// 当前是占位实现:通过 window.chatAgentMode = 'v2' 标志告诉 UI 用新 Agent
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function isV2Enabled() {
    if (typeof window === 'undefined') return false;
    return window.__memoc_agent_v2 === true;
}

// 启用 v2(前端调用)
export function enableV2() {
    if (typeof window !== 'undefined') {
        window.__memoc_agent_v2 = true;
    }
}

// V2 入口: 通过 IPC 调 C++ 新 Agent
// 占位:实际 IPC 需要在 midware/bridge_chat_cmds.cpp 实现 agent_v2_chat
export async function replyV2(text, sessionId) {
    // 临时 stub: 直接返回帮助
    return {
        sessionId,
        kind: 'local',
        content: 'agent_v2 mode placeholder. Set up C++ IPC at midware/bridge_chat_cmds.cpp.\nInput: ' + text,
    };
}