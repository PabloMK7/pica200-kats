# Contributing to PICA200 KATs

How the tool works inside, and how to add or change tests. [README.md](README.md) explains how to use it and what the results mean.

- [Layout](#layout)
- [Maintenance scripts](#maintenance-scripts)
- [Adding a test](#adding-a-test)
- [Rules for writing tests](#rules-for-writing-tests)
- [Expected statuses](#expected-statuses)
- [Hangs and corruption](#hangs-and-corruption)
- [Options for investigating](#options-for-investigating)
- [Timing](#timing)
- [Stress mode](#stress-mode)
- [Interface and output files](#interface-and-output-files)

## Layout

The program is in `source/`. It does not use citro3d. Every command list is built raw, with libctru's `GPUCMD_*` and `shaderProgramConfigure`.

The main files are in `source/` itself:

| File | Holds |
| --- | --- |
| `kat.h` | The functions and types the tests use |
| `main.c` | The run loop |
| `menu.c` | The menu, the configuration screen and the tree of tests |
| `config.c` | The options and their descriptions |
| `runview.c` | The screens of a run |
| `results.c` | The browser of runs |
| `runs.c` | The files of the saved runs, and the choice of the reference |
| `answers.c` | What results are compared with, the answers or an earlier run |
| `expect.c` | The expected statuses |
| `recover.c` | The canary and the list of tests to skip |
| `stress.c` | The stress mode |
| `net.c` | The network server |

`source/tests/` has the tests:

| File | Holds |
| --- | --- |
| `tests.c` | The list of tests, made from the tables |
| `t_<area>.c` | The tests of one area, registered by `kat_register_<area>` |

`source/utils/` has what the tests and the main files are built on:

| File | Holds |
| --- | --- |
| `gpu.c` | The baseline state written before every test, targets with guards, the pass-through program, vertices, draws, submission and readback |
| `texture.c` | Texture memory and shape textures |
| `lut.c` | LUT curves |
| `pixel.c` | Buffer decoding and the comparison with tolerance |
| `vsasm.c` | A small shader assembler, for the programs the tests build at run time |
| `ui.c` | Drawing by the CPU |
| `io.c` | Writing to the SD card |
| `index.c` | The index of a run |
| `dump.h` | The format of the `.bin` files |

`source/shaders/` has the shader programs assembled in the build, `*.pica`, and the lists that join a vertex and a geometry one, `*.shlist`.

The files in `romfs/` are built into the 3dsx. A copy next to the 3dsx takes precedence.

- `romfs/answers.bin` has the known answers. Every answer comes from the console, and a test that times out there has none.
- `romfs/expect.tsv` has the [expected status](#expected-statuses) of each test on each platform.

`tests.tsv`, `values.tsv`, `inputs.tsv` and `coverage.tsv` describe the tests. See [The tables](#the-tables).

## Maintenance scripts

The README explains `report.py`, `analyse.py` and `remote.py`.

**`pack-answers.py DUMP`** writes `romfs/answers.bin` from a console run. To take every answer from that run, use `--keep /dev/null`. By default, it
starts from the current answers:

- A test that already has an answer keeps it, and the ones that differ are listed. `--replace PREFIX` takes the new answer.
- An answer whose test is not in the run stays, unless `--drop-missing` is used.
- `--drop PREFIX` leaves those tests without an answer.
- `--exact` makes `--replace` and `--drop` take whole ids. As a prefix, `tex.cube.shadow` also matches `tex.cube.shadow_linear`.
- `--first` is needed for a run with `repeat`, as the script stops if a test has more than one result. With `--first` the script takes the first one and does not check that the
  others are equal, which `report.py` shows.

Results with the status `TIME`, `SKIP`, `UB` or `CRASH` and canary images are never answers. The script stops if a test
wrote outside its buffers (`GUARD`), unless `--drop` names it.

**`expect.py`** handles the expected statuses. It judges each run again with the current answers, so runs made before new answers are still valid.

- `update PLATFORM DUMP ...` writes the lines of a platform from its runs.
- `check PLATFORM DUMP` tells if a run is as expected. Use `--no-canary` for a run with `canary=0`.
- `show [PLATFORM]` lists the lines.

**`coverage.py`** tells which registers and values the tests cover. Without options, it checks `coverage.tsv` and the descriptions and classes in `tests.tsv`.
It reads the names from the libctru headers in `/opt/devkitpro`.

- `--regs` and `--values` list what is covered, and `--untested` the libctru registers and enumerators that are not.
- `--reserved` lists the values that fit in a field but are not documented, and which of them no test uses.
- `--test PATTERN` and `--reg NAME` search by test and by register.
- `--fails PLATFORM` lists the expected fails of a platform, `spec` first.

**`tables.py OUT.h`** checks the tables and writes them as C for the program. The Makefile runs it.

## Adding a test

1. Register it with `kat_add(id, fn, param)` in the register function of its area.
2. Add its row to `tests.tsv`, in the same place as in the registration.
3. Add the registers it tests to `coverage.tsv`, and check the tables with `coverage.py`.
4. Build, run it on a console, and add its answer with `pack-answers.py`. Until then its result is `NOANS`.
5. Build again to include the answer, run it on every platform, and update the [expected statuses](#expected-statuses).

A new area also needs its register function declared in `source/kat.h` and called in `kat_register_all`, in `source/tests/tests.c`.

If the registration and `tests.tsv` do not have the same tests in the same order, the program stops at the start and names the first one that differs.

### Ids

Ids are paths with dots, and each dot starts a group. Similar tests share a group, and the tests of a group are registered together.
An id has up to 63 characters, which are letters, digits, `_` and the dots.

Answers are found by id. When a test is renamed or removed, add a line to `renames.tsv` with the old id, a tab and the new id, which is empty for a
removed test. Create the file if it does not exist. The scripts read every run through it, so older runs can still be compared. Never use an old id again.

### The tables

The tables have one tab between columns, and a line that starts with `#` is a comment, with its text in the last column. Every line needs the same number of columns, because GitHub only shows such files as tables. A mistake in `tests.tsv`, `values.tsv` or `inputs.tsv` stops the build and shows its line.
The build does not read `coverage.tsv`, which `coverage.py` checks.

`tests.tsv` has a row per test:

| Column | Holds |
| --- | --- |
| id | The id given to `kat_add` |
| class | `spec`, `quirk` or `illdef` |
| tolerance | `channel/pixels`. Up to `pixels` pixels may have a channel that differs by more than `channel` |
| flags | `ub`, `reset_after` and `crash_emu`, separated by commas, or `-` for none |
| description | What the test draws, in up to 95 characters. It is unique, without colons, semicolons, em dashes or a final period |

The **flags** are:

- `ub` marks [undefined behaviour](#undefined-behaviour), which is not judged.
- `reset_after` resets the GPU after the test, for the ones whose corruption affects later tests.
- `crash_emu` marks a test that crashes the emulator. On Azahar, the tool does not run it and records `CRASH`. On the console, it runs as any other.

`values.tsv` has the `vs.*` tests that are shown as numbers, with their inputs, the scale and offset of their values, and the operands they read. The inputs are in
`inputs.tsv`, a row per case.

`coverage.tsv` has the registers each test covers. The program does not use it. Each row has a pattern of ids, a tab, and registers separated by spaces:

```
<pattern><tab><register>[.<field>][=<value>[|<value>...]] ...
```

- In `<pattern>`, `*` matches any characters and `{a,b}` gives alternatives. A test gets the registers of every row that matches it.
- `<register>` is the `GPUREG_*` name in libctru. Those without a name are written as `GPUREG_0058`. `GPUREG_TEXUNIT3_PROCTEX4` and
  `GPUREG_TEXUNIT3_PROCTEX5` mean 0x0AC and 0x0AD, although libctru gives them other values.
- `<field>` is a lower case name for a part of the register, the same in every row.
- `<value>` is a `GPU_*` enumerator of libctru if there is one. Otherwise it is a number or a word, such as a shader opcode. `|` separates the values a test uses.

Leave out the registers that are only written to set the test up. Every test must match a row, and every row must match a test.

### Classes

The README explains what each class means. The class is that of the setup, not of the result:

- A test that Azahar fails is not a `quirk` for that reason, and neither is a surprising result of a valid setup.
- A setup that looks valid but that the hardware cannot do is a `quirk`, such as two input registers in one instruction.
- A test that uses what an earlier draw left is `illdef`, even if it writes that state itself first. If the state comes from the same draw, it is a `quirk`.
- A test that hangs or corrupts the GPU is `illdef`.

A `ub` test is always `illdef`, but an `illdef` test is only `ub` if its result varies.

### Undefined behaviour

A test is `ub` when its own draws do not determine its result, because it reads state that an earlier test left or depends on timing. It runs and its images are saved,
but it is not judged and has no answer. Its status is `UB`.

Everything else is judged, however odd it is. This includes a test that sets the state it reads at the start of its own draw, and one that depends on what
its own earlier draws left in a cache.

### Writing the function

Before calling `fn`, the program sets up:

- the baseline state, with everything off, blending as a plain copy, and combiner stage 0 passing the primary colour
- a 32x32 RGBA8 target filled with `KAT_CLEAR` (the same grey as the user interface), and no depth buffer
- the pass-through program and its six float4 attributes

`fn` changes what it tests and draws. The program submits the last command list and reads the target back. `reg` and `regm` write a register, whole or with a byte mask.
These functions do the rest, and `source/kat.h` describes their parameters:

| Function | What it does |
| --- | --- |
| **Target** | |
| `kat_target` | Sets the formats, the size (up to 64x64) and the initial contents of the target, and a viewport that covers it |
| **Drawing** | |
| `kat_quad`, `kat_quad4` | Draw a quad with one colour, or with a colour per corner |
| `kat_quad_uv`, `kat_draw_tc` | Fill in the texture coordinates of a quad, and draw a white quad with them |
| `kat_vtx_alloc` | Allocates vertices in the standard layout, `kat_vtx` |
| `kat_raw_alloc` | Allocates memory for indices, or for vertices in another layout |
| `kat_draw_arrays`, `kat_draw_elements` | Draw the allocated vertices, in order or through indices |
| **Shaders** | |
| `kat_program` | Selects one of the built-in programs, `PROG_*` |
| `kat_vs_upload`, `kat_gs_upload` | Upload the code of a vertex or geometry shader made with `source/utils/vsasm.h`. The geometry one needs a `PROG_GS_*` program |
| `kat_uniform_*`, `kat_gs_uniform_*` | Set the uniforms of the vertex or geometry shader |
| **Textures and LUTs** | |
| `kat_tex_alloc` | Allocates a texture |
| `kat_tex_shapes`, `kat_tex_pattern` | Fill a texture with a shape in each 8x8 tile, or with the texels a function returns |
| `kat_tex_bind`, `kat_tex_bind_cube` | Set a texture, or the six faces of a cube map, in a texture unit |
| `kat_tex_units` | Enables the texture units and clears the texture cache |
| `kat_lut_curve` | Makes the contents of a LUT from a seed, as the sum of two simple curves |
| **Combiners** | |
| `kat_tev` | Sets every register of a combiner stage |
| `kat_tev_replace` | Makes stage 0 output one source unchanged |
| **Command lists** | |
| `gpu_submit` | Submits the command list, waits for the GPU and starts another list |
| `kat_cmdbuf_jump` | Continues the command list in another place of the command buffer |

`fn` can also set these fields of its context `c`:

| Field | What it does |
| --- | --- |
| `read_depth` | Saves the depth buffer as a second image when it is `true` |
| `tol_depth` | Sets the tolerance of the depth image, which is 0 by default. The one in `tests.tsv` is for the colour |
| `submit_flags` | Adds GX flags to the next submit only |

Row 0 of the memory is the top of the viewport, where y is +1 in clip space. `analyse.py` shows it at the top.

**The input of a test depends on the test alone.** Adding, removing or reordering tests must not change any answer. Write random seeds as constants, in the
test, in its table of cases or in the parameter with `KAT_P(case, seed)`, which `KAT_V` and `KAT_SEED` read back. Never compute a seed from the parameter, the case or an index.

## Rules for writing tests

These were found on a New 3DS.

- **Shader outputs.** A vertex shader must write every component of every register in `VSH_OUTMAP_MASK` for every vertex, or the GPU hangs. The
  `vs.output.unwritten.*` tests do this on purpose.
- **Output writes.** Write each output component once. A write to a register that is already complete is dropped, and writing a whole register
  twice hangs the next draw (`vs.output.*`). If an output changes, build it in a temporary register.
- **Positions.** A NaN in y or w hangs the GPU, and in x it covers the window (`raster.position_values.*`). Data read as a position must not have any.
  Infinities and values too large for f24 drop the triangle, and denormals are 0.
- **Viewport.** The hardware does not clip to the framebuffer and writes past its end. A test whose viewport goes past the target, by its size or its
  position, needs a scissor inside the target.
- **Vertex loaders.** The stride must be the size of the components, rounded up to 4 at most. Fill a larger gap with the padding codes 0xC to 0xF, or the
  loader reads wrong vertices (`vinput.gap.*`). The loader can change between draws.
- **Early depth.** `EARLYDEPTH_CLEAR` only works if `EARLYDEPTH_TEST1` is set when it is written, as `ed_clear` in `source/tests/t_raster.c` does. The program
  ends every list with a clear, so a test that leaves `EARLYDEPTH_TEST1` set passes its early depth data to the next one.
- **Primitive restart.** `kat_draw_arrays` and `kat_draw_elements` write `RESTART_PRIMITIVE` before every draw, and `kat_draw_arrays_continue` does not.
- **Shader source fields.** A 5-bit source field cannot take a uniform, and `source/utils/vsasm.c` stops if it gets one. Use the 7-bit field. The 5-bit ones are src2 of most
  arithmetic operations and of CMP, and src1 and src3 of MAD.
- **Registers nobody restores.** citro3d and libctru never write some registers, such as flat shading (0x058), so a value left there breaks what the
  next program draws. `gpu_leave` in `source/utils/gpu.c` puts them back to 0 when the tool exits or opens the HOME Menu. If a test changes another one, add it there.

## Expected statuses

`romfs/expect.tsv` has a row with a test, a platform and the statuses its result may have there. They are `pass`, `fail`, `noans`, `guard`, `shape`, `time`,
`skip`, `ub` and `crash`. `+corr` is added when the canary drawn after the test is wrong. `|` separates alternatives, as in `pass+corr|time`.

A test without a row expects the first of these that applies:

1. `ub` if it is undefined behaviour.
2. `crash` on Azahar if it has the `crash_emu` flag.
3. `noans` on Azahar if it has no answer.
4. `pass`.

The platforms are `console`, `software`, `opengl` and `vulkan`. The tool detects its own. The rows of Azahar are for the most accurate settings of each renderer:

- `software` has the shader JIT off.
- `opengl` and `vulkan` have hardware shaders with accurate multiplication.
- `vulkan` uses the SPIR-V shader generator, with **Fast precision** (`shaders_fast_precision`) off. Azahar has it on by default.

When a change in Azahar gives a test another status, runs fail until its row is updated:

1. Run the tests on that platform.
2. Run `expect.py update PLATFORM RUN.bin`. For a result that varies between runs, `--add` keeps the statuses it already had.

New console answers change the statuses of Azahar too. After adding them, run `expect.py check` on the last run of each platform.

In `pica200-kats.txt`, each unexpected result has a line `UNEXP <id> got <status> expected <list>`, and the `END` line has the platform, the number of unexpected
results and `result=ok` or `result=failed`. A run that was stopped is a failed one. With `canary=0`, and for the tests followed by a reset, a status is accepted with or without `+corr`.

## Hangs and corruption

Some tests hang the GPU or leave it corrupted. The tool detects both, resets the GPU and goes on:

- **Hangs.** If the GPU does not finish within `timeout_ms`, the test ends with the status `TIME` and no images.
- **Corruption.** After every test, the tool draws the canary and compares it with the first one of the run. If it differs, the test gets `CORR`, a
  `canary@<id>` image is saved, and `pica200-kats.txt` has a `CORRUPT` line.

The reset calls `ResetGpuCore` of GSP and sets `START_DRAW_FUNC0` again in the next command list. Without the second step, the GPU stays hung. The screens turn
off during a reset, and the tool waits 8 frames before turning them on.

The run stops if the canary is still wrong after a reset. With `reset_on_timeout=0`, it stops at the first problem.

The memory of the textures is cleared before each test, with a margin of 4 KiB, so that a test does not read what an earlier one left next to its own.

## Options for investigating

These are for finding out why a result changes. The README has the common options, and **Configure** describes them all.

| Option | What it does |
| --- | --- |
| `order=normal` | Runs the `spec` tests, then the `quirk` ones and then the `illdef` ones, each class in the order of `tests.tsv`. This is the default |
| `order=alternate` | As `normal`, but backwards in every second repetition. With `repeat=2` and `canary=0`, it shows if a test depends on the one before |
| `order=shuffle` | Runs the whole list in another order in each repetition. With `repeat` and `canary=0`, it puts each test after many different ones |
| `order=random` | Picks each test at random from the whole list, so in a repetition some run several times and others do not run |
| `sequence=<ids>` | Takes whole ids, and runs exactly these tests in this order, instead of the selected ones. A test can appear several times |
| `between=<prefixes>` | Runs these tests before each selected one, `between_n` times. Leave them out of the selection, as the selected ones are not run in between |
| `reset=<prefixes>` | Resets the GPU after these tests |
| `capture=1` | Draws nothing, and writes the command lists and the memory of each test to `pica200-kats.cap`. Use it with `canary=0`. The format is in `capture_submit` in `source/utils/gpu.c` |
| `n3ds_speedup=1` | Runs a New 3DS at 804 MHz with the L2 cache. The GPU is the same, so a result that changes depends on timing |
| `vram=0` | Uses FCRAM instead of VRAM. The CPU cannot write to VRAM, so with `vram=1` the tool works in FCRAM and copies to VRAM and back in each submit |

`seed` decides the orders of `shuffle` and `random`. The lines of `pica200-kats.txt` are in the order the tests ran.

## Timing

The times are only informative, and no test checks them. For each test, the tool records how long it took to build the command lists, and how long the GPU took from
the submit to its interrupt. Both are in ticks of the console. In Azahar, they are also in nanoseconds of the PC.

Without `simulate_3ds_gpu_timings`, Azahar gives every submit the same GPU time. The times of the PC depend on what else it is doing, so compare them only
within a run.

## Stress mode

Each combination draws a random destination and then 1 to 4 quads, with random choices for these features:

- a generated vertex shader, with its operations, flow control and output registers
- the vertex layout, with formats, order, one or two loaders and padding
- up to three textures, procedural texture and lighting
- 1 to 6 combiner stages with buffer updates, and fog
- blending or a logic operation, the colour mask, and the depth, stencil and alpha tests
- the colour and depth formats

A combination depends only on `seed` and on its number, so `only=K` draws combination K alone.

It is drawn once in its batch and again after the rest of the batch and some frames. The options `batch` (up to 32) and `frames` set how many. The first draw includes compiling its shaders and pipelines, and the second does not.
Both images are saved, as `stress.<k>` and `stress.<k>.r`. The tolerance is computed from the features it uses.

The canary is drawn once per batch, so a `CORRUPT` line names the whole batch. Use `only` to find the combination.

### What stress avoids

Combinations stay where the renderers of Azahar and the console agree, so that a difference is a new one. The start of `source/stress.c` lists the limits. The
generator also follows these rules, for what the console does differently:

- It writes 16 registers before every indexed draw (`vinput.mix.*`).
- Attributes are widened to a multiple of 4 bytes, and their fourth component reads as the default (`vinput.loader.*`).
- A loader never starts with padding (`vinput.loader.*`).
- Each texture unit has its own memory (`tex.mix4.corrupt.*`).
- When the colour operation is DOT3_RGBA, the same is set for the alpha one (`tev.dot3.*`).
- In a later stage with three operands, slot 1 is previous if the three slots would select sources below 8 (`tev.slot3.*`).

### Finding the cause of a failure

Draw the combination alone with `only=K`, and remove parts of it. This does not change anything else in what it draws.

- `stages=N` keeps the first N combiner stages.
- `disable=` takes any of these letters:

| Letter | Change |
| --- | --- |
| `f` | No fog |
| `b` | No blending or logic operation |
| `d` | No depth, stencil or alpha test |
| `l` | One loader |
| `p` | No padding |
| `s` | Float positions |
| `i` | Indexed quads as lists |
| `q` | Only the first quad |
| `x` | Combiner scale 1 |
| `E` | Blend equations set to add |
| `C`, `A` | Colour or alpha blend factors set to one and zero |
| `S`, `Z` | Only the source or the destination colour factor |

`variants=V1,V2,...` draws several versions of each combination in one run. A variant has these parts, in this order and all optional:

1. The number of combiner stages to keep.
2. `r<hex>` to make the last stage a replace of that source, or `o<1-3>` to make it a replace of that operand.
3. The letters of `disable`.

`only` takes several combinations separated by commas. `only=K@N` gives the number of stages for the variants that do not have one. `only2` to `only4`, with `variants2` to `variants4`, add more sets to the same run.

## Interface and output files

The CPU draws the interface, and only between tests, so the GPU does nothing but the tests.

`KAT_VERSION` in `source/kat.h` is the version on the top screen, in `pica200-kats.txt` and in the page of `report.py`. Change it for each release.

The interface, `report.py` and the README use the same words and colours for the results. Change them together. The legend of `report.py` is in `NOTES`, `STATUS_NOTES`,
`CLASS_NOTES` and `NUMBER_NOTES`.

Vertex shader tests write their values as colours. Each cell of 4x4 pixels holds one pair of values, so its pixels should all be equal. If they are not, the interface and
the report show the value of the pixel that is farthest from the answer, so that an error in a single pixel is visible.

The end of `pica200-kats.txt` has two lines with counts. `SUMMARY` counts each test once, by its first unexpected result, or by its first result if all were expected. `END` counts every result.

`pica200-kats.idx` has the place, the id and the status of each result in the `.bin`, so that a run opens without reading it whole. It is written at the end of a
run. If it is missing, it is made when the run opens.

A thread writes the output files (`source/utils/io.c`), so that a slow SD card does not delay the tests. On a New 3DS it runs on another core. The run only waits for the card
before the HOME Menu opens and when 4 MiB are pending. If the console freezes, the last lines may be missing.
