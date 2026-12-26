#pragma once

#include <xiao-reader/ast.hpp>
#include <xiao-reader/lexer.hpp>

#include <bit>
#include <charconv>
#include <expected>
#include <format>
#include <limits>
#include <string>
#include <string_view>

namespace xiao::reader
{
    class Parser
    {
    public:
        explicit Parser( const std::string_view src ) : m_lex { src }
        {
            m_tok  = m_lex.next( );
            m_next = m_lex.next( );
        }

        [[nodiscard]] std::expected< ast::Module, ParseError > parse_module( )
        {
            ast::Module module;

            while ( m_tok.ty != TokenType::eof && !m_failed )
            {
                if ( is_word( "define" ) ) parse_function( module.functions.emplace_back( ) );
                else if ( is_word( "declare" ) )
                    parse_declare( module.declares.emplace_back( ) );
                else if ( m_tok.ty == TokenType::symbol )
                    parse_data( module.data.emplace_back( ) );
                else
                    fail( m_tok.loc, std::format( "expected 'define', 'declare' or '@name =', found {}", found( ) ) );
            }

            if ( m_lex.error( ) ) return std::unexpected( *m_lex.error( ) );
            if ( m_failed ) return std::unexpected( m_error );
            return module;
        }

        bool parse_int( ast::Int& out )
        {
            if ( m_tok.ty != TokenType::number ) return fail( m_tok.loc, std::format( "expected an integer, found {}", found( ) ) );

            auto value   = m_tok.value;
            out.negative = value.starts_with( '-' );
            if ( out.negative ) value.remove_prefix( 1 );

            int base = 10;
            if ( value.starts_with( "0x" ) || value.starts_with( "0X" ) ) base = 16;
            else if ( value.starts_with( "0b" ) || value.starts_with( "0B" ) )
                base = 2;
            if ( base != 10 ) value.remove_prefix( 2 );

            const auto [ end, ec ] = std::from_chars( value.data( ), value.data( ) + value.size( ), out.magnitude, base );
            if ( ec == std::errc::result_out_of_range || ( out.negative && out.magnitude > uint64_t { 1 } << 63 ) )
                return fail( m_tok.loc, std::format( "{} does not fit in 64 bits", m_tok.value ) );
            if ( ec != std::errc { } || end != value.data( ) + value.size( ) || value.empty( ) )
                return fail( m_tok.loc, std::format( "'{}' is not an integer", m_tok.value ) );

            advance( );
            return true;
        }

        bool parse_u32( uint32_t& out )
        {
            const auto loc = m_tok.loc;
            ast::Int   i;
            if ( !parse_int( i ) ) return false;
            if ( i.negative || i.magnitude > std::numeric_limits< uint32_t >::max( ) )
                return fail( loc, "expected a 32-bit unsigned integer" );
            out = static_cast< uint32_t >( i.magnitude );
            return true;
        }

        bool parse_offset( int64_t& out )
        {
            const auto loc = m_tok.loc;
            if ( const bool has = accept( TokenType::plus ); !has && !( m_tok.ty == TokenType::number && m_tok.value.starts_with( '-' ) ) )
                return true;

            ast::Int i;
            if ( !parse_int( i ) ) return false;
            if ( i.magnitude > uint64_t { 1 } << 31 || ( !i.negative && i.magnitude == uint64_t { 1 } << 31 ) )
                return fail( loc, "offset does not fit in 32 bits" );
            out = i.negative ? -static_cast< int64_t >( i.magnitude ) : static_cast< int64_t >( i.magnitude );
            return true;
        }

