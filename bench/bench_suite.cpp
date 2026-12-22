#include "support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <functional>
#include <print>

using namespace xt;
using CC = ir::ICmpCC;

namespace
{
    using Body   = std::function< ValueRef( ir::IRBuilder&, const Args& ) >;
    using Values = std::vector< ValueRef >;

    const std::vector three_args { ir::AbiParam { Type::i64 }, ir::AbiParam { Type::i64 }, ir::AbiParam { Type::ptr } };

    struct Program
    {
        std::string group;
        std::string name;
        int64_t     n;
        Body        body;
    };

    struct Init
    {
        ValueRef value;
        Type     type { Type::i64 };
    };

    Values loop_while( ir::IRBuilder& b, const std::vector< Init >& init, const std::function< ValueRef( const Values& ) >& cond,
                       const std::function< Values( const Values& ) >& step )
    {
        std::vector< Type > types;
        Values              start;
        for ( const auto& [ value, type ] : init )
        {
            types.push_back( type );
            start.push_back( value );
        }
        const auto header = b.add_block( std::span< const Type > { types } );
        const auto body   = b.add_block( );
        const auto exit   = b.add_block( );
        b.br( header, start );

        b.switch_to_block( header );
        Values state;
        for ( uint16_t k { }; k < init.size( ); ++k ) state.push_back( b.block_param( header, k ) );
        b.brif( cond( state ), body, { }, exit, { } );

        b.switch_to_block( body );
        const auto next = step( state );
        b.br( header, next );

        b.switch_to_block( exit );
        return state;
    }

    Values loop( ir::IRBuilder& b, const ValueRef from, const ValueRef to, std::vector< Init > init,
                 const std::function< Values( ValueRef, const Values& ) >& step )
    {
        init.insert( init.begin( ), Init { from } );
        auto out = loop_while(
            b, init,
            [ & ]( const Values& s )
            {
                return b.icmp( CC::slt, s[ 0 ], to );
            },
            [ & ]( const Values& s )
            {
                auto next = step( s[ 0 ], Values { s.begin( ) + 1, s.end( ) } );
                next.insert( next.begin( ), b.iadd_imm( s[ 0 ], 1 ) );
                return next;
            } );
        out.erase( out.begin( ) );
        return out;
    }

    ValueRef k64( ir::IRBuilder& b, const uint64_t v )
    { return b.iconst( Type::i64, v ); }

    ValueRef at( ir::IRBuilder& b, const ValueRef base, const ValueRef index )
    { return b.iadd( base, b.ishl_imm( index, 3 ) ); }

    ValueRef scaled( ir::IRBuilder& b, const ValueRef v )
    { return b.fcvt_to_sint( Type::i64, b.fmul( v, b.f64const( 1e6 ) ) ); }

    void fill( ir::IRBuilder& b, const ValueRef mem, const ValueRef n, const uint64_t mul, const uint64_t mask )
    {
        loop( b, k64( b, 0 ), n, { },
              [ & ]( const ValueRef i, const Values& )
              {
                  b.store( b.band_imm( b.ushr_imm( b.imul_imm( i, static_cast< int64_t >( mul ) ), 7 ), static_cast< int64_t >( mask ) ),
                           at( b, mem, i ) );
                  return Values { };
              } );
    }

