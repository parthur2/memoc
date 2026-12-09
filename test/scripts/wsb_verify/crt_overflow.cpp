// crt_overflow.cpp —— 复现 CRT sprintf_s 在 char buf[1024] 上溢出的行为（0xC0000409）
#include <cstdio>
#include <string>

int main() {
    // 模拟 ~5KB 的 emit(prompt) 行
    std::string big(5000, 'A');
    char buf[1024];
    std::printf("calling sprintf_s(buf[1024], \"%%s\", <5000 chars>) ...\n");
    std::fflush(stdout);
    // 1024 缓冲装不下 5000 字节 ⇒ 溢出
    sprintf_s(buf, sizeof(buf), "%s", big.c_str());
    std::printf("survived (no crash)\n");
    return 0;
}
