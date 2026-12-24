# The graphics in Blood

All of the graphics is Blood: what was 70,000 lines of our and shadPS4's C++ in `old/gpu/`, and the shader recompiler
(SHADER.md). The C++ in `old/gpu/` stays unchanged as the reference of the tests, and nothing of it is in the game's
`bbhost.dll`. This file says which part is where, how it is tested, and what was left out. Read `PORTING.md` first; its
rules hold here too.

**Libraries that stay libraries**, all called from Blood by their C functions: Vulkan and VMA, FSR 3.1 and FSR 4's v07
(`third_party/fsr-vulkan`), stb_truetype, xxHash, SDL, FFmpeg, and the DLLs of NVIDIA and AMD where they are there.
Dear ImGui with its Vulkan backend has only a C++ interface: `host/libs/imgui.cpp` is its binding, a plain function for
each of its functions that `gpu/overlay*.blood` calls, and the one file of C++ with code of ours.

## Which part is where

| | |
|---|---|
| `vk/` | Vulkan for Blood: 191 structures, 172 functions, 1,355 constants, made from vk.xml by `vk/gen.py`; VMA |
| `vk_smoke/` | opens the device without a window, fills a buffer with a compute shader, checks 65,536 values |
| `gpu/device.blood` | the game's own device and allocator for Blood: `gpu.device()`, `gpu.allocator()`, `vk.cmd_...` |
| `gpu/tiling.blood`, `gpu/regs.blood` | whole files moved: `amdgpu/tiling.cpp`, `amdgpu/regs.cpp` |
| `gpu/queues.blood`, `gpu/pm4.blood`, `gpu/graphics_packets.blood`, `gpu/compute_packets.blood`, `gpu/fences.blood`, `gpu/draw_prep.blood` | whole files moved: `amdgpu/liverpool.cpp`, `vk_draw_prep.cpp`. Pipelines and the rasterizer are called directly |
| `gpu/files.blood`, `gpu/cache_storage.blood` | whole files moved: `video_core/cache_storage.cpp`, `common/`: `io_file`, `path_util`, `string_util`, `thread`, `error` |
| `gpu/settings.blood`, `gpu/pc_menu.blood` | whole files moved: `shim/bbport_settings.cpp`, `shim/bbport_pc_menu.cpp` |
| `gpu/video.blood` | whole files moved: `core/libraries/avplayer/`, `videodec/video_utils.cpp`; FFmpeg is called through its DLLs, by nothing else in the program |
| `gpu/pipelines.blood`, `gpu/shader_hle.blood` | whole files moved: `vk_graphics_pipeline.cpp`, `vk_compute_pipeline.cpp`, `vk_pipeline_common.cpp`, `vk_shader_hle.cpp`. They use the first 0x1000 bytes of `V_PIPELINES`; piece 20 begins behind |
| `gpu/pipeline_*.blood` | whole files moved: `vk_pipeline_cache.cpp`, `vk_pipeline_serialization.cpp`. Shaders go straight to `shader/`. The rasterizer calls it directly: `gpu.pcache_graphics(prepared, vertex_sgpr, instance_sgpr)`, `gpu.pcache_compute()`, `gpu.pcache_note_frame()` and `gpu.pcache_note_stale()`. Not moved: shader patches and shader collection, which this game's settings never turn on |
| `gpu/presenter.blood`, `gpu/present_draw.blood`, `gpu/swapchain.blood`, `gpu/passes.blood`, `gpu/low_latency.blood` | whole files moved: `vk_presenter.cpp`, `vk_swapchain.cpp`, `host_passes/pp_pass.cpp`, `host_passes/fsr_pass.cpp`, `vk_low_latency.cpp`. Everything is called directly |
| `gpu/world.blood` | makes the renderer's objects when the game starts, in Blood's memory: the device, the schedulers, the runtime, the rasterizer with the caches, the scene's targets, motion and the upscaler. The tests' C++ classes have their constructors here, too (`gpu_tests/glue/`) |
| `gpu/overlay*.blood` | whole file moved: `shim/bbport_overlay.cpp`. ImGui is called by the `bb_gpu_ui_...` functions of `host/libs/imgui.cpp` |
| `gpu/motion.blood`, `gpu/object_motion.blood`, `gpu/camera_motion.blood`, `gpu/scene_targets.blood` | whole files moved: `vk_object_motion.cpp`, `vk_camera_motion.cpp`, `vk_scene_targets.cpp` |
| `gpu/start.blood` | whole file moved: `shim/bbgpu.cpp`: the settings, the window's thread, the presenter and video out, in this order. It also puts the addresses of what the runtime asks (pad, sound, text dialog, trophies, the game's menu) into the table of `runtime/graphics.blood`, as the `runtime` package cannot call `gpu`. |
| `gpu/window.blood`, `gpu/mouse*.blood`, `gpu/prompts.blood`, `gpu/prompt_icons.blood`, `gpu/video_out.blood`, `gpu/flip_stats.blood`, `gpu/frame_rate.blood`, `gpu/equeue.blood`, `gpu/gnm.blood`, `gpu/hang.blood`, `gpu/write_log.blood`, `gpu/frame_capture.blood` | whole files moved; the font of the prompts is drawn by stb_truetype |
| `gpu/upscaler*.blood` | whole file moved: `renderer_vulkan/vk_temporal_upscaler.cpp`. FSR 3.1 is called by its C functions (`gpu/upscaler_doors.blood`). Its test runs by itself: `./gpu-tests.exe ../ref/bbgpuref.dll upscaler` |
| `gpu/fsr4*.blood` | whole files moved: `vk_fsr4.cpp`, `vk_fsr4vk.cpp`, `fsr4vk_post.cpp`, `vk_fsr411_native.cpp`, `vk_fsr412_driver.cpp`, `fsr411/fsr411.cpp` and `old/gpu/fsr411_dx12/`. v07 is C functions of `third_party/fsr-vulkan`; AMD's DLLs and fsr4vk's are called directly, too. v07 and fsr4vk are tested with the real files (`BB_FSR4_DIR`, `BB_FSR4VK_DIR`). What needs an AMD card has only ever run on stand-ins for AMD's DLLs, but with real memory and fences shared between Vulkan and DirectX 12: 4.1.1 on DirectX 12, 4.1.2 on both, the replay. See `gpu_tests/fsr4/make.sh` |
| `gpu/dlss.blood`, `gpu/frame_gen.blood`, `gpu/frame_gen_make.blood`, `gpu/fg401*.blood` | whole files moved: `vk_dlss.cpp`, `vk_frame_generation.cpp`, and `fg401_dx12/` with AMD's ML-FG on DirectX 12. Foreign code stays what it is: FSR 3.1's library (C functions), `bbport_dlss.dll` (`gpu/dlss_bridge`, built apart, never part of this program) and AMD's DLLs, both loaded when they are there. Only FSR 3.1 can really run on the PC this was written on; the others were tested with DLLs that are made up: `gpu_tests/frame_gen.sh` |
| `gpu/buffers.blood`, `gpu/arena.blood`, `gpu/dirty.blood`, `gpu/ranges.blood`, `gpu/copies.blood`, `gpu/faults.blood` | whole files moved: `buffer_cache/`: `buffer_cache.cpp`, `fault_manager.cpp`, and what C++ had in the headers `memory_tracker.h`, `region_manager.h`, `range_set.h`. `gpu/buffers_outside.blood` has the calls that the test replaces |
| `gpu/rast_state.blood`, `gpu/rast_pipe.blood`, `gpu/rast_memory.blood`, `gpu/rast_clears.blood`, `gpu/indirect_guard.blood` | whole file moved: `vk_indirect_guard.cpp`. From `vk_rasterizer.cpp` (piece 22b): the dynamic state of a draw, the draw pipe's packets, drains and pending writes, submissions, fills and copies, faults and mapped memory, clears, resolves and copies by themselves, markers. Not seen in the scripted game, only tested or read: resolves, copies between depth buffers, fills by the GPU, GDS. `BB_PIPE_VERIFY=1` checks the registers of the packets in the game |
| `gpu/rasterizer.blood`, `gpu/rasterizer_bind.blood`, `gpu/rasterizer_targets.blood`, `gpu/rasterizer_says.blood` | `vk_rasterizer.cpp` (piece 22a), so nothing of that file is linked any more: draws and dispatches, their targets, buffers, textures, samplers, vertex inputs and passes. They call the scheduler, runtime, caches, pipelines and upscaler in Blood directly. The test runs the C++ class around Blood's functions, from `bbglue.dll` |
| `gpu/shaders.blood` | the SPIR-V of the emulator's own shaders (`host_shaders/`), made by `tools/shaders.py`; `--check` says whether it is current |
| `gpu/guarded.blood` | reads and walks of the game's tables that may be gone: a fault on any thread ends the read, not the game |
| `gpu/counters.blood` | what the threads count for `BB_FRAME_STATS` |
| `gpu_tests/` | Blood and C++ on the same input in one process, compared and timed |
| `tools/layout.py`, `tools/cut.py` | where the fields of a C++ class are, for the tests; leave functions out of a C++ file (`shader/ref`) |

