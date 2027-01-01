#pragma once

#include <xiao/codegen/machbuffer.hpp>
#include <xiao/codegen/call_conv.hpp>
#include <xiao/codegen/vcode.hpp>
#include <xiao/codegen/reg.hpp>
#include <xiao/isa/x86/inst/encoding.hpp>
#include <xiao/isa/x86/inst/fmt.hpp>
#include <xiao/ir/extname.hpp>
#include <xiao/ir/inst.hpp>
#include <xiao/support/box.hpp>

#include <cassert>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xiao::x86_64::inst
{
    struct MovImm
    {
        Reg     dst { };
        int64_t imm { };

        void visit( this auto& self, auto& v )
        {
            v.def( self.dst );
            visit_attr( v, self.imm );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto d = dst.as_preg( );

            if ( imm == 0 ) emit_rm( buf, Opcode { .bytes = { 0x31 }, .len = 1 }, d, GprMem { dst }, false );
            else if ( imm > 0 && imm <= INT64_C( 0xFFFFFFFF ) )
            {
                emit_opreg( buf, Opcode { .bytes = { 0xB8 }, .len = 1 }, d, false );
                buf.emit_u32( static_cast< uint32_t >( imm ) );
            }
            else if ( imm >= INT32_MIN && imm < 0 )
            {
                emit_rm_digit( buf, Opcode { .rex_w = true, .bytes = { 0xC7 }, .len = 1 }, 0, GprMem { dst }, false );
                buf.emit_i32( static_cast< int32_t >( imm ) );
            }
            else
            {
                emit_opreg( buf, Opcode { .rex_w = true, .bytes = { 0xB8 }, .len = 1 }, d, false );
                buf.emit_u64( static_cast< uint64_t >( imm ) );
            }
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "mov {}, {}", fmt_gpr( dst, 64 ), imm ); }
    };

    struct Jmp
    {
        BlockId target { };

        void visit( this auto& self, auto& v )
        { visit_attr( v, self.target ); }

        void emit( MachBuffer< LabelUse >& buf ) const
        { emit_jmp( buf, target.id ); }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "jmp .L{}", target.id ); }
    };

    struct Jcc
    {
        CC      cc { };
        BlockId taken { };
        BlockId not_taken { };

        void visit( this auto& self, auto& v )
        {
            visit_attr( v, self.taken );
            visit_attr( v, self.not_taken );
            visit_attr( v, self.cc );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            emit_jcc( buf, cc_nibble( cc ), taken.id );
            emit_jmp( buf, not_taken.id );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "j{} .L{}; jmp .L{}", x86_64::to_string( cc ), taken.id, not_taken.id ); }
    };

    template < typename V >
    void visit_call( const std::span< const PReg > args, const std::span< const PReg > rets, V& v )
    {
        if constexpr ( requires { v.implicit = true; } ) v.implicit = true;

        for ( const auto arg : args )
        {
            Reg r { Reg::from_preg( arg ) };
            v.use( r );
        }

        for ( const auto ret : rets )
        {
            Reg r { Reg::from_preg( ret ) };
            v.def( r );
        }
    }

    struct CallInfo
    {
        std::vector< PReg > args { };
        std::vector< PReg > rets { };
        std::vector< PReg > clobbers { };
        CallConv            cc { };
        uint32_t            stack_arg_bytes { };
    };

    struct Call
    {
        ir::ExternalName         name { };
        support::Box< CallInfo > info { };

        void visit( this auto& self, auto& v )
        {
            visit_attr( v, self.name );
            visit_attr( v, self.info->cc == CallConv::SystemV ? "csr_64" : "csr_win64" );
            visit_call( self.info->args, self.info->rets, v );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            buf.emit_u8( 0xE8 );
            buf.add_reloc( codegen::RelocKind::X86CallPCRel4, name, -4 );
            buf.emit_u32( 0 );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "call u{}:{}", name.ns, name.index ); }
    };

    struct CallInd
    {
        Reg                      target { };
        support::Box< CallInfo > info { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.target );
            visit_attr( v, self.info->cc == CallConv::SystemV ? "csr_64" : "csr_win64" );
            visit_call( self.info->args, self.info->rets, v );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        { emit_rm_digit( buf, Opcode { .bytes = { 0xFF }, .len = 1 }, 2, GprMem { target }, false ); }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "call *{}", fmt_gpr( target, 64 ) ); }
    };

    struct Rets
    {
        support::Box< std::vector< PReg > > regs { };

        void visit( this auto& self, auto& v )
        { visit_call( *self.regs, { }, v ); }

        void emit( MachBuffer< LabelUse >& buf ) const
        { buf.emit_u8( 0xC3 ); }

        [[nodiscard]] std::string to_string( ) const
        { return "ret"; }
    };

    struct LoadExtName
    {
        Reg              dst { };
        ir::ExternalName name { };
        int64_t          offset { };
        RelocDistance    distance { RelocDistance::Far };

        void visit( this auto& self, auto& v )
        {
            v.def( self.dst );
            visit_attr( v, self.name, self.offset );
            visit_attr( v, self.distance == RelocDistance::Near ? "near" : "far" );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto d = dst.as_preg( );
            if ( distance == RelocDistance::Near )
            {
                emit_rex( buf, true, d, PReg::invalid( ) );
                buf.emit_u8( 0x8D );
                buf.emit_u8( modrm( 0b00, d.hw( ), 5 ) );
                buf.add_reloc( codegen::RelocKind::X86PCRel4, name, offset - 4 );
                buf.emit_u32( 0 );
                return;
            }

            emit_rex( buf, true, PReg::invalid( ), d );
            buf.emit_u8( static_cast< uint8_t >( 0xB8 + ( d.hw( ) & 7 ) ) );
            buf.add_reloc( codegen::RelocKind::Abs8, name, offset );
            buf.emit_u64( 0 );
        }

        [[nodiscard]] std::string to_string( ) const
        {
            const auto off = offset ? std::format( "{:+}", offset ) : std::string { };
            if ( distance == RelocDistance::Near )
                return std::format( "lea {}, [rip+u{}:{}{}]", fmt_gpr( dst, 64 ), name.ns, name.index, off );
            return std::format( "mov {}, u{}:{}{}", fmt_gpr( dst, 64 ), name.ns, name.index, off );
        }
    };

    struct Trap
    {
        ir::TrapCode code { };

        void visit( this auto& self, auto& v )
        { visit_attr( v, self.code ); }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            buf.add_trap( code );
            buf.emit_u8( 0x0F );
            buf.emit_u8( 0x0B );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "ud2 ; trap {}", code ); }
    };

    struct TrapIf
    {
        CC           cc { };
        ir::TrapCode code { };

        void visit( this auto& self, auto& v )
        {
            visit_attr( v, self.cc );
            visit_attr( v, self.code );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            buf.emit_u8( static_cast< uint8_t >( 0x70 | ( cc_nibble( cc ) ^ 1 ) ) );
            buf.emit_u8( 0x02 );
            buf.add_trap( code );
            buf.emit_u8( 0x0F );
            buf.emit_u8( 0x0B );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "trap{} {}", x86_64::to_string( cc ), code ); }
    };

    struct CheckedSRem
    {
        uint8_t      bits { };
        Reg          divisor { };
        Reg          rax { };
        Reg          rdx { };
        ir::TrapCode code { ir::TrapCode::integer_division_by_zero };

        void visit( this auto& self, auto& v )
        {
            v.use( self.divisor );
            v.usedef( self.rax, RAX );
            if ( self.bits != 8 ) v.usedef( self.rdx, RDX );
            visit_attr( v, self.bits );
            visit_attr( v, self.code );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto do_div = buf.new_label( );
            const auto done   = buf.new_label( );
            const auto rm     = GprMem { divisor };
            const auto byte   = bits == 8;
            const auto opcode = [ & ]( const uint8_t op )
            {
                return Opcode { .p66 = bits == 16, .rex_w = bits == 64, .bytes = { op }, .len = 1 };
            };

            emit_rm_digit( buf, opcode( byte ? 0x80 : 0x83 ), 7, rm, byte );
            buf.emit_u8( 0xFF );
            emit_jcc( buf, cc_nibble( CC::NE ), do_div );
            MovImm { .dst = byte ? rax : rdx, .imm = 0 }.emit( buf );
            emit_jmp( buf, done );

            buf.bind_label( do_div );
            buf.add_trap( code );
            emit_rm_digit( buf, opcode( byte ? 0xF6 : 0xF7 ), 7, rm, byte );
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "checked_srem {} ; trap {}", fmt_gpr( divisor, bits ), code ); }
    };

    namespace detail
    {
        inline void sse( MachBuffer< LabelUse >& buf, const uint8_t prefix, const bool rex_w, const uint8_t op, const Reg reg,
                         const Reg rm )
        {
            const Opcode o {
                .p66   = prefix == 0x66,
                .rep   = static_cast< uint8_t >( prefix == 0xF2 || prefix == 0xF3 ? prefix : 0 ),
                .rex_w = rex_w,
                .bytes = { 0x0F, op },
                .len   = 2
            };
            emit_rm( buf, o, reg.as_preg( ), GprMem { rm }, false );
        }

        inline void scalar( MachBuffer< LabelUse >& buf, const bool f64, const uint8_t op, const Reg reg, const Reg rm )
        { sse( buf, f64 ? 0xF2 : 0xF3, false, op, reg, rm ); }

        inline void ucomis( MachBuffer< LabelUse >& buf, const bool f64, const Reg a, const Reg b )
        { sse( buf, f64 ? 0x66 : 0, false, 0x2E, a, b ); }

        inline void cvtt( MachBuffer< LabelUse >& buf, const bool f64, const uint8_t bits, const Reg dst, const Reg src )
        { sse( buf, f64 ? 0xF2 : 0xF3, bits == 64, 0x2C, dst, src ); }

        inline void gpr_rm( MachBuffer< LabelUse >& buf, const bool w64, const uint8_t op, const Reg reg, const Reg rm )
        { emit_rm( buf, Opcode { .rex_w = w64, .bytes = { op }, .len = 1 }, reg.as_preg( ), GprMem { rm }, false ); }

        inline void gpr_imm8( MachBuffer< LabelUse >& buf, const bool w64, const uint8_t digit, const Reg rm, const int8_t imm )
        {
            emit_rm_digit( buf, Opcode { .rex_w = w64, .bytes = { 0x83 }, .len = 1 }, digit, GprMem { rm }, false );
            buf.emit_u8( static_cast< uint8_t >( imm ) );
        }
    } // namespace detail

    struct XmmCmove
    {
        CC  cc { };
        Reg dst { };
        Reg src { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.src );
            v.usedef( self.dst );
            visit_attr( v, self.cc );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto skip = buf.new_label( );
            emit_jcc( buf, cc_nibble( cc ) ^ 1, skip );
            detail::sse( buf, 0, false, 0x28, dst, src );
            buf.bind_label( skip );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "xmm_cmov{} {}, {}", x86_64::to_string( cc ), fmt_xmm( dst ), fmt_xmm( src ) ); }
    };

    struct XmmMinMax
    {
        bool is_min { };
        bool f64 { };
        Reg  lhs { };
        Reg  dst { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.lhs );
            v.usedef( self.dst );
            visit_attr( v, self.is_min ? "min" : "max" );
            visit_attr( v, self.f64 ? "f64" : "f32" );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto do_min_max = buf.new_label( );
            const auto nan        = buf.new_label( );
            const auto done       = buf.new_label( );

            detail::ucomis( buf, f64, dst, lhs );
            emit_jcc( buf, cc_nibble( CC::NE ), do_min_max );
            emit_jcc( buf, cc_nibble( CC::P ), nan );
            detail::sse( buf, 0x66, false, is_min ? 0x56 : 0x54, dst, lhs );
            emit_jmp( buf, done );

            buf.bind_label( nan );
            detail::scalar( buf, f64, 0x58, dst, lhs );
            emit_jmp( buf, done );

            buf.bind_label( do_min_max );
            detail::scalar( buf, f64, is_min ? 0x5D : 0x5F, dst, lhs );
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "xmm_{}_seq.{} {}, {}", is_min ? "min" : "max", f64 ? "f64" : "f32", fmt_xmm( dst ), fmt_xmm( lhs ) ); }
    };

    enum class Rounding : uint8_t
    {
        Nearest,
        Down,
        Up,
        Zero
    };

    [[nodiscard]] constexpr std::string_view rounding_name( const Rounding mode ) noexcept
    {
        constexpr std::string_view names[] = { "nearest", "floor", "ceil", "trunc" };
        return names[ static_cast< uint8_t >( mode ) ];
    }

    struct XmmRound
    {
        Rounding mode { };
        bool     f64 { };
        Reg      dst { };
        Reg      tmp_gpr { };
        Reg      tmp_xmm { };

        void visit( this auto& self, auto& v )
        {
            v.usedef( self.dst );
            v.early_def( self.tmp_gpr );
            v.early_def( self.tmp_xmm );
            visit_attr( v, rounding_name( self.mode ) );
            visit_attr( v, self.f64 ? "f64" : "f32" );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto    adjusted      = buf.new_label( );
            const auto    integral      = buf.new_label( );
            const auto    done          = buf.new_label( );
            const uint8_t scalar_prefix = f64 ? 0xF2 : 0xF3;
            const uint8_t to_int        = mode == Rounding::Nearest ? 0x2D : 0x2C;
            const auto    from_int      = [ & ]
            {
                detail::sse( buf, scalar_prefix, true, 0x2A, tmp_xmm, tmp_gpr );
            };

            detail::sse( buf, scalar_prefix, true, to_int, tmp_gpr, dst );
            detail::gpr_imm8( buf, true, 7, tmp_gpr, 1 );
            emit_jcc( buf, cc_nibble( CC::O ), integral );
            from_int( );

            if ( mode == Rounding::Down || mode == Rounding::Up )
            {
                const bool down = mode == Rounding::Down;
                detail::ucomis( buf, f64, down ? tmp_xmm : dst, down ? dst : tmp_xmm );
                emit_jcc( buf, cc_nibble( CC::BE ), adjusted );
                detail::gpr_imm8( buf, true, down ? 5 : 0, tmp_gpr, 1 );
                from_int( );
            }

            buf.bind_label( adjusted );
            const uint8_t sign_bit = f64 ? 63 : 31;
            detail::sse( buf, 0x66, f64, 0x7E, dst, tmp_gpr );
            for ( const uint8_t shift : { 5, 4 } )
            {
                emit_rm_digit( buf, Opcode { .rex_w = f64, .bytes = { 0xC1 }, .len = 1 }, shift, GprMem { tmp_gpr }, false );
                buf.emit_u8( sign_bit );
            }
            detail::sse( buf, 0x66, f64, 0x6E, dst, tmp_gpr );
            detail::sse( buf, 0, false, 0x56, dst, tmp_xmm );
            emit_jmp( buf, done );

            buf.bind_label( integral );
            detail::sse( buf, 0, false, 0x57, tmp_xmm, tmp_xmm );
            detail::scalar( buf, f64, 0x58, dst, tmp_xmm );
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "xmm_{}_seq.{} {}", rounding_name( mode ), f64 ? "f64" : "f32", fmt_xmm( dst ) ); }
    };

    struct CvtU64ToFloat
    {
        bool f64 { };
        Reg  src { };
        Reg  dst { };
        Reg  tmp { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.src );
            v.def( self.dst );
            v.early_def( self.tmp );
            visit_attr( v, self.f64 ? "f64" : "f32" );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto negative = buf.new_label( );
            const auto even     = buf.new_label( );
            const auto done     = buf.new_label( );
            const auto cvt      = [ & ]( const Reg from )
            {
                detail::sse( buf, f64 ? 0xF2 : 0xF3, true, 0x2A, dst, from );
            };

            detail::gpr_imm8( buf, true, 7, src, 0 );
            emit_jcc( buf, cc_nibble( CC::L ), negative );
            cvt( src );
            emit_jmp( buf, done );

            buf.bind_label( negative );
            detail::gpr_rm( buf, true, 0x89, src, tmp );
            emit_rm_digit( buf, Opcode { .rex_w = true, .bytes = { 0xD1 }, .len = 1 }, 5, GprMem { tmp }, false );
            emit_jcc( buf, cc_nibble( CC::AE ), even );
            detail::gpr_imm8( buf, true, 1, tmp, 1 );
            buf.bind_label( even );
            cvt( tmp );
            detail::scalar( buf, f64, 0x58, dst, dst );
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "cvt_u64_to_{} {}, {}", f64 ? "f64" : "f32", fmt_xmm( dst ), fmt_gpr( src, 64 ) ); }
    };

    namespace detail
    {
        inline void load_float_bits( MachBuffer< LabelUse >& buf, const bool f64, const Reg gpr, const Reg xmm, const uint64_t bits )
        {
            MovImm { .dst = gpr, .imm = static_cast< int64_t >( bits ) }.emit( buf );
            sse( buf, 0x66, f64, 0x6E, xmm, gpr );
        }
    } // namespace detail

    struct CvtFloatToSint
    {
        bool    f64 { };
        bool    sat { };
        uint8_t bits { };
        Reg     src { };
        Reg     dst { };
        Reg     tmp_gpr { };
        Reg     tmp_xmm { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.src );
            v.def( self.dst );
            v.early_def( self.tmp_gpr );
            v.early_def( self.tmp_xmm );
            visit_attr( v, self.f64 ? "f64" : "f32" );
            visit_attr( v, self.bits );
            visit_attr( v, self.sat ? "sat" : "trap" );
        }

        [[nodiscard]] uint64_t threshold( ) const noexcept
        {
            if ( f64 ) return bits == 32 ? 0xC1E0000000200000ull : 0xC3E0000000000000ull;
            return bits == 32 ? 0xCF000000ull : 0xDF000000ull;
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto done = buf.new_label( );
            const auto w64  = bits == 64;

            detail::cvtt( buf, f64, bits, dst, src );
            detail::gpr_imm8( buf, w64, 7, dst, 1 );
            emit_jcc( buf, cc_nibble( CC::NO ), done );

            if ( sat )
            {
                const auto not_nan = buf.new_label( );
                detail::ucomis( buf, f64, src, src );
                emit_jcc( buf, cc_nibble( CC::NP ), not_nan );
                detail::gpr_rm( buf, false, 0x31, dst, dst );
                emit_jmp( buf, done );

                buf.bind_label( not_nan );
                detail::sse( buf, 0x66, false, 0x57, tmp_xmm, tmp_xmm );
                detail::ucomis( buf, f64, src, tmp_xmm );
                emit_jcc( buf, cc_nibble( CC::B ), done );
                MovImm { .dst = dst, .imm = w64 ? INT64_MAX : INT32_MAX }.emit( buf );
            }
            else
            {
                detail::ucomis( buf, f64, src, src );
                TrapIf { .cc = CC::P, .code = ir::TrapCode::bad_conversion_to_integer }.emit( buf );
                detail::load_float_bits( buf, f64, tmp_gpr, tmp_xmm, threshold( ) );
                detail::ucomis( buf, f64, src, tmp_xmm );
                TrapIf { .cc = f64 && bits == 32 ? CC::BE : CC::B, .code = ir::TrapCode::integer_overflow }.emit( buf );
                detail::sse( buf, 0x66, false, 0x57, tmp_xmm, tmp_xmm );
                detail::ucomis( buf, f64, tmp_xmm, src );
                TrapIf { .cc = CC::B, .code = ir::TrapCode::integer_overflow }.emit( buf );
            }
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        {
            return std::format( "cvt_{}_to_sint{}{} {}, {}", f64 ? "f64" : "f32", bits, sat ? "_sat" : "", fmt_gpr( dst, bits ),
                                fmt_xmm( src ) );
        }
    };

    struct CvtFloatToU64
    {
        bool f64 { };
        bool sat { };
        Reg  src { };
        Reg  dst { };
        Reg  tmp_gpr { };
        Reg  tmp_xmm { };

        void visit( this auto& self, auto& v )
        {
            v.use( self.src );
            v.def( self.dst );
            v.early_def( self.tmp_gpr );
            v.early_def( self.tmp_xmm );
            visit_attr( v, self.f64 ? "f64" : "f32" );
            visit_attr( v, self.sat ? "sat" : "trap" );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto large    = buf.new_label( );
            const auto not_nan  = buf.new_label( );
            const auto done     = buf.new_label( );
            const auto zero_dst = [ & ]
            {
                detail::gpr_rm( buf, false, 0x31, dst, dst );
            };

            detail::load_float_bits( buf, f64, tmp_gpr, tmp_xmm, f64 ? 0x43E0000000000000ull : 0x5F000000ull );
            detail::ucomis( buf, f64, src, tmp_xmm );
            emit_jcc( buf, cc_nibble( CC::AE ), large );

            emit_jcc( buf, cc_nibble( CC::NP ), not_nan );
            if ( sat )
            {
                zero_dst( );
                emit_jmp( buf, done );
            }
            else
                TrapIf { .cc = CC::P, .code = ir::TrapCode::bad_conversion_to_integer }.emit( buf );

            buf.bind_label( not_nan );
            detail::cvtt( buf, f64, 64, dst, src );
            detail::gpr_imm8( buf, true, 7, dst, 0 );
            emit_jcc( buf, cc_nibble( CC::GE ), done );
            if ( sat ) zero_dst( );
            else
                TrapIf { .cc = CC::L, .code = ir::TrapCode::integer_overflow }.emit( buf );
            emit_jmp( buf, done );

            buf.bind_label( large );
            detail::scalar( buf, f64, 0x5C, tmp_xmm, src );
            detail::cvtt( buf, f64, 64, dst, tmp_xmm );
            emit_rm_digit( buf, Opcode { .rex_w = true, .bytes = { 0xF7 }, .len = 1 }, 3, GprMem { dst }, false );
            if ( sat )
            {
                const auto in_range = buf.new_label( );
                emit_jcc( buf, cc_nibble( CC::NO ), in_range );
                MovImm { .dst = dst, .imm = -1 }.emit( buf );
                emit_jmp( buf, done );
                buf.bind_label( in_range );
            }
            else
                TrapIf { .cc = CC::O, .code = ir::TrapCode::integer_overflow }.emit( buf );
            MovImm { .dst = tmp_gpr, .imm = INT64_MIN }.emit( buf );
            detail::gpr_rm( buf, true, 0x09, tmp_gpr, dst );
            buf.bind_label( done );
        }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "cvt_{}_to_u64{} {}, {}", f64 ? "f64" : "f32", sat ? "_sat" : "", fmt_gpr( dst, 64 ), fmt_xmm( src ) ); }
    };

    struct DummyUse
    {
        Reg reg { };

        void visit( this auto& self, auto& v )
        { v.use( self.reg ); }

        void emit( MachBuffer< LabelUse >& ) const { }

        [[nodiscard]] std::string to_string( ) const
        { return std::format( "# keep-alive {}", fmt_gpr( reg, 64 ) ); }
    };

    struct JmpTable
    {
        Reg                    index { };
        Reg                    tmp { };
        std::vector< BlockId > targets { };

        void visit( this auto& self, auto& v )
        {
            v.usedef( self.index );
            v.early_def( self.tmp );
            visit_attr( v, self.targets );
        }

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            const auto table = buf.new_label( );
            const auto t     = x86_64::detail::preg_of( tmp );

            emit_rex( buf, true, t, PReg::invalid( ) );
            buf.emit_u8( 0x8D );
            buf.emit_u8( modrm( 0b00, t.hw( ), 0b101 ) );
            buf.emit_label_ref( table, LabelUse { LabelUse::Kind::JmpRel32 } );

            emit_rm( buf,
                     Opcode {
                         .rex_w = true,
                         .bytes = { 0x63 },
                         .len   = 1
            },
                     index.as_preg( ), GprMem { AddressMode { .base = tmp, .index = index, .scale = 2 } }, false );
            detail::gpr_rm( buf, true, 0x01, index, tmp );
            emit_rm_digit( buf, Opcode { .bytes = { 0xFF }, .len = 1 }, 4, GprMem { tmp }, false );

            buf.bind_label( table );
            for ( auto i = 0uz; i < targets.size( ); ++i )
                buf.emit_label_ref( targets[ i ].id, LabelUse { LabelUse::Kind::PCRel32 }, static_cast< int32_t >( 4 * i ) );
        }

        [[nodiscard]] std::string to_string( ) const
        {
            std::string tbl;
            for ( auto i = 0uz; i < targets.size( ); ++i ) tbl += std::format( "{}.L{}", i ? ", " : "", targets[ i ].id );
            return std::format( "jmp_table {}, {}, [{}]", fmt_gpr( index, 64 ), fmt_gpr( tmp, 64 ), tbl );
        }
    };
} // namespace xiao::x86_64::inst
