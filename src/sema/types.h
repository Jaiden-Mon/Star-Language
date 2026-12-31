// sema/types.h
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include "ast/ast.h"

struct Type {
    enum class Base { Void, Bool, Bit, Char, Int, UInt, Float, Class };

    Base base = Base::Void;
    int width = 0;                       // storage width in BITS
    const ClassDecl* cls = nullptr;      // when base == Class
    int pointer_depth = 0;

    bool operator==(const Type& o) const {
        return base == o.base && width == o.width && cls == o.cls && pointer_depth == o.pointer_depth;
    }
    bool operator!=(const Type& o) const { return !(*this == o); }

    bool is_pointer() const { return pointer_depth > 0; }
    bool is_void()    const { return base == Base::Void && !is_pointer(); }
    bool is_void_ptr() const { return base == Base::Void && pointer_depth == 1; }
    bool is_integer() const {
        return !is_pointer() && (base == Base::Int || base == Base::UInt || base == Base::Char
                                 || base == Base::Bool || base == Base::Bit);
    }
    bool is_float()  const { return !is_pointer() && base == Base::Float; }
    bool is_arith()  const { return is_integer() || is_float(); }
    bool is_scalar() const { return is_arith() || is_pointer(); }
    bool is_class()  const { return !is_pointer() && base == Base::Class; }

    Type pointer_to() const { Type t = *this; ++t.pointer_depth; return t; }
    Type pointee()    const { Type t = *this; --t.pointer_depth; return t; }

    uint64_t size_bits()  const { return is_pointer() ? 64 : width; }
    uint64_t size_bytes() const { return (size_bits() + 7) / 8; }

    std::string str() const;
};

std::optional<Type> builtin_type(const std::string& name);

Type bool_type();
Type int_type(int width, bool is_signed);
Type common_arith(const Type& a, const Type& b);   // usual arithmetic conversions

std::optional<Type> builtin_type(const std::string& name);