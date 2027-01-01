# Changelog

All notable changes to xiao are listed in this file. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and xiao follows
[Semantic Versioning](https://semver.org). See [API stability](README.md#status) for what
counts as a breaking change.

## [Unreleased]

## [0.5.1] - 2027-01-01

### Added

- `std::format` support for `codegen::VCode`, in the syntax of LLVM's machine IR dumps: `bb.N:` blocks with
  their predecessors and successors, and instructions such as
  `%130:gr64 = addq_mr %130:gr64(tied-def 0), %129:gr64`. `X86Inst::to_mir` prints one instruction.
  `X86Inst::to_string` still prints assembly

## [0.5.0] - 2026-12-27

### Added

- `ceil`, `floor`, `trunc`, `nearest` and `fcopysign` in the IR, the builder and the text form.
  `nearest` rounds halves to even
- `isa::host_flags`, which turns on the instruction set flags the current machine supports. Pass its
  result to `isa::lookup_host` for code that runs on this machine. `lookup_host( )` alone still makes code for
  any x86-64 CPU
- `Flags::has_sse41`, which rounds with one instruction.
- Functions and calls with more than one return value, up to two integers and two floats. Pass the types
  as a list, return with `ret( { a, b } )` and read the later results of a call with `call_result`. More
  values than that is a `CodegenError::Kind::Unsupported` error
- `JITModule::lookup_address`, which finds the function, trap code and source location of an address in
  compiled code, such as the address of a crash
- `CompiledCode::srclocs`, the source location of each range of code, from `IRBuilder::set_srcloc`
- Windows x64 unwind info for compiled functions. `JITModule` registers it with Windows and
  `ObjectModule` writes it to `.pdata` and `.xdata`, so C++ exceptions, SEH and debuggers can go through
  xiao functions
- ELF64 relocatable objects, with `ObjectFormat::Elf`. The code is not position independent, so link it with
  `-no-pie`
- `Symbol::size` in the object model, written to the ELF symbol table
- `examples/exceptions`: throws a C++ exception through JIT compiled functions on Windows

### Changed

- **Breaking:** `ret` in `ir::IRSig`, `ir::ExtFunc`, `ir::ExtSig` and `module::Signature` is an
  `ir::RetTypes` instead of an `ir::Type`. Code that passes one type still compiles. Code that reads it
  needs `ret.empty( )` for `ret == Type::unit` and `ret[ 0 ]` for the type

## [0.4.0] - 2026-12-25

### Added

- Strength reduction at `OptLevel::O1`: integer multiplication, division and remainder by a power of
  two become shifts and masks
- Redundant load elimination at `OptLevel::O1`: within a block, a load of an address that was just
  loaded or stored reuses that value. xiao has no volatile loads, so read memory that changes on its
  own through a call, or compile that function at `OptLevel::O0`
- Loop-invariant code motion at `OptLevel::O1`: a pure computation whose operands don't change in a
  loop runs once before it. Constants, integer compares, loads and divisions stay in the loop

### Changed

- Better x86-64 instruction selection at every `OptLevel`: loads and stores use base, scaled index and
  offset addressing, compares feed `select`, branches and traps directly, and bit tests, constant
  stores and multiplication by 3, 5 and 9 use shorter forms
- Pure instructions with no uses are no longer emitted, including at `OptLevel::O0`

## [0.3.0] - 2026-12-22

### Added

- `codegen::OptLevel` and `Flags::opt_level`. At `O1`, `Context::compile` runs the passes in
  `xiao/opt/pipeline.hpp` before lowering and edits the function it was given. The default,
  `O0`, leaves the function untouched
- `opt::FuncEditor` for passes: replace a value's uses, remove instructions, and rebuild the
  function with unreachable blocks dropped
- Constant folding at `OptLevel::O1`: integer operations on constants become constants,
  identities such as `x + 0`, `x * 1` and `x - x` are simplified, and `brif`, `br_table`,
  `trapz` and `trapnz` on constants are resolved. Divisions that would trap are never folded
- Dead code elimination at `OptLevel::O1`: unused instructions with no side effects are
  removed, including what constant folding leaves behind. Loads, stores, calls, divisions and
  trapping conversions are always kept
- Global value numbering at `OptLevel::O1`: a pure computation repeated in a block the first
  copy dominates reuses the first result. Loads are never merged, and constants only merge within
  one block
- `examples/optimise`: prints a function before and after optimisation
- `XIAO_BENCH` CMake option, off by default: builds `xiao_bench`, which compares run time and
  compile time at `O0` and `O1`

### Changed

- At `OptLevel::O1`, `Context::compile` edits the caller's function. Print it first if you
  want to see the original IR

## [0.2.1] - 2026-12-21

### Fixed

- `IRModule::declare( name, ret )` with no parameter list no longer fails to compile as an
  ambiguous call
- The headers build without warnings on GCC 14 with `-Wall -Wextra`: `-Wreturn-type` in the
  `Type` and `ICmpCC` formatters and the condition code mapping, `-Wparentheses` and
  `-Wrange-loop-construct` in lowering and liveness

## [0.2.0] - 2026-12-21

### Added

- `icmp` on `i8`, `i16` and `i32` operands, compared at their own width
- `ushr` and `sshr` on `i8`, `i16` and `i32` values
- `rotl` and `rotr`, with the count masked to the value's width
- `bswap` on `i16`, `i32` and `i64`
- `clz`, `ctz` and `popcnt`. they use `lzcnt`, `tzcnt` and `popcnt` when `Flags::has_lzcnt`,
  `has_bmi1` and `has_popcnt` are set, and portable sequences otherwise
- `umulhi` and `smulhi`, the high half of a double width multiply
- `trap`, a terminator, and `trapz` / `trapnz`, which stop the program with a `TrapCode`. each
  trap site is recorded in `CompiledCode::traps` with its offset and code
- `idiv`, `udiv`, `srem` and `urem` on `i8`, `i16` and `i32` operands, computed at their own width
- Divisions record their trap sites: `integer_division_by_zero` for a zero divisor and
  `integer_overflow` for `idiv` of `MIN` by `-1`
- `xiao-frontend/builder.hpp`: `frontend::FunctionBuilder` builds SSA from variables. Declare a
  variable, assign it with `def_var` and read it with `use_var`; block parameters and branch
  arguments are placed for you once blocks are sealed. It follows Cranelift's `SSABuilder`
- `IRBuilder::block_params`, `append_block_param`, `remove_block_param`, `append_branch_arg`,
  `change_to_alias`, `resolve_aliases` and `current_block`, so block parameters and branch
  arguments can be added after a block is built
- `CMakePresets.json` with `clang-debug`, `clang-release`, `gcc-debug`, `gcc-release` and
  `consumer` presets
- `f32` and `f64` values, held in XMM registers: `f32const`, `f64const`, `bitcast`, and `load` /
  `store` of float types
- Float arithmetic: `fadd`, `fsub`, `fmul`, `fdiv`, `fneg`, `fabs`, `sqrt`, and `fmin` / `fmax`
  with NaN propagation and `-0 < +0`, as in Cranelift
- `fcmp` with a `FloatCC` (`ord`, `uno`, `eq`, `ne`, `one`, `ueq`, `lt`, `le`, `gt`, `ge`, `ult`,
  `ule`, `ugt`, `uge`), and `select` of float values
- Conversions: `fcvt_from_sint`, `fcvt_from_uint`, `fcvt_to_sint`, `fcvt_to_uint`, their `_sat`
  forms, `fpromote` and `fdemote`. Trapping conversions raise `bad_conversion_to_integer` for NaN
  and `integer_overflow` out of range
- Float parameters, arguments and return values in Windows x64 and System V, including floats
  passed on the stack
- `IRBuilder::value_type`
- `ir::AbiParam`, a parameter type plus a `ParamPurpose`: `normal`, `sret` or `byval`
- `sret` parameters. A function writes its result through the pointer and returns it in `rax`
- `byval(N)` parameters on System V. The caller copies `N` bytes from the pointer onto the stack,
  and the callee sees the address of that copy. `N` must be a multiple of 8
- Calls to variadic functions, such as `printf`. Imports and signatures take a `variadic` flag.
  Windows x64 copies float arguments to the matching integer register, and System V sets `al` to
  the number of XMM registers used
- `br_table index, default, [targets]`, a jump through an inline table of offsets relative to
  the table. Out of range indices take the default. `FunctionBuilder::br_table` routes each target
  through a trampoline so SSA construction can still add block parameters
- Immediate shortcuts on `IRBuilder`: `iadd_imm`, `isub_imm`, `imul_imm`, `idiv_imm`, `udiv_imm`,
  `srem_imm`, `urem_imm`, `band_imm`, `bor_imm`, `bxor_imm`, `ishl_imm`, `ushr_imm`, `sshr_imm`,
  `rotl_imm`, `rotr_imm` and `icmp_imm`, which build the constant at the operand's type, plus
  `iconst_like` and `i8const` to `i64const`
- `IRBuilder::set_srcloc` and `FunctionBuilder::set_srcloc` tag every instruction emitted after
  them with a frontend defined location, kept in `IRFunction::srclocs`. The table stays empty if
  `set_srcloc` is never called
- Verifier errors carry the `block`, the `inst`, the printed instruction and its source location.
  `Err::to_string` formats them as `block3, inst 12 (v7 = iadd v5, v6): msg [loc N]`
- `xiao-reader/reader.hpp`: `reader::parse_module` reads xiao's text IR (functions, imports,
  data) into an `IRModule` plus module declarations, and `reader::define_all` defines it in a
  JIT or object module. Errors carry a line and column; each instruction's `srcloc` is its line
