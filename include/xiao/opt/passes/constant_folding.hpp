#pragma once

#include <xiao/opt/editor.hpp>
#include <bit>
#include <optional>
#include <utility>

namespace xiao::opt
{
    namespace detail
    {
        [[nodiscard]] constexpr uint64_t mask( const ir::Type ty, const uint64_t val ) noexcept
        {
            const auto w = ir::bit_width( ty );
            return w >= 64 ? val : val & ( ( uint64_t { 1 } << w ) - 1 );
        }

        [[nodiscard]] constexpr int64_t sext( const ir::Type ty, const uint64_t val ) noexcept
        {
            const auto sh = 64 - ir::bit_width( ty );
            return static_cast< int64_t >( val << sh ) >> sh;
        }

        [[nodiscard]] constexpr std::optional< uint64_t > eval( const ir::IRInst& isnt, const ir::Type ty, const uint64_t a,
                                                                const uint64_t b ) noexcept
        {
            using enum ir::IROp;
            const uint32_t w = ir::bit_width( ty );
            const auto     n = b & ( w - 1 );

            switch ( isnt.op )
            {
                case iadd: return a + b;
                case isub: return a - b;
                case imul: return a * b;
                case band: return a & b;
                case bor: return a | b;
                case bxor: return a ^ b;
                case bnot: return ~a;
                case ineg: return uint64_t { 0 } - a;
                case ishl: return a << n;
                case ushr: return mask( ty, a ) >> n;
                case sshr: return static_cast< uint64_t >( sext( ty, a ) >> n );
                case rotl:
                case rotr:
                {
                    const auto v = mask( ty, a );
                    if ( n == 0 ) return v;
                    return isnt.op == rotl ? ( v << n ) | ( v >> ( w - n ) ) : ( v >> n ) | ( v << ( w - n ) );
                }
                case bswap:
                {
                    uint64_t r { };
                    for ( uint32_t k { }; k < w / 8; ++k ) r = ( r << 8 ) | ( ( a >> ( 8 * k ) ) & 0xFF );
                    return r;
                }
                case clz: return static_cast< uint64_t >( std::countl_zero( mask( ty, a ) ) ) - ( 64 - w );
                case ctz: return mask( ty, a ) == 0 ? w : static_cast< uint64_t >( std::countr_zero( a ) );
                case popcnt: return static_cast< uint64_t >( std::popcount( mask( ty, a ) ) );
                case udiv:
                case urem:
                {
                    const auto d = mask( ty, b );
                    if ( d == 0 ) return std::nullopt;
                    return isnt.op == udiv ? mask( ty, a ) / d : mask( ty, a ) % d;
                }
                case idiv:
                case srem:
                {
                    const auto x = sext( ty, a ), d = sext( ty, b );
                    if ( d == 0 ) return std::nullopt;
                    if ( d == -1 )
                    {
                        if ( isnt.op == srem ) return 0;
                        if ( x == sext( ty, uint64_t { 1 } << ( w - 1 ) ) ) return std::nullopt;
                        return uint64_t { 0 } - static_cast< uint64_t >( x );
                    }
                    return static_cast< uint64_t >( isnt.op == idiv ? x / d : x % d );
                }
                case icmp:
                {
                    const auto ua = mask( ty, a ), ub = mask( ty, b );
                    const auto sa = sext( ty, a ), sb = sext( ty, b );
                    switch ( isnt.cc )
                    {
                        case ir::ICmpCC::eq: return ua == ub;
                        case ir::ICmpCC::ne: return ua != ub;
                        case ir::ICmpCC::slt: return sa < sb;
                        case ir::ICmpCC::sle: return sa <= sb;
                        case ir::ICmpCC::sgt: return sa > sb;
                        case ir::ICmpCC::sge: return sa >= sb;
                        case ir::ICmpCC::ult: return ua < ub;
                        case ir::ICmpCC::ule: return ua <= ub;
                        case ir::ICmpCC::ugt: return ua > ub;
                        case ir::ICmpCC::uge: return ua >= ub;
                    }
                    return std::nullopt;
                }
                case uextend: return mask( ty, a );
                case sextend: return static_cast< uint64_t >( sext( ty, a ) );
                case ireduce: return a;
                default: return std::nullopt;
            }
        }

