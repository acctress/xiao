<p align="center">
  <img src="assets/logo.svg" width="112" alt="xiao logo">
</p>

<h1 align="center">xiao</h1>

<p align="center">
  A small, header-only compiler backend in C++23.
</p>

<p align="center">
  <a href="https://github.com/acctress/xiao/actions/workflows/ci.yml"><img src="https://github.com/acctress/xiao/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License: MIT"></a>
</p>

xiao (小, "small") compiles SSA IR to x86-64 machine code, either JIT into memory (`xiao-jit`) or
as COFF or ELF object files (`xiao-object`). Its design follows [Cranelift](https://cranelift.dev).

It covers integer and floating point code, SSA construction from variables, multiple return
values, calls into C libraries (variadic functions, `sret` and `byval` structs), jump tables, traps, and a text form of
the IR that can be printed and read back. [`examples/`](examples) has a program that parses text
IR and runs it.

An optional optimizer folds constants, turns multiplication and division by powers of two into
shifts, merges repeated computations and loads, moves invariant code out of loops and removes dead
code before lowering. It is off by default; see [Optimisation](#optimisation).

## Example

```cpp
#include <xiao-jit/module.hpp>
#include <xiao/isa/host.hpp>
#include <xiao/ir/builder.hpp>
#include <xiao/ir/module.hpp>

using namespace xiao;
using ir::Type;

int main( )
{
    jit::JITModule jit { jit::JITBuilder { isa::lookup_host( ) } };

    ir::IRModule irm;
    const auto   ref = irm.declare( "add", Type::i64, { Type::i64, Type::i64 } );
    const auto   id  = *jit.declare_function( "add", module::Linkage::Export,
                                              module::signature_of( *irm.get( ref ) ) );

    ir::IRBuilder b { *irm.get( ref ) };
    b.switch_to_block( b.add_block( { Type::i64, Type::i64 } ) );
    b.ret( b.iadd( b.param( 0 ), b.param( 1 ) ) );
    b.finalise( );

    codegen::Context ctx { *irm.get( ref ) };
    if ( !jit.define_function( id, ctx ) || !jit.finalise_definitions( ) ) return 1;

    auto* const add = jit.get_finalised_function< int64_t( int64_t, int64_t ) >( id );
    return add( 3, 4 ) == 7 ? 0 : 1;
}
```

## CPU Features

Code uses only what every x86-64 cpu has, unless the flags say otherwise. For code that runs on the machine that compiles it, enable what the machine supports:
```cpp
const auto isa = isa::lookup_host( isa::host_flags() );
```

## Crashes in JIT code

Mark the IR with `IRBuilder::set_srcloc` while building it. When compiled code crashes, give the
address from your signal or exception handler to the module:

```cpp
if ( const auto where = jit.lookup_address( address ) )
    report( jit.declarations( ).get( where->func ).name, where->srcloc, where->trap );
```

`trap` is empty when the crash is not an IR trap, for example a load through a bad pointer.

## Optimisation

Set `opt_level` in the flags to optimize each function before it is compiled:

```cpp
const auto isa = isa::lookup_host( codegen::Flags { .opt_level = codegen::OptLevel::O1 } );
```

At `O1`, `Context::compile` edits the function you give it. The default, `O0`, leaves it as
built. [`examples/optimise`](examples/optimise) prints a function before and after.

## Building

Header-only: add `include/` to your include path. To build and run the tests:

```bash
cmake --workflow --preset clang-debug
```

The tests also build and run each program in `examples/`; pass `-DXIAO_EXAMPLES=OFF` to skip them.

Presets: `clang-debug`, `clang-release`, `gcc-debug`, `gcc-release` and `consumer` (library only,
no downloads). Tests fetch Catch2 and Zydis; pass `-DXIAO_DISASM=OFF` to skip Zydis.
`-DXIAO_BENCH=ON` builds the `xiao_bench` benchmarks.

## Layout

| Path | Contents |
|---|---|
| `include/xiao/ir` | IR, builder, verifier, printer |
| `include/xiao/opt` | Optimizer passes |
| `include/xiao/codegen` | Target-independent code generation |
| `include/xiao/isa/x86` | x86-64 lowering, encoding and ABIs |
| `include/xiao/regalloc` | Register allocator |
| `include/xiao/module` | Declarations, data objects, `Module` interface |
| `include/xiao-jit` | JIT module |
| `include/xiao-object` | COFF and ELF object module |
| `include/xiao-frontend` | SSA construction from variables |
| `include/xiao-reader` | Text IR reader |
| `include/xiao-disasm` | Optional Zydis disassembler |
| `examples` | Runnable examples, built and run with the tests |
| `bench` | Optimizer benchmarks |

## Status

Early development; x86-64 only, Windows x64 and System V. Not yet supported: other targets,
defining variadic functions, `fma`, atomics, Mach-O, TLS and unwind info on
System V. See the [changelog](CHANGELOG.md).

xiao follows [SemVer](https://semver.org): while `0.x`, breaking changes land only in minor
releases. The stable API is the IR builder and module, `Context`, `isa::lookup_host`, `isa::host_flags`,
`codegen::OptLevel`, `Flags::opt_level`, the `Module` interface, `JITModule`, `ObjectModule`,
`FunctionBuilder`, `AbiParam`, the `IRBuilder` `_imm` shortcuts, and `reader::parse_module` /
`reader::define_all`. Anything under `isa/x86`, `regalloc`, `opt`, `support` or a `detail`
namespace is internal.

## License

[MIT](LICENSE)
