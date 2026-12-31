#include "asm_info.h"
#include <unordered_map>

int register_bytes(const std::string& s) {
    static const std::unordered_map<std::string, int> regs = [] {
        std::unordered_map<std::string, int> m;
        for (const char* r : {"rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp"}) m[r] = 8;
        for (const char* r : {"eax","ebx","ecx","edx","esi","edi","ebp","esp"}) m[r] = 4;
        for (const char* r : {"ax","bx","cx","dx","si","di","bp","sp"})         m[r] = 2;
        for (const char* r : {"al","bl","cl","dl","ah","bh","ch","dh",
                              "sil","dil","bpl","spl"})                         m[r] = 1;
        for (int i = 8; i <= 15; ++i) {
            const std::string r = "r" + std::to_string(i);
            m[r] = 8; m[r + "d"] = 4; m[r + "w"] = 2; m[r + "b"] = 1;
        }
        return m;
    }();
    auto it = regs.find(s);
    return it == regs.end() ? 0 : it->second;
}

bool is_register(const std::string& s) { return register_bytes(s) > 0; }

bool is_scratch_register(const std::string& s) {
    return is_register(s) && (s.compare(0, 3, "r10") == 0 || s.compare(0, 3, "r11") == 0);
}