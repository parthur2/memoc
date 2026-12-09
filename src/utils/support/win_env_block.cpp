// win_env_block.cpp —— Windows 子进程环境块组装（父进程环境 + 覆盖/追加项）
#ifdef _WIN32

#include "win_env_block.h"

#include "text_util.h"

#include <algorithm>
#include <cwchar>
#include <windows.h>

namespace memoc::util {

namespace {

/// 读父进程环境（KEY=VALUE 列表，键名原样）。
std::vector<std::wstring> currentEnvPairs() {
    std::vector<std::wstring> out;
    LPWCH block = GetEnvironmentStringsW();
    if (!block) return out;
    for (LPWCH p = block; *p; p += wcslen(p) + 1) out.push_back(std::wstring(p));
    FreeEnvironmentStringsW(block);
    return out;
}

/// 拆 KEY=VALUE 的键名（没有 '=' ⇒ 空串）。
std::wstring keyOf(const std::wstring& pair) {
    const size_t eq = pair.find(L'=');
    return eq == std::wstring::npos ? std::wstring() : pair.substr(0, eq);
}

/// 两个键名是否同名（Windows 环境变量大小写不敏感）。
bool sameKey(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

}  // namespace

std::wstring parentEnvValueW(const std::string& key) {
    const std::wstring want = utf8ToWide(key);
    for (const std::wstring& pair : currentEnvPairs()) {
        if (!sameKey(keyOf(pair), want)) continue;
        const size_t eq = pair.find(L'=');
        return eq == std::wstring::npos ? std::wstring() : pair.substr(eq + 1);
    }
    return std::wstring();
}

std::wstring buildWinEnvBlock(const std::map<std::string, std::string>& overrides) {
    if (overrides.empty()) return std::wstring();
    std::vector<std::wstring> pairs = currentEnvPairs();
    for (const auto& kv : overrides) {
        const std::wstring key = utf8ToWide(kv.first);
        // 同名的**所有**大小写变体都要清掉再写：Windows 按大小写不敏感查环境变量，
        // 留下旧值就可能同时存在两个 PATH ⇒ 取到哪个不确定。
        pairs.erase(std::remove_if(pairs.begin(), pairs.end(),
                                   [&](const std::wstring& p) { return sameKey(keyOf(p), key); }),
                    pairs.end());
        pairs.push_back(key + L"=" + utf8ToWide(kv.second));
    }
    std::sort(pairs.begin(), pairs.end());
    std::wstring block;
    for (const auto& p : pairs) {
        block += p;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

}  // namespace memoc::util

#endif  // _WIN32
