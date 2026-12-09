# gui_type.py —— CDP 逐字打字的**唯一真源**（桌面端两个 E2E 共用：verify_gui_long_task / verify_gui_human_ops）
#
# 核心约束：windowsVirtualKeyCode 必须是**真实的 Windows VK 码**，不能拿 ord(ch) 顶替。
#   ord('!')=33 是 VK_HOME、ord('#')=35 是 VK_END、ord('%')=37 是 VK_PGDN、ord('^')=94 是 VK_POWER
#   ⇒ CDP 会把它当**功能键**处理：字符被吞 + 光标跳到行首/行尾 ⇒ 整串顺序错乱。
#   （实测 2026-10-20：'!#$%' 丢失且前 20 个字符被甩到末尾。）
#   Shift 符号必须给「物理键的 VK + code + modifiers=Shift」。
#
# 换行：CDP 的 dispatchKeyEvent 的 text 参数不插入换行（只认单个可打印字符），
#   '\n' 会被静默丢掉；textarea 的真人换行路径是 **Shift+Enter**（Composer 只在 !e.shiftKey 时发送）。
import asyncio

# 不带 Shift 的 ASCII 标点 → Windows OEM 区 VK
_VK_PUNCT = {
    " ": 32, "`": 192, "-": 189, "=": 187, "[": 219, "]": 221, "\\": 220,
    ";": 186, "'": 222, ",": 188, ".": 190, "/": 191,
}
# 物理键位 code（浏览器按 code+key 判定字符，缺了会丢字）
_CODE_PUNCT = {
    " ": "Space", "`": "Backquote", "-": "Minus", "=": "Equal", "[": "BracketLeft",
    "]": "BracketRight", "\\": "Backslash", ";": "Semicolon", "'": "Quote",
    ",": "Comma", ".": "Period", "/": "Slash",
}
# 需要 Shift 的符号 → (vk, code, 未加 Shift 时的字符)
_SHIFT_SYMBOLS = {
    "~": (192, "Backquote", "`"), "!": (49, "Digit1", "1"), "@": (50, "Digit2", "2"),
    "#": (51, "Digit3", "3"), "$": (52, "Digit4", "4"), "%": (53, "Digit5", "5"),
    "^": (54, "Digit6", "6"), "&": (55, "Digit7", "7"), "*": (56, "Digit8", "8"),
    "(": (57, "Digit9", "9"), ")": (48, "Digit0", "0"), "_": (189, "Minus", "-"),
    "+": (187, "Equal", "="), "{": (219, "BracketLeft", "["), "}": (221, "BracketRight", "]"),
    "|": (220, "Backslash", "\\"), ":": (186, "Semicolon", ";"), "<": (188, "Comma", ","),
    ">": (190, "Period", "."), "?": (191, "Slash", "/"), '"': (222, "Quote", "'"),
}

MOD_SHIFT = 8


def key_of(ch):
    """字符 → (vk, code, modifiers, unmodified_text)；非 ASCII 返回 (0, "", 0, ch)。"""
    if len(ch) != 1:
        return 0, "", 0, ch
    if ch in _SHIFT_SYMBOLS:
        vk, code, raw = _SHIFT_SYMBOLS[ch]
        return vk, code, MOD_SHIFT, raw
    if not ch.isascii():
        return 0, "", 0, ch
    if ch in _VK_PUNCT:
        return _VK_PUNCT[ch], _CODE_PUNCT[ch], 0, ch
    if ch.isalpha():
        return ord(ch.upper()), "Key" + ch.upper(), 0, ch
    if ch.isdigit():
        return ord(ch), "Digit" + ch, 0, ch
    return 0, "", 0, ch


async def type_text(cdp, text, interval=0.05):
    """逐字敲：普通字符 keyDown(+text)+keyUp；换行走 Shift+Enter（真人换行路径）。"""
    for ch in text:
        if ch == "\n":
            for kind in ("keyDown", "keyUp"):
                await cdp.call("Input.dispatchKeyEvent",
                               {"type": kind, "key": "Enter", "code": "Enter",
                                "text": "\r", "unmodifiedText": "\r",
                                "windowsVirtualKeyCode": 13, "nativeVirtualKeyCode": 13,
                                "modifiers": MOD_SHIFT})
            await asyncio.sleep(interval)
            continue
        vk, code, mods, raw = key_of(ch)
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": "keyDown", "text": ch, "unmodifiedText": raw,
                        "key": ch, "code": code, "modifiers": mods,
                        "windowsVirtualKeyCode": vk, "nativeVirtualKeyCode": vk})
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": "keyUp", "key": ch, "code": code, "modifiers": mods,
                        "windowsVirtualKeyCode": vk, "nativeVirtualKeyCode": vk})
        await asyncio.sleep(interval)


# 输入框当前内容（Composer 的 textarea）。
JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""


async def clear_input(cdp):
    """清空输入框（Ctrl+A → Delete）。"""
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "a", "code": "KeyA",
                        "windowsVirtualKeyCode": 65, "nativeVirtualKeyCode": 65,
                        "modifiers": 2})
    await asyncio.sleep(0.1)
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "Delete", "code": "Delete",
                        "windowsVirtualKeyCode": 46, "nativeVirtualKeyCode": 46})
    await asyncio.sleep(0.15)


async def type_and_verify(cdp, text, retries=2, on_warn=None):
    """逐字敲 + 校验；**丢字就清空重敲**（最多 retries 次）。

    🔴 为什么要有这一层：`type_text` 是 50ms/字 的连打，遇上 React 受控输入框
    会偶发丢字（实测 400 字的任务书掉了 10 来个字 ⇒ 任务书残缺 ⇒ 模型按残缺指令跑，
    闸门还会先判「逐字敲进去的字进了输入框」红）。丢字是**测试写法**的问题，
    不是产品的锅 —— 补一层重敲就够，不必让每个任务书都短到看不出效果。
    """
    for attempt in range(retries + 1):
        await type_text(cdp, text)
        val = await cdp.ev(JS_VALUE)
        if val == text:
            return val
        if on_warn:
            on_warn("第 %d 次逐字敲有丢字（长度 %s ≠ %s），清空重敲"
                    % (attempt + 1, len(val or ""), len(text)))
        await clear_input(cdp)
    return await cdp.ev(JS_VALUE)
