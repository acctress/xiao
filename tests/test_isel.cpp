#include "support.hpp"

#include <xiao/isa/x86/abi.hpp>
#include <xiao/isa/x86/emit.hpp>
#include <xiao/isa/x86/frame.hpp>
#include <xiao/isa/x86/lower.hpp>
#include <xiao/regalloc/regalloc.hpp>

#include <array>
#include <cstring>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <vector>

using namespace xt;
using namespace xiao::x86_64;
using ir::FloatCC;
using ir::ICmpCC;

namespace
{
    struct Lowered
    {
        std::unique_ptr< ir::IRModule > irm { };
        VCode< X86Inst >                vc { };
    };

    template < typename Body >
    [[nodiscard]] Lowered lower_fn( const Type ret, const std::vector< Type >& params, Body&& body, const CallConv cc = host_call_conv( ) )
    {
        Lowered l { .irm = std::make_unique< ir::IRModule >( ) };
        auto&   fn = *l.irm->get( l.irm->declare( "f", ret, std::vector< ir::AbiParam > { params.begin( ), params.end( ) }, cc ) );
        {
            ir::IRBuilder b { fn };
            b.switch_to_block( b.add_block( std::span< const Type > { params } ) );
            Args args;
            for ( uint16_t i { }; i < params.size( ); ++i ) args.push_back( b.param( i ) );
            body( b, args );
            b.finalise( );
        }
        REQUIRE( verify( fn ).empty( ) );
        const auto env = env_for( cc );
        l.vc           = IRLowerer { env, host_abi( ) }.lower( fn );
        return l;
    }

    [[nodiscard]] std::string listing( const Lowered& l )
    {
        std::string out;
        for ( const auto& i : l.vc.insts ) out += i.to_string( ) + "\n";
        return out;
    }

    template < typename T >
    [[nodiscard]] std::size_t count( const Lowered& l )
    { return static_cast< std::size_t >( std::ranges::count_if( l.vc.insts, []( const X86Inst& i ) { return i.inner.is< T >( ); } ) ); }

    [[nodiscard]] ValueRef k64( ir::IRBuilder& b, const int64_t v )
    { return b.iconst( Type::i64, static_cast< uint64_t >( v ) ); }

    constexpr ICmpCC int_ccs[] = { ICmpCC::eq,  ICmpCC::ne,  ICmpCC::slt, ICmpCC::sle, ICmpCC::sgt,
                                   ICmpCC::sge, ICmpCC::ult, ICmpCC::ule, ICmpCC::ugt, ICmpCC::uge };

    constexpr FloatCC float_ccs[]
        = { FloatCC::ord, FloatCC::uno, FloatCC::eq,  FloatCC::ne,  FloatCC::one, FloatCC::ueq, FloatCC::gt,
            FloatCC::ge,  FloatCC::lt,  FloatCC::le,  FloatCC::ult, FloatCC::ule, FloatCC::ugt, FloatCC::uge };

    using Use = std::function< ValueRef( ir::IRBuilder&, ValueRef ) >;

    const std::vector< Use > wrappers {
        []( ir::IRBuilder&, const ValueRef c ) { return c; },
        []( ir::IRBuilder& b, const ValueRef c ) { return b.icmp( ICmpCC::ne, c, b.iconst( Type::i8, 0 ) ); },
        []( ir::IRBuilder& b, const ValueRef c ) { return b.icmp( ICmpCC::eq, c, b.iconst( Type::i8, 0 ) ); },
        []( ir::IRBuilder& b, const ValueRef c ) { return b.icmp( ICmpCC::eq, b.uextend( Type::i64, c ), b.iconst( Type::i64, 0 ) ); },
        []( ir::IRBuilder& b, const ValueRef c )
        {
            const auto once = b.icmp( ICmpCC::eq, b.uextend( Type::i32, c ), b.iconst( Type::i32, 0 ) );
            return b.icmp( ICmpCC::eq, once, b.iconst( Type::i8, 0 ) );
        },
    };

    void use_condition( ir::IRBuilder& b, const ValueRef plain, const ValueRef cond )
    {
        const auto yes    = b.add_block( );
        const auto no     = b.add_block( );
        const auto picked = b.select( cond, k64( b, 2 ), k64( b, 0 ) );
        const auto base   = b.iadd( picked, b.uextend( Type::i64, plain ) );
        b.brif( cond, yes, { }, no, { } );
        b.switch_to_block( yes );
        b.ret( b.iadd( base, k64( b, 4 ) ) );
        b.switch_to_block( no );
        b.ret( base );
    }
} // namespace