    std::vector< Program > integer_programs( )
    {
        const std::string g { "integer" };
        return {
            {g, "sum of squares", 20'000,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 return Values { b.iadd( s[ 0 ], b.imul( i, i ) ) };
 } )[ 0 ];
 }},
            {g,      "fibonacci", 20'000,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) }, { k64( b, 1 ) } },
 [ & ]( ValueRef, const Values& s )
 {
 return Values { s[ 1 ], b.iadd( s[ 0 ], s[ 1 ] ) };
 } )[ 0 ];
 }},
            {g,     "polynomial", 10'000,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 auto p = k64( b, 3 );
 for ( const int64_t c : { 5, 7, 11, 13, 17, 19 } ) p = b.iadd_imm( b.imul( p, i ), c );
 return Values { b.bxor( s[ 0 ], p ) };
 } )[ 0 ];
 }},
            {g,     "lcg random", 20'000,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 0 ), a[ 0 ], { { a[ 1 ] } },
 [ & ]( ValueRef, const Values& s )
 {
 return Values { b.iadd_imm( b.imul_imm( s[ 0 ], 6364136223846793005 ), 1442695040888963407 ) };
 } )[ 0 ];
 }},
            {g,            "gcd",    400,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 1 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto r = loop_while(
 b, { { i }, { k64( b, 3600 ) } },
 [ & ]( const Values& v )
 {
 return b.icmp_imm( CC::ne, v[ 1 ], 0 );
 },
 [ & ]( const Values& v )
 {
 return Values { v[ 1 ], b.srem( v[ 0 ], v[ 1 ] ) };
 } );
 return Values { b.iadd( s[ 0 ], r[ 0 ] ) };
 } )[ 0 ];
 }},
            {g,        "collatz",    300,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 1 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 return Values { loop_while(
 b, { { i }, { s[ 0 ] } },
 [ & ]( const Values& v )
 {
 return b.icmp_imm( CC::ne, v[ 0 ], 1 );
 },
 [ & ]( const Values& v )
 {
 const auto odd = b.iadd_imm( b.imul_imm( v[ 0 ], 3 ), 1 );
 return Values {
 b.select( b.icmp_imm( CC::ne, b.band_imm( v[ 0 ], 1 ), 0 ), odd, b.sshr_imm( v[ 0 ], 1 ) ),
 b.iadd_imm( v[ 1 ], 1 ) };
 } )[ 1 ] };
 } )[ 0 ];
 }},
            {g,    "prime count",    800,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 2 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto r = loop_while(
 b, { { k64( b, 2 ) }, { k64( b, 1 ) } },
 [ & ]( const Values& v )
 {
 const auto more = b.uextend( Type::i64, b.icmp( CC::sle, b.imul( v[ 0 ], v[ 0 ] ), i ) );
 return b.icmp_imm( CC::ne, b.band( more, v[ 1 ] ), 0 );
 },
 [ & ]( const Values& v )
 {
 return Values { b.iadd_imm( v[ 0 ], 1 ),
 b.uextend( Type::i64, b.icmp_imm( CC::ne, b.srem( i, v[ 0 ] ), 0 ) ) };
 } );
 return Values { b.iadd( s[ 0 ], r[ 1 ] ) };
 } )[ 0 ];
 }},
            {g,  "modular power",    200,
             []( ir::IRBuilder& b, const Args& a )
 {
 return loop( b, k64( b, 1 ), a[ 0 ], { { k64( b, 0 ) } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto r = loop_while(
 b, { { k64( b, 1 ) }, { i }, { k64( b, 65'537 ) } },
 [ & ]( const Values& v )
 {
 return b.icmp_imm( CC::ne, v[ 2 ], 0 );
 },
 [ & ]( const Values& v )
 {
 const auto hit  = b.icmp_imm( CC::ne, b.band_imm( v[ 2 ], 1 ), 0 );
 const auto mult = b.urem_imm( b.imul( v[ 0 ], v[ 1 ] ), 1'000'003 );
 return Values { b.select( hit, mult, v[ 0 ] ), b.urem_imm( b.imul( v[ 1 ], v[ 1 ] ), 1'000'003 ),
 b.ushr_imm( v[ 2 ], 1 ) };
 } );
 return Values { b.iadd( s[ 0 ], r[ 0 ] ) };
 } )[ 0 ];
 }},
        };
    }

    std::vector< Program > bit_programs( )
    {
        const std::string g { "bits" };
        const auto        mix = []( const std::function< ValueRef( ir::IRBuilder&, ValueRef, ValueRef ) >& f )
        {
            return [ f ]( ir::IRBuilder& b, const Args& a )
            {
                return loop( b, k64( b, 0 ), a[ 0 ], { { a[ 1 ] } },
                             [ & ]( const ValueRef i, const Values& s )
                             {
                                 return Values { f( b, i, s[ 0 ] ) };
                             } )[ 0 ];
            };
        };
        return {
            { g, "xorshift", 20'000,
             mix(
                  []( ir::IRBuilder& b, ValueRef, ValueRef x )
                  {
                      x = b.bxor( x, b.ishl_imm( x, 13 ) );
                      x = b.bxor( x, b.ushr_imm( x, 7 ) );
                      return b.bxor( x, b.ishl_imm( x, 17 ) );
                  } ) },
            { g, "murmur mix", 10'000,
             mix(
                  []( ir::IRBuilder& b, const ValueRef i, ValueRef x )
                  {
                      x = b.bxor( x, i );
                      x = b.imul_imm( b.bxor( x, b.ushr_imm( x, 33 ) ), static_cast< int64_t >( 0xff51afd7ed558ccdULL ) );
                      x = b.imul_imm( b.bxor( x, b.ushr_imm( x, 33 ) ), static_cast< int64_t >( 0xc4ceb9fe1a85ec53ULL ) );
                      return b.bxor( x, b.ushr_imm( x, 33 ) );
                  } ) },
            { g, "fnv hash", 5'000,
             mix(
                  []( ir::IRBuilder& b, const ValueRef i, ValueRef x )
                  {
                      for ( const int64_t shift : { 0, 8, 16, 24 } )
                          x = b.imul_imm( b.bxor( x, b.band_imm( b.ushr_imm( i, shift ), 255 ) ), 1'099'511'628'211 );
                      return x;
                  } ) },
            { g, "bit reverse", 5'000,
             mix(
                  []( ir::IRBuilder& b, const ValueRef i, const ValueRef x )
                  {
                      auto v = b.bxor( x, i );
                      for ( const auto& [ mask, shift ] : {
                                std::pair { 0x5555555555555555LL, 1 }, std::pair { 0x3333333333333333LL, 2 },
                                std::pair { 0x0f0f0f0f0f0f0f0fLL, 4 } } )
                          v = b.bor( b.band_imm( b.ushr_imm( v, shift ), mask ), b.ishl_imm( b.band_imm( v, mask ), shift ) );
                      return b.bswap( v );
                  } ) },
            { g, "popcount", 20'000,
             mix(
                  []( ir::IRBuilder& b, const ValueRef i, const ValueRef x )
                  {
                      return b.iadd( x, b.popcnt( b.imul_imm( i, 0x9e3779b97f4a7c15LL ) ) );
                  } ) },
            { g, "crc32", 600,
             mix(
                  []( ir::IRBuilder& b, const ValueRef i, const ValueRef x )
                  {
                      auto c = b.bxor( x, b.band_imm( i, 255 ) );
                      for ( int k { }; k < 8; ++k )
                          c = b.bxor( b.ushr_imm( c, 1 ), b.band_imm( b.ineg( b.band_imm( c, 1 ) ), 0xedb88320LL ) );
                      return c;
                  } ) },
            { g, "sip round", 5'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  return loop(
                      b, k64( b, 0 ), a[ 0 ],
                      { { a[ 1 ] }, { k64( b, 0x646f72616e646f6d ) }, { k64( b, 0x6c7967656e657261 ) }, { k64( b, 0x7465646279746573 ) } },
                      [ & ]( const ValueRef i, const Values& s )
                      {
                          auto v0 = b.iadd( s[ 0 ], s[ 1 ] );
                          auto v1 = b.bxor( b.rotl_imm( s[ 1 ], 13 ), v0 );
                          v0      = b.rotl_imm( v0, 32 );
                          auto v2 = b.iadd( s[ 2 ], b.bxor( s[ 3 ], i ) );
                          auto v3 = b.bxor( b.rotl_imm( s[ 3 ], 16 ), v2 );
                          v0      = b.iadd( v0, v3 );
                          v3      = b.bxor( b.rotl_imm( v3, 21 ), v0 );
                          v2      = b.iadd( v2, v1 );
                          v1      = b.bxor( b.rotl_imm( v1, 17 ), v2 );
                          return Values { v0, v1, b.rotl_imm( v2, 32 ), v3 };
                      } )[ 0 ];
              } },
        };
    }

    std::vector< Program > float_programs( )
    {
        const std::string g { "float" };
        return {
            {g,   "leibniz pi",  5'000,
             []( ir::IRBuilder& b,                const Args& a )
              {
                  const auto r = loop( b, k64( b, 0 ), a[ 0 ],
                                       {
                                           {   b.f64const( 0 ),   Type::f64 },
                                           {   b.f64const( 4 ), Type::f64 } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto d = b.fcvt_from_sint( Type::f64, b.iadd_imm( b.imul_imm( i, 2 ), 1 ) );
 return Values { b.fadd( s[ 0 ], b.fdiv( s[ 1 ], d ) ), b.fneg( s[ 1 ] ) };
 } );
 return scaled( b, r[ 0 ] );
 } },
            {g,  "newton sqrt",  1'000,
             []( ir::IRBuilder& b,   const Args& a )
              {
                  const auto r = loop( b, k64( b, 1 ), a[ 0 ],
                                       {
                                           {   b.f64const( 0 ), Type::f64 } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto v = b.fcvt_from_sint( Type::f64, i );
 auto       x = v;
 for ( int k { }; k < 8; ++k ) x = b.fmul( b.f64const( 0.5 ), b.fadd( x, b.fdiv( v, x ) ) );
 return Values { b.fadd( s[ 0 ], x ) };
 } );
 return scaled( b, r[ 0 ] );
 } },
            {g,   "oscillator", 10'000,
             []( ir::IRBuilder& b,   const Args& a )
              {
                  const auto r = loop( b, k64( b, 0 ), a[ 0 ],
                                       {
                                           {   b.f64const( 1 ),   Type::f64 },
                                           {   b.f64const( 0 ), Type::f64 } },
 [ & ]( ValueRef, const Values& s )
 {
 const auto v = b.fsub( s[ 1 ], b.fmul( s[ 0 ], b.f64const( 0.01 ) ) );
 return Values { b.fadd( s[ 0 ], b.fmul( v, b.f64const( 0.01 ) ) ), v };
 } );
 return scaled( b, r[ 0 ] );
 } },
            {g,  "taylor sine",  2'000,
             []( ir::IRBuilder& b,   const Args& a )
              {
                  const auto r = loop( b, k64( b, 0 ), a[ 0 ],
                                       {
                                           {   b.f64const( 0 ), Type::f64 } },
 [ & ]( const ValueRef i, const Values& s )
 {
 const auto x  = b.fmul( b.fcvt_from_sint( Type::f64, i ), b.f64const( 0.0005 ) );
 const auto xx = b.fmul( x, x );
 auto       p  = b.f64const( 1.0 / 362880 );
 for ( const double c : { -1.0 / 5040, 1.0 / 120, -1.0 / 6, 1.0 } )
 p = b.fadd( b.fmul( p, xx ), b.f64const( c ) );
 return Values { b.fadd( s[ 0 ], b.fmul( p, x ) ) };
 } );
 return scaled( b, r[ 0 ] );
 } },
            {g,   "mandelbrot",     24,
             []( ir::IRBuilder& b,   const Args& a )
              {
                  return loop(
                      b, k64( b, 0 ), b.imul( a[ 0 ], a[ 0 ] ), { { k64( b, 0 ) } },
                      [ & ]( const ValueRef i, const Values& s )
                      {
                          const auto step = b.fdiv( b.f64const( 3 ), b.fcvt_from_sint( Type::f64, a[ 0 ] ) );
                          const auto cx   = b.fsub( b.fmul( b.fcvt_from_sint( Type::f64, b.srem( i, a[ 0 ] ) ), step ), b.f64const( 2 ) );
                          const auto cy   = b.fsub( b.fmul( b.fcvt_from_sint( Type::f64, b.idiv( i, a[ 0 ] ) ), step ), b.f64const( 1.5 ) );
                          const auto r    = loop_while(
                              b,
                              {
                                  {   k64( b,   0 ) },
                                  {   b.f64const( 0 ),   Type::f64 },
                                  {   b.f64const( 0 ), Type::f64 } },
 [ & ]( const Values& v )
 {
 const auto mag    = b.fadd( b.fmul( v[ 1 ], v[ 1 ] ), b.fmul( v[ 2 ], v[ 2 ] ) );
 const auto inside = b.uextend( Type::i64, b.fcmp( ir::FloatCC::lt, mag, b.f64const( 4 ) ) );
 return b.icmp_imm( CC::ne, b.band( inside, b.uextend( Type::i64, b.icmp_imm( CC::slt, v[ 0 ], 64 ) ) ),
 0 );
 },
 [ & ]( const Values& v )
 {
 const auto x = b.fadd( b.fsub( b.fmul( v[ 1 ], v[ 1 ] ), b.fmul( v[ 2 ], v[ 2 ] ) ), cx );
 const auto y = b.fadd( b.fmul( b.f64const( 2 ), b.fmul( v[ 1 ], v[ 2 ] ) ), cy );
 return Values { b.iadd_imm( v[ 0 ], 1 ), x, y };
 } );
 return Values { b.iadd( s[ 0 ], r[ 0 ] ) };
 } )[ 0 ];
 } },
            {g, "logistic map", 10'000,
             []( ir::IRBuilder& b,   const Args& a )
              {
                  const auto r
                      = loop( b, k64( b, 0 ), a[ 0 ],
                              {
                                  {   b.f64const( 0.5 ), Type::f64 } },
 [ & ]( ValueRef, const Values& s )
 {
 return Values { b.fmul( b.fmul( b.f64const( 3.7 ), s[ 0 ] ), b.fsub( b.f64const( 1 ), s[ 0 ] ) ) };
 } );
 return scaled( b, r[ 0 ] );
 } },
        };
    }

    Body matmul( const bool naive )
    {
        return [ naive ]( ir::IRBuilder& b, const Args& a )
        {
            const auto n    = a[ 0 ];
            const auto mem  = a[ 2 ];
            const auto zero = k64( b, 0 );
            const auto size = b.imul( n, n );
            fill( b, mem, b.imul_imm( size, 2 ), 2'654'435'761, 255 );
            const auto cell = [ & ]( const ValueRef base, const ValueRef row, const ValueRef col )
            {
                return b.load( Type::i64, at( b, base, b.iadd( b.imul( row, n ), col ) ) );
            };
            const auto second = at( b, mem, size );
            return loop( b, zero, n, { { zero } },
                         [ & ]( const ValueRef i, const Values& s )
                         {
                             return loop( b, zero, n, { { s[ 0 ] } },
                                          [ & ]( const ValueRef j, const Values& t )
                                          {
                                              const auto dot = loop( b, zero, n, { { zero } },
                                                                     [ & ]( const ValueRef k, const Values& u )
                                                                     {
                                                                         const auto x = cell( mem, i, k );
                                                                         const auto y
                                                                             = cell( naive ? at( b, mem, b.imul( n, n ) ) : second, k, j );
                                                                         return Values { b.iadd( u[ 0 ], b.imul( x, y ) ) };
                                                                     } );
                                              return Values { b.bxor( b.imul_imm( t[ 0 ], 31 ), dot[ 0 ] ) };
                                          } );
                         } )[ 0 ];
        };
    }

    std::vector< Program > memory_programs( )
    {
        const std::string g { "memory" };
        return {
            { g, "array sum", 4'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  fill( b, a[ 2 ], a[ 0 ], 2'654'435'761, 1023 );
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   return Values { b.iadd( s[ 0 ], b.load( Type::i64, at( b, a[ 2 ], i ) ) ) };
                               } )[ 0 ];
              } },
            { g, "prefix sum", 4'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  fill( b, a[ 2 ], a[ 0 ], 2'654'435'761, 1023 );
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   const auto p = at( b, a[ 2 ], i );
                                   const auto t = b.iadd( s[ 0 ], b.load( Type::i64, p ) );
                                   b.store( t, p );
                                   return Values { t };
                               } )[ 0 ];
              } },
            { g, "sieve", 4'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  loop( b, k64( b, 0 ), a[ 0 ], { },
                        [ & ]( const ValueRef i, const Values& )
                        {
                            b.store( k64( b, 1 ), at( b, a[ 2 ], i ) );
                            return Values { };
                        } );
                  return loop( b, k64( b, 2 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   const auto prime = b.load( Type::i64, at( b, a[ 2 ], i ) );
                                   const auto from  = b.select( b.icmp_imm( CC::ne, prime, 0 ), b.imul( i, i ), a[ 0 ] );
                                   loop_while(
                                       b, { { from } },
                                       [ & ]( const Values& v )
                                       {
                                           return b.icmp( CC::slt, v[ 0 ], a[ 0 ] );
                                       },
                                       [ & ]( const Values& v )
                                       {
                                           b.store( k64( b, 0 ), at( b, a[ 2 ], v[ 0 ] ) );
                                           return Values { b.iadd( v[ 0 ], i ) };
                                       } );
                                   return Values { b.iadd( s[ 0 ], prime ) };
                               } )[ 0 ];
              } },
            { g, "bubble sort", 80,
             []( ir::IRBuilder& b, const Args& a )
              {
                  fill( b, a[ 2 ], a[ 0 ], 2'654'435'761, 1023 );
                  const auto last = b.isub_imm( a[ 0 ], 1 );
                  loop( b, k64( b, 0 ), last, { },
                        [ & ]( const ValueRef i, const Values& )
                        {
                            loop( b, k64( b, 0 ), b.isub( last, i ), { },
                                  [ & ]( const ValueRef j, const Values& )
                                  {
                                      const auto p    = at( b, a[ 2 ], j );
                                      const auto q    = at( b, a[ 2 ], b.iadd_imm( j, 1 ) );
                                      const auto x    = b.load( Type::i64, p );
                                      const auto y    = b.load( Type::i64, q );
                                      const auto swap = b.icmp( CC::sgt, x, y );
                                      b.store( b.select( swap, y, x ), p );
                                      b.store( b.select( swap, x, y ), q );
                                      return Values { };
                                  } );
                            return Values { };
                        } );
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   return Values { b.iadd( b.imul_imm( s[ 0 ], 31 ), b.load( Type::i64, at( b, a[ 2 ], i ) ) ) };
                               } )[ 0 ];
              } },
            { g, "histogram", 4'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  loop( b, k64( b, 0 ), k64( b, 64 ), { },
                        [ & ]( const ValueRef i, const Values& )
                        {
                            b.store( k64( b, 0 ), at( b, a[ 2 ], i ) );
                            return Values { };
                        } );
                  loop( b, k64( b, 0 ), a[ 0 ], { },
                        [ & ]( const ValueRef i, const Values& )
                        {
                            const auto p = at( b, a[ 2 ], b.band_imm( b.ushr_imm( b.imul_imm( i, 2'654'435'761 ), 9 ), 63 ) );
                            b.store( b.iadd_imm( b.load( Type::i64, p ), 1 ), p );
                            return Values { };
                        } );
                  return b.load( Type::i64, a[ 2 ], 8 * 17 );
              } },
            { g, "binary search", 500,
             []( ir::IRBuilder& b, const Args& a )
              {
                  loop( b, k64( b, 0 ), k64( b, 1024 ), { },
                        [ & ]( const ValueRef i, const Values& )
                        {
                            b.store( b.imul_imm( i, 3 ), at( b, a[ 2 ], i ) );
                            return Values { };
                        } );
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   const auto key = b.imul_imm( i, 5 );
                                   const auto r   = loop_while(
                                       b, { { k64( b, 0 ) }, { k64( b, 1024 ) } },
                                       [ & ]( const Values& v )
                                       {
                                           return b.icmp( CC::slt, v[ 0 ], v[ 1 ] );
                                       },
                                       [ & ]( const Values& v )
                                       {
                                           const auto mid  = b.sshr_imm( b.iadd( v[ 0 ], v[ 1 ] ), 1 );
                                           const auto less = b.icmp( CC::slt, b.load( Type::i64, at( b, a[ 2 ], mid ) ), key );
                                           return Values { b.select( less, b.iadd_imm( mid, 1 ), v[ 0 ] ), b.select( less, v[ 1 ], mid ) };
                                       } );
                                   return Values { b.iadd( s[ 0 ], r[ 0 ] ) };
                               } )[ 0 ];
              } },
            { g, "matrix multiply", 16, matmul( false ) },
        };
    }

    std::vector< Program > naive_programs( )
    {
        const std::string g { "naive frontend" };
        const auto        per_item = []( const std::function< ValueRef( ir::IRBuilder&, ValueRef, const Args& ) >& f )
        {
            return [ f ]( ir::IRBuilder& b, const Args& a )
            {
                return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                             [ & ]( const ValueRef i, const Values& s )
                             {
                                 return Values { b.iadd( s[ 0 ], f( b, i, a ) ) };
                             } )[ 0 ];
            };
        };
        return {
            { g, "repeated maths", 10'000,
             per_item(
                  []( ir::IRBuilder& b, const ValueRef i, const Args& a )
                  {
                      auto t = k64( b, 0 );
                      for ( int k { }; k < 4; ++k ) t = b.iadd( t, b.imul( b.bxor( i, a[ 1 ] ), b.iadd( i, a[ 1 ] ) ) );
                      return t;
                  } ) },
            { g, "constant units", 10'000,
             per_item(
                  []( ir::IRBuilder& b, const ValueRef i, const Args& )
                  {
                      const auto day = b.imul( b.imul( k64( b, 60 ), k64( b, 60 ) ), k64( b, 24 ) );
                      const auto ms  = b.imul( day, b.imul( k64( b, 10 ), k64( b, 100 ) ) );
                      return b.bxor( b.imul( i, ms ), b.isub( ms, day ) );
                  } ) },
            { g, "identity maths", 10'000,
             per_item(
                  []( ir::IRBuilder& b, const ValueRef i, const Args& )
                  {
                      auto v = i;
                      for ( int k { }; k < 4; ++k ) v = b.bor_imm( b.iadd_imm( b.imul_imm( v, 1 ), 0 ), 0 );
                      return b.iadd( v, b.imul_imm( v, 0 ) );
                  } ) },
            { g, "unused results", 10'000,
             per_item(
                  []( ir::IRBuilder& b, const ValueRef i, const Args& a )
                  {
                      auto dead = i;
                      for ( int k { }; k < 8; ++k ) dead = b.imul( b.bxor( dead, a[ 1 ] ), i );
                      return b.bxor( i, a[ 1 ] );
                  } ) },
            { g, "debug flag off", 5'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   constexpr Type merged[] { Type::i64 };
                                   auto           v = b.iadd( s[ 0 ], i );
                                   for ( int k { }; k < 3; ++k )
                                   {
                                       const auto     on    = b.add_block( );
                                       const auto     after = b.add_block( merged );
                                       const ValueRef skip[] { v };
                                       b.brif( b.icmp_imm( CC::ne, k64( b, 0 ), 0 ), on, { }, after, skip );
                                       b.switch_to_block( on );
                                       const ValueRef traced[] { b.imul( v, b.iadd( v, i ) ) };
                                       b.br( after, traced );
                                       b.switch_to_block( after );
                                       v = b.block_param( after, 0 );
                                   }
                                   return Values { v };
                               } )[ 0 ];
              } },
            { g, "grid stencil", 60,
             []( ir::IRBuilder& b, const Args& a )
              {
                  const auto n = a[ 0 ];
                  fill( b, a[ 2 ], b.imul( n, n ), 2'654'435'761, 255 );
                  const auto cell = [ & ]( const ValueRef y, const ValueRef x )
                  {
                      return b.load( Type::i64, at( b, a[ 2 ], b.iadd( b.imul( y, n ), x ) ) );
                  };
                  const auto last = b.isub_imm( n, 1 );
                  return loop( b, k64( b, 1 ), last, { { k64( b, 0 ) } },
                               [ & ]( const ValueRef y, const Values& s )
                               {
                                   return loop( b, k64( b, 1 ), last, { { s[ 0 ] } },
                                                [ & ]( const ValueRef x, const Values& t )
                                                {
                                                    const auto up    = cell( b.isub_imm( y, 1 ), x );
                                                    const auto down  = cell( b.iadd_imm( y, 1 ), x );
                                                    const auto left  = cell( y, b.isub_imm( x, 1 ) );
                                                    const auto right = cell( y, b.iadd_imm( x, 1 ) );
                                                    const auto mid   = b.imul_imm( cell( y, x ), 4 );
                                                    const auto sum   = b.iadd( b.iadd( up, down ), b.iadd( left, right ) );
                                                    return Values { b.iadd( t[ 0 ], b.isub( sum, mid ) ) };
                                                } );
                               } )[ 0 ];
              } },
            { g, "bounds checks", 4'000,
             []( ir::IRBuilder& b, const Args& a )
              {
                  fill( b, a[ 2 ], a[ 0 ], 2'654'435'761, 1023 );
                  return loop( b, k64( b, 0 ), a[ 0 ], { { k64( b, 0 ) } },
                               [ & ]( const ValueRef i, const Values& s )
                               {
                                   auto t = s[ 0 ];
                                   for ( int k { }; k < 3; ++k )
                                   {
                                       b.trapz( b.icmp( CC::ult, i, a[ 0 ] ), ir::user_trap( 1 ) );
                                       t = b.iadd( t, b.load( Type::i64, at( b, a[ 2 ], i ) ) );
                                   }
                                   return Values { t };
                               } )[ 0 ];
              } },
            { g, "naive matrix multiply", 16, matmul( true ) },
        };
    }

    const std::vector< Program >& programs( )
    {
        static const auto all = []
        {
            std::vector< Program > out;
            for ( auto& part : { integer_programs( ), bit_programs( ), float_programs( ), memory_programs( ), naive_programs( ) } )
                out.insert( out.end( ), part.begin( ), part.end( ) );
            return out;
        }( );
        return all;
    }

    Body straight_line( const int steps )
    {
        return [ steps ]( ir::IRBuilder& b, const Args& a )
        {
            auto x = a[ 0 ];
            for ( int k { }; k < steps; ++k )
            {
                const auto unit = b.imul_imm( k64( b, static_cast< uint64_t >( k % 7 ) ), 3 );
                const auto s    = b.iadd( x, unit );
                const auto t    = b.iadd( x, b.imul_imm( k64( b, static_cast< uint64_t >( k % 7 ) ), 3 ) );
                x               = b.bxor( s, b.imul( t, a[ 1 ] ) );
            }
            return x;
        };
    }

    constexpr std::array levels {
        std::pair {codegen::OptLevel::O0, "O0"},
         std::pair {codegen::OptLevel::O1, "O1"}
    };

    void bench_compile( const std::string& name, const codegen::OptLevel level, const Body& body )
    {
        BENCHMARK_ADVANCED( std::string { name } )( Catch::Benchmark::Chronometer meter )
        {
            const auto                                     isa = isa::lookup_host( codegen::Flags { .opt_level = level } );
            std::vector< std::unique_ptr< ir::IRModule > > modules;
            for ( int r { }; r < meter.runs( ); ++r )
            {
                auto&         m  = *modules.emplace_back( std::make_unique< ir::IRModule >( ) );
                auto&         fn = *m.get( m.declare( "f", Type::i64, std::span< const ir::AbiParam > { three_args } ) );
                ir::IRBuilder b { fn };
                const Type    params[] { Type::i64, Type::i64, Type::ptr };
                b.switch_to_block( b.add_block( params ) );
                b.ret( body( b, Args { b.param( 0 ), b.param( 1 ), b.param( 2 ) } ) );
                b.finalise( );
            }
            meter.measure(
                [ & ]( const int r )
                {
                    codegen::Context ctx { *modules[ static_cast< size_t >( r ) ]->get( ir::FunctionRef { 0 } ) };
                    return ctx.compile( *isa ).has_value( );
                } );
        };
    }
} // namespace

