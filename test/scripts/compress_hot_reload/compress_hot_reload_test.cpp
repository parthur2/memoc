// compress_hot_reload_test.cpp —— 「改完 compress.yaml 立刻生效」的回归测试。
// 被测对象：src/utils/support/yaml_edit.h（定点改写）＋ src/agent/internal/internal_{registry,loader}.cpp（yaml → InternalDef）。
// 三段：A 真实 compress.yaml 能被解析 / B 改完重新加载即新模板（热生效）/ C 改这两段不动其它参数与注释。
#include "internal/internal_registry.h"
#include "internal/internal_loader.h"
#include "utils/support/yaml_edit.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>


// ---- 本测试的详细说明（需求原文 / 关键承诺 / 用法）----
// 需求原文：「获取到 compress.yaml 的内容，然后可以对 yaml 里的 system,prompt 内容进行编辑。
//          实时对话看上下文的压缩效果。」
// ⇒ 关键承诺是**热生效**：设置页保存后，**运行中的会话**下一次压缩就必须用新模板
//    （靠的是「每次压缩都 find("compress") 读注册表当前值」＋ 保存后 loadFromYaml 重载）。
// 被测对象：
//   src/utils/support/yaml_edit.h            —— 定点改写（只动 system / prompt 两段）
//   src/agent/internal/internal_registry.cpp —— 内部机制注册表（loadFromYaml 重载）
//   src/agent/internal/internal_loader.cpp   —— yaml → InternalDef
// 用法（🔴 不走 scripts/build.ps1）：
//   python tmp/p1_build.py --src test/scripts/compress_hot_reload --build-dir build/compress_hot_reload_test
//       --log-dir test/scripts/compress_hot_reload/_logs --no-c-compiler
//       --targets compress_hot_reload_test
//   ./build/compress_hot_reload_test/Release/compress_hot_reload_test.exe

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& what) {
    if (cond) { ++g_pass; std::printf("PASS  %s\n", what.c_str()); }
    else      { ++g_fail; std::printf("FAIL  %s\n", what.c_str()); }
    std::fflush(stdout);
}

void checkEq(const std::string& actual, const std::string& expected, const std::string& what) {
    if (actual == expected) {
        ++g_pass;
        std::printf("PASS  %s\n", what.c_str());
    } else {
        ++g_fail;
        std::printf("FAIL  %s\n        实际 [%s]\n        期望 [%s]\n",
                    what.c_str(), actual.c_str(), expected.c_str());
    }
    std::fflush(stdout);
}

bool readFile(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

bool writeFile(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(f);
}

std::string defSystem(const agent::internal::InternalDef& d) { return d.system; }

}  // namespace
// A. 真实 compress.yaml 能被解析成 InternalDef（system / prompt 非空、占位符还在）。
static bool testLoadRealYaml(const std::string& srcPath, std::string& outMarker) {
    std::printf("--- A. 真实 compress.yaml 能被解析 ---\n");
    agent::internal::InternalRegistry& reg = agent::internal::InternalRegistry::instance();
    std::string err;
    check(reg.loadFromYaml(srcPath, &err), "A1 loadFromYaml 真实 compress.yaml 成功");
    const agent::internal::InternalDef* d0 = reg.find("compress");
    check(d0 != nullptr, "A2 注册表里有 compress");
    if (!d0) return false;
    check(!d0->system.empty(), "A3 system 非空");
    check(!d0->prompt.empty(), "A4 prompt 非空");
    check(d0->prompt.find("{user_demand}") != std::string::npos, "A6 prompt 保住 {user_demand} 占位符");
    check(d0->prompt.find("{tool_results}") != std::string::npos, "A7 prompt 保住 {tool_results} 占位符");
    // 🔴 2026-10-26 口径：摘要长度要求**写死在 system 段**（30%-50%），不用占位符、不由代码算。
    check(d0->system.find("30%-50%") != std::string::npos, "A8 system 写死 30%-50% 的长度要求");
    check(d0->system.find("{") == std::string::npos, "A8b system 不含占位符（长度要求写死）");
    // 🔴 数值策略（开关 / 触发比例）真源 = base_config 的 compress 段 ⇒ yaml 里不该再有它们。
    check(d0->params.count("threshold_ratio") == 0, "A9 yaml 里没有 threshold_ratio（已移到 base_config）");
    check(d0->params.count("max_input_bytes") == 0, "A10 yaml 里没有 max_input_bytes（不做截断）");
    check(d0->params.count("max_chars") == 0, "A11 yaml 里没有 max_chars（长度写死在 prompt）");
    check(d0->params.count("enabled") == 0, "A12 yaml 里没有 enabled（已移到 base_config）");
    outMarker = d0->params.count("summary_marker") ? d0->params.at("summary_marker") : "";
    check(!outMarker.empty(), "A13 summary_marker 进了 params");
    return true;
}