The game runs with all of this: PASS in `game.sh`, the picture right, 108 FPS, worst frame 96 ms. That it is no slower
than before is all this says: the same script gave 87 FPS for the C++, and other programs were running each time.

## How it is tested

`gpu_tests` runs a piece in Blood and in the original's C++ on the same input, in one process, and compares. Three DLLs:

- `out/bin/bbhost.dll`: the libraries, as in the game.
- `out/ref/bbgpuref.dll`: the unchanged C++ with the tests' doors into it (`gpu_tests/ref/`).
- `out/ref/bbglue.dll`: the C++ classes with their functions in Blood (`gpu_tests/glue/`), for the pieces that drive both
  sides with the same C++: image, motion, runtime, rasterizer. `BLOOD(result, gpu_x, (parameters))` there declares a
  function that Blood gives by this name; the lists are in `gpu_tests/ports.blood` and `ports/`.

A piece whose neighbours a test makes up has a *door*: the address of a table of functions, or of one function, in its
block of variables (`VO_WORLD`, `UP_PLACES`, `WINDOW_DOORS`, `PROMPTS_MAPPED`, `GNM_DOORS`). In the game it is 0 and Blood
calls Blood; `gpu_tests` puts its own there. The tables' types are in `gpu_tests/ref`.

- *Pure functions*: every input if there are few, else random ones. Time what runs more than 1,000 times a frame.
- *What needs a device*: record with both sides, read back, compare the bytes, with the validation layer on.
- *What has a state* (caches, trackers): the same random series of calls on both, and after each the answers and the
  state must agree.
