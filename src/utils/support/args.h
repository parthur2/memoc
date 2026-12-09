// args.h —— 轻量命令行参数 + 环境变量解析（header-only）
#pragma once

#include <cstdlib>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace agent {

// 取命令行参数为 UTF-8 数组（argc/argv 为 main 入参）；Windows 会把 ANSI(GBK) 还原为 UTF-8，
// 非 Windows 原样返回。
inline std::vector<std::string> utf8Args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv) {
        for (int i = 0; i < wargc; ++i) {
            int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
            if (n > 0) {
                out.emplace_back(n - 1, '\0');
                WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, out.back().data(), n, nullptr, nullptr);
            } else {
                out.emplace_back();
            }
        }
        LocalFree(wargv);
        return out;
    }
#endif
    (void)argc;
    for (int i = 0; i < argc; ++i) out.push_back(argv[i]);
    return out;
}

class Args {
public:
    Args() = default;
    Args(int argc, char** argv) { parse(argc, argv); }
    explicit Args(const std::vector<std::string>& argv) { parse(argv); }

    // 解析 argv。支持 --key=value 与 --key value；其余作位置参数。
    void parse(int argc, char** argv) {
        std::vector<std::string> v;
        for (int i = 0; i < argc; ++i) v.push_back(argv[i]);
        parse(v);
    }
    void parse(const std::vector<std::string>& argv) {
        for (size_t i = 1; i < argv.size(); ++i) {
            const std::string& a = argv[i];
            if (a.rfind("--", 0) != 0) { pos_.push_back(a); continue; }
            std::string key = a.substr(2);
            auto eq = key.find('=');
            if (eq != std::string::npos) {
                std::string val = key.substr(eq + 1);
                key = key.substr(0, eq);
                flags_[key] = val;
                order_.emplace_back(key, val);
            } else if (i + 1 < argv.size() && argv[i + 1].rfind("--", 0) != 0) {
                flags_[key] = argv[++i];
                order_.emplace_back(key, flags_[key]);
            } else {
                flags_[key] = "true";
                order_.emplace_back(key, "true");
            }
        }
    }

    // 同一 key 出现多次时收集全部值（按出现顺序），用于 --path=a --path=b 这类
    std::vector<std::string> getAll(const std::string& key) const {
        std::vector<std::string> out;
        for (const auto& kv : order_)
            if (kv.first == key) out.push_back(kv.second);
        return out;
    }

    bool has(const std::string& key) const {
        auto it = flags_.find(key);
        return it != flags_.end();
    }

    // 命令行 --key > 环境变量 env（非空时） > 默认 def
    std::string get(const std::string& key, const std::string& env,
                    const std::string& def = {}) const {
        auto it = flags_.find(key);
        if (it != flags_.end()) return it->second;
        if (!env.empty()) {
#ifdef _WIN32
            char* envBuf = nullptr; size_t envLen = 0;
            if (_dupenv_s(&envBuf, &envLen, env.c_str()) == 0 && envBuf) {
                std::string e(envBuf);
                free(envBuf);
                if (!e.empty()) return e;
            }
#else
            const char* e = std::getenv(env.c_str());
            if (e && *e) return e;
#endif
        }
        return def;
    }

    // getInt / getBool 把 get() 的结果转成整数 / 布尔；def 为缺省值。
    long long getInt(const std::string& key, const std::string& env, long long def) const {
        std::string v = get(key, env, "");
        if (v.empty()) return def;
        try { return std::stoll(v); } catch (...) { return def; }
    }

    bool getBool(const std::string& key, const std::string& env, bool def) const {
        std::string v = get(key, env, "");
        if (v.empty() || v == "true") return has(key) ? true : def;
        return (v == "1" || v == "true" || v == "yes" || v == "on");
    }

    // 第 idx 个位置参数；不足返回 def
    std::string positionalArg(size_t idx, const std::string& def = {}) const {
        return idx < pos_.size() ? pos_[idx] : def;
    }
    const std::vector<std::string>& positional() const { return pos_; }

    // 打印所有已解析标志（调试用）
    void dump() const {
        for (const auto& kv : flags_) std::fprintf(stderr, "  --%s = %s\n", kv.first.c_str(), kv.second.c_str());
    }

private:
    std::map<std::string, std::string> flags_;
    std::vector<std::pair<std::string, std::string>> order_;
    std::vector<std::string> pos_;
};

} // namespace agent