        class ConstantFolder
        {
        public:
            explicit ConstantFolder( FuncEditor& editor ) : m_editor { editor }, m_fn { editor.func( ) } { }

            [[nodiscard]] bool run( ir::IRBlock& block, const uint32_t i )
            {
                if ( m_editor.is_removed( i ) ) return false;

                auto& inst = m_fn.insts[ i ];
                switch ( inst.op )
                {
                    case ir::IROp::brif: return fold_brif( block, inst );
                    case ir::IROp::br_table: return fold_br_table( block, inst );
                    case ir::IROp::trapz:
                    case ir::IROp::trapnz: return fold_trap( inst, i );
                    default: break;
                }

                if ( inst.ops_count == 0 || m_editor.resolve( inst.result ) != inst.result ) return false;
                return fold( inst ) || simplify( inst );
            }

        private:
            FuncEditor&     m_editor;
            ir::IRFunction& m_fn;

            [[nodiscard]] std::optional< uint64_t > constant( const ir::ValueRef value ) const
            {
                const auto def = m_fn.values[ m_editor.resolve( value ).id ].inst.id;
                if ( def == ~0u || m_editor.is_removed( def ) || m_fn.insts[ def ].op != ir::IROp::iconst ) return std::nullopt;
                return m_fn.insts[ def ].imm;
            }

            [[nodiscard]] ir::Type type( const ir::ValueRef value ) const
            { return m_fn.values[ value.id ].type; }

            bool to_const( ir::IRInst& inst, const uint64_t value )
            {
                inst.op        = ir::IROp::iconst;
                inst.cc        = { };
                inst.ops_count = 0;
                inst.imm       = detail::mask( type( inst.result ), value );
                m_editor.mark_changed( );
                return true;
            }

            bool to_alias( const ir::IRInst& inst, const ir::ValueRef value )
            {
                m_editor.replace_uses( inst.result, value );
                return true;
            }

            [[nodiscard]] bool fold( ir::IRInst& inst )
            {
                if ( inst.ops_count > 2 ) return false;

                const auto a = constant( m_editor.operand( inst, 0 ) );
                const auto b = inst.ops_count == 2 ? constant( m_editor.operand( inst, 1 ) ) : std::optional< uint64_t > { 0 };

                if ( !a || !b ) return false;

                const auto value = detail::eval( inst, type( m_editor.operand( inst, 0 ) ), *a, *b );
                return value && to_const( inst, *value );
            }

            [[nodiscard]] bool fold_brif( ir::IRBlock& block, ir::IRInst& inst ) const
            {
                const auto c = constant( m_editor.operand( inst, 0 ) );
                if ( !c ) return false;

                const auto [ then_args, else_args ] = ir::branch_args( m_fn, block, inst );
                const auto taken                    = *c ? then_args : else_args;

                inst.op         = ir::IROp::br;
                inst.ops_offset = static_cast< uint32_t >( taken.data( ) - m_fn.operands.data( ) );
                inst.ops_count  = static_cast< uint16_t >( taken.size( ) );

                if ( !*c ) ++block.succs_offset;
                block.succs_count = 1;
                m_editor.mark_changed( );

                return true;
            }

            [[nodiscard]] bool fold_br_table( ir::IRBlock& block, ir::IRInst& inst ) const
            {
                const auto c = constant( m_editor.operand( inst, 0 ) );
                if ( !c ) return false;

                const auto targets = block.succs_count - 1;

                inst.op             = ir::IROp::br;
                inst.ops_count      = 0;
                block.succs_offset += *c < targets ? static_cast< uint32_t >( *c ) : targets;
                block.succs_count   = 1;
                m_editor.mark_changed( );

                return true;
            }

