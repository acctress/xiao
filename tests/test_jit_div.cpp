#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

using namespace xt;

namespace {
    using BinBuild = ValueRef (ir::IRBuilder::*)(ValueRef, ValueRef);

    struct DivOp {
        std::string_view name;
        BinBuild build;
    };

    constexpr DivOp div_ops[] = {
        {"idiv", &ir::IRBuilder::idiv},
        {"udiv", &ir::IRBuilder::udiv},
        {"srem", &ir::IRBuilder::srem},
        {"urem", &ir::IRBuilder::urem},
    };

    constexpr Type int_types[] = {Type::i8, Type::i16, Type::i32, Type::i64};

    uint64_t u(const int64_t v) { return static_cast<uint64_t>(v); }

    [[nodiscard]] uint64_t min_of(const Type ty) { return mask(ty, uint64_t{1} << (ir::bit_width(ty) - 1)); }

    [[nodiscard]] std::vector<uint64_t> div_operands(const Type ty) {
        std::vector<uint64_t> out;
        for (const auto v: edge_values()) out.push_back(mask(ty, u(v)));
        const auto min = min_of(ty);
        for (const auto v: {
                 min, min + 1, min - 1, mask(ty, ~uint64_t{0}), uint64_t{1}, mask(ty, min - 2)
             }) out.push_back(v);
        return out;
    }

    [[nodiscard]] std::optional<uint64_t> reference(const ir::IRFunction &fn, const uint64_t a, const uint64_t b) {
        const uint64_t args[] = {a, b};
        try {
            return Interp{}.run(fn, args);
        } catch (const InterpError &) {
            return std::nullopt;
        }
    }

    [[nodiscard]] Compiled<int64_t(int64_t, int64_t)> compile_div(const DivOp &op, const Type ty) {
        return compile<int64_t(int64_t, int64_t)>(Type::i64, {Type::i64, Type::i64},
                                                  [ & ](ir::IRBuilder &b, const Args &a) {
                                                      if (ty == Type::i64) {
                                                          b.ret((b.*op.build)(a[0], a[1]));
                                                          return;
                                                      }
                                                      const auto r = (b.*op.build)(
                                                          b.ireduce(ty, a[0]), b.ireduce(ty, a[1]));
                                                      b.ret(b.uextend(Type::i64, r));
                                                  });
    }

    [[nodiscard]] bool is_div_at(const codegen::CompiledCode &code, uint32_t offset) {
        if (offset < code.code.size() && code.code[offset] == 0x66) ++offset;
        if (offset < code.code.size() && (code.code[offset] & 0xF0) == 0x40) ++offset;
        if (offset + 1 >= code.code.size()) return false;
        const auto opc = code.code[offset];
        const auto ext = (code.code[offset + 1] >> 3) & 7;
        return (opc == 0xF6 || opc == 0xF7) && (ext == 6 || ext == 7);
    }

    [[nodiscard]] bool is_ud2_at(const codegen::CompiledCode &code, const uint32_t offset) {
        return offset + 1 < code.code.size() && code.code[offset] == 0x0F && code.code[offset + 1] == 0x0B;
    }

    template<typename T>
    void check_native(const Type ty) {
        for (const auto &op: div_ops) {
            auto f = compile<T(T, T, T, T)>(ty, {ty, ty, ty, ty},
                                            [ & ](ir::IRBuilder &b, const Args &a) {
                                                b.ret(b.iadd((b.*op.build)(a[1], a[2]), (b.*op.build)(a[3], a[0])));
                                            });
            const auto &fn = *f.jit->irm.get(ir::FunctionRef{0});
            for (const auto x: div_operands(ty))
                for (const auto y: div_operands(ty)) {
                    const uint64_t args[] = {y, x, y, x};
                    uint64_t want{};
                    try {
                        want = Interp{}.run(fn, args);
                    } catch (const InterpError &) {
                        continue;
                    }
                    CAPTURE(op.name, x, y);
                    CHECK(static_cast< uint64_t >( f( static_cast< T >( y ), static_cast< T >( x ), static_cast< T >( y
                        ), static_cast< T >( x ) ) )
                        == sext( ty, want ));
                }
        }
    }
}

TEST_CASE("division and remainder at every width match the interpreter", "[jit][div]") {
    for (const auto ty: int_types)
        for (const auto &op: div_ops) {
            DYNAMIC_SECTION(std::format( "{} {}", op.name, ty )) {
                auto f = compile_div(op, ty);
                const auto &fn = *f.jit->irm.get(ir::FunctionRef{0});
                for (const auto x: div_operands(ty))
                    for (const auto y: div_operands(ty)) {
                        const auto want = reference(fn, x, y);
                        if (!want) continue;
                        CAPTURE(x, y);
                        CHECK(u( f( static_cast< int64_t >( x ), static_cast< int64_t >( y ) ) ) == *want);
                    }
            }
        }
}

