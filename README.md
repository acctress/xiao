<p align="center">
  <img src="assets/logo.svg" width="112" alt="xiao logo">
</p>

<h1 align="center">xiao</h1>

<p align="center">
  A small, general purpose compiler backend written in C++23.
</p>

<p align="center">
  <a href="https://github.com/acctress/xiao/actions/workflows/ci.yml"><img src="https://github.com/acctress/xiao/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License: MIT"></a>
  <img src="https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/acctress/xiao/main/.github/badges/loc.json" alt="Lines of code">
</p>

## Overview

xiao (小, *xiǎo*, meaning "small") is a compiler backend. It takes functions written in an SSA
intermediate representation and compiles them to native machine code. It is independent of any
frontend, so it can be used beneath a programming language, a scripting engine, a domain specific
language or any other tool that needs to generate code.

How the compiled code is used is decided by the output module. xiao currently provides `xiao-jit`,
which loads code into memory for immediate execution. The module layer is designed so that other
outputs, such as ahead of time compilation to object files, can be added alongside it.

The architecture is modelled on [Cranelift](https://cranelift.dev), and the library is header-only.

## Features

**Intermediate representation**
- SSA form with block parameters
- Builder API, verifier and text printer
- Integer types `i8`, `i16`, `i32`, `i64` and `ptr`
- Arithmetic: `iconst`, `iadd`, `isub`, `imul`, `ineg`, `idiv`, `udiv`, `srem`, `urem`
- Bitwise and shifts: `band`, `bor`, `bxor`, `bnot`, `ishl`, `ushr`, `sshr`
- Conversions: `uextend`, `sextend`, `ireduce`
- Comparisons and selection: `icmp` with all signed and unsigned conditions, `select`
- Control flow: `br`, `brif` and `ret` with block arguments, supporting loops and merges
- Memory: 8, 16, 32 and 64-bit `load` and `store` through pointers with a constant offset
- Calls to functions in the same module or to external symbols
- Indirect calls: `func_addr` takes the address of a function and `call_indirect` calls through a
  pointer using a signature imported into the function
- Global values and `symbol_value` for the address of a data object, with an optional offset

**x86-64 backend**
- Lowering to machine instructions on virtual registers, with constants folded into immediates
- Backtracking register allocation in the style of LLVM's greedy allocator and regalloc2: live
  ranges with holes, copy coalescing into bundles, fixed register hints, exact call clobbers,
  eviction by spill weight, live range splitting with parallel move resolution, and a symbolic
  checker in debug builds
- Prologue and epilogue generation with stack alignment and Win64 shadow space
- Windows x64 and System V calling conventions
- Relocations for calls and data: RIP-relative `lea` for data in the module, absolute addresses for
  imported data

**Module layer**
- Named function and data declarations with `Import`, `Local` and `Export` linkage
- Data objects described by `DataDescription`: byte contents or zero fill, alignment, and pointers
  to functions or other data written in at link time
- A `Module` interface implemented by output modules

**xiao-jit**
- Declare, define, finalise and call functions at runtime
- Host symbol registration, with fallback lookup in the executable and the C runtime
- Code memory that is writable until finalisation and executable afterwards
- Read-only data protected at finalisation, writable data that stays writable
- Code and data allocated from one reserved address range, so RIP-relative references always fit

**xiao-disasm** (optional)
- Disassembles compiled code to Intel syntax using [Zydis](https://github.com/zyantific/zydis),
  annotated with relocations

**xiao-object**
- Ahead of time compilation to COFF object files that link with `lld-link` and `link.exe`
- Functions and data placed in `.text`, `.rdata`, `.data` and `.bss`, with symbols for each
  declaration and relocations resolved by the linker
- A readable dump of an object's sections, symbols, relocations and contents

## Example

The following compiles `calc(x, y) = sqr_func(x + y) - x * y` with `xiao-jit`, where `sqr_func` is
an ordinary C++ function.

```cpp
#include <xiao-jit/module.hh>
#include <xiao/isa/host.hh>
#include <xiao/ir/builder.hh>
#include <xiao/ir/module.hh>

using namespace xiao;
using ir::Type;

extern "C" int64_t sqr_func( const int64_t v )
{ return v * v; }

int main( )
{
    jit::JITBuilder builder { isa::lookup_host( ) };
    builder.symbol( "sqr_func", reinterpret_cast< const void* >( &sqr_func ) );
    jit::JITModule jit { std::move( builder ) };

    const auto square_id = *jit.declare_function( "sqr_func", module::Linkage::Import,
                                                  { { Type::i64 }, Type::i64, codegen::host_call_conv( ) } );

    ir::IRModule irm;
    const auto   calc_ref = irm.declare( "calc", Type::i64, { Type::i64, Type::i64 } );
    const auto   calc_id  = *jit.declare_function( "calc", module::Linkage::Export,
                                                   module::signature_of( *irm.get( calc_ref ) ) );

    {
        ir::IRBuilder b { *irm.get( calc_ref ) };
        const auto    square = jit.declare_func_in_func( square_id, b );
        const auto    entry  = b.add_block( { Type::i64, Type::i64 } );
        b.switch_to_block( entry );

        const auto         x      = b.param( 0 );
        const auto         y      = b.param( 1 );
        const ir::ValueRef args[] = { b.iadd( x, y ) };
        b.ret( b.isub( b.call( square, args ), b.imul( x, y ) ) );
        b.finalise( );
    }

    codegen::Context ctx { *irm.get( calc_ref ) };
    if ( !jit.define_function( calc_id, ctx ) || !jit.finalise_definitions( ) ) return 1;

    auto* const calc = jit.get_finalised_function< int64_t( int64_t, int64_t ) >( calc_id );
    return calc( 3, 4 ) == 37 ? 0 : 1;
}
```

The function's IR, printed with `irm.fmt( out, names )`, where `names` maps each external name to
its symbol:

```
define @calc(%v0: i64, %v1: i64) -> i64 {
block0:
    %v2 = iadd %v0, %v1
    %v3 = call @sqr_func(%v2)
    %v4 = imul %v0, %v1
    %v5 = isub %v3, %v4
    return %v5
}
```

The text format mixes LLVM and Cranelift: `@` for symbols and `%` for values as in LLVM, with
Cranelift's instruction names, block parameters and calling conventions written after the
signature (`-> i64 system_v`). Constants and symbol addresses are printed inline where their type
can be inferred, and a function whose calling convention is not the host's says so.

### Data and strings

Strings and other constant or global data live in data objects, as in Cranelift. A data object is
declared and defined on the module, and a function reads its address with `symbol_value`:

```cpp
const auto hello_id = *jit.declare_data( "hello", module::Linkage::Local, false );

module::DataDescription desc;
desc.define( std::string_view { "hello, world" } );
if ( !jit.define_data( hello_id, desc ) ) return 1;

ir::IRBuilder b { *irm.get( fn_ref ) };
const auto    hello = jit.declare_data_in_func( hello_id, b );
b.switch_to_block( b.add_block( { } ) );

const auto text  = b.symbol_value( Type::ptr, hello );
const auto first = b.uextend( Type::i64, b.load( Type::i8, text ) );
```

Data in the same module is addressed with a RIP-relative `lea`. Writable data (`declare_data` with
`writable = true`) can be read and written by both compiled code and the host through
`get_finalised_data`. A `DataDescription` can also hold the addresses of functions and other data
objects, which are filled in when the module is finalised.

### Ahead of time compilation

`xiao-object` implements the same `Module` interface but writes an object file instead of loading
the code. The object file is linked by the frontend, for example with `lld-link` or `link.exe`.

## Architecture

1. Functions are built in the IR with `IRBuilder` and checked by `IRVerifier`.
2. `Context::compile` lowers each function to target instructions on virtual registers.
3. The register allocator assigns physical registers.
4. Emission produces `CompiledCode`: the machine code and its relocations.
5. An output module consumes the compiled code and the module's data objects. `xiao-jit` places
   them in memory, resolves their relocations and protects them.

## Building

xiao is header-only. Add `include/` to your include path and compile with a C++23 compiler.

The tests are built with CMake presets. Each preset builds into `build/<preset>`:

```bash
cmake --workflow --preset clang-debug
```

This configures, builds and runs the test suite. The presets are `clang-debug` and `clang-release`
on every platform, `gcc-debug` and `gcc-release` outside Windows, and `consumer`, which builds
only the library without fetching anything. The steps can also be run on their own:

```bash
cmake --preset clang-release
cmake --build --preset clang-release
ctest --preset clang-release
```

The test suite downloads Catch2 at configure time and, unless `-DXIAO_DISASM=OFF` is passed,
Zydis for `xiao-disasm` and the encoding round-trip tests. xiao is developed with Clang on Windows
and tested in CI with Clang on Windows and GCC 14 on Linux.

| Option | Default (top level) | Effect |
|---|---|---|
| `XIAO_TESTS` | `ON` | build the test suite |
| `XIAO_DISASM` | `ON` | fetch Zydis for `xiao-disasm` and the round-trip tests |
| `XIAO_ISAGEN` | `ON` | build `xiao-isagen` and regenerate `isa/x86/inst/gen/insts.hh` from the `.isa` files |
| `XIAO_INSTALL` | `ON` | install rules and the `xiao` CMake package |

All options default to `OFF` when xiao is added with `add_subdirectory` or `FetchContent`.

## Project layout

| Path | Contents |
|---|---|
| `include/xiao/ir` | IR definitions, builder, verifier and printer |
| `include/xiao/codegen` | Target independent code generation: VCode, machine buffer, relocations, `Context`, `TargetIsa` |
| `include/xiao/isa/x86` | x86-64 instructions, lowering, encoding, frames and calling conventions |
| `include/xiao/regalloc` | Liveness, live ranges, coalescing, the backtracking allocator, move resolution and the checker |
| `include/xiao/module` | Function and data declarations, `DataDescription`, linkage and the `Module` interface |
| `include/xiao-jit` | JIT module, builder, and code and data memory |
| `include/xiao-object` | Object module, object file model, COFF writer and dumper |
| `include/xiao-disasm` | Optional disassembler for compiled code, built on Zydis |

## Status

xiao is in early development. The current release is 0.1.0, which compiles integer code for
x86-64 on Windows x64 and System V, both tested in CI. Input that xiao cannot compile returns a
`CodegenError`. See the [changelog](CHANGELOG.md) for what each release contains.

The following are not yet supported:

- Targets other than x86-64.
- Floating point types. They are rejected with `CodegenError::Unsupported` and are planned for
  0.2.0.
- Varargs, `br_table` and atomics.
- Calls from a `windows_fastcall` function to a `system_v` function.
- ELF and Mach-O object files.
- Thread-local data and unwind information.

## API stability

Xiao follows Semantic Versioning, so while xiao is `0.x` a breaking change only happens in a minor bump, so `0.1` to `0.2`, every breaking change which is made to xiao is listed in `CHANGELOG.md`, along with everything else.

Patch releases (`0.1.x`) never break the stable API, enforced by SemVer.

xiao is header-only, so this is a promise about source compatibility, not ABI. A program should
use one version of xiao throughout; mixing two in the same binary is not supported.

### Stable

The following are covered by the promise above. Xiao's version is updated in `xiao/version.hh`, CMake fetches this and updates the project version.

| Area | API |
|---|---|
| Version | `XIAO_VERSION_MAJOR`, `_MINOR`, `_PATCH` and `XIAO_VERSION_STRING`, and `xiao::version` |
| IR | `IRModule`, `IRBuilder`, `Type`, the reference handles (`ValueRef`, `BlockRef`, `FuncRef` and so on) and `ExternalName` |
| Verifier | Running `IRVerifier` and reading its messages |
| Code generation | `Context`, `CodegenError` and its kinds, `Flags`, `CallConv`, and reading `CompiledCode` and its `RelocKind`s |
| Targets | `isa::lookup_host` and `codegen::host_call_conv`. `TargetIsa` can be called, but implementing your own target is not supported |
| Modules | `FuncId`, `DataId`, `Linkage`, `Signature`, `signature_of`, `DataDescription`, `ModuleError` and the `Module` interface |
| xiao-jit | `JITBuilder` and `JITModule` |
| xiao-object | `ObjectBuilder`, `ObjectModule` and `ObjectProduct` |
| xiao-frontend | `FunctionBuilder` and `Variable` |

### Visible but not stable

These are public in C++, but may change in any release, including patch releases:

- The data members of `IRFunction` and the layout of `IRBlock`, `IRInst` and `Value`. They can be
  read, but code should not depend on their layout.
- The IR text printed by `IRModule::fmt`. It is meant for debugging and is not a file format.
- `ir::DomTree` and `IRVisitor`.
- The object file model in `xiao-object/object.hh`, `coff.hh` and `dump.hh`. Use `ObjectModule`
  to write object files.
- `xiao-disasm`, which is optional, needs Zydis and is not installed by the CMake package.

### Internal

Everything else is internal and may change or be removed at any time. This includes:

- Anything in a `detail` namespace.
- `support::ListPool` and `support::EntityList`.
- `xiao/isa/x86`, including `x86_64::inst` and the generated `inst/gen/insts.hh`. The x86 backend
  is reached through `isa::lookup_host`.
- `xiao/regalloc` and `xiao/support`.
- The backend parts of `xiao/codegen`: `abi`, `machbuffer`, `machenv`, `machinst`, `operand`,
  `reg` and `vcode`.
- `IRModule::arena()`, which exposes `support::Arena`.

## Acknowledgements

xiao's design is based on [Cranelift](https://github.com/bytecodealliance/wasmtime/tree/main/cranelift).

## License

xiao is available under the [MIT License](LICENSE).
