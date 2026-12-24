# The shader recompiler in Blood

`shader/` turns the game's GCN shaders into SPIR-V, as `old/gpu/shadps4/shader_recompiler` does in C++ (38,500
lines), and is measured by one thing: the same bytes come out. Read PORTING.md first; then this, `shader/ir.blood`,
`shader/unit.blood`, `shader/emit.blood`, and one finished stage (`shader/phi.blood` for a pass, `shader/t_basic.blood`
for the translator, `shader/spv_image.blood` for SPIR-V).

## State

All 402 golden shaders go the whole way from the game's code to byte-identical SPIR-V with nothing from the C++
except what their tables pointed to (`test.sh --chain`; the smallest is `000000007cde8e5f_0`). Every stage is also tested alone, on what the C++ made
until then:

| Stage | Equal of 402 | Missing |
| --- | --- | --- |
| decode, cfg | 402 | |
| translate | 402 | |
| ssa, const_prop, shared_*, clip_*, phi_simplify, inverse_ballot, intrinsics, lower_phis, structure, ssa_repair, dead_code, wave64, collect, and those that run twice | 402 | |
| tessellation, ring | 402 | |
| read_lane, buffer_format | 402 | |
| discover, flatten, patch | 402 | |
| spirv | 402 | |
| aux, the pipelines' own shaders | all 6 | |