TEST_CASE("division by constants at every width matches the interpreter", "[jit][div]") {
    for (const auto ty: int_types)
        for (const auto &op: div_ops)
            for (const int64_t c: {1, 2, 3, 7, -1, -3, -7, 100, -128}) {
                auto f = compile<int64_t(int64_t)>(Type::i64, {Type::i64},
                                                   [ & ](ir::IRBuilder &b, const Args &a) {
                                                       const auto x = ty == Type::i64 ? a[0] : b.ireduce(ty, a[0]);
                                                       const auto r = (b.*op.build)(x, b.iconst(ty, mask(ty, u(c))));
                                                       b.ret(ty == Type::i64 ? r : b.uextend(Type::i64, r));
                                                   });
                const auto &fn = *f.jit->irm.get(ir::FunctionRef{0});
                for (const auto x: div_operands(ty)) {
                    const uint64_t args[] = {x};
                    uint64_t want{};
                    try {
                        want = Interp{}.run(fn, args);
                    } catch (const InterpError &) {
                        continue;
                    }
                    CAPTURE(op.name, ty, x, c);
                    CHECK(u( f( static_cast< int64_t >( x ) ) ) == want);
                }
            }
}

TEST_CASE("srem of MIN by -1 is zero at every width", "[jit][div]") {
    for (const auto ty: int_types) {
        const auto min = min_of(ty);
        const auto m1 = mask(ty, ~uint64_t{0});

        auto by_param = compile_div(div_ops[2], ty);
        CHECK(by_param( static_cast< int64_t >( min ), static_cast< int64_t >( m1 ) ) == 0);
        CHECK(by_param( 12345, static_cast< int64_t >( m1 ) ) == 0);

        auto by_const = compile<int64_t(int64_t)>(Type::i64, {Type::i64},
                                                  [ & ](ir::IRBuilder &b, const Args &a) {
                                                      const auto x = ty == Type::i64 ? a[0] : b.ireduce(ty, a[0]);
                                                      const auto r = b.srem(x, b.iconst(ty, m1));
                                                      b.ret(ty == Type::i64 ? r : b.uextend(Type::i64, r));
                                                  });
        CAPTURE(ty);
        CHECK(by_const( static_cast< int64_t >( min ) ) == 0);
        CHECK(by_const( -5 ) == 0);
    }
}

TEST_CASE("interpreter traps on division by zero and on idiv overflow only", "[jit][div]") {
    for (const auto ty: int_types) {
        auto sdiv = compile_div(div_ops[0], ty);
        auto srem = compile_div(div_ops[2], ty);
        const auto &fd = *sdiv.jit->irm.get(ir::FunctionRef{0});
        const auto &fr = *srem.jit->irm.get(ir::FunctionRef{0});
        const auto min = min_of(ty);
        const auto m1 = mask(ty, ~uint64_t{0});
        CAPTURE(ty);
        CHECK_FALSE(reference( fd, 5, 0 ));
        CHECK_FALSE(reference( fd, min, m1 ));
        CHECK_FALSE(reference( fr, 5, 0 ));
        CHECK(reference( fr, min, m1 ) == 0);
    }
}

TEST_CASE("a non constant sdiv records a zero check and an overflow site", "[jit][div][trap]") {
    for (const auto ty: int_types) {
        auto f = compile_div(div_ops[0], ty);
        CAPTURE(ty);
        REQUIRE(f.code.traps.size( ) == 2);
        CHECK(f.code.traps[ 0 ].code == ir::TrapCode::integer_division_by_zero);
        CHECK(is_ud2_at( f.code, f.code.traps[ 0 ].offset ));
        CHECK(f.code.traps[ 1 ].code == ir::TrapCode::integer_overflow);
        CHECK(is_div_at( f.code, f.code.traps[ 1 ].offset ));
    }
}

TEST_CASE("udiv urem and srem record one division by zero site at the div", "[jit][div][trap]") {
    for (const auto ty: int_types)
        for (const auto &op: {div_ops[1], div_ops[2], div_ops[3]}) {
            auto f = compile_div(op, ty);
            CAPTURE(op.name, ty);
            REQUIRE(f.code.traps.size( ) == 1);
            CHECK(f.code.traps[ 0 ].code == ir::TrapCode::integer_division_by_zero);
            CHECK(is_div_at( f.code, f.code.traps[ 0 ].offset ));
        }
}

TEST_CASE("sdiv by a safe constant needs no zero check", "[jit][div][trap]") {
    auto f = compile<int64_t(int64_t)>(Type::i64, {Type::i64},
                                       [ & ](ir::IRBuilder &b, const Args &a) {
                                           b.ret(b.idiv(a[0], b.iconst(Type::i64, 7)));
                                       });
    CHECK(f( 49 ) == 7);
    CHECK(f( -50 ) == -7);
    REQUIRE(f.code.traps.size( ) == 1);
    CHECK(f.code.traps[ 0 ].code == ir::TrapCode::integer_overflow);
    CHECK(is_div_at( f.code, f.code.traps[ 0 ].offset ));
}

TEST_CASE("i8 division with native i8 parameters in any register", "[jit][div]") { check_native<int8_t>(Type::i8); }

TEST_CASE("i16 division with native i16 parameters in any register", "[jit][div]") { check_native<int16_t>(Type::i16); }

TEST_CASE("i32 division with native i32 parameters in any register", "[jit][div]") { check_native<int32_t>(Type::i32); }
