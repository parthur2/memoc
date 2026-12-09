// product/dialog/dialog_session.h —— 多轮会话持久化(基于新 storage)
#pragma once

#include <vector>

#include "infra/entity/message.h"

namespace agent::product {

class DialogSession {
public:
    // 加载历史(从新 storage::Storage 读)
    //   pid: 所属项目 id(定位 project 库);<=0 表示不读库(单轮/测试场景)
    //   cid: 会话 conversation id
    bool load(long long pid, long long cid, std::string* err);
    // 落盘
    bool save(std::string* err);
    // 重置(清空)
    void reset(long long cid);

    std::vector<agent::infra::Message>& all();
    void set(std::vector<agent::infra::Message> msgs);
    void push(agent::infra::Message msg);

long long cid_ = 0;
    std::vector<agent::infra::Message> messages_;
};

}  // namespace agent::product