- `examples/jit-from-text`, which parses text IR and calls it through `xiao-jit`
- `xiao-reader/reader.hpp`: `reader::parse_module` reads xiaos textual IR into an `IRModule` plus module decls, and `reader::define_all` defines it in a jit or object module (aot). Errors carry a location, each instruction's `srcloc` is its line.

### Changed

- `iconst` masks its value to the type's width, so `iconst( i8, -1 )` stores `0xFF`. The printer
  still writes narrow constants as signed numbers
- `CodegenError::messages` from a verifier failure use the located form from `Err::to_string`
- The IR printer writes each import as a `fnN = ...` line, `symbol_value` and `func_addr` as
  instructions instead of inline `@name` operands, `sret` / `byval(N)` on entry parameters,
  and NaN constants as `nan:0x<bits>`, so its output can be read back
- The `XIAO_EXAMPLE` CMake option is now `XIAO_EXAMPLES`. It builds each program in `examples/`
  and runs it as a test
- The IR printer writes each import as a `fnN = ...` line, `symbol_value` and `func_addr` as instructions instead of inline `@name` operands, `sret` / `byval(N)` on entry params, and NaN constants as `nan:0x<bits>` so its output can be read back
- Signature parameters are `ir::AbiParam` instead of `ir::Type`. Lists of `Type` still convert
- Headers now use `.hpp` and sources `.cpp`. Update includes, for example
  `<xiao/ir/builder.hh>` becomes `<xiao/ir/builder.hpp>`
