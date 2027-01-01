#include "support.hpp"

#include <xiao/isa/x86/abi.hpp>
#include <xiao/isa/x86/lower.hpp>

#include <format>
#include <string>

using namespace xt;
using namespace xiao::x86_64;

namespace
{
    [[nodiscard]] Reg v( const uint32_t i, const RegClass rc = RegClass::Int )
    { return Reg::from_vreg( VReg::make( i, rc ) ); }

    [[nodiscard]] std::string mir( const X86Inst& i )
    { return i.to_mir( ); }
}

TEST_CASE( "mir instructions put defs on the left and tie read write operands", "[vcode][mir]" )
{
    CHECK( mir( inst::addq_mr { GprMem { v( 200 ) }, v( 201 ) } ) == "%200:gr64 = addq_mr %200:gr64(tied-def 0), %201:gr64" );
    CHECK( mir( inst::movq_mr { GprMem { v( 200 ) }, Reg::from_preg( RCX ) } ) == "%200:gr64 = movq_mr $rcx" );
    CHECK( mir( inst::MovImm { v( 200 ), -5 } ) == "%200:gr64 = MovImm -5" );
    CHECK( mir( inst::shlq_mc { GprMem { v( 200 ) }, v( 201 ) } )
           == "%200:gr64 = shlq_mc %200:gr64(tied-def 0), %201:gr64(fixed $rcx)" );
    CHECK( mir( inst::XmmRound { .mode    = inst::Rounding::Up,
                                 .f64     = true,
                                 .dst     = v( 200, RegClass::Float ),
                                 .tmp_gpr = v( 201 ),
                                 .tmp_xmm = v( 202, RegClass::Float ) } )
           == "%200:vr128, early-clobber %201:gr64, early-clobber %202:vr128 = XmmRound %200:vr128(tied-def 0), ceil, f64" );
}

TEST_CASE( "mir memory operands are base, scale, index, displacement, segment", "[vcode][mir]" )
{
    const AddressMode full { .base = v( 200 ), .index = v( 201 ), .scale = 3, .disp = -8 };
    CHECK( mir( inst::movq_mr { GprMem { full }, v( 202 ) } ) == "movq_mr %200:gr64, 8, %201:gr64, -8, $noreg, %202:gr64" );
    CHECK( mir( inst::movq_rm { v( 202 ), GprMem { AddressMode { .base = v( 200 ) } } } )
           == "%202:gr64 = movq_rm %200:gr64, 1, $noreg, 0, $noreg" );
    CHECK( mir( inst::movq_rm { v( 202 ), GprMem { stack_slot( 2, 4 ) } } ) == "%202:gr64 = movq_rm %stack.2, 1, $noreg, 4, $noreg" );
    CHECK( mir( inst::movq_rm { v( 202 ), GprMem { incoming_arg( 16 ) } } )
           == "%202:gr64 = movq_rm %fixed-stack.0, 1, $noreg, 16, $noreg" );
    CHECK( mir( inst::movq_mr { GprMem { outgoing_arg( 32 ) }, v( 202 ) } ) == "movq_mr $rsp, 1, $noreg, 32, $noreg, %202:gr64" );
}

TEST_CASE( "mir control flow and calls", "[vcode][mir]" )
{
    CHECK( mir( inst::Jmp { { 3 } } ) == "Jmp %bb.3" );
    CHECK( mir( inst::Jcc { CC::LE, { 1 }, { 2 } } ) == "Jcc %bb.1, %bb.2, le" );
    CHECK( mir( inst::JmpTable { v( 200 ), v( 201 ), { { 1 }, { 2 } } } )
           == "%200:gr64, early-clobber %201:gr64 = JmpTable %200:gr64(tied-def 0), %bb.1, %bb.2" );
    CHECK( mir( inst::ret { } ) == "ret" );

    const inst::CallInfo info { .args = { RCX, RDX }, .rets = { RAX }, .cc = CallConv::WindowsFastcall };
    CHECK( mir( inst::Call { { 0, 5 }, support::Box< inst::CallInfo > { info } } )
           == "Call @u0:5, csr_win64, implicit $rcx, implicit $rdx, implicit-def $rax" );
    CHECK( mir( inst::CallInd { Reg::from_preg( R11 ), support::Box< inst::CallInfo > { info } } )
           == "CallInd $r11, csr_win64, implicit $rcx, implicit $rdx, implicit-def $rax" );
    CHECK( mir( inst::LoadExtName { .dst = v( 200 ), .name = { 1, 2 }, .offset = 8 } ) == "%200:gr64 = LoadExtName @u1:2+8, far" );
}

TEST_CASE( "vcode prints as mir blocks", "[vcode][mir]" )
{
    codegen::VCodeBuilder< X86Inst > b;
    const auto                       entry = b.start_block( );
    const auto                       exit  = b.start_block( );

    b.begin_block( entry );
    b.push( inst::MovImm { v( 200 ), 1 } );
    b.push( inst::Jmp { exit } );
    const codegen::BlockId succs[] = { exit };
    b.end_block( succs );

    b.begin_block( exit );
    b.push( inst::ret { } );
    b.end_block( { } );

    CHECK( std::format( "{}", std::move( b ).finalise( ) ) == R"(bb.0:
  successors: %bb.1

  %200:gr64 = MovImm 1
  Jmp %bb.1

bb.1:
; predecessors: %bb.0

  ret
)" );
}

TEST_CASE( "lowered functions print as mir", "[vcode][mir]" )
{
    ir::IRModule irm;
    auto&        fn = *irm.get( irm.declare( "f", Type::i64, { Type::i64, Type::i64 }, CallConv::SystemV ) );
    ir::IRBuilder b { fn };
    b.switch_to_block( b.add_block( { Type::i64, Type::i64 } ) );
    b.ret( b.iadd( b.param( 0 ), b.param( 1 ) ) );
    b.finalise( );

    const auto env = env_for( CallConv::SystemV );
    CHECK( std::format( "{}", IRLowerer { env, host_abi( ) }.lower( fn ) ) == R"(bb.0:
  %128:gr64 = movq_mr $rdi
  %129:gr64 = movq_mr $rsi
  %130:gr64 = movq_mr %128:gr64
  %130:gr64 = addq_mr %130:gr64(tied-def 0), %129:gr64
  $rax = movq_mr %130:gr64
  ret
)" );
}
