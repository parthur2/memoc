// runtime_manager_jobs.cpp —— 耗时操作的异步入口：刷新 / 扫描都在后台线程跑，UI 线程只收发包。
#include "runtime_manager.h"

#include "runtime_jobs.h"

namespace midware::runtime {

long long RuntimeManager::startRefresh(const std::string& lang, const std::string& uiLang) {
    RuntimeManager* self = this;
    return RuntimeJobs::instance().start([self, lang, uiLang] {
        JobState st;
        std::string err;
        st.ok = self->refresh(lang, uiLang, &st.updated, &st.failed, &err);
        st.err = err;
        return st;
    });
}

long long RuntimeManager::startScanLocal(const std::string& lang) {
    RuntimeManager* self = this;
    return RuntimeJobs::instance().start([self, lang] {
        JobState st;
        st.locals = self->scanLocal(lang);
        st.ok = true;
        return st;
    });
}

long long RuntimeManager::startScanSystem(const std::string& lang) {
    RuntimeManager* self = this;
    return RuntimeJobs::instance().start([self, lang] {
        JobState st;
        st.systems = self->scanSystem(lang);
        st.ok = true;
        return st;
    });
}

long long RuntimeManager::startRemove(const std::string& lang, const std::string& version) {
    RuntimeManager* self = this;
    return RuntimeJobs::instance().start([self, lang, version] {
        JobState st;
        std::string err;
        st.ok = self->remove(lang, version, &err);
        st.err = err;
        return st;
    });
}

long long RuntimeManager::startCleanup() {
    RuntimeManager* self = this;
    return RuntimeJobs::instance().start([self] {
        JobState st;
        std::string err;
        int removed = 0;
        st.ok = self->cleanup(&removed, &err);
        st.removed = removed;
        st.err = err;
        return st;
    });
}

}  // namespace midware::runtime