// B. 改完 system/prompt 后重新 loadFromYaml ⇒ 注册表立刻是新模板（热生效）。
static bool testHotReload(const std::string& raw, std::string& outEdited2, const agent::internal::InternalDef*& outDef) {
    std::printf("--- B. 改完 yaml 重新加载 ⇒ 注册表立刻是新模板（热生效）---\n");
    agent::internal::InternalRegistry& reg = agent::internal::InternalRegistry::instance();
    std::string err;
    const std::string newSystem = "你是压缩助手（测试模板）。\n## 规则\n0. 只留要点。";
    const std::string newPrompt = "## 需求\n{user_demand}\n\n## 结果\n{tool_results}";
    std::string edited;
    std::string e1;
    check(memoc::util::replaceBlockScalar(raw, "system", newSystem, &edited, &e1),
          "B1 定点改写 system 成功");
    std::string edited2;
    check(memoc::util::replaceBlockScalar(edited, "prompt", newPrompt, &edited2, &e1),
          "B2 定点改写 prompt 成功");
    const std::string tmp = "compress_hot_reload_test.yaml";
    check(writeFile(tmp, edited2), "B3 写临时 yaml 成功");
    check(reg.loadFromYaml(tmp, &err), "B4 重新 loadFromYaml 成功");
    const agent::internal::InternalDef* d1 = reg.find("compress");
    check(d1 != nullptr, "B5 注册表里还有 compress");
    if (!d1) return false;
    checkEq(defSystem(*d1), newSystem, "B6 注册表里的 system 已是新模板（热生效）");
    checkEq(d1->prompt, newPrompt, "B7 注册表里的 prompt 已是新模板（热生效）");
    outEdited2 = edited2;
    outDef = d1;
    return true;
}

// C. 改 system/prompt 两段不动其它参数与文件里的注释。
static void testParamsUnchanged(const std::string& oldMarker, const agent::internal::InternalDef* d1, const std::string& edited2) {
    std::printf("--- C. 改这两段不动其它参数与注释 ---\n");
    const std::string newMarker = d1->params.count("summary_marker") ? d1->params.at("summary_marker") : "";
    checkEq(newMarker, oldMarker, "C1 summary_marker 没被改");
    check(edited2.find("# compress.yaml") != std::string::npos, "C3 文件头的注释还在");
}

int main() {
    const std::string srcPath = std::string(MEMOC_ROOT_DIR) + "/src/.memoc/agent/compress.yaml";
    std::string raw;
    if (!readFile(srcPath, &raw)) {
        std::printf("FAIL  读不到 %s\n", srcPath.c_str());
        return 1;
    }

    std::string oldMarker;
    if (!testLoadRealYaml(srcPath, oldMarker)) return 1;

    std::string edited2;
    const agent::internal::InternalDef* d1 = nullptr;
    if (!testHotReload(raw, edited2, d1)) return 1;

    testParamsUnchanged(oldMarker, d1, edited2);

    std::remove("compress_hot_reload_test.yaml");

    std::printf("\n%s  (PASS=%d FAIL=%d)\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}