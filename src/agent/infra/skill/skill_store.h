// infra/skill/skill_store.h —— 技能索引：扫 <storageRoot>/skills/*/SKILL.md 的 frontmatter，按需读全文
// 对外只暴露**不可变快照**（shared_ptr<const vector<SkillEntry>>）与值语义的 find：
// 调用方拿到的快照在它自己用完前一定有效，不会被别的线程重建打断。
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace agent::infra::skill {

/// 一条技能索引项（来自 <skills>/<dir>/SKILL.md）。
struct SkillEntry {
    std::string name;         // 技能名（frontmatter name；缺省用目录名）
    std::string slug;         // 技能标识（frontmatter slug；缺省用目录名）
    std::string dirName;      // 技能目录名（匹配与卸载用）
    std::string rel;          // 相对技能根的路径（如 @命名空间/名字；同名技能靠它区分）
    std::string description;  // 一句话说明
    std::string emoji;        // 图标（frontmatter metadata.*.emoji，如 📦；没有则空串）
    std::string dir;          // 技能目录绝对路径
    std::string file;         // SKILL.md 绝对路径
};

/// 技能索引：扫 <storageRoot>/skills/*/SKILL.md ⇒ 进 prompt 清单 + 按需取全文。
class SkillStore {
public:
    static SkillStore& instance();

    /// 技能根目录（<storageRoot>/skills）。
    static std::string skillsDir();

    /// 立刻重扫索引（装完/删掉技能后调用），锁内换快照。
    void refresh();

    /// 当前索引快照（技能目录有增删时自动重建；读到的快照全程有效）。
    std::shared_ptr<const std::vector<SkillEntry>> snapshot();

    /// 按名字找技能（技能名 / slug / 目录名任一命中，大小写不敏感）；找不到返回空。
    std::optional<SkillEntry> find(const std::string& name);

    /// prompt 清单文本（渲染 {skills_block}）：每行「name：description」。
    std::string listBlock();

    /// 读技能全文（SKILL.md 原文）；找不到返回空串。
    std::string readSkill(const std::string& name);

    /// 技能名列表（逗号分隔）—— 报错时提示模型可用哪些。
    std::string namesText();

private:
    SkillStore() = default;

    /// 重扫技能根并原子换快照（调用方必须已持 mu_）。
    void rebuildLocked();

    std::mutex mu_;
    std::shared_ptr<const std::vector<SkillEntry>> snap_;
    long long snap_stamp_ = 0;
};

}  // namespace agent::infra::skill