TEST_CASE( "suite: run time", "[suite][run]" )
{
    std::vector< int64_t > mem( 8192 );
    for ( const auto& p : programs( ) )
    {
        std::optional< int64_t > expected;
        for ( const auto& [ level, label ] : levels )
        {
            Jit        j { jit::JITBuilder { isa::lookup_host( codegen::Flags { .opt_level = level } ) } };
            const auto id = j.define( "f", Type::i64, three_args,
                                      [ & ]( ir::IRBuilder& b, const Args& a )
                                      {
                                          b.ret( p.body( b, a ) );
                                      } );
            j.finalise( );
            const auto f   = j.get< int64_t( int64_t, int64_t, int64_t* ) >( id );
            const auto got = f( p.n, 7, mem.data( ) );
            INFO( p.name );
            REQUIRE( got == expected.value_or( got ) );
            expected = got;

            std::println( "size|{}|{}|{}|{}|{}|{}", p.group, p.name, label, j.irm.get( ir::FunctionRef { 0 } )->insts.size( ),
                          j.last_code.code.size( ), got );
            BENCHMARK( p.group + "|" + p.name + "|" + label )
            { return f( p.n, 7, mem.data( ) ); };
        }
    }
}

TEST_CASE( "suite: compile time", "[suite][compile]" )
{
    for ( const auto& p : programs( ) )
        for ( const auto& [ level, label ] : levels ) bench_compile( p.group + "|" + p.name + "|" + label, level, p.body );
}

TEST_CASE( "suite: compile time by function size", "[suite][scaling]" )
{
    for ( const int steps : { 10, 20, 40, 80, 160, 320, 640, 1280 } )
        for ( const auto& [ level, label ] : levels ) bench_compile( std::format( "{}|{}", steps, label ), level, straight_line( steps ) );
}
