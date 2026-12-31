// sema/types.cpp
#include "types.h"
#include <unordered_map>

std::optional<Type> builtin_type(const std::string& name) {
    using B = Type::Base;
    static const std::unordered_map<std::string, Type> table = {
        {"void",  {B::Void,  0}},
        {"bit",   {B::Bit,   1}},
        {"bool",  {B::Bool,  8}},
        {"char",  {B::Char,  8}},
        {"float", {B::Float, 32}},
        {"int8",  {B::Int,   8}},  {"int16",  {B::Int,  16}},
        {"int32", {B::Int,  32}},  {"int64",  {B::Int,  64}},
        {"uint8", {B::UInt,  8}},  {"uint16", {B::UInt, 16}},
        {"uint32",{B::UInt, 32}},  {"uint64", {B::UInt, 64}},
    };
    auto it = table.find(name);
    if (it == table.end()) return std::nullopt;
    return it->second;
}

std::string Type::str() const {
    std::string s;
    switch (base) {
        case Base::Class: s = cls ? cls->name.name : "<class>"; break;
        case Base::Void:  s = "void";  break;
        case Base::Bit:   s = "bit";   break;
        case Base::Bool:  s = "bool";  break;
        case Base::Char:  s = "char";  break;
        case Base::Float: s = "float"; break;
        case Base::Int:   s = "int"  + std::to_string(width); break;
        case Base::UInt:  s = "uint" + std::to_string(width); break;
    }
    return s + std::string(static_cast<size_t>(pointer_depth), '*');
}

static Type mk(Type::Base b, int w) { Type t; t.base = b; t.width = w; return t; }

Type bool_type() { return mk(Type::Base::Bool, 8); }
Type int_type(int width, bool is_signed) {
    return mk(is_signed ? Type::Base::Int : Type::Base::UInt, width);
}

Type common_arith(const Type& a, const Type& b) {
    if (a.is_float() || b.is_float()) return mk(Type::Base::Float, 32);
    auto promote = [](const Type& t) { return t.width < 32 ? int_type(32, true) : t; };
    Type x = promote(a), y = promote(b);
    if (x.width != y.width) return x.width > y.width ? x : y;
    return x.base == Type::Base::UInt ? x : y;          // same width: unsigned wins
}