# Porting a module to Blood

The game's own x86-64 code runs as it is. It calls the PS4's system functions; those were C in `old/src/` and C++ in `old/gpu/`,
and are all Blood now. `bbhost.dll` has only libraries that others wrote (`host/bbhost.def` lists what Blood calls):
VMA, LibAtrac9, FSR 3.1 and 4, stb_truetype, miniupnpc and Dear ImGui. ImGui has no C interface, so `host/libs/imgui.cpp`
is its binding. SDL, FFmpeg and xxHash are DLLs of their own. `old/src/` and `old/gpu/` stay as the reference of the tests.

Read first: `runtime/sema.blood` with `tests/sema.blood` (a complete example), `guest/*.blood`.

## The parts of a module

1. `runtime/x.blood`: the module. Functions the game or Windows calls are `@c_fn("bb_x_...")`, each opening
   `provide { std.Unsafe } { provide { guest.Os } { ... } }`. `XOwn` gives their addresses, and `x_imports()` lists
   what the game imports. A variable the game imports is an `Import` of `kind: .Data`, machine code it may call as it is
   one of `kind: .Native`.
2. `runtime/all.blood`: the module in `Own` and `imports()`. What it must do before anything else runs goes into `open()`
   in `runtime/runtime.blood`. Other packages call Blood's functions directly; Blood refuses that for a `@c_fn`, so
   those that they need are in the service `Calls`, by their C names.
3. `tests/x.blood` and its two lines in `tests/main.blood`: a series of calls whose results must be the same in Blood and
   in the original's C. `ports/x.blood` has the names by which the test calls both. What a process can have only once runs
   each side in a program of its own (`alone` there, `tests/memory.blood`).
4. Build, test, play (below).

`old/src/` stays unchanged. Behaviour stays the same, down to error numbers and the log lines that tools
and people look for. Statistics nobody reads may go.

## Facts about Blood here

- No global variables, thread locals, inline assembly, or atomics on raw addresses. A module's
  variables are constants in its block (`guest.V_X + offset`, 64 KiB, zero at the start). Atomics are
  `guest.add64` and so on. Thread locals are `guest.Kernel.fls_*`/`tls_*` slots.
- Addresses are `u64`. Structures in raw memory are offset constants with `guest.r32(at + F)`.
- `guest.Os` = Win32 and C functions; put new ones into the module's own `extern service`, or into
  `guest/kernel.blood` if others need them too. Extern services must be `shareable`.
- `errno_at()` is the address of the thread's guest errno (`*runtime_errno()` in C), `report()` is
  `runtime_report`, `guest.symbol(nid)` is `runtime_symbol`.
- `guest.enter(fn, args)` calls the game's code (System V convention) from Blood.
- Memory that may be missing is read with `bridge.guarded_copy`, and a shader's walker runs with `bridge.guarded_call`: the
  fault handler (`loader/fault.blood`) knows their machine code by its address and lets them return "missing".
- A `Vec` or `str` is freed at the end of its scope; memory that outlives a call is `guest.Kernel.calloc`.
- Hot paths must not allocate: build strings only when they are printed.
- Blood traps on integer overflow and on slices out of range: a trap ends the game. Use the wrapping
  operators where C relied on wrapping. Never trust a value the game passes.
- A callback on a thread Blood did not start works, heap included.
- `blood guide` lists the language's guides (`blood guide ffi`, `traps`, `effects`, ...). Read them before
  guessing. The compiler's messages are good.
- `std.sys.Env` does not work in a worker; `provide` a service at the root of a `c_fn`; a `catch` must
  cover every failure.
- Keep to the style of the existing files: short, direct comments on what the code cannot say.

## Commands

From the top folder, in Git Bash. `MAIN` is `/s/dev/blood-borne`, which has the built libraries and the tools.

    export PATH="/s/dev/tools/blood-llvm/bin:/s/dev/tools/blood-0.0.19/bin:$PATH"
    blood load . && blood check --all-errors
    # bbhost.dll in seconds, with the libraries of the main checkout:
    BB="$(cygpath -m /s/dev/blood-borne)"
    /s/dev/blood-borne/.local/toolchain/sh.sh "BB_BUILT=$BB bash host/quick.sh"
    blood build tests.main -o out/bin/bb-tests.exe --release --lto thin
    cp -u /s/dev/blood-borne/out/ref/bbref.dll out/bin/
    (cd out/bin && ./bb-tests.exe bbref.dll x)
    blood build loader.main -o out/bin/bb-blood.exe --release --lto thin
    # The real game, by script; one at a time on this PC, it waits for its turn (about 2 minutes each):
    bash /s/dev/blood-borne/.local/game.sh "$PWD" 40      # then look at out/game/sheet.png

`--lto thin` matters: without it the null check behind every `guest.r64` stays a call in larger programs. Never use
`--lto full`: the standard library declares `strlen` as a function of a pointer that only reads, ours takes a number, and
when both meet in one module the optimizer keeps old lengths across writes.

A new checkout has no submodules and needs none. `quick.sh ref` builds the reference for `tests/`
(`gpuref`, `glue`, `netref`: the others'), with the libraries of a checkout where `host/build.sh refs` has run.

## Rules on this PC

- Never send real mouse or keyboard input, and never touch windows other than the game's. A firewall
  prompt may be open; it is not ours to answer.
- Do not change anything outside your checkout, except the output of `game.sh`.
- Never put game files, or anything extracted from them, into git.