TEST_CASE( "isel folds base plus scaled index into the access", "[isel]" )
{
    const auto l = lower_fn( Type::i64, { Type::ptr, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             { b.ret( b.load( Type::i64, b.iadd( a[ 0 ], b.ishl( a[ 1 ], k64( b, 3 ) ) ), 16 ) ); } );
    CHECK( count< inst::shlq_mi8 >( l ) == 0 );
    CHECK( count< inst::addq_mr >( l ) == 0 );
    CHECK( listing( l ).contains( "*8+0x10]" ) );
}

TEST_CASE( "isel keeps an address that is also used as a value", "[isel]" )
{
    const auto l = lower_fn( Type::ptr, { Type::ptr, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             {
                                 const auto p = b.iadd( a[ 0 ], a[ 1 ] );
                                 b.ret( b.iadd( p, b.load( Type::i64, p ) ) );
                             } );
    CHECK( count< inst::addq_mr >( l ) == 2 );
}

TEST_CASE( "isel shares one folded address between a load and a store", "[isel]" )
{
    const auto l = lower_fn( Type::unit, { Type::ptr, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             {
                                 const auto p = b.iadd( a[ 0 ], b.imul( a[ 1 ], k64( b, 8 ) ) );
                                 b.store( b.bnot( b.load( Type::i64, p ) ), p );
                                 b.ret( );
                             } );
    CHECK( count< inst::imulq_rmi8 >( l ) == 0 );
    CHECK( count< inst::addq_mr >( l ) == 0 );
}

TEST_CASE( "isel does not fold an offset past the displacement range", "[isel]" )
{
    const auto l = lower_fn( Type::i64, { Type::ptr },
                             []( ir::IRBuilder& b, const Args& a )
                             { b.ret( b.load( Type::i64, b.iadd( a[ 0 ], k64( b, 1 ) ), std::numeric_limits< int32_t >::max( ) ) ); } );
    CHECK( count< inst::addq_mi8 >( l ) == 1 );
}

TEST_CASE( "isel drops pure work that nothing reads but keeps traps", "[isel]" )
{
    const auto l = lower_fn( Type::i64, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             {
                                 ( void ) b.imul( b.iadd( a[ 0 ], a[ 1 ] ), a[ 1 ] );
                                 ( void ) b.idiv( a[ 0 ], a[ 1 ] );
                                 b.ret( a[ 0 ] );
                             } );
    CHECK( count< inst::imulq_rm >( l ) == 0 );
    CHECK( count< inst::addq_mr >( l ) == 0 );
    CHECK( count< inst::idivq_m >( l ) == 1 );
}

TEST_CASE( "isel fuses one compare into every select and branch that reads it", "[isel]" )
{
    const auto l = lower_fn( Type::i64, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             {
                                 const auto c = b.icmp( ICmpCC::slt, a[ 0 ], a[ 1 ] );
                                 b.ret( b.isub( b.select( c, a[ 0 ], a[ 1 ] ), b.select( c, a[ 1 ], a[ 0 ] ) ) );
                             } );
    CHECK( count< inst::setcc_m8 >( l ) == 0 );
    CHECK( count< inst::testb_mr >( l ) == 0 );
    CHECK( count< inst::cmpq_mr >( l ) == 2 );
}

TEST_CASE( "isel traps on the inverted compare for trapz", "[isel]" )
{
    for ( const bool on_zero : { true, false } )
    {
        const auto l = lower_fn( Type::unit, { Type::i64, Type::i64 },
                                 [ & ]( ir::IRBuilder& b, const Args& a )
                                 {
                                     const auto c = b.icmp( ICmpCC::ult, a[ 0 ], a[ 1 ] );
                                     if ( on_zero ) b.trapz( c, ir::TrapCode::integer_overflow );
                                     else
                                         b.trapnz( c, ir::TrapCode::integer_overflow );
                                     b.ret( );
                                 } );
        CHECK( count< inst::setcc_m8 >( l ) == 0 );
        for ( const auto& i : l.vc.insts )
            if ( const auto* t = i.inner.get_if< inst::TrapIf >( ) ) CHECK( t->cc == ( on_zero ? CC::AE : CC::B ) );
    }
}

TEST_CASE( "isel tests bits without a separate and", "[isel]" )
{
    const auto l = lower_fn( Type::i64, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             { b.ret( b.select( b.icmp( ICmpCC::ne, b.band( a[ 0 ], k64( b, 1 ) ), k64( b, 0 ) ), a[ 0 ], a[ 1 ] ) ); } );
    CHECK( count< inst::testq_mi32 >( l ) == 1 );
    CHECK( count< inst::andq_mi8 >( l ) == 0 );
}

TEST_CASE( "isel random address shapes load and store the right element", "[isel]" )
{
    std::mt19937_64         rng { 20261222 };
    std::vector< uint8_t >  mem( 4096 );
    const auto              pick = [ & ]( const int64_t lo, const int64_t hi ) { return std::uniform_int_distribution< int64_t > { lo, hi }( rng ); };
    constexpr std::array    types { Type::i8, Type::i16, Type::i32, Type::i64 };

    for ( int round { }; round < 400; ++round )
    {
        for ( auto& x : mem ) x = static_cast< uint8_t >( rng( ) );
        const auto ty    = types[ static_cast< std::size_t >( pick( 0, 3 ) ) ];
        const auto bytes = ir::bit_width( ty ) / 8;
        const auto shift = pick( 0, 4 ), c1 = pick( -8, 8 ), c2 = pick( -64, 64 ), off = pick( -64, 64 ), i = pick( -16, 16 );
        const auto shape = pick( 0, 63 );
        const auto imm   = static_cast< int64_t >( rng( ) >> pick( 0, 60 ) );
        const auto at    = 2048 + ( ( i + c1 ) << shift ) + c2 + off;

        const auto f = compile< int64_t( uint8_t*, int64_t, int64_t ) >(
            Type::i64, { Type::ptr, Type::i64, Type::i64 },
            [ & ]( ir::IRBuilder& b, const Args& a )
            {
                const auto idx    = shape & 1 ? b.iadd( a[ 1 ], k64( b, c1 ) ) : b.isub( a[ 1 ], k64( b, -c1 ) );
                const auto scaled = shape & 2 ? b.ishl( idx, k64( b, shift ) ) : b.imul( idx, k64( b, int64_t { 1 } << shift ) );
                auto       p      = shape & 4 ? b.iadd( a[ 0 ], scaled ) : b.iadd( b.iadd( a[ 0 ], k64( b, 0 ) ), scaled );
                p                 = shape & 8 ? b.iadd( p, k64( b, c2 ) ) : b.isub( p, k64( b, -c2 ) );
                const auto old    = b.load( ty, p, static_cast< int32_t >( off ) );
                const auto value  = shape & 16 ? b.iconst( ty, static_cast< uint64_t >( imm ) ) : ty == Type::i64 ? a[ 2 ] : b.ireduce( ty, a[ 2 ] );
                b.store( value, p, static_cast< int32_t >( off ) );
                const auto wide = ty == Type::i64 ? old : b.uextend( Type::i64, old );
                b.ret( shape & 32 ? b.bxor( wide, b.iadd( scaled, idx ) ) : wide );
            } );

        auto     want = mem;
        uint64_t old { };
        std::memcpy( &old, &want[ static_cast< std::size_t >( at ) ], bytes );
        std::memcpy( &want[ static_cast< std::size_t >( at ) ], &imm, bytes );
        if ( shape & 32 ) old ^= static_cast< uint64_t >( ( ( i + c1 ) << shift ) + i + c1 );

        INFO( "round " << round << " shape " << shape << " shift " << shift );
        REQUIRE( static_cast< uint64_t >( f( mem.data( ) + 2048, i, imm ) ) == old );
        REQUIRE( mem == want );
    }
}

TEST_CASE( "isel indexes into a stack slot", "[isel]" )
{
    const auto f = compile< int64_t( int64_t, int64_t ) >( Type::i64, { Type::i64, Type::i64 },
                                                           []( ir::IRBuilder& b, const Args& a )
                                                           {
                                                               const auto pad  = b.create_stack_slot( 24, 8 );
                                                               const auto slot = b.create_stack_slot( 64, 8 );
                                                               b.store( k64( b, -1 ), b.stack_addr( Type::ptr, pad ), 16 );
                                                               for ( int64_t i { }; i < 8; ++i )
                                                                   b.store( k64( b, 100 + i ), b.stack_addr( Type::ptr, slot, static_cast< int32_t >( 8 * i ) ) );
                                                               const auto p = b.iadd( b.stack_addr( Type::ptr, slot ), b.ishl( a[ 0 ], k64( b, 3 ) ) );
                                                               b.store( a[ 1 ], p );
                                                               b.ret( b.iadd( b.load( Type::i64, p ), b.load( Type::i64, b.stack_addr( Type::ptr, slot, 56 ) ) ) );
                                                           } );
    for ( int64_t i { }; i < 7; ++i ) CHECK( f( i, 1000 ) == 1107 );
    CHECK( f( 7, 5 ) == 10 );
}

TEST_CASE( "isel integer conditions agree with C++ through every wrapper", "[isel]" )
{
    constexpr std::array< int64_t, 9 > values { 0, 1, -1, 2, 127, -128, 128, 0x7fffffff, std::numeric_limits< int64_t >::min( ) };

    const auto run = [ & ]< typename T >( const Type ty, T )
    {
        using U = std::make_unsigned_t< T >;
        for ( const auto cc : int_ccs )
            for ( std::size_t w { }; w < wrappers.size( ); ++w )
                for ( const int mode : { 0, 1, 2 } )
                {
                    const auto f = compile< int64_t( int64_t, int64_t ) >(
                        Type::i64, { Type::i64, Type::i64 },
                        [ & ]( ir::IRBuilder& b, const Args& a )
                        {
                            const auto x = ty == Type::i64 ? a[ 0 ] : b.ireduce( ty, a[ 0 ] );
                            const auto y = mode == 1 ? b.iconst( ty, 0 ) : ty == Type::i64 ? a[ 1 ] : b.ireduce( ty, a[ 1 ] );
                            const auto l = mode == 2 ? b.band( x, y ) : x;
                            const auto r = mode == 2 ? b.iconst( ty, 0 ) : y;
                            use_condition( b, b.icmp( cc, l, r ), wrappers[ w ]( b, b.icmp( cc, l, r ) ) );
                        } );
                    for ( const auto p : values )
                        for ( const auto q : values )
                        {
                            const auto x = static_cast< T >( mode == 2 ? p & q : p );
                            const auto y = static_cast< T >( mode == 0 ? q : 0 );
                            bool       c { };
                            switch ( cc )
                            {
                                case ICmpCC::eq: c = x == y; break;
                                case ICmpCC::ne: c = x != y; break;
                                case ICmpCC::slt: c = x < y; break;
                                case ICmpCC::sle: c = x <= y; break;
                                case ICmpCC::sgt: c = x > y; break;
                                case ICmpCC::sge: c = x >= y; break;
                                case ICmpCC::ult: c = static_cast< U >( x ) < static_cast< U >( y ); break;
                                case ICmpCC::ule: c = static_cast< U >( x ) <= static_cast< U >( y ); break;
                                case ICmpCC::ugt: c = static_cast< U >( x ) > static_cast< U >( y ); break;
                                case ICmpCC::uge: c = static_cast< U >( x ) >= static_cast< U >( y ); break;
                            }
                            const bool taken = w == 2 || w == 3 ? !c : c;
                            if ( f( p, q ) != c + 6 * taken ) FAIL( "cc " << int( cc ) << " wrapper " << w << " mode " << mode << " " << p << " " << q );
                        }
                }
    };
    run( Type::i8, int8_t { } );
    run( Type::i16, int16_t { } );
    run( Type::i32, int32_t { } );
    run( Type::i64, int64_t { } );
}

TEST_CASE( "isel float conditions agree with C++ through every wrapper", "[isel]" )
{
    constexpr auto                    nan = std::numeric_limits< double >::quiet_NaN( );
    constexpr std::array< double, 5 > values { 0.0, -0.0, 1.5, -2.0, nan };
    for ( const auto cc : float_ccs )
        for ( std::size_t w { }; w < wrappers.size( ); ++w )
        {
            const auto f = compile< int64_t( double, double ) >( Type::i64, { Type::f64, Type::f64 },
                                                                 [ & ]( ir::IRBuilder& b, const Args& a )
                                                                 {
                                                                     use_condition( b, b.fcmp( cc, a[ 0 ], a[ 1 ] ),
                                                                                    wrappers[ w ]( b, b.fcmp( cc, a[ 0 ], a[ 1 ] ) ) );
                                                                 } );
            for ( const auto x : values )
                for ( const auto y : values )
                {
                    const bool un = x != x || y != y;
                    bool       c { };
                    switch ( cc )
                    {
                        case FloatCC::ord: c = !un; break;
                        case FloatCC::uno: c = un; break;
                        case FloatCC::eq: c = x == y; break;
                        case FloatCC::ne: c = x != y; break;
                        case FloatCC::one: c = !un && x != y; break;
                        case FloatCC::ueq: c = un || x == y; break;
                        case FloatCC::gt: c = x > y; break;
                        case FloatCC::ge: c = x >= y; break;
                        case FloatCC::lt: c = x < y; break;
                        case FloatCC::le: c = x <= y; break;
                        case FloatCC::ult: c = un || x < y; break;
                        case FloatCC::ule: c = un || x <= y; break;
                        case FloatCC::ugt: c = un || x > y; break;
                        case FloatCC::uge: c = un || x >= y; break;
                    }
                    const bool taken = w == 2 || w == 3 ? !c : c;
                    if ( f( x, y ) != c + 6 * taken ) FAIL( "cc " << int( cc ) << " wrapper " << w << " " << x << " " << y );
                }
        }
}

TEST_CASE( "isel multiplies by small odd constants with lea", "[isel]" )
{
    for ( const int64_t k : { 3, 5, 9 } )
        for ( const bool lhs : { false, true } )
        {
            const auto body = [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( lhs ? b.imul( k64( b, k ), a[ 0 ] ) : b.imul( a[ 0 ], k64( b, k ) ) ); };
            CHECK( count< inst::leaq_rm >( lower_fn( Type::i64, { Type::i64 }, body ) ) == 1 );
            const auto f = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 }, body );
            for ( const int64_t x : { 0ll, 7ll, -11ll, 1ll << 61 } )
                CHECK( f( x ) == static_cast< int64_t >( static_cast< uint64_t >( x ) * static_cast< uint64_t >( k ) ) );
        }
}

TEST_CASE( "isel zero extends compares and narrow loads once", "[isel]" )
{
    const auto cmp = lower_fn( Type::i64, { Type::i64 }, []( ir::IRBuilder& b, const Args& a )
                               { b.ret( b.uextend( Type::i64, b.icmp( ICmpCC::eq, a[ 0 ], k64( b, 7 ) ) ) ); } );
    CHECK( count< inst::movzxq_rm8 >( cmp ) == 1 );

    const std::array< uint8_t, 8 > bytes { 0xff, 0xfe, 0xfd, 0xfc, 0xfb, 0xfa, 0xf9, 0xf8 };
    for ( const auto ty : { Type::i8, Type::i16, Type::i32 } )
    {
        const auto body = [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( b.uextend( Type::i64, b.load( ty, a[ 0 ] ) ) ); };
        const auto f    = compile< uint64_t( const uint8_t* ) >( Type::i64, { Type::ptr }, body );
        uint64_t   want { };
        std::memcpy( &want, bytes.data( ), ir::bit_width( ty ) / 8 );
        CHECK( f( bytes.data( ) ) == want );
    }
}

TEST_CASE( "isel an indexed store works with every register spilled", "[isel][regalloc]" )
{
    const auto l = lower_fn( Type::i64, { Type::ptr, Type::i64, Type::i64 },
                             []( ir::IRBuilder& b, const Args& a )
                             {
                                 const auto p = b.iadd( a[ 0 ], b.ishl( a[ 1 ], k64( b, 3 ) ) );
                                 b.store( a[ 2 ], p, 8 );
                                 b.ret( b.load( Type::i64, b.iadd( a[ 0 ], b.ishl( a[ 1 ], k64( b, 3 ) ) ), 16 ) );
                             } );

    const auto            env    = env_for( host_call_conv( ) );
    auto                  vc     = l.vc;
    auto                  allocs = regalloc::allocate( vc, env );
    std::vector< int32_t > slot_of( vc.vclasses.size( ), -1 );
    int32_t               slots { };
    for ( std::size_t o { }; o < vc.operands.size( ); ++o )
    {
        if ( vc.operands[ o ].is_fixed( ) ) continue;
        auto& slot = slot_of[ vc.operands[ o ].vreg( ).index( ) ];
        if ( slot < 0 ) slot = slots++;
        allocs.ops[ o ] = regalloc::Allocation { .slot = slot };
    }
    allocs.edits.clear( );
    allocs.spill_slots = static_cast< uint32_t >( slots );

    const auto             frame = compute_frame( vc, allocs, env );
    MachBuffer< LabelUse > buf;
    emit( vc, allocs, frame, buf );
    const auto code = std::move( buf ).finish( );

    jit::Memory memory;
    const auto  where = memory.allocate( code.code.size( ), 16 );
    REQUIRE( where.has_value( ) );
    std::memcpy( *where, code.code.data( ), code.code.size( ) );
    REQUIRE( memory.finalise( ).has_value( ) );

    const auto                f = reinterpret_cast< int64_t ( * )( int64_t*, int64_t, int64_t ) >( *where );
    std::array< int64_t, 16 > mem { };
    std::iota( mem.begin( ), mem.end( ), 0 );
    CHECK( f( mem.data( ), 4, 777 ) == 6 );
    CHECK( mem[ 5 ] == 777 );
    CHECK( mem[ 4 ] == 4 );
    CHECK( mem[ 6 ] == 6 );
}
