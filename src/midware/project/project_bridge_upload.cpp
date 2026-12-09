// project_bridge_upload.cpp —— 上传桥命令：粘贴 / 拖入的原始字节落到 memoc/tmp/upfiles。
#include "project_bridge_internal.h"
#include "../upload/upload_files.h"
#include "../../utils/support/base64.h"

#include <string>

namespace midware {

// save_upfile { data(base64), name } → { path, name, size }
// data 是文件原始字节的 base64；落盘后前端用 path 拼 <filelist src=...> 标签。
std::string cmdSaveUpfile(const Value& a, int reqId) {
    const std::string b64 = getStr(a, "data");
    const std::string name = getStr(a, "name");
    if (b64.empty()) return errRes("save_upfile: 缺 data", reqId);
    std::string raw;
    if (!memoc::util::base64Decode(b64, &raw))
        return errRes("save_upfile: data 不是合法 base64", reqId, "bad_base64");
    if (raw.size() > upload::kMaxFileBytes)
        return errRes("save_upfile: 文件超过 10MB", reqId, "too_large");
    std::string path;
    std::string err;
    if (!upload::saveUploadedBytes(raw, name, &path, &err))
        return errRes("save_upfile: " + err, reqId, "save_failed");
    Value o = obj();
    o.obj["path"] = str(path);
    o.obj["name"] = str(name);
    o.obj["size"] = num(static_cast<long long>(raw.size()));
    return okRes(std::move(o), reqId);
}

}  // namespace midware
