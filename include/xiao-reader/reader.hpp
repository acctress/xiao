#pragma once

#include <xiao-reader/parser.hpp>
#include <xiao/ir/builder.hpp>
#include <xiao/ir/module.hpp>
#include <xiao/module/module.hpp>

#include <algorithm>
#include <bit>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xiao::reader
{
    struct Module
    {
        ir::IRModule                                                        ir { };
        module::ModuleDeclarations                                          decls { };
        std::vector< std::pair< module::FuncId, ir::FunctionRef > >         functions { };
        std::vector< std::pair< module::DataId, module::DataDescription > > data { };

        [[nodiscard]] std::string_view name( const ir::ExternalName n ) const
        {
            if ( n.ns == ir::extns::function ) return decls.get( module::FuncId { n.index } ).name;
            return decls.get( module::DataId { n.index } ).name;
        }

        [[nodiscard]] std::string print( ) const
        {
            std::string out;
            ir.fmt( std::back_inserter( out ),
                    [ this ]( const ir::ExternalName n )
                    {
                        return name( n );
                    } );
            return out;
        }
    };

    namespace detail
    {
        class Failure
        {
        public:
            bool fail( const Location loc, std::string message )
            {
                if ( !m_error ) m_error = ParseError { loc.line, loc.column, std::move( message ) };
                return false;
            }

            [[nodiscard]] const std::optional< ParseError >& error( ) const noexcept
            { return m_error; }

        private:
            std::optional< ParseError > m_error { };
        };

        [[nodiscard]] inline bool fits( const ast::Int val, const ir::Type ty ) noexcept
        {
            const auto w = ir::bit_width( ty );
            if ( w >= 64 ) return true;
            if ( val.negative ) return val.magnitude <= uint64_t { 1 } << ( w - 1 );
            return val.magnitude <= ( uint64_t { 1 } << w ) - 1;
        }

        [[nodiscard]] inline uint64_t bits_of( const ast::Int val ) noexcept
        { return val.negative ? uint64_t { 0 } - val.magnitude : val.magnitude; }

        [[nodiscard]] inline module::Signature signature_of( const ast::Sig& s )
        { return module::Signature { .params = s.params, .ret = s.ret, .cc = s.cc, .variadic = s.variadic }; }

        [[nodiscard]] inline bool is_term( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            return op == br || op == brif || op == br_table || op == ret || op == trap;
        }

        using Binary  = ir::ValueRef ( ir::IRBuilder::* )( ir::ValueRef, ir::ValueRef );
        using Unary   = ir::ValueRef ( ir::IRBuilder::* )( ir::ValueRef );
        using Convert = ir::ValueRef ( ir::IRBuilder::* )( ir::Type, ir::ValueRef );

        [[nodiscard]] inline Binary binary( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            using B = ir::IRBuilder;
            switch ( op )
            {
                case iadd: return &B::iadd;
                case isub: return &B::isub;
                case imul: return &B::imul;
                case idiv: return &B::idiv;
                case udiv: return &B::udiv;
                case srem: return &B::srem;
                case urem: return &B::urem;
                case band: return &B::band;
                case bor: return &B::bor;
                case bxor: return &B::bxor;
                case ishl: return &B::ishl;
                case ushr: return &B::ushr;
                case sshr: return &B::sshr;
                case rotl: return &B::rotl;
                case rotr: return &B::rotr;
                case umulhi: return &B::umulhi;
                case smulhi: return &B::smulhi;
                case fadd: return &B::fadd;
                case fsub: return &B::fsub;
                case fmul: return &B::fmul;
                case fdiv: return &B::fdiv;
                case fmin: return &B::fmin;
                case fmax: return &B::fmax;
                case fcopysign: return &B::fcopysign;
                default: return nullptr;
            }
        }

        [[nodiscard]] inline Unary unary( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            using B = ir::IRBuilder;
            switch ( op )
            {
                case bnot: return &B::bnot;
                case ineg: return &B::ineg;
                case bswap: return &B::bswap;
                case clz: return &B::clz;
                case ctz: return &B::ctz;
                case popcnt: return &B::popcnt;
                case fneg: return &B::fneg;
                case fabs: return &B::fabs;
                case sqrt: return &B::sqrt;
                case ceil: return &B::ceil;
                case floor: return &B::floor;
                case trunc: return &B::trunc;
                case nearest: return &B::nearest;
                case fpromote: return &B::fpromote;
                case fdemote: return &B::fdemote;
                default: return nullptr;
            }
        }

        [[nodiscard]] inline Convert convert( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            using B = ir::IRBuilder;
            switch ( op )
            {
                case uextend: return &B::uextend;
                case sextend: return &B::sextend;
                case ireduce: return &B::ireduce;
                case bitcast: return &B::bitcast;
                case fcvt_from_sint: return &B::fcvt_from_sint;
                case fcvt_from_uint: return &B::fcvt_from_uint;
                case fcvt_to_sint: return &B::fcvt_to_sint;
                case fcvt_to_uint: return &B::fcvt_to_uint;
                case fcvt_to_sint_sat: return &B::fcvt_to_sint_sat;
                case fcvt_to_uint_sat: return &B::fcvt_to_uint_sat;
                default: return nullptr;
            }
        }

        class BBuilder : public Failure
        {
        public:
            BBuilder( const ast::Function& f, Module& m, ir::IRFunction& fn ) : m_f { f }, m_m { m }, m_b { fn } { }

            bool build( )
            {
                if ( !declare_preamble( ) || !add_blocks( ) ) return false;
                for ( const auto i : order( ) )
                    if ( !emit_block( i ) ) return false;
                m_b.finalise( );
                return true;
            }

        private:
            const ast::Function&                                 m_f;
            Module&                                              m_m;
            ir::IRBuilder                                        m_b;
            std::unordered_map< std::string_view, uint32_t >     m_labels { };
            std::vector< ir::BlockRef >                          m_blocks { };
            std::unordered_map< std::string_view, ir::ValueRef > m_values { };
            std::unordered_set< std::string_view >               m_names { };
            std::unordered_map< std::string_view, ir::FuncRef >  m_import_names { };
            std::vector< module::Signature >                     m_import_sigs { };

            bool declare_preamble( )
            {
                for ( const auto& [ params, ret, cc, variadic ] : m_f.sigs ) ( void ) m_b.import_signature( params, ret, cc, variadic );
                for ( const auto& i : m_f.imports )
                {
                    const auto id = m_m.decls.declare_function( i.name, module::Linkage::Import, signature_of( i.sig ) );
                    if ( !id ) return fail( i.loc, std::format( "@{} is declared with a different signature", i.name ) );
                    const auto ref = m_b.import_function( ir::ExternalName { ir::extns::function, id->id }, i.sig.params, i.sig.ret,
                                                          i.sig.cc, i.colocated, i.sig.variadic );
                    m_import_sigs.push_back( signature_of( i.sig ) );
                    m_import_names.try_emplace( i.name, ref );
                }
                for ( const auto& s : m_f.slots )
                {
                    if ( s.align == 0 || !std::has_single_bit( s.align ) ) return fail( m_f.loc, "stack slot alignment must be a power of two" );
                    ( void ) m_b.create_stack_slot( s.size, s.align );
                }
                return true;
            }

            bool bind( const std::string_view name, const ir::ValueRef v, const Location loc )
            {
                if ( !m_values.try_emplace( name, v ).second ) return fail( loc, std::format( "%{} is defined twice", name ) );
                return true;
            }

            bool add_blocks( )
            {
                if ( m_f.blocks.empty( ) ) return fail( m_f.loc, std::format( "@{} has no blocks", m_f.name ) );
                for ( auto i { 0uz }; i < m_f.blocks.size( ); ++i )
                {
                    const auto&             blk = m_f.blocks[ i ];
                    const auto&             ps  = i == 0 ? m_f.params : blk.params;
                    std::vector< ir::Type > types;
                    for ( const auto& p : ps ) types.push_back( p.abi.ty );

                    if ( !m_labels.try_emplace( blk.label, static_cast< uint32_t >( i ) ).second )
                        return fail( blk.loc, std::format( "block {} is defined twice", blk.label ) );
                    m_blocks.push_back( m_b.add_block( types ) );

                    for ( auto k { 0uz }; k < ps.size( ); ++k )
                        if ( !bind( ps[ k ].name, m_b.block_param( m_blocks.back( ), static_cast< uint16_t >( k ) ), ps[ k ].loc ) )
                            return false;
                    for ( const auto& in : blk.insts )
                    {
                        if ( !in.result.empty( ) ) m_names.insert( in.result );
                        m_names.insert( in.more_results.begin( ), in.more_results.end( ) );
                    }
                }
                return true;
            }

            [[nodiscard]] std::vector< uint32_t > order( ) const
            {
                std::vector< uint32_t >                        post;
                std::vector< uint8_t >                         seen( m_f.blocks.size( ), 0 );
                std::vector< std::pair< uint32_t, uint32_t > > stack { { 0u, 0u } };
                seen[ 0 ] = 1;
                while ( !stack.empty( ) )
                {
                    auto& [ b, next ] = stack.back( );
                    const auto& insts = m_f.blocks[ b ].insts;
                    const auto  succs = insts.empty( ) ? std::span< const ast::Target > { } : std::span { insts.back( ).targets };
                    if ( next < succs.size( ) )
                    {
                        const auto it = m_labels.find( succs[ next++ ].block );
                        if ( it != m_labels.end( ) && !seen[ it->second ] )
                        {
                            seen[ it->second ] = 1;
                            stack.emplace_back( it->second, 0u );
                        }
                        continue;
                    }
                    post.push_back( b );
                    stack.pop_back( );
                }
                std::ranges::reverse( post );
                for ( auto i { 0u }; i < m_f.blocks.size( ); ++i )
                    if ( !seen[ i ] ) post.push_back( i );
                return post;
            }

            [[nodiscard]] std::optional< ir::BlockRef > block( const ast::Target& t )
            {
                if ( const auto it = m_labels.find( t.block ); it != m_labels.end( ) && it->second != 0 ) return m_blocks[ it->second ];
                if ( m_labels.contains( t.block ) ) fail( t.loc, "a branch cannot target the entry block" );
                else
                    fail( t.loc, std::format( "unknown block {}", t.block ) );
                return std::nullopt;
            }

            [[nodiscard]] std::optional< ir::FuncRef > function( const std::string_view name, const Location loc )
            {
                if ( const auto it = m_import_names.find( name ); it != m_import_names.end( ) ) return it->second;

                const auto id = m_m.decls.get_name( name );
                if ( !id || !std::holds_alternative< module::FuncId >( *id ) )
                {
                    fail( loc, std::format( "@{} is not a declared function", name ) );
                    return std::nullopt;
                }
                const auto  fid  = std::get< module::FuncId >( *id );
                const auto& decl = m_m.decls.get( fid );
                const auto  ref  = m_b.import_function( ir::ExternalName { ir::extns::function, fid.id }, decl.sig.params, decl.sig.ret,
                                                        decl.sig.cc, decl.linkage != module::Linkage::Import, decl.sig.variadic );
                m_import_sigs.push_back( decl.sig );
                m_import_names.emplace( name, ref );
                return ref;
            }

            [[nodiscard]] std::optional< ir::ValueRef > symbol( const ast::Operand& op )
            {
                const auto id = m_m.decls.get_name( op.name );
                if ( !id )
                {
                    fail( op.loc, std::format( "unknown symbol @{}", op.name ) );
                    return std::nullopt;
                }
                if ( std::holds_alternative< module::FuncId >( *id ) )
                {
                    if ( op.offset != 0 )
                    {
                        fail( op.loc, "a function address takes no offset" );
                        return std::nullopt;
                    }
                    const auto f = function( op.name, op.loc );
                    if ( !f ) return std::nullopt;
                    return m_b.func_addr( ir::Type::ptr, *f );
                }
                const auto did = std::get< module::DataId >( *id );
                const auto gv  = m_b.create_global_value( ir::GlobalValueData {
                     .name      = ir::ExternalName { ir::extns::data, did.id },
                     .offset    = op.offset,
                     .colocated = m_m.decls.get( did ).linkage != module::Linkage::Import,
                } );
                return m_b.symbol_value( ir::Type::ptr, gv );
            }

            [[nodiscard]] std::optional< ir::ValueRef > operand( const ast::Operand& op, const std::optional< ir::Type > hint )
            {
                switch ( op.kind )
                {
                    case ast::Operand::Kind::value:
                    {
                        if ( const auto it = m_values.find( op.name ); it != m_values.end( ) ) return it->second;
                        if ( m_names.contains( op.name ) )
                            fail( op.loc, std::format( "%{} is used in a block its definition does not dominate", op.name ) );
                        else
                            fail( op.loc, std::format( "unknown value %{}", op.name ) );
                        return std::nullopt;
                    }
                    case ast::Operand::Kind::symbol: return symbol( op );
                    case ast::Operand::Kind::integer:
                    {
                        if ( !hint ) fail( op.loc, "can't infer the type of this integer; write it with iconst" );
                        else if ( ir::is_float( *hint ) )
                            fail( op.loc, std::format( "an integer can't be a {}; write it with {}const", *hint, *hint ) );
                        else if ( !fits( op.integer, *hint ) )
                            fail( op.loc, std::format( "integer does not fit in {}", *hint ) );
                        else
                            return m_b.iconst( *hint, bits_of( op.integer ) );
                        return std::nullopt;
                    }
                }
                return std::nullopt;
            }

            [[nodiscard]] std::optional< ir::Type > type_of( const ast::Operand& op ) const
            {
                if ( op.kind == ast::Operand::Kind::symbol ) return ir::Type::ptr;
                if ( op.kind != ast::Operand::Kind::value ) return std::nullopt;
                const auto it = m_values.find( op.name );
                if ( it == m_values.end( ) ) return std::nullopt;
                return m_b.value_type( it->second );
            }

            bool operands( const std::span< const ast::Operand > ops, const std::span< const std::optional< ir::Type > > hints,
                           std::vector< ir::ValueRef >& out )
            {
                for ( auto k { 0uz }; k < ops.size( ); ++k )
                {
                    const auto v = operand( ops[ k ], k < hints.size( ) ? hints[ k ] : std::nullopt );
                    if ( !v ) return false;
                    out.push_back( *v );
                }
                return true;
            }

            bool pair( const ast::Inst& in, std::vector< ir::ValueRef >& out )
            {
                const std::optional< ir::Type > hints[] = { type_of( in.args[ 1 ] ), type_of( in.args[ 0 ] ) };
                return operands( in.args, hints, out );
            }

            bool args( const std::span< const ast::Operand > ops, const std::span< const ir::AbiParam > params, std::vector< ir::ValueRef >& out )
            {
                std::vector< std::optional< ir::Type > > hints;
                for ( const auto& p : params ) hints.emplace_back( p.ty );
                return operands( ops, hints, out );
            }

            bool block_args( const ast::Target& t, const ir::BlockRef target, std::vector< ir::ValueRef >& out )
            {
                std::vector< std::optional< ir::Type > > hints;
                for ( const auto v : m_b.block_params( target ) ) hints.emplace_back( m_b.value_type( v ) );
                return operands( t.args, hints, out );
            }

            bool emit_block( const uint32_t i )
            {
                const auto& blk = m_f.blocks[ i ];
                if ( blk.insts.empty( ) || !is_term( blk.insts.back( ).op ) )
                    return fail( blk.loc, std::format( "block {} does not end with a terminator", blk.label.empty( ) ? "0" : blk.label ) );

                m_b.switch_to_block( m_blocks[ i ] );
                for ( auto k { 0uz }; k < blk.insts.size( ); ++k )
                {
                    const auto& in = blk.insts[ k ];
                    if ( k + 1 < blk.insts.size( ) && is_term( in.op ) )
                        return fail( blk.insts[ k + 1 ].loc, "instruction after the block's terminator" );
                    m_b.set_srcloc( in.loc.line );
                    if ( !emit( in ) ) return false;
                }
                return true;
            }

            bool result( const ast::Inst& in, const std::optional< ir::ValueRef > v, const std::size_t count = 1 )
            {
                if ( in.result.empty( ) ) return true;
                if ( !v ) return fail( in.loc, "this instruction has no result to name" );
                if ( in.more_results.size( ) >= count )
                    return fail( in.loc, std::format( "{} names for {} result(s)", in.more_results.size( ) + 1, count ) );
                if ( !bind( in.result, *v, in.loc ) ) return false;
                for ( auto i { 0uz }; i < in.more_results.size( ); ++i )
                    if ( !bind( in.more_results[ i ], m_b.call_result( *v, static_cast< uint32_t >( i + 1 ) ), in.loc ) ) return false;
                return true;
            }

            bool need_type( const ast::Inst& in )
            {
                if ( in.type ) return true;
                return fail( in.loc, "this instruction needs a result type, for example .i64" );
            }

            bool emit( const ast::Inst& in )
            {
                using enum ir::IROp;
                std::vector< ir::ValueRef > v;

                if ( const auto f = binary( in.op ) ) return pair( in, v ) && result( in, ( m_b.*f )( v[ 0 ], v[ 1 ] ) );
                if ( const auto f = unary( in.op ) ) return operands( in.args, { }, v ) && result( in, ( m_b.*f )( v[ 0 ] ) );
                if ( const auto f = convert( in.op ) )
                    return need_type( in ) && operands( in.args, { }, v ) && result( in, ( m_b.*f )( *in.type, v[ 0 ] ) );

                switch ( in.op )
                {
                    case iconst:
                        if ( !need_type( in ) ) return false;
                        if ( !ir::is_int( *in.type ) ) return fail( in.loc, "iconst needs an integer type" );
                        if ( !fits( in.integer, *in.type ) ) return fail( in.loc, std::format( "integer does not fit in {}", *in.type ) );
                        return result( in, m_b.iconst( *in.type, bits_of( in.integer ) ) );
                    case f32const: return result( in, m_b.f32const( std::bit_cast< float >( static_cast< uint32_t >( in.imm ) ) ) );
                    case f64const: return result( in, m_b.f64const( std::bit_cast< double >( in.imm ) ) );
                    case icmp: return pair( in, v ) && result( in, m_b.icmp( static_cast< ir::ICmpCC >( in.imm ), v[ 0 ], v[ 1 ] ) );
                    case fcmp: return pair( in, v ) && result( in, m_b.fcmp( static_cast< ir::FloatCC >( in.imm ), v[ 0 ], v[ 1 ] ) );
                    case select:
                    {
                        const std::optional< ir::Type > hints[] = { ir::Type::i64, type_of( in.args[ 2 ] ), type_of( in.args[ 1 ] ) };
                        return operands( in.args, hints, v ) && result( in, m_b.select( v[ 0 ], v[ 1 ], v[ 2 ] ) );
                    }
                    case load:
                        return need_type( in ) && operands( in.args, { }, v ) &&
                               result( in, m_b.load( *in.type, v[ 0 ], static_cast< int32_t >( in.offset ) ) );
                    case store:
                    {
                        const std::optional< ir::Type > hints[] = { in.type, std::nullopt };
                        if ( !operands( in.args, hints, v ) ) return false;
                        m_b.store( v[ 0 ], v[ 1 ], static_cast< int32_t >( in.offset ) );
                        return result( in, std::nullopt );
                    }
                    case stack_addr:
                        return result( in, m_b.stack_addr( in.type.value_or( ir::Type::ptr ), ir::StackSlotRef { static_cast< uint32_t >( in.imm ) },
                                                           static_cast< int32_t >( in.offset ) ) );
                    case symbol_value:
                    {
                        const auto     id = m_m.decls.get_name( in.callee );
                        module::DataId did { };
                        if ( id && std::holds_alternative< module::DataId >( *id ) ) did = std::get< module::DataId >( *id );
                        else if ( id )
                            return fail( in.loc, std::format( "@{} is a function; use func_addr", in.callee ) );
                        else
                            did = *m_m.decls.declare_data( in.callee, module::Linkage::Import, false );
                        const auto gv = m_b.create_global_value( ir::GlobalValueData {
                            .name = ir::ExternalName { ir::extns::data, did.id }, .offset = in.offset, .colocated = in.colocated } );
                        return result( in, m_b.symbol_value( in.type.value_or( ir::Type::ptr ), gv ) );
                    }
                    case func_addr:
                    {
                        const auto f = function( in.callee, in.loc );
                        return f && result( in, m_b.func_addr( in.type.value_or( ir::Type::ptr ), *f ) );
                    }
                    case call:
                    {
                        const auto f = function( in.callee, in.loc );
                        if ( !f ) return false;
                        const auto& sig = m_import_sigs[ f->id ];
                        if ( !args( in.args, sig.params, v ) ) return false;
                        const auto r = m_b.call( *f, v );
                        return result( in, sig.ret.empty( ) ? std::nullopt : std::optional { r }, sig.ret.size( ) );
                    }
                    case call_indirect:
                    {
                        if ( in.imm >= m_f.sigs.size( ) ) return fail( in.loc, std::format( "sig{} is not declared", in.imm ) );
                        const auto&                              s = m_f.sigs[ in.imm ];
                        std::vector< std::optional< ir::Type > > hints { std::nullopt };
                        for ( const auto& p : s.params ) hints.emplace_back( p.ty );
                        if ( !operands( in.args, hints, v ) ) return false;
                        const auto r = m_b.call_indirect( ir::SigRef { static_cast< uint32_t >( in.imm ) }, v[ 0 ], std::span { v }.subspan( 1 ) );
                        return result( in, s.ret.empty( ) ? std::nullopt : std::optional { r }, s.ret.size( ) );
                    }
                    case br:
                    {
                        const auto t = block( in.targets[ 0 ] );
                        if ( !t || !block_args( in.targets[ 0 ], *t, v ) ) return false;
                        m_b.br( *t, v );
                        return result( in, std::nullopt );
                    }
                    case brif:
                    {
                        const std::optional< ir::Type > hint[] = { ir::Type::i64 };
                        std::vector< ir::ValueRef >     then_args, else_args;
                        const auto                      then_b = block( in.targets[ 0 ] );
                        const auto                      else_b = then_b ? block( in.targets[ 1 ] ) : std::nullopt;
                        if ( !else_b || !operands( in.args, hint, v ) || !block_args( in.targets[ 0 ], *then_b, then_args ) ||
                             !block_args( in.targets[ 1 ], *else_b, else_args ) )
                            return false;
                        m_b.brif( v[ 0 ], *then_b, then_args, *else_b, else_args );
                        return result( in, std::nullopt );
                    }
                    case br_table:
                    {
                        std::vector< ir::BlockRef > table;
                        for ( const auto& t : in.targets )
                        {
                            const auto b = block( t );
                            if ( !b ) return false;
                            table.push_back( *b );
                        }
                        if ( !operands( in.args, { }, v ) ) return false;
                        m_b.br_table( v[ 0 ], table.back( ), std::span { table }.first( table.size( ) - 1 ) );
                        return result( in, std::nullopt );
                    }
                    case ret:
                    {
                        const std::vector< std::optional< ir::Type > > hints { m_f.ret.begin( ), m_f.ret.end( ) };
                        if ( !operands( in.args, hints, v ) ) return false;
                        m_b.ret( v );
                        return result( in, std::nullopt );
                    }
                    case trap: m_b.trap( static_cast< ir::TrapCode >( in.imm ) ); return result( in, std::nullopt );
                    case trapz:
                    case trapnz:
                        if ( !operands( in.args, { }, v ) ) return false;
                        if ( in.op == trapz ) m_b.trapz( v[ 0 ], static_cast< ir::TrapCode >( in.imm ) );
                        else
                            m_b.trapnz( v[ 0 ], static_cast< ir::TrapCode >( in.imm ) );
                        return result( in, std::nullopt );
                    default: return fail( in.loc, std::format( "{} is not supported by the reader", in.op ) );
                }
            }
        };

        inline bool build_data( const ast::Data& d, Module& m, const module::DataId id, Failure& f )
        {
            module::DataDescription desc;
            if ( d.init.size( ) == 1 )
                if ( const auto* z = std::get_if< ast::DataItem::Zeros >( &d.init[ 0 ].item ) )
                {
                    desc.define_zeroinit( z->size );
                    if ( d.align ) desc.set_align( *d.align );
                    m.data.emplace_back( id, std::move( desc ) );
                    return true;
                }

            std::vector< uint8_t >                                     bytes;
            std::vector< std::pair< uint32_t, const ast::DataItem* > > addrs;
            for ( const auto& item : d.init )
            {
                if ( const auto* b = std::get_if< ast::DataItem::Bytes >( &item.item ) ) bytes.insert( bytes.end( ), b->bytes.begin( ), b->bytes.end( ) );
                else if ( const auto* s = std::get_if< ast::DataItem::Scalar >( &item.item ) )
                {
                    if ( !fits( s->value, s->type ) ) return f.fail( item.loc, std::format( "integer does not fit in {}", s->type ) );
                    const auto v = bits_of( s->value );
                    for ( auto k { 0u }; k < ir::bit_width( s->type ) / 8u; ++k ) bytes.push_back( static_cast< uint8_t >( v >> ( k * 8 ) ) );
                }
                else if ( std::holds_alternative< ast::DataItem::Address >( item.item ) )
                {
                    addrs.emplace_back( static_cast< uint32_t >( bytes.size( ) ), &item );
                    bytes.insert( bytes.end( ), 8, 0 );
                }
                else
                    bytes.insert( bytes.end( ), std::get< ast::DataItem::Zeros >( item.item ).size, 0 );
            }

            desc.define( bytes );
            if ( d.align ) desc.set_align( *d.align );
            for ( const auto [ offset, item ] : addrs )
            {
                const auto& a   = std::get< ast::DataItem::Address >( item->item );
                const auto  sym = m.decls.get_name( a.name );
                if ( !sym ) return f.fail( item->loc, std::format( "unknown symbol @{}", a.name ) );
                if ( const auto* fid = std::get_if< module::FuncId >( &*sym ) )
                {
                    if ( a.offset != 0 ) return f.fail( item->loc, "a function address takes no offset" );
                    desc.write_function_addr( offset, desc.import_function( ir::ExternalName { ir::extns::function, fid->id } ) );
                }
                else
                {
                    const auto did = std::get< module::DataId >( *sym );
                    desc.write_data_addr( offset, desc.import_global_value( ir::ExternalName { ir::extns::data, did.id } ), a.offset );
                }
            }
            m.data.emplace_back( id, std::move( desc ) );
            return true;
        }
    } // namespace detail

    [[nodiscard]] inline std::expected< Module, ParseError > parse_module( const std::string_view text )
    {
        auto tree = parse_ast( text );
        if ( !tree ) return std::unexpected( tree.error( ) );

        Module          m;
        detail::Failure f;
        using module::Linkage;

        for ( const auto& d : tree->declares )
            if ( !m.decls.declare_function( d.name, Linkage::Import, detail::signature_of( d.sig ) ) )
                f.fail( d.loc, std::format( "@{} is declared with a different signature", d.name ) );

        std::unordered_set< std::string_view > defined;
        for ( const auto& fn : tree->functions )
        {
            std::vector< ir::AbiParam > params;
            for ( const auto& p : fn.params ) params.push_back( p.abi );
            const auto id = m.decls.declare_function( fn.name, fn.internal ? Linkage::Local : Linkage::Export,
                                                      module::Signature { .params = params, .ret = fn.ret, .cc = fn.cc } );
            if ( !defined.insert( fn.name ).second ) f.fail( fn.loc, std::format( "@{} is defined twice", fn.name ) );
            else if ( !id )
                f.fail( fn.loc, std::format( "@{} is declared with a different signature", fn.name ) );
            else
                m.functions.emplace_back( *id, m.ir.declare( fn.name, fn.ret, params, fn.cc ) );
        }

        std::vector< module::DataId > data_ids;
        for ( const auto& d : tree->data )
        {
            const auto linkage = d.internal ? Linkage::Local : d.external ? Linkage::Import : Linkage::Export;
            const auto id      = m.decls.declare_data( d.name, linkage, d.writable );
            if ( !id ) f.fail( d.loc, std::format( "@{} is already a function", d.name ) );
            else if ( !d.external && !defined.insert( d.name ).second )
                f.fail( d.loc, std::format( "@{} is defined twice", d.name ) );
            data_ids.push_back( id.value_or( module::DataId { } ) );
        }
        if ( f.error( ) ) return std::unexpected( *f.error( ) );

        for ( auto i { 0uz }; i < tree->functions.size( ); ++i )
        {
            detail::BBuilder b { tree->functions[ i ], m, *m.ir.get( m.functions[ i ].second ) };
            if ( !b.build( ) ) return std::unexpected( *b.error( ) );
        }

        for ( auto i { 0uz }; i < tree->data.size( ); ++i )
            if ( !tree->data[ i ].external && !detail::build_data( tree->data[ i ], m, data_ids[ i ], f ) ) return std::unexpected( *f.error( ) );

        return m;
    }

    [[nodiscard]] inline std::expected< void, module::ModuleError > define_all( module::Module& target, Module& m )
    {
        for ( auto i { 0u }; i < m.decls.size( ); ++i )
        {
            const auto& d  = m.decls.get( module::FuncId { i } );
            const auto  id = target.declare_function( d.name, d.linkage, d.sig );
            if ( !id ) return std::unexpected( id.error( ) );
            if ( id->id != i ) return std::unexpected( module::ModuleError::IncompatibleDeclaration );
        }
        for ( auto i { 0u }; i < m.decls.data_count( ); ++i )
        {
            const auto& d  = m.decls.get( module::DataId { i } );
            const auto  id = target.declare_data( d.name, d.linkage, d.writable );
            if ( !id ) return std::unexpected( id.error( ) );
            if ( id->id != i ) return std::unexpected( module::ModuleError::IncompatibleDeclaration );
        }
        for ( const auto& [ id, ref ] : m.functions )
        {
            codegen::Context ctx { *m.ir.get( ref ) };
            if ( const auto r = target.define_function( id, ctx ); !r ) return r;
        }
        for ( const auto& [ id, desc ] : m.data )
            if ( const auto r = target.define_data( id, desc ); !r ) return r;
        return { };
    }
} // namespace xiao::reader