            [[nodiscard]] bool fold_trap( const ir::IRInst& in, const uint32_t i ) const
            {
                const auto c = constant( m_editor.operand( in, 0 ) );
                if ( !c || ( in.op == ir::IROp::trapz ) != ( *c != 0 ) ) return false;
                m_editor.remove( i );

                return true;
            }

            [[nodiscard]] bool simplify( ir::IRInst& inst )
            {
                using enum ir::IROp;

                if ( inst.op == select )
                {
                    const auto x = m_editor.operand( inst, 1 ), y = m_editor.operand( inst, 2 );
                    if ( const auto c = constant( m_editor.operand( inst, 0 ) ) ) return to_alias( inst, *c ? x : y );
                    return x == y && to_alias( inst, x );
                }

                if ( inst.op == bnot || inst.op == ineg )
                {
                    const auto def = m_fn.values[ m_editor.operand( inst, 0 ).id ].inst.id;
                    if ( def == ~0u || m_editor.is_removed( def ) || m_fn.insts[ def ].op != inst.op ) return false;
                    return to_alias( inst, m_editor.operand( m_fn.insts[ def ], 0 ) );
                }

                if ( inst.ops_count != 2 ) return false;

                auto       x = m_editor.operand( inst, 0 ), y = m_editor.operand( inst, 1 );
                const auto ty = type( x );

                if ( !ir::is_int( ty ) ) return false;

                const bool commu = inst.op == iadd || inst.op == imul || inst.op == band || inst.op == bor || inst.op == bxor;
                if ( commu && constant( x ) && !constant( y ) ) std::swap( x, y );

                if ( x == y )
                {
                    switch ( inst.op )
                    {
                        case isub:
                        case bxor: return to_const( inst, 0 );
                        case band:
                        case bor: return to_alias( inst, x );
                        case icmp:
                        {
                            using enum ir::ICmpCC;
                            const auto cc = inst.cc;
                            return to_const( inst, cc == eq || cc == sle || cc == sge || cc == ule || cc == uge );
                        }
                        default: return false;
                    }
                }

                const auto k = constant( y );
                if ( !k ) return false;

                const auto ones = detail::mask( ty, ~uint64_t { } );
                const auto w    = ir::bit_width( ty );

                switch ( inst.op )
                {
                    case iadd:
                    case isub:
                    case bor:
                    case bxor:
                        if ( *k == 0 ) return to_alias( inst, x );
                        if ( inst.op == bor && *k == ones ) return to_const( inst, ones );
                        return false;
                    case imul:
                        if ( *k == 1 ) return to_alias( inst, x );
                        return *k == 0 && to_const( inst, 0 );
                    case band:
                        if ( *k == ones ) return to_alias( inst, x );
                        return *k == 0 && to_const( inst, 0 );
                    case udiv:
                    case idiv: return *k == 1 && to_alias( inst, x );
                    case urem: return *k == 1 && to_const( inst, 0 );
                    case srem: return ( *k == 1 || *k == ones ) && to_const( inst, 0 );
                    case ishl:
                    case ushr:
                    case sshr:
                    case rotl:
                    case rotr: return ( *k & ( w - 1 ) ) == 0 && to_alias( inst, x );
                    default: return false;
                }
            }
        };
    } // namespace detail

    inline void fold_constants( FuncEditor& editor )
    {
        detail::ConstantFolder folder { editor };
        auto&                  fn = editor.func( );

        for ( bool again { true }; again; )
        {
            again = false;
            for ( auto& block : fn.blocks )
                for ( uint32_t i { block.insts_offset }; i < block.insts_offset + block.insts_count; ++i ) again |= folder.run( block, i );
        }
    }

} // namespace xiao::opt