- *The game*: `game.sh`, PASS and the picture right. Its FPS vary by 20 percent with what else the PC does, so it
  shows only large losses; judge speed by `gpu_tests`. "ended before the title" with a `run.log` that lacks
  "Loader: written in Blood" means that the PC was too busy, not that the piece is broken: run it again.

Run each piece in a process of its own; `gpu_tests/main.blood` has three lines per piece.

    # after the exports of PORTING.md; $BB is a checkout where `host/build.sh refs` has run
    for what in "" gpuref glue; do $MAIN/.local/toolchain/sh.sh "BB_BUILT=$BB bash host/quick.sh $what"; done
    blood build gpu_tests.main -o out/bin/gpu-tests.exe --release --lto thin
    (cd out/bin && ./gpu-tests.exe ../ref/bbgpuref.dll x)

`quick.sh` compiles again what is older than itself or than anything of ours it includes (`tools/old.py`). A C++ file of
the tests that needs the original's flags for a certain file says `// FLAGS OF path`.

The objects that the tests' C++ shares with Blood keep C++'s layout: write the classes into `gpu/layouts/x.txt` and run
`python tools/layout.py gpu/layouts/x.txt` for `gpu/layout_x.blood`. A C++ exception must not cross Blood.

## Vulkan

**Calling.** Vulkan's functions are in a table at a fixed address (`vk.TABLE`), and `vk.cmd_draw(cb, ...)` is one load and
one indirect call, as Vulkan-Hpp does it. Device functions come from `vkGetDeviceProcAddr`, past the loader. Optional ones
are asked for with `vk.has(vk.AT_...)`. The table is filled when `gpu/device_open.blood` has made the device.

