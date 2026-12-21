#pragma once

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace xiao::reader
{
    struct Location
    {
        uint32_t line { 1 };
        uint32_t column { 1 };
    };

    struct ParseError
    {
        uint32_t    line { };
        uint32_t    column { };
        std::string message { };

        [[nodiscard]] std::string to_string( ) const noexcept
        { return std::format( "{}:{}: {}", line, column, message ); }
    };

    enum class TokenType : uint8_t
    {
        eof,
        ident,
        value,
        symbol,
        number,
        string,
        lparen,
        rparen,
        lbrace,
        rbrace,
        lbracket,
        rbracket,
        comma,
        colon,
        equal,
        dot,
        plus,
        arrow,
        ellipsis,
        error,
    };

    struct Token
    {
        TokenType        ty { };
        std::string_view value { };
        Location         loc { };
    };

    class Lexer
    {
    public:
        explicit Lexer( const std::string_view src ) : m_src { src } { }

        [[nodiscard]] Token next( )
        {
            skip_ws( );

            const auto start = m_pos;
            const auto loc   = m_loc;
            const auto make  = [ & ]( const TokenType ty, const std::size_t from, const std::size_t to )
            {
                return Token { ty, m_src.substr( from, to - from ), loc };
            };

            if ( m_pos >= m_src.size( ) ) return make( TokenType::eof, start, start );

            const char c = peek( );
            if ( c == '%' || c == '@' )
            {
                advance( );
                const auto name = m_pos;
                while ( m_pos < m_src.size( )
                        && ( is_alnum( peek( ) ) || ( c == '@' && ( peek( ) == '.' || peek( ) == ':' || peek( ) == '$' ) ) ) )
                    advance( );

                if ( m_pos == name ) return err( loc, std::format( "expected a name after '{}'", c ) );
                return make( c == '%' ? TokenType::value : TokenType::symbol, name, m_pos );
            }

            if ( is_digit( c ) || ( c == '-' && m_pos + 1 < m_src.size( ) && is_alnum( peek( 1 ) ) ) )
            {
                advance( );
                lex_number( start );
                return make( TokenType::number, start, m_pos );
            }

            if ( is_alnum( c ) )
            {
                while ( m_pos < m_src.size( ) && is_alnum( peek( ) ) ) advance( );
                return make( TokenType::ident, start, m_pos );
            }

            if ( c == '"' )
            {
                advance( );
                while ( m_pos < m_src.size( ) && peek( ) != '"' && peek( ) != '\n' )
                {
                    if ( peek( ) == '\\' && m_pos + 1 < m_src.size( ) ) advance( );
                    advance( );
                }
                if ( m_pos >= m_src.size( ) || peek( ) != '"' ) return err( loc, "unterminated string" );
                advance( );
                return make( TokenType::string, start + 1, m_pos - 1 );
            }
            if ( c == '-' && peek( 1 ) == '>' )
            {
                advance( );
                advance( );
                return make( TokenType::arrow, start, m_pos );
            }
            if ( c == '.' && peek( 1 ) == '.' && peek( 2 ) == '.' )
            {
                advance( );
                advance( );
                advance( );
                return make( TokenType::ellipsis, start, m_pos );
            }

            advance( );
            switch ( c )
            {
                case '(': return make( TokenType::lparen, start, m_pos );
                case ')': return make( TokenType::rparen, start, m_pos );
                case '{': return make( TokenType::lbrace, start, m_pos );
                case '}': return make( TokenType::rbrace, start, m_pos );
                case '[': return make( TokenType::lbracket, start, m_pos );
                case ']': return make( TokenType::rbracket, start, m_pos );
                case ',': return make( TokenType::comma, start, m_pos );
                case ':': return make( TokenType::colon, start, m_pos );
                case '=': return make( TokenType::equal, start, m_pos );
                case '.': return make( TokenType::dot, start, m_pos );
                case '+': return make( TokenType::plus, start, m_pos );
                default: return err( loc, std::format( "unexpected character '{}'", c ) );
            }
        }

        [[nodiscard]] const std::optional< ParseError >& error( ) const noexcept
        { return m_error; }

    private:
        std::string_view            m_src;
        std::size_t                 m_pos { };
        Location                    m_loc { };
        std::optional< ParseError > m_error { };

        [[nodiscard]] static bool is_digit( const char c ) noexcept
        { return c >= '0' && c <= '9'; }

        [[nodiscard]] static bool is_alnum( const char c ) noexcept
        { return is_digit( c ) || ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || c == '_'; }

        [[nodiscard]] char peek( const std::size_t by = 0 ) const noexcept
        { return m_pos + by < m_src.size( ) ? m_src[ m_pos + by ] : '\0'; }

        void advance( ) noexcept
        {
            if ( m_src[ m_pos++ ] == '\n' )
            {
                ++m_loc.line;
                m_loc.column = 1;
            }
            else
                ++m_loc.column;
        }

        void skip_ws( ) noexcept
        {
            while ( m_pos < m_src.size( ) )
            {
                if ( const char c = peek( ); c == ' ' || c == '\t' || c == '\r' || c == '\n' ) advance( );
                else if ( c == ';' || ( c == '/' && peek( 1 ) == '/' ) )
                    while ( m_pos < m_src.size( ) && peek( ) != '\n' ) advance( );
                else
                    return;
            }
        }

        void lex_number( const std::size_t start ) noexcept
        {
            const auto digits = m_src.substr( m_src[ start ] == '-' ? start + 1 : start, 2 );
            const bool hex    = digits == "0x" || digits == "0X";

            while ( m_pos < m_src.size( ) )
            {
                const char c    = peek( );
                const char prev = m_src[ m_pos - 1 ];

                if ( const bool sign
                     = ( c == '+' || c == '-' ) && ( prev == 'p' || prev == 'P' || ( !hex && ( prev == 'e' || prev == 'E' ) ) );
                     !is_alnum( c ) && c != '.' && !sign )
                    return;
                if ( c == '.' && peek( 1 ) == '.' ) return;

                advance( );
            }
        }

        [[nodiscard]] Token err( const Location loc, std::string message )
        {
            if ( !m_error ) m_error = ParseError { loc.line, loc.column, std::move( message ) };
            return Token { TokenType::error, { }, loc };
        }
    };
} // namespace xiao::reader