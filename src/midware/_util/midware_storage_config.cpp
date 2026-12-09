// midware/_util/midware_storage_config.cpp —— midware 存储适配层:base_config / agent_config
// 承载配置项的 typed 读、钳位/枚举白名单校验与原值读写,统一落 config 表。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// ---- config(base_config / agent_config) ----
bool Store::ensureSchema(std::string* err) {
    return agent::storage::Storage::instance().configs().ensureSchema(err);
}
std::string Store::getStr(CfgTable t, const std::string& kp, const std::string& kn,
                          const std::string& def, CfgDiag* diag, const char* label) {
    if (diag) { diag->source = diagSource(); diag->present = kp + "." + kn; diag->fallback_used.clear(); }
    if (!agent::storage::Storage::instance().ok()) return def;
    NewCfgDiag nd;
    std::string v = agent::storage::Storage::instance().configs().getStr(
        toNew(t), kp.c_str(), kn.c_str(), def, newDiagOf(diag, &nd), label);
    mergeDiag(diag, nd);
    return v;
}
int Store::getInt(CfgTable t, const std::string& kp, const std::string& kn,
                  int def, CfgDiag* diag, const char* label) {
    if (diag) { diag->source = diagSource(); diag->present = kp + "." + kn; diag->fallback_used.clear(); }
    if (!agent::storage::Storage::instance().ok()) return def;
    NewCfgDiag nd;
    int v = agent::storage::Storage::instance().configs().getInt(
        toNew(t), kp.c_str(), kn.c_str(), def, newDiagOf(diag, &nd), label);
    mergeDiag(diag, nd);
    return v;
}
int Store::getIntClamped(CfgTable t, const std::string& kp, const std::string& kn,
                         int def, int lo, int hi, CfgDiag* diag, const char* label) {
    int v = getInt(t, kp, kn, def, diag, label);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}
bool Store::getBool(CfgTable t, const std::string& kp, const std::string& kn,
                    bool def, CfgDiag* diag, const char* label) {
    if (diag) { diag->source = diagSource(); diag->present = kp + "." + kn; diag->fallback_used.clear(); }
    if (!agent::storage::Storage::instance().ok()) return def;
    NewCfgDiag nd;
    bool v = agent::storage::Storage::instance().configs().getBool(
        toNew(t), kp.c_str(), kn.c_str(), def, newDiagOf(diag, &nd), label);
    mergeDiag(diag, nd);
    return v;
}
int Store::getEnum(CfgTable t, const std::string& kp, const std::string& kn,
                   int def, const std::vector<int>& allowed, CfgDiag* diag, const char* label) {
    int v = getInt(t, kp, kn, def, diag, label);
    if (std::find(allowed.begin(), allowed.end(), v) == allowed.end()) {
        if (diag) diag->fallback_used = "不在 allowed 集合,回退到 def";
        v = def;
    }
    return v;
}
std::string Store::getEnumStr(CfgTable t, const std::string& kp, const std::string& kn,
                               const std::string& def, const std::vector<std::string>& allowed,
                               CfgDiag* diag, const char* label) {
    std::string v = getStr(t, kp, kn, def, diag, label);
    if (std::find(allowed.begin(), allowed.end(), v) == allowed.end()) {
        if (diag) diag->fallback_used = "不在 allowed 字符串集合,回退到 def";
        v = def;
    }
    return v;
}
bool Store::getRaw(CfgTable t, const std::string& kp, const std::string& kn,
                   std::string* out, std::string* err) {
    return agent::storage::Storage::instance().configs().getRaw(toNew(t), kp, kn, out);
}
bool Store::setRaw(CfgTable t, const std::string& kp, const std::string& kn,
                   const std::string& val, const std::string& desc, std::string* err) {
    return agent::storage::Storage::instance().configs().setRaw(toNew(t), kp, kn, val, desc, err);
}
std::vector<std::string> Store::listPrefix(CfgTable t, const std::string& kp) {
    auto rows = agent::storage::Storage::instance().configs().listPrefix(toNew(t), kp);
    std::vector<std::string> out;
    out.reserve(rows.size());
    for (auto& r : out) (void)r;
    return out;
}

}  // namespace midware
