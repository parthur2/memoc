// utils/support/scope_guard.h —— 作用域守卫（RAII 通用底座）：析构时执行一个动作。
// 🔴 用途：注册/订阅这类「必须配对收尾」的资源，把收尾绑到作用域上
//    ⇒ 早退 / 异常路径也不会漏收尾（早前靠手工配对 ⇒ 漏一处就永久泄漏）。
#pragma once

#include <utility>

namespace memoc::util {

// 作用域守卫：析构时调用 fn（除非 release 过）⇒ 早退/异常路径都保证收尾。
template <typename F>
class ScopeGuard {
public:
    explicit ScopeGuard(F fn) : fn_(std::move(fn)), active_(true) {}
    ScopeGuard(ScopeGuard&& other) noexcept
        : fn_(std::move(other.fn_)), active_(other.active_) {
        other.active_ = false;
    }
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
    ~ScopeGuard() {
        if (active_) fn_();
    }
    // 放行：收尾交给别处做时用（此后析构不再调 fn）。
    void release() { active_ = false; }

private:
    F fn_;
    bool active_;
};

}  // namespace memoc::util