**Structures** are Blood structures with C's layout, defaults filled in, `s_type` too. A C check of every size, offset and
constant against the real header (`gen.py --check`) passes. A thread keeps a `vk.Scratch` for them: `put` copies one in and
returns its address, `reset` forgets all, nothing is allocated. A missing structure: add its name to the list in `gen.py`,
run it, commit the result.

**VMA** is a library; Blood calls 13 of its functions, which `bbhost.dll` exports (`vk/vma.blood`).

**Errors.** `vk.check(result, "what")` ends the game with the result's name. What the original handles itself
(out of memory, device lost, swapchain out of date) is compared by hand.

**Cost**, on this PC (RTX 3070):

| | |
|---|---|
| calls in a frame, in the clinic | 5,087, of 72 different functions; about 680 draws and 92 dispatches |
| the most frequent | vkCmdBindPipeline 774, PushConstants 769, SetVertexInputEXT 679, BindVertexBuffers 669, Draw 341, DrawIndexed 337, SetDepthBounds 270, PipelineBarrier2 202, SetScissorWithCount 170, BeginRendering 140, CopyBuffer 111 |
| a call from Blood, without the driver's work | 1.3 ns, so 7 µs a frame |
| vkCmdPushConstants | 7.7 ns |
| vkCmdPipelineBarrier2 with its two structures | 247 ns, nearly all of it the driver |

## Hot paths

Measured with counters in a scripted game, per frame:

| | times a frame |
|---|---|
| register packets (command thread, scanner, 8 workers) | 19,400 |
| packets on the command thread | 11,300 |
| surface format lookups | 930 |
| `ObtainBuffer` | 760 |
| `GetProgram` | 760 |
| `FindTexture` | 290 |
| page faults of the game's writes | 17 |
| tiling and detiling | 2, on the GPU: the CPU only works out sizes |

The packet reader was the test: 280 draws with 26 packets each, random contents. **Blood 15.1 ns a packet, C++ 14.9 ns**
(second run 15.8 and 15.6), with 2,000 random command buffers giving equal registers, dirty bits and checksums. The detiler
is a compute shader and not a hot path of the CPU.

What it takes: `guest.r32`/`w32` on addresses, `@inline` for small functions, `@overflow(wrap)` on the function, no `Vec`,
`str` or closure in the loop. Between C++ and Blood nothing is inlined: a crossing costs about 2 ns, so cross per draw or
per packet, not per register. Move a loop together with what it calls.

## Not ported

*Never built*: `common/assert.cpp`, `common/logging/log.cpp` (`shim/` has its own), `common/ntapi`, `discord_rpc_handler`,
`key_manager`, `memory_patcher`, `stb`, `aes.h`, `sha1.h`, `video_core/renderdoc.cpp` (stubs in `bbgpu.cpp`).

*Built, never called*: `common/native_clock`, `common/rdtsc`, `uint128.h`; in `io_file` everything but open, read, write,
size and close; in `equeue` the timers, user events and `kevent` (the game imports create, delete and wait; gnm and video
out add their own events); vblank events, `GetVblankStatus`, `ColorSettings`, `WaitVblank` in `video_out`.

*Not importable by this game*: 204 of gnmdriver's 254 functions, 22 of video out's 30, 14 of equeue's 17, 11 of the
player's 27. The import table is fixed, so these are dead whatever the player does.

*Ported, but not seen in the scripted game, which only walks and fights in the clinic*:

- memory pressure: `BufferCache::ReleaseChunk`, `ReleaseIdleChunks`, `PutBackReleased`, `KeepFaultedRange`,
  `TextureCache::ReclaimMemory`, `DownloadImageMemory`, `UnmapMemory`, `Image::RetryAllocation`, `Scheduler::RetireChunk`
- multisampled copies: `BlitHelper` nearly whole, `Runtime::ResolveImage`, `CopyDepthStencil`, `Rasterizer::Resolve`
- shaders that read memory by address: `FaultManager`, `SynchronizeDmaBuffers`, `GetBdaPageTableBuffer`
- losing the device, resizing the window, HDR, checkpoints, the GPU profiler, screenshots, frame capture

## How these numbers were made

`bbgpu` built with clang's coverage, one `game.sh` of 40 s from the usual save: its counters against the count of
`Presenter::Present`; Vulkan's calls by counting functions put into Vulkan-Hpp's table.
