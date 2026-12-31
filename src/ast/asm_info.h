#pragma once
#include <string>
bool is_register(const std::string& s);
int  register_bytes(const std::string& s);        // 1, 2, 4 or 8; 0 if it isn't a register
bool is_scratch_register(const std::string& s);   // r10 and r11 (any width) belong to the compiler