        bool parse_float( const bool f32, uint64_t& bits )
        {
            if ( is_word( "nan" ) && m_next.ty == TokenType::colon )
            {
                advance( );
                advance( );
                const auto loc = m_tok.loc;
                ast::Int   i;
                if ( !parse_int( i ) ) return false;
                if ( i.negative || ( f32 && i.magnitude > 0xFFFF'FFFF ) ) return fail( loc, "NaN bits do not fit the type" );
                bits = i.magnitude;
                return true;
            }

            if ( m_tok.ty != TokenType::number && m_tok.ty != TokenType::ident )
                return fail( m_tok.loc, std::format( "expected a float, found {}", found( ) ) );

            const auto  value = m_tok.value;
            const bool  neg   = value.starts_with( '-' );
            const auto  body  = neg ? value.substr( 1 ) : value;
            std::string buf { value };
            auto        fmt = std::chars_format::general;
            if ( body.starts_with( "0x" ) || body.starts_with( "0X" ) )
            {
                buf = std::format( "{}{}", neg ? "-" : "", body.substr( 2 ) );
                fmt = std::chars_format::hex;
            }
            else if ( body.contains( 'p' ) || body.contains( 'P' ) )
                fmt = std::chars_format::hex;

            const auto first = buf.data( );
            const auto last  = buf.data( ) + buf.size( );
            bool       ok    = false;
            if ( f32 )
            {
                float f { };
                const auto [ ptr, ec ] = std::from_chars( first, last, f, fmt );
                ok                     = ec == std::errc { } && ptr == last;
                bits                   = std::bit_cast< uint32_t >( f );
            }
            else
            {
                double d { };
                const auto [ ptr, ec ] = std::from_chars( first, last, d, fmt );
                ok                     = ec == std::errc { } && ptr == last;
                bits                   = std::bit_cast< uint64_t >( d );
            }
            if ( !ok ) return fail( m_tok.loc, std::format( "'{}' is not a float", value ) );
            advance( );
            return true;
        }

        bool parse_type( ir::Type& out )
        {
            for ( auto t { 0 }; t < static_cast< int >( ir::Type::unit ); ++t )
                if ( m_tok.ty == TokenType::ident && m_tok.value == std::format( "{}", static_cast< ir::Type >( t ) ) )
                {
                    out = static_cast< ir::Type >( t );
                    advance( );
                    return true;
                }
            return fail( m_tok.loc, std::format( "expected a type, found {}", found( ) ) );
        }

        bool parse_abi( ir::AbiParam& out )
        {
            if ( accept_word( "sret" ) )
            {
                out.purpose = ir::ParamPurpose::sret;
                return parse_type( out.ty );
            }
            if ( accept_word( "byval" ) )
            {
                out.purpose = ir::ParamPurpose::byval;
                return expect( TokenType::lparen, "'('" ) && parse_u32( out.size ) && expect( TokenType::rparen, "')'" )
                    && parse_type( out.ty );
            }
            return parse_type( out.ty );
        }

        void accept_cc( codegen::CallConv& cc )
        {
            for ( const auto c : { codegen::CallConv::SystemV, codegen::CallConv::WindowsFastcall } )
                if ( accept_word( codegen::to_string( c ) ) )
                {
                    cc = c;
                    return;
                }
        }

        bool parse_returns( ir::RetTypes& ret )
        {
            do {
                ir::Type ty { };
                if ( ret.size( ) == ir::RetTypes::max_size )
                    return fail( m_tok.loc, std::format( "a function returns at most {} values", ir::RetTypes::max_size ) );
                if ( !parse_type( ty ) ) return false;
                ret.push_back( ty );
            }
            while ( accept( TokenType::comma ) );
            return true;
        }

        bool parse_sig( ast::Sig& sig )
        {
            if ( !expect( TokenType::lparen, "'('" ) ) return false;
            while ( m_tok.ty != TokenType::rparen )
            {
                if ( accept( TokenType::ellipsis ) )
                {
                    sig.variadic = true;
                    break;
                }
                if ( !parse_abi( sig.params.emplace_back( ) ) ) return false;
                if ( !accept( TokenType::comma ) ) break;
            }
            if ( !expect( TokenType::rparen, "')'" ) ) return false;
            if ( accept( TokenType::arrow ) && !parse_returns( sig.ret ) ) return false;
            accept_cc( sig.cc );
            return true;
        }

        template < typename E >
        bool parse_enum( const E last, E& out, const std::string_view what )
        {
            for ( auto i { 0 }; i <= static_cast< int >( last ); ++i )
                if ( m_tok.ty == TokenType::ident && m_tok.value == std::format( "{}", static_cast< E >( i ) ) )
                {
                    out = static_cast< E >( i );
                    advance( );
                    return true;
                }
            return fail( m_tok.loc, std::format( "expected {}, found {}", what, found( ) ) );
        }

        bool parse_trap( uint64_t& out )
        {
            using enum ir::TrapCode;
            for ( const auto c : { unreachable, integer_overflow, integer_division_by_zero, bad_conversion_to_integer } )
                if ( accept_word( std::format( "{}", c ) ) )
                {
                    out = static_cast< uint64_t >( c );
                    return true;
                }

            const auto value = m_tok.value;
            for ( const auto& [ prefix, base ] : {
                      std::pair {std::string_view { "user" }, static_cast< uint16_t >( user )},
                      std::pair {std::string_view { "code" },                  uint16_t { 0 }}
            } )
            {
                if ( m_tok.ty != TokenType::ident || !value.starts_with( prefix ) ) continue;
                uint16_t   n { };
                const auto digits = value.substr( prefix.size( ) );
                if ( const auto [ end, ec ] = std::from_chars( digits.data( ), digits.data( ) + digits.size( ), n );
                     ec != std::errc { } || end != digits.data( ) + digits.size( ) || n > 0xFFFF - base )
                    break;
                out = uint64_t { base } + n;
                advance( );
                return true;
            }
            return fail( m_tok.loc, std::format( "expected a trap code, found {}", found( ) ) );
        }

        bool parse_operand( ast::Operand& op )
        {
            op.loc = m_tok.loc;
            switch ( m_tok.ty )
            {
                case TokenType::value:
                    op.kind = ast::Operand::Kind::value;
                    op.name = m_tok.value;
                    advance( );
                    return true;
                case TokenType::number: op.kind = ast::Operand::Kind::integer; return parse_int( op.integer );
                case TokenType::symbol:
                    op.kind = ast::Operand::Kind::symbol;
                    op.name = m_tok.value;
                    advance( );
                    return parse_offset( op.offset );
                default: return fail( m_tok.loc, std::format( "expected an operand, found {}", found( ) ) );
            }
        }

        bool parse_operands( ast::Inst& in, const int n )
        {
            for ( auto i { 0 }; i < n; ++i )
                if ( ( i && !expect( TokenType::comma, "','" ) ) || !parse_operand( in.args.emplace_back( ) ) ) return false;
            return true;
        }

        bool parse_args( std::vector< ast::Operand >& args )
        {
            if ( !expect( TokenType::lparen, "'('" ) ) return false;
            while ( m_tok.ty != TokenType::rparen )
            {
                if ( !parse_operand( args.emplace_back( ) ) ) return false;
                if ( !accept( TokenType::comma ) ) break;
            }
            return expect( TokenType::rparen, "')'" );
        }

        bool parse_target( ast::Target& t )
        {
            t.loc = m_tok.loc;
            if ( !expect_name( TokenType::ident, t.block, "a block" ) ) return false;
            return m_tok.ty != TokenType::lparen || parse_args( t.args );
        }

        bool parse_numbered( const std::string_view prefix, uint64_t& out )
        {
            if ( const auto value = m_tok.value;
                 m_tok.ty == TokenType::ident && value.starts_with( prefix ) && value.size( ) > prefix.size( ) )
            {
                const auto digits = value.substr( prefix.size( ) );
                if ( const auto [ end, ec ] = std::from_chars( digits.data( ), digits.data( ) + digits.size( ), out );
                     ec == std::errc { } && end == digits.data( ) + digits.size( ) )
                {
                    advance( );
                    return true;
                }
            }
            return fail( m_tok.loc, std::format( "expected {}N, found {}", prefix, found( ) ) );
        }

        [[nodiscard]] static std::string op_name( const ir::IROp op )
        {
            if ( op == ir::IROp::br ) return "jump";
            if ( op == ir::IROp::ret ) return "return";
            return std::format( "{}", op );
        }

        [[nodiscard]] static int arity( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            switch ( op )
            {
                case bnot:
                case ineg:
                case bswap:
                case clz:
                case ctz:
                case popcnt:
                case fneg:
                case fabs:
                case sqrt:
                case ceil:
                case floor:
                case trunc:
                case nearest:
                case fpromote:
                case fdemote:
                case uextend:
                case sextend:
                case ireduce:
                case bitcast:
                case fcvt_from_sint:
                case fcvt_from_uint:
                case fcvt_to_sint:
                case fcvt_to_uint:
                case fcvt_to_sint_sat:
                case fcvt_to_uint_sat: return 1;
                default: return 2;
            }
        }

        bool parse_inst( ast::Inst& in )
        {
            in.loc = m_tok.loc;
            if ( m_tok.ty == TokenType::value )
            {
                in.result = m_tok.value;
                advance( );
                while ( accept( TokenType::comma ) )
                    if ( !expect_name( TokenType::value, in.more_results.emplace_back( ), "a result" ) ) return false;
                if ( !expect( TokenType::equal, "'='" ) ) return false;
            }

            if ( m_tok.ty != TokenType::ident ) return fail( m_tok.loc, std::format( "expected an instruction, found {}", found( ) ) );
            bool known = false;
            for ( auto i { 0 }; i <= static_cast< int >( ir::IROp::br_table ) && !known; ++i )
                if ( m_tok.value == op_name( static_cast< ir::IROp >( i ) ) )
                {
                    in.op = static_cast< ir::IROp >( i );
                    known = true;
                }
            if ( !known ) return fail( m_tok.loc, std::format( "unknown instruction '{}'", m_tok.value ) );
            advance( );

            if ( accept( TokenType::dot ) )
            {
                ir::Type t { };
                if ( !parse_type( t ) ) return false;
                in.type = t;
            }

            using enum ir::IROp;
            switch ( in.op )
            {
                case iconst: return parse_int( in.integer );
                case f32const:
                case f64const: return parse_float( in.op == f32const, in.imm );
                case icmp:
                {
                    auto cc = ir::ICmpCC::eq;
                    if ( !parse_enum( ir::ICmpCC::uge, cc, "an icmp condition" ) ) return false;
                    in.imm = static_cast< uint64_t >( cc );
                    return parse_operands( in, 2 );
                }
                case fcmp:
                {
                    auto cc = ir::FloatCC::ord;
                    if ( !parse_enum( ir::FloatCC::uge, cc, "an fcmp condition" ) ) return false;
                    in.imm = static_cast< uint64_t >( cc );
                    return parse_operands( in, 2 );
                }
                case select: return parse_operands( in, 3 );
                case load: return parse_operands( in, 1 ) && parse_offset( in.offset );
                case store: return parse_operands( in, 2 ) && parse_offset( in.offset );
                case stack_addr: return parse_numbered( "ss", in.imm ) && parse_offset( in.offset );
                case symbol_value:
                    in.colocated = accept_word( "colocated" );
                    return expect_name( TokenType::symbol, in.callee, "a symbol" ) && parse_offset( in.offset );
                case func_addr: return expect_name( TokenType::symbol, in.callee, "a function" );
                case call: return expect_name( TokenType::symbol, in.callee, "a function" ) && parse_args( in.args );
                case call_indirect:
                    return parse_numbered( "sig", in.imm ) && expect( TokenType::comma, "','" ) && parse_operands( in, 1 )
                        && parse_args( in.args );
                case br: return parse_target( in.targets.emplace_back( ) );
                case brif:
                    return parse_operands( in, 1 ) && expect( TokenType::comma, "','" ) && parse_target( in.targets.emplace_back( ) )
                        && expect( TokenType::comma, "','" ) && parse_target( in.targets.emplace_back( ) );
                case br_table:
                {
                    ast::Target def;
                    if ( !parse_operands( in, 1 ) || !expect( TokenType::comma, "','" ) ) return false;
                    def.loc = m_tok.loc;
                    if ( !expect_name( TokenType::ident, def.block, "a block" ) || !expect( TokenType::comma, "','" ) ) return false;
                    if ( !expect( TokenType::lbracket, "'['" ) ) return false;
                    while ( m_tok.ty != TokenType::rbracket )
                    {
                        auto& t = in.targets.emplace_back( );
                        t.loc   = m_tok.loc;
                        if ( !expect_name( TokenType::ident, t.block, "a block" ) ) return false;
                        if ( !accept( TokenType::comma ) ) break;
                    }
                    in.targets.push_back( def );
                    return expect( TokenType::rbracket, "']'" );
                }
                case ret:
                    if ( m_tok.ty == TokenType::value || m_tok.ty == TokenType::number || m_tok.ty == TokenType::symbol )
                    {
                        do
                            if ( !parse_operands( in, 1 ) ) return false;
                        while ( accept( TokenType::comma ) );
                    }
                    return true;
                case trap: return parse_trap( in.imm );
                case trapz:
                case trapnz: return parse_operands( in, 1 ) && expect( TokenType::comma, "','" ) && parse_trap( in.imm );
                default: return parse_operands( in, arity( in.op ) );
            }
        }

        [[nodiscard]] bool starts_block( ) const noexcept
        { return m_tok.ty == TokenType::ident && ( m_next.ty == TokenType::colon || m_next.ty == TokenType::lparen ); }

        bool parse_block( ast::Function& f )
        {
            auto& b = f.blocks.emplace_back( );
            b.loc   = m_tok.loc;
            if ( starts_block( ) )
            {
                b.label = m_tok.value;
                advance( );
                if ( accept( TokenType::lparen ) )
                {
                    while ( m_tok.ty != TokenType::rparen )
                    {
                        auto& [ name, abi, loc ] = b.params.emplace_back( );
                        loc                      = m_tok.loc;
                        if ( !expect_name( TokenType::value, name, "a block parameter" ) || !expect( TokenType::colon, "':'" )
                             || !parse_type( abi.ty ) )
                            return false;
                        if ( !accept( TokenType::comma ) ) break;
                    }
                    if ( !expect( TokenType::rparen, "')'" ) ) return false;
                }
                if ( !expect( TokenType::colon, "':'" ) ) return false;
                if ( f.blocks.size( ) == 1 && !b.params.empty( ) )
                    return fail( b.loc, "the entry block takes its parameters from the define line" );
            }
            else if ( f.blocks.size( ) > 1 )
                return fail( b.loc, std::format( "expected a block label, found {}", found( ) ) );

            while ( m_tok.ty != TokenType::rbrace && m_tok.ty != TokenType::eof && !starts_block( ) )
                if ( !parse_inst( b.insts.emplace_back( ) ) ) return false;
            return true;
        }

        bool parse_decl( ast::Function& f )
        {
            const auto loc  = m_tok.loc;
            const auto word = m_tok.value;
            const auto next = [ & ]( const std::string_view prefix, const std::size_t count )
            {
                if ( word == std::format( "{}{}", prefix, count ) ) return true;
                return fail( loc, std::format( "expected {}{} here; declarations are numbered in order", prefix, count ) );
            };
            advance( );
            advance( );

            if ( word.starts_with( "sig" ) ) return next( "sig", f.sigs.size( ) ) && parse_sig( f.sigs.emplace_back( ) );
            if ( word.starts_with( "fn" ) )
            {
                if ( !next( "fn", f.imports.size( ) ) ) return false;
                auto& i     = f.imports.emplace_back( );
                i.loc       = loc;
                i.colocated = accept_word( "colocated" );
                return expect_name( TokenType::symbol, i.name, "a function" ) && parse_sig( i.sig );
            }
            if ( word.starts_with( "ss" ) )
            {
                if ( !next( "ss", f.slots.size( ) ) ) return false;
                auto& s = f.slots.emplace_back( );
                if ( !expect_word( "explicit_slot" ) || !parse_u32( s.size ) ) return false;
                if ( accept( TokenType::comma ) )
                    return expect_word( "align" ) && expect( TokenType::equal, "'='" ) && parse_u32( s.align );
                return true;
            }
            return fail( loc, std::format( "expected sigN, fnN or ssN, found '{}'", word ) );
        }

        bool parse_function( ast::Function& f )
        {
            f.loc = m_tok.loc;
            advance( );
            f.internal = accept_word( "internal" );
            if ( !expect_name( TokenType::symbol, f.name, "a function name" ) || !expect( TokenType::lparen, "'('" ) ) return false;
            while ( m_tok.ty != TokenType::rparen )
            {
                auto& p = f.params.emplace_back( );
                p.loc   = m_tok.loc;
                if ( !expect_name( TokenType::value, p.name, "a parameter" ) || !expect( TokenType::colon, "':'" ) || !parse_abi( p.abi ) )
                    return false;
                if ( !accept( TokenType::comma ) ) break;
            }
            if ( !expect( TokenType::rparen, "')'" ) ) return false;
            if ( accept( TokenType::arrow ) && !parse_returns( f.ret ) ) return false;
            accept_cc( f.cc );
            if ( !expect( TokenType::lbrace, "'{'" ) ) return false;

            while ( m_tok.ty == TokenType::ident && m_next.ty == TokenType::equal )
                if ( !parse_decl( f ) ) return false;
            while ( m_tok.ty != TokenType::rbrace )
            {
                if ( m_tok.ty == TokenType::eof ) return fail( m_tok.loc, "expected '}', found the end of the input" );
                if ( !parse_block( f ) ) return false;
            }
            advance( );
            return true;
        }

        bool parse_declare( ast::Declare& d )
        {
            d.loc = m_tok.loc;
            advance( );
            return expect_name( TokenType::symbol, d.name, "a function name" ) && parse_sig( d.sig );
        }

    private:
        Lexer      m_lex;
        Token      m_tok { };
        Token      m_next { };
        ParseError m_error { };
        bool       m_failed { };

        void advance( )
        {
            m_tok  = m_next;
            m_next = m_lex.next( );
        }

        [[nodiscard]] std::string found( ) const
        {
            if ( m_tok.ty == TokenType::eof ) return "END OF INPUT";
            return std::format( "'{}'", m_tok.value );
        }

        bool fail( const Location loc, std::string message )
        {
            if ( !m_failed ) m_error = ParseError { loc.line, loc.column, std::move( message ) };
            m_failed = true;
            return false;
        }

        [[nodiscard]] bool is_word( const std::string_view word ) const noexcept
        { return m_tok.ty == TokenType::ident && m_tok.value == word; }

        bool accept( const TokenType kind )
        {
            if ( m_tok.ty != kind ) return false;
            advance( );
            return true;
        }

        bool accept_word( const std::string_view w )
        {
            if ( !is_word( w ) ) return false;
            advance( );
            return true;
        }

        bool expect( const TokenType kind, const std::string_view what )
        {
            if ( accept( kind ) ) return true;
            return fail( m_tok.loc, std::format( "expected {}, found {}", what, found( ) ) );
        }

        bool expect_word( const std::string_view w )
        {
            if ( accept_word( w ) ) return true;
            return fail( m_tok.loc, std::format( "expected '{}', found {}", w, found( ) ) );
        }

        bool expect_name( const TokenType kind, std::string_view& out, const std::string_view what )
        {
            if ( m_tok.ty != kind ) return fail( m_tok.loc, std::format( "expected {}, found {}", what, found( ) ) );
            out = m_tok.value;
            advance( );
            return true;
        }

        bool decode( const Token& tok, std::string& out )
        {
            const auto raw = tok.value;
            for ( auto i { 0uz }; i < raw.size( ); ++i )
            {
                if ( raw[ i ] != '\\' )
                {
                    out += raw[ i ];
                    continue;
                }
                const char e = i + 1 < raw.size( ) ? raw[ ++i ] : '\0';
                switch ( e )
                {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case '0': out += '\0'; break;
                    case '\\': out += '\\'; break;
                    case '"': out += '"'; break;
                    case 'x':
                    {
                        uint8_t    byte { };
                        const auto hex         = raw.substr( i + 1, 2 );
                        const auto [ end, ec ] = std::from_chars( hex.data( ), hex.data( ) + hex.size( ), byte, 16 );
                        if ( hex.size( ) != 2 || ec != std::errc { } || end != hex.data( ) + 2 )
                            return fail( tok.loc, "\\x needs two hex digits" );
                        out += static_cast< char >( byte );
                        i   += 2;
                        break;
                    }
                    default: return fail( tok.loc, std::format( "unknown escape '\\{}'", e ) );
                }
            }
            return true;
        }

        bool parse_data_item( ast::DataItem& item )
        {
            item.loc = m_tok.loc;
            if ( m_tok.ty == TokenType::string )
            {
                ast::DataItem::Bytes b;
                const auto           tok = m_tok;
                advance( );
                if ( !decode( tok, b.bytes ) ) return false;
                item.item = std::move( b );
                return true;
            }
            if ( m_tok.ty == TokenType::symbol )
            {
                ast::DataItem::Address a { .name = m_tok.value };
                advance( );
                if ( !parse_offset( a.offset ) ) return false;
                item.item = a;
                return true;
            }
            if ( accept_word( "zeroinit" ) )
            {
                ast::Int n;
                if ( !parse_int( n ) ) return false;
                item.item = ast::DataItem::Zeros { n.magnitude };
                return true;
            }
            ast::DataItem::Scalar s;
            if ( !parse_type( s.type ) || !parse_int( s.value ) ) return false;
            item.item = s;
            return true;
        }

        bool parse_data( ast::Data& d )
        {
            d.loc  = m_tok.loc;
            d.name = m_tok.value;
            advance( );
            if ( !expect( TokenType::equal, "'='" ) ) return false;
            d.internal = accept_word( "internal" );
            d.external = !d.internal && accept_word( "external" );
            if ( accept_word( "global" ) ) d.writable = true;
            else if ( !expect_word( "constant" ) )
                return false;
            if ( d.external ) return true;

            if ( accept( TokenType::lbrace ) )
            {
                while ( m_tok.ty != TokenType::rbrace )
                {
                    if ( !parse_data_item( d.init.emplace_back( ) ) ) return false;
                    if ( !accept( TokenType::comma ) ) break;
                }
                if ( !expect( TokenType::rbrace, "'}'" ) ) return false;
            }
            else if ( !parse_data_item( d.init.emplace_back( ) ) )
                return false;

            if ( accept( TokenType::comma ) )
            {
                uint32_t   align { };
                const auto loc = m_tok.loc;
                if ( !expect_word( "align" ) || !parse_u32( align ) ) return false;
                if ( align == 0 || !std::has_single_bit( align ) ) return fail( loc, "alignment must be a power of two" );
                d.align = align;
            }
            return true;
        }
    };

    [[nodiscard]] inline std::expected< ast::Module, ParseError > parse_ast( const std::string_view text )
    { return Parser { text }.parse_module( ); }
} // namespace xiao::reader