Nothing differs anywhere: what is not there says so. The same holds for all shaders of the game with inputs made up ("All
shaders of the game" below).

## Golden data

`S:\dev\blood-borne\.local\golden` (never into git: it comes from the game):

- `shaders/<hash>_<permutation>.shader`: 402 shaders and 6 auxiliary ones (`aux*`), captured while playing. All the
  recompiler read (`meta code profile runtime binding userdata memory flat`) and made (`out.info out.walker
  out.runtime out.binding out.spirv`).
- `stages/<name>.stages`: what the C++ recompiler left after each of its 29 stages: the program, Info and
  RuntimeInfo, besides `decode`, `cfg`, `lengths`, `resources`, `resources.9` and `spirv`.

Files are named sections of 32-bit words. The structures are written field by field in the order of
`shader/ref/bb_shader_words.h`, which `shader/gen_record.blood` reads and writes; the program's form is described in
`shader/image.blood`.

More shaders: a build of commit `d1919ad`, the last with the C++ recompiler in the game, and `BB_SHADER_CAPTURE=<folder>` make
it write each shader it translates, with what the C++ made of it. The pipeline cache must be empty, since cached shaders are not translated. Then make the stages:

    # in the MSYS2 shell (.local/toolchain/sh.sh "..."), from the checkout
    BB_BUILT=S:/dev/blood-borne bash shader/ref/build.sh
    out/bin/bb-shader-ref.exe <golden>/shaders --stages <golden>/stages [--only TEXT] [--dump]

`--dump` prints the C++'s program after each stage. Two shaders (`2da7fe60_0`, `42f2a521_0`) come out in another order
than in the game: there the order depended on addresses. The stages have the order Blood keeps.

## Testing

    bash shader/test.sh [--stage NAME] [--only TEXT] [--diff] [--chain] [--time N]    # Git Bash, 10 seconds

Prints how many shaders are equal for each stage, then what is missing, most frequent first. `--diff` shows the
first difference as text. A translator with opcodes missing is tested all the same: the C++'s translation stands in
for those (`Lender` in `translate.blood`), every missing opcode is listed, and `differs` means that something ported
is wrong. `--chain` uses nothing from the C++ except the flattened tables. `--time` measures the chain.

`shader/ref/coverage.py <golden> gcn|ir|small` (Python in the MSYS2 shell) lists the opcodes the shaders use, with
the number of shaders.

### All shaders of the game

    python shader/ref/all/run.py S:/games/CUSA03173 S:/dev/blood-borne/.local/shaders-all [--mixed N] [--broken N] [--alone] [--validate] [--only TEXT] [--seed N]

`game.py` reads every shader binary from the game's folder (`dvdroot_ps4/shader/*.dcx`, `eboot.bin`, `libSceS3DConversion.prx`),
`cases.py` makes what the recompiler reads besides the code: registers and descriptors' places from the shader's header, a
fetch shader, tables, and with `--mixed` random formats, types, strides, targets and capabilities of the card. `run.py` puts
each through `shader-test --cases` and `bb-shader-ref --cases` and compares words, Info, runtime info, bindings, walker and flat
table. What is not equal stays in the output folder, which must be outside the repository, as files like the golden ones: put
one in `<folder>/shaders`, run `bb-shader-ref <folder>/shaders --stages <folder>/stages` and `shader-test <folder> --chain --diff`
to see the first stage that differs. `--broken` damages code, tables, user data or the copy shader; with `--alone` only Blood runs:
it must end each in words or a refusal, since a trap ends the game.

There are 24,012 shaders with 9,847 hashes, 9,236 of them distinct: 6,628 pixel, 1,998 vertex, 186 domain, 170 export, 130 local,
57 compute, 36 geometry, 31 hull. With plain inputs 9,232 are equal; `spirv-val` finds fault with 12 of them, for
which the C++ has the same words. Both refuse 4: the hull shader `ffd53a4d` (equal with other tessellation constants), the
geometry shaders `8a38ef64` and `afa71df6` with stream-out (always: their copy shader takes a constant from a register), and the
debug pixel shader `f9c8eb4a`, which samples without a sampler.

With ten random inputs each besides (101,596 cases) no two translations differ; about 8,500 are refused by both, 97 by Blood only:

- A geometry shader that reads a vertex which its kind of primitive has not. The C++ takes an address in its own memory for
  the vertex's number.
- Modules that would name nothing (id 0), and images sampled without a sampler: the C++ aborts, or hands the driver a broken
  module.

With damaged code (65,000 cases against the C++, over two million with Blood alone, none a trap at the end) what both translate is
equal. Only Blood refuses: opcodes the game has not (float and some 64-bit buffer atomics, DPP, wave64, fp64), interpolation outside
of pixel shaders, a patch of impossible size. Only the C++ fails where its walker follows wild pointers. Code without an end hangs it.
Small tests of the same without the game's data: `blood test shader/refusal_tests.blood`.

The slowest are `CS_VFX_SparkParticle` (5,811 words of code, 78,000 of SPIR-V) with 52 to 103 ms and `CS_VFX_StandardParticle` with 47 to
76, where the C++ takes 75 to 188 and 58 to 131 (several processes at once and a busy PC, so all times are too long). The average is 0.6 ms, C++ 1.4.

## Design

- **`Unit`** is one translation: inputs, what stages leave for each other, each stage's own state, outputs. It is kept
  and used again: a warm translation allocates nothing (`--time` counts). It must stay so: working
  lists are `Vec` fields of the stage's state struct, cleared and not made anew; text is built only for a failure.
- **`Ir`** is one arena. Instructions, blocks and arguments are `u32` indices; `NIL` is none. Instructions of a block
  are a linked list, so are the uses of an instruction, newest first as in the C++: several passes depend on that order.
  An index stays valid when its instruction is unlinked. Stages get `mut u: Unit`.
- **`Value`** is a type bit and 64 bits: an instruction, a constant or a register. `imm`, `immf`, `val`, ...
- **Emitting**: `u.ir.at(block, before)`, then `u.ir.fadd(a, b)` and so on, or `u.ir.emit(op.X, [...])` for an
  instruction with no choice of type. Nested calls evaluate left to right, as clang does; where C++ gives arguments
  names first, do the same, since the order of instructions is compared.
- **Tables** (`gen_*.blood`: opcodes of both kinds, SPIR-V numbers, enums, records) are written by `shader/ref/gen.py`
  from the C++ `.inc` and header files. Never edit them.
- **Errors**: `fails { Missing }` with a text that names the piece. Where C++ asserts, and where something is not
  ported, fail; never guess. Emitters use `ir.miss("...")` instead, which the driver turns into the failure after the stage,
  so that they need no `?`. In the game a `Missing` hands the shader to the C++.
- **Order**: where C++ iterates over a hash map or sorts by address, `shader/ref/replay_*.h` gives the reference a fixed
  order. SPIR-V's capability list comes from a `std::unordered_set`; `SpvSet` in `spv.blood` has its order.
- **SPIR-V**: `Spv` has a stream for each section and gives ids in the order of the C++, hence the same bytes.

One flat namespace: private helpers start with their file's name (`phi_fold`). Stages follow in `Unit.run`.

Speed: on 402 shaders the stages take about 350 to 380 ms the first time and 143 ms warm (`--time 5`), the whole C++ 490 to 780 ms. `ssa` is the largest.

## What this game uses

181 vertex, 178 fragment, 34 compute, 4 tessellation evaluation, 3 tessellation control and 2 geometry shaders.

- 154 GCN opcodes of about 900: 83 vector arithmetic, 21 scalar arithmetic, 21 buffer and image, 7 data share,
  8 scalar memory, 11 flow, 3 interpolation, export. Port these, and others only where they come for free (a comparison
  with another sign, say); the rest stays `unknown`.
- 134 IR opcodes after translation, 130 at the end, of 416.
- Stages that never change anything here: clip_distance, fp64, shared_simplify, shared_storage, ssa_repair,
  shared_barrier, wave64, interp_integer. They are ported where short, else fail when they would have work (fp64, wave64).
- Never used: direct memory access (`uses_dma`), 64-bit atomics, image atomics, float buffer atomics, doubles.

The capture is what was played so far. A shader with something else must fail with `Missing`, not come out wrong.

## The parts

Each part has files nobody else changes. The stubs are there with their final signatures and are called already.
A helper several parts could use goes into your own file; a mistake in a shared file (`ir`, `emit`, `unit`, `t_operand`,
`convert`, `spv*.blood` of the finished backend, `test.blood`) is fixed in a commit of its own. "Done" is: no
`differs`, nothing of the part under missing, `blood check` passes, no allocations of its own in a warm run, not slower than the C++.

C++ sources are in `old/gpu/shadps4/shader_recompiler/`.

**1. Scalar arithmetic, lanes, formats: done.** `t_scalar.blood`, `lane.blood` (read_lane), `buffer_format.blood`.
From `frontend/translate/scalar_alu.cpp`, `ir/passes/{readlane_elimination_pass,lower_buffer_format_to_raw}.cpp`: 1,100
lines. All opcodes the C++ has, not only the 21 of this game; S_BITCMP on 64 bits is `Missing`, since the C++ stops there.
Beyond the golden shaders, compared with the C++ on golden ones with changed code: 776 scalar instructions, 364 buffer
formats, 299 control flows with lanes written and read.
Test: `--stage translate`, `read_lane`, `buffer_format`.

**2. Vector arithmetic: done.** `t_vector.blood`. From `frontend/translate/vector_alu.cpp`: 2,050 lines. All opcodes the
C++ has, of which this game uses 83; 3,135 instructions compared with the C++ in the same way. Never compared, because
the C++'s decoder does not know them: V_ADD3_U32, V_LSHL_ADD_U32, V_AND_OR_B32 and their like, V_{MIN3,MAX3,MED3}_F16,
shifts of 16 bits. Test: `--stage translate`.

**3. Memory instructions: done.** `t_memory.blood`, `t_share.blood`. From `frontend/translate/{vector_memory,data_share}.cpp`:
1,100 lines, 28 opcodes (buffers, images, LDS, append and consume, quad swizzle). `Unit.scratch_vgpr` is there. About 500
lines. Test: `--stage translate`. Atomics on 64 bits and on floats stay unknown: no golden shader has them.

**4. Resources: done.** `discover.blood`, `patch.blood`. From `ir/passes/{resource_discover_pass,resource_patching_pass}.cpp`,
`resource_pass.h`, `resource.h`. The golden shaders have none of the descriptors' special forms, no images with samples,
FMasks, number conversions, offsets or atomics; those were compared with the C++ on 6,268 golden shaders with changed
instructions and descriptors, up to this stage. `sharp.blood` has V# and T#, `patch.blood` S#.
Test: `--stage discover` (compares the list too), `--stage patch` (gets the C++'s list and flat table).

**5. Tables: done.** `flatten.blood`, `x86.blood`. From `ir/passes/{flatten_extended_userdata_pass.cpp,srt.h}`
and the value numbering it uses: 1,000 lines. Makes the list of pointers to follow, offsets in the instructions, and
`u.walker`, the machine code C++ runs before draws, byte for byte as Xbyak writes it (the test compares it with
`out.walker`). For `memory.live` the pass does the same walk itself and fills `u.flat`; null and bad pointers read as zeros.
Where the C++ sorts by a block's address, the reference has blocks in the order
they were made. Test: `--stage flatten`, and `blood test shader/flatten_tests.blood` for arithmetic on offsets and tables in tables,
which the golden shaders hardly have. Those were also compared with the C++ on golden shaders with changed instructions.
In the game (empty cache, both recompilers at once) the tables filled from live memory equal the C++'s for every shader. With
`BB_READBACKS=2`, the only setting that locks pages the GPU wrote, `guest_page` (`memory.blood`) read 300 pages and none was
locked: the game keeps no tables there so far. Its way through a locked page ran only in a test by itself, with a page
that a fault handler unlocks and fills.

**6. Tessellation and geometry: done.** `tess.blood`, `lower.blood` (ring of a geometry shader), `copy_shader.blood`,
`spv_stages.blood`. From `ir/passes/{hull_shader_transform,ring_access_elimination}.cpp`, `frontend/copy_shader.cpp`,
`frontend/tessellation.h`, and these stages' cases in `backend/spirv/{spirv_emit_context,emit_spirv,
emit_spirv_context_get_set,emit_spirv_special}.cpp`: 1,500 lines. About 800 lines.
Test: `--stage tessellation`, `ring`, and `spirv` (stages 1 to 4). Only 9 shaders: read the C++ with care.
The golden ones are quads whose hull shader leaves the control points as they are, and points that become triangle strips.
Ported but never compared: hull shaders that write control points, isolines, triangles, other primitives of a geometry shader.

**7. The rest of SPIR-V: done.** `spv_motion.blood`, `spv_atomic.blood`, `spv_lib.blood`, `spv_aux.blood`. From
`motion_{storage,varyings}.h`, the motion parts of `backend/spirv/{spirv_emit_context,emit_spirv_special}.cpp`,
`emit_spirv_{atomic,shared_memory,quad_rect,discard_frag}.cpp`, `DefineFunctions`: 1,400 lines.
Test: `--stage spirv`, `--stage aux`. What no golden shader has was compared with the C++ on about 1,300 golden shaders with
changed instructions, settings and profiles, and 210 auxiliary ones: motion vectors in storage buffers, shared memory, most
atomics, direct memory access, packed floats, AMD's cube instruction, kinds 1 and 3. `Missing`, as in the C++: append,
consume, increment and decrement of images.

**8. The connection: done.** `gpu/pipeline_shaders.blood`. Below. Test: `gpu_tests pipeline_cache`, and the game, by
`game.sh`, with an empty pipeline cache.

1 to 7 do not wait for each other. The order in which they help the chain most: 2, 1, 3, 4, 5.

## The connection

The pipeline cache is Blood too (`gpu/pipeline_cache.blood`) and calls the recompiler directly. `shader_compile`
(`gpu/pipeline_shaders.blood`) is the only place that translates, on the GPU's thread: it fills a `Unit` from `Info` and the
runtime info, which keep C++'s layout while the rasterizer is C++, sets `memory.live`, runs `Unit.translate_all`, and puts what
came out back. `gen_record.blood`'s words go between the two, so that no field is written down a second time. The table walkers
that `flatten.blood` writes are x86 code, called with C++'s convention for them. The pipelines' own small shaders come from
`pcache_auxiliary`.

The C++ recompiler is not in `bbhost.dll` any more, nor are the modes that ran it (`BB_SHADER_BLOOD=0` and `2`) and
`BB_SHADER_CAPTURE`. Commit `d1919ad` has them all: new golden files are made with that. What Blood has no translation for is
named once in the log ("Shaders: ... is left out"), and its draws are skipped; so are those whose fetch shader cannot be
read. If that, or a table, is not there when a shader is new, the shader stays left out until the game is started again (the C++
ends the game there). The tests still have the C++:
`bb-shader-ref.exe`, and `bbgpuref.dll`, where `pipeline_cache` compares both sides' SPIR-V, Info and flat tables.

In the game, from an empty cache (title, loading, the clinic; 340 to 396 shaders, the PC busy with other work): Blood 329
and 441 ms, the longest shader 106 and 140 ms; the C++ 732 and 1,045 ms, the longest 184 and 249 ms. All shader and pipeline
work on the GPU's thread: 585 and 750 ms with Blood, 1,049 and 1,379 ms with the C++.

A line "Shaders: ... by Blood in ... ms (worst ...)" says what the translations took.

`old/gpu/shadps4` is as in the original port, so `BB_SHADER_BUILD` is what it was in 0.1.4 (`7cf37e566be767f8`), and players keep
their pipeline caches: the same bytes come out of both. When Blood's shaders change on purpose, the cache has to be told.