- Shifts of narrow values shift at the value's width and mask the count to `bits - 1`. A narrow
  `ishl` by its width or more used to shift as 64 bits.
- `srem x, -1` returns 0 for every `x`, as in Cranelift. `srem MIN, -1` used to fault.
- `idiv` by a divisor that is not a constant checks for zero first, so the two faults have
  different trap codes.

- Windows x64 functions save and restore `xmm6`-`xmm15` when they use them.
- A `windows_fastcall` function may call a `system_v` one: registers the callee clobbers that the
  caller must preserve (`rsi`, `rdi`, `xmm6`-`xmm15`) are saved in the caller's frame. The verifier
  used to reject such calls.
- Each register class has two scratch registers, so spills and move cycles of floats no longer
  borrow integer registers.

### Removed

- The `Unsupported` error for functions that use floating point types.

### Known limitations

- A function returns at most one value, so C structs of 9 to 16 bytes that come back in two
  registers can't be returned directly; use `sret`.
- Variadic functions can be called but not defined.
- There are no `fma`, rounding (`floor`, `ceil`, `trunc`, `nearest`) or `copysign` operations.
- Atomics, thread-local data and unwind information are not supported.
- Object files are COFF only. ELF and Mach-O are not supported.
- x86-64 is the only target.

## [0.1.0] - 2026-11-22

