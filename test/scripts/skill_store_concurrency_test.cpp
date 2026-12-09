// skill_store_concurrency_test.cpp -- SkillStore concurrent-list regression
// Seeds N fake skills, then hammers listBlock/find/namesText/refresh from many threads.
// The old unlocked implementation dies with a write AV here; the fixed one must stay consistent.

#include "infra/skill/skill_store.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kSkills = 40;
constexpr int kReaders = 4;
constexpr int kRefreshers = 2;
constexpr int kIterations = 200;

void setEnv(const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}

void writeSkillFile(const fs::path& dir, int index) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream out(dir / "SKILL.md", std::ios::binary);
    out << "---\nname: s" << index << "\nslug: s" << index << "\ndescription: skill " << index
        << "\n---\n\nbody of skill " << index << "\n";
}

void seedSkills(const std::string& root, int count) {
    for (int i = 0; i < count; ++i) {
        writeSkillFile(fs::path(root) / "skills" / ("skill" + std::to_string(i)), i);
    }
}

std::string nameOfLine(const std::string& line) {
    std::string out;
    for (size_t i = 2; i < line.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        if (c < 0x20 || c > 0x7E) break;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::set<std::string> blockNames(const std::string& block) {
    std::set<std::string> names;
    size_t pos = 0;
    while (pos < block.size()) {
        const size_t eol = block.find('\n', pos);
        const size_t end = (eol == std::string::npos) ? block.size() : eol;
        const std::string line = block.substr(pos, end - pos);
        pos = end + 1;
        if (line.rfind("- ", 0) != 0) continue;
        const std::string name = nameOfLine(line);
        if (!name.empty()) names.insert(name);
    }
    return names;
}

bool checkBlock(const std::string& block, int expect, std::string* why) {
    const std::set<std::string> names = blockNames(block);
    if (static_cast<int>(names.size()) != expect) {
        *why = "list count " + std::to_string(names.size()) + " != " + std::to_string(expect);
        return false;
    }
    for (int i = 0; i < expect; ++i) {
        if (names.count("s" + std::to_string(i)) == 0) {
            *why = "missing s" + std::to_string(i);
            return false;
        }
    }
    return true;
}

void readerLoop(std::atomic<int>* failures, int iterations) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    for (int i = 0; i < iterations; ++i) {
        std::string why;
        const std::string block = store.listBlock();
        if (!checkBlock(block, kSkills, &why)) {
            std::printf("FAIL reader: %s\n", why.c_str());
            failures->fetch_add(1);
        }
        const std::optional<agent::infra::skill::SkillEntry> hit = store.find("s7");
        if (!hit || hit->name != "s7") {
            std::printf("FAIL reader: find(s7) missed\n");
            failures->fetch_add(1);
        }
        if (store.namesText().empty()) {
            std::printf("FAIL reader: namesText empty\n");
            failures->fetch_add(1);
        }
        if (store.readSkill("s7").empty()) {
            std::printf("FAIL reader: readSkill(s7) empty\n");
            failures->fetch_add(1);
        }
    }
}

void refresherLoop(std::atomic<int>* failures, int iterations) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    for (int i = 0; i < iterations; ++i) {
        store.refresh();
        if (!store.snapshot()) {
            std::printf("FAIL refresher: snapshot null\n");
            failures->fetch_add(1);
        }
    }
}

int checkGrowth(const std::string& root) {
    agent::infra::skill::SkillStore& store = agent::infra::skill::SkillStore::instance();
    writeSkillFile(fs::path(root) / "skills" / "skill_new", kSkills);
    std::string why;
    for (int i = 0; i < 5; ++i) {
        if (checkBlock(store.listBlock(), kSkills + 1, &why)) return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    std::printf("FAIL new skill dir not picked up: %s\n", why.c_str());
    return 1;
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "memoc_skill_conc_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "skills", ec);
    const std::string rootText = root.string();
    setEnv("MEMOC_STORAGE_ROOT", rootText);
    seedSkills(rootText, kSkills);

    std::atomic<int> failures{0};
    std::vector<std::thread> pool;
    for (int i = 0; i < kReaders; ++i) {
        pool.emplace_back(readerLoop, &failures, kIterations);
    }
    for (int i = 0; i < kRefreshers; ++i) {
        pool.emplace_back(refresherLoop, &failures, kIterations);
    }
    for (std::thread& t : pool) t.join();

    int bad = failures.load() + checkGrowth(rootText);
    if (bad != 0) {
        std::printf("FAIL skill_store concurrency: %d problem(s)\n", bad);
        return 1;
    }
    std::printf("PASS skill_store: %d skills, %d readers + %d refreshers x %d rounds\n", kSkills,
                kReaders, kRefreshers, kIterations);
    return 0;
}