The first release of xiao. It compiles integer code correctly for x86-64 on Windows x64 and
System V, and input it cannot compile returns a `CodegenError` instead of producing wrong code.

### Added

**Intermediate representation**
- SSA form with block parameters, built with `IRBuilder` and printed as text
- Integer types `i8`, `i16`, `i32`, `i64` and `ptr`
- Arithmetic, bitwise operations, shifts, conversions, `icmp` and `select`
- Control flow with `br`, `brif` and `ret`, and memory access with `load`, `store` and stack slots
- Direct, external and indirect calls, global values and `symbol_value`
- `IRVerifier`, which checks types, returns, terminator placement, value ids and that every value
  is defined before it is used

**Code generation**
- `codegen::Context`, which verifies a function and then compiles it
- `codegen::Flags` to turn the verifier and stack probes on or off, both on by default
- `CodegenError`, with the kinds `Verifier`, `Unsupported`, `ImplLimitExceeded` and
  `RegallocFailed`

**x86-64 backend**
- Lowering to machine instructions and backtracking register allocation, with a symbolic checker
  in debug builds
- Prologue and epilogue generation with stack alignment and an outgoing argument area
- Windows x64 and System V calling conventions, including arguments passed on the stack
- Inline stack probes for frames larger than a page

**Modules**
- A `Module` interface with function and data declarations, `Import`, `Local` and `Export`
  linkage, and `DataDescription`
- `xiao-jit`, which compiles functions into memory and calls them at runtime, with host symbol
  lookup and code that is writable until finalisation and executable afterwards
- `xiao-object`, which writes COFF object files, including sections with more than 65535
  relocations

**Packaging**
- A CMake package: `find_package(xiao 0.1)`, `add_subdirectory` and `FetchContent` all provide
  `xiao::xiao`
- `xiao/version.hh`, which CMake reads for the project version
- CI on Windows with Clang and Linux with GCC 14, in Debug and Release

### Known limitations

- Floating point types are rejected with `CodegenError::Unsupported`. They are planned for 0.2.0.
- Varargs, `br_table`, atomics and traps are not supported yet.
- `icmp`, the division operations, `ushr` and `sshr` need `i64` operands. Narrow values have to be
  extended first.
- The verifier rejects a `windows_fastcall` function that calls a `system_v` function.
- Object files are COFF only. ELF and Mach-O are not supported.
- There is no thread-local data or unwind information.
- x86-64 is the only target.

[Unreleased]: https://github.com/acctress/xiao/compare/v0.5.1...HEAD
[0.5.1]: https://github.com/acctress/xiao/compare/v0.5.0...v0.5.1
[0.5.0]: https://github.com/acctress/xiao/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/acctress/xiao/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/acctress/xiao/compare/v0.2.1...v0.3.0
[0.2.1]: https://github.com/acctress/xiao/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/acctress/xiao/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/acctress/xiao/releases/tag/v0.1.0
