# PICA200 KATs - Nintendo 3DS Homebrew

Known answer tests (KATs) for the PICA200, the GPU of the Nintendo 3DS. This homebrew draws about 1600 small images, where each exercises one
feature of the PICA200, and compares them to the result taken from a real console. It is made for emulator developers to find what an emulator
draws wrong and to notice when a change breaks something.

- [Getting started](#getting-started)
- [Reading the results](#reading-the-results)
- [Using the tool](#using-the-tool)
- [Finding regressions](#finding-regressions)
- [Configuration](#configuration)
- [Stress mode](#stress-mode)
- [Scripts for the PC](#scripts-for-the-pc)
- [Building](#building)
- [Contributing](#contributing)
- [License](#license)

## Getting started

**On a console**, copy `pica200-kats.3dsx` to `/3ds/pica200-kats/` on the SD card and open it from the Homebrew Launcher. The output goes to the
same folder.

> [!WARNING]
> Some tests hang or temporarily corrupt the GPU of a real console on purpose (harmless).
> The tool then resets the GPU and goes on, so the screens turn off and on
> during a run. If the console freezes, power it off and start the tool again.

**On Azahar**, open `pica200-kats.3dsx` like any other application. The tool detects the renderer by itself (needs the newest Azahar version).

Once launched, press **Start** in the menu to start the default test suite. When the run ends, check the `UNEXPECTED` line.
If it is 0, then every test did what was expected on that platform. If it is not, **Results** shows which tests did not.
High level emulators are expected to fail some tests, as some GPU quirks don't make sense to be emulated, for the sake of simplicity and performance.

![The main menu, with the number of tests and the platform on the top screen](images/menu.png)

## Reading the results

A result has three things to look at: whether it was **expected**, its **result type** (`PASS`, `FAIL`...) and the **class** of its test, which tells
how much it matters.

### Images

Each test shows three images side by side (in most cases):

- **Result**: what was drawn in this run.
- **Answer**: the known answer for the test.
- **Difference**: The difference between the previous two. White pixels mark the differences, while blue ones are within the tolerance.

There is a row for each part of the render target: colour, alpha, depth, etc. (depends on the test).

![A blending test in Results, with its result, answer and difference for colour and alpha](images/test-images.png)

As an example, the above test is of class `spec` and its result is an expected `FAIL` (because the tested feature is not implemented yet on Azahar).

An image is replaced by a red cross in the following cases:

- There is no **result** because the test hung the GPU, was skipped or was not run because it crashes the emulator.
- There is no **answer** because the console hangs on the test or its result is undefined behaviour that varies between runs.

#### Vertex shader tests
Vertex shader tests (`vs.*`) do not show images, instead they show the numbers the shader computed. A wrong value is marked red with its expected answer in green, and a value that differs within the tolerance is marked blue. `<=` and `>=` mark the ends of the range the test can hold.

![A vertex shader test in Results, with a wrong value in red and its answer in green](images/test-values.png)

### Test classes

The class describes the setup of the test, and tells how much its result matters to an emulator.

| Class | Colour | Setup | Matters |
| --- | --- | --- | --- |
| `spec` | blue | Well defined, as how applications are expected to use the GPU. | Most |
| `quirk` | orange | Invalid, incomplete or undefined. A setup an application would only use by mistake, but the GPU gives it a result that depends on the setup alone. | Partly |
| `illdef` | purple | Ill-defined. The GPU hangs, corrupts something or uses what an earlier draw left. | Least |

When working on an emulator, `spec` tests should be the priority, then the `quirk` ones. The `illdef` ones may never be worth it.

### Result types

The test result falls within the following categories.

| Result | Meaning |
| --- | --- |
| `PASS` | The result is the expected answer, within the tolerance of the test. |
| `FAIL` | The result differs from the expected answer by more than the tolerance. |
| `TIME` | The test hung the GPU. |
| `UB` | The result depends on earlier draws or varies between runs, so it is not judged (undefined behaviour). |
| `CORR` | Added to another result, as in `PASS+CORR`. The test left the GPU corrupted, and a known draw after it (the canary) came out wrong. |
| `GUARD` | The test wrote outside its buffers. |
| `SHAPE` | The result has a different number of images, size or format than the expected answer. |
| `CRASH` | The test was not run because it crashes the emulator. |
| `SKIP` | The test was not run because it is listed in `pica200-kats.skip`. |
| `NOANS` | There is no expected answer to compare the result with. |

### Expected and unexpected

The tool stores the result type each test is expected to have on each platform: the console, and the software, OpenGL and Vulkan renderers of
Azahar. A result is **unexpected** when it does not match, and has a red square instead of a green one in the results list.

This is not the same as passing or failing:

- A known difference between Azahar and the console is an **expected `FAIL`**. It is still wrong, but it is not a new finding.
- A test that starts to pass after a fix is an **unexpected `PASS`** until its stored result type is updated.
- On the console, which is the reference, some tests are expected to give `TIME`, `UB` or `CORR` instead of `PASS`.

`UNEXPECTED=0` therefore means that nothing changed, not that the emulator is perfect. The number of `FAIL` tells how far it is from the console.

The stored result types are for the default options of the tool and the most accurate settings of each renderer. Other settings, or another graphics
driver, can give unexpected results. On Vulkan, turn off **Fast precision** in Azahar's graphics settings, which is on by default. [Finding regressions](#finding-regressions) explains what to do then.

### Numbers

Tests with both a result and an answer show how much they differ:

| Number | Meaning |
| --- | --- |
| Wrong pixels | The amount of pixels that differ from the answer, taking into account the value tolerance. |
| Count | How many wrong pixels there are. |
| Value tolerance | How much any channel of a pixel may differ without the pixel being wrong. |
| Count tolerance | How many wrong pixels a result may have without the test failing. |
| Max difference | The largest difference of any channel of any pixel, wrong or not. |

The test fails when an image has more wrong pixels than the count tolerance. The value tolerance and the max difference are in the units of the image,
such as 0 to 255 for an 8-bit colour or 0 to 16777215 for a 24-bit depth. Vertex shader tests have them in the units of the numbers shown.

The tool itself only shows the wrong pixels and the max difference. The HTML report shows everything.

## Using the tool

- **Start** begins a run. The top screen shows each test as it runs, and the bottom one lists the results. Hold B to stop.
- **Configure** changes the options, which are saved when you leave. **Tests to run** turns groups or single tests on and off.
- **Results** opens the last run and the saved ones. Once a result is loaded, Y filters the tests by expected, unexpected, class and result type. Left and right go through the draws of a
  test that ran several times. In vertex shader tests, holding X shows the operands instead of the answer.

Test names are paths with dots, and each dot starts a group: `fragop.stencil.op.incr` is in `fragop.stencil.op`, inside `fragop.stencil`, inside `fragop`.

**Saved runs.** The next run overwrites the previous one. Press Y in the main menu or in **Results** to save it, or turn `save_runs` on to always keep all.

**Output files**, next to the 3dsx:

| File | Description |
| --- | --- |
| `pica200-kats.txt` | Summary of the run: a line per test, the unexpected results (`UNEXP`), and the counts of the run (`SUMMARY` and `END`) |
| `pica200-kats.bin` | The rendered images |
| `pica200-kats.idx` | An index of the `.bin` |
| `pica200-kats.<n>.*` | The same files of a previous saved run |
| `pica200-kats.cfg` | The options (`key=value` per line) |
| `pica200-kats.skip` | The tests to skip, one per line. It can be edited manually, or emptied in **Configure** |

If an `answers.bin` or `expect.tsv` file is put next to the 3dsx, it is used instead of the one built into the romfs (which normally holds the console answers).

## Finding regressions

To help determine what a change in an emulator does, the tool allows comparing a run with a previous run, instead of using the built-in console results.

1. Run the tests before the change, and save the run.
2. In **Results**, press SELECT while selecting that run, so that it becomes the reference (pressing SELECT again goes back to the console answers).
3. Apply the change to the emulator and run the tests again.

When using a reference run, the reference results become the answers of the next runs, and failing tests on the reference will have to fail the same way on the new run for them to pass (even if it is wrong on the real console). Other test types such as `UB`, `TIME` or `CORR` are marked as expected if they match. If the reference has a missing answer (because the test was not run, or it hung the GPU) then the corresponding test is marked as `NOANS`.

## Configuration

The **Configure** menu explains every option and value. These are the ones most people may need:

| Option | Default | What it does |
| --- | --- | --- |
| `mode` | `kat` | `kat` runs the tests, `stress` runs the [stress mode](#stress-mode), and `list` writes the list of tests to the log without drawing them |
| `class` | `all` | Runs only the tests of one class: `spec`, `quirk` or `illdef` |
| `reference` | `built-in` | What the results are compared with (`built-in`, `last` or the number of a saved run) |
| `order` | `normal` | `normal`, `alternate`, `shuffle` or `random`. The last two follow the `seed` |
| `repeat` | 1 | How many times the tests run |
| `minutes` | 0 | For how many minutes the tests run, overrides `repeat` |
| `save_runs` | 0 | Automatically keeps every run when set to 1 |
| `vram` | 1 | Puts textures and render targets in VRAM, or in FCRAM with 0 |
| `n3ds_speedup` | 0 | Makes New 3DS consoles run at 804 MHz, to find results that depend on timing |
| `canary` | 1 | Draws a known image after every test to detect a corrupted GPU |
| `reset_on_timeout` | 1 | When set to 1 and a test hangs, the GPU is reset and the run goes on. 0 stops the run |
| `automate` | 0 | 1 starts the run by itself 3 seconds after opening the tool |
| `network` | 0 | 1 lets a PC control the tool with `remote.py` |

The other options are for investigating the GPU, and [CONTRIBUTING.md](CONTRIBUTING.md) explains them.

The `filter` option on the config file can be edited manually, and is a list of rules separated by commas and applied in order. `raster.` turns on the tests that start with it, `-raster.viewport.` turns them off, and
`vs.op.add.general$` is exactly one test. If the first rule turns tests off, all the others start on. **Tests to run** writes this list for you inside the tool.

## Stress mode

`mode=stress` draws random combinations of features instead of the tests, to exercise shader and pipeline generation. There are no answers from the console for
them. Each combination is drawn twice, and `FAIL` means that the second image differs from the first.

`seed` and `count` choose the combinations, and the same seed always gives the same sequence. To compare two renderers, run the same seed and count on both and use
`analyse.py diff`.

## Scripts for the PC

They need Python 3 and nothing else. Run them from this folder. `-h` shows all their options.

| Command | What it does |
| --- | --- |
| `python3 report.py RUN.bin` | Writes `RUN.html`, an HTML report with every result of a run. It is one file with nothing to load, so it is easy to share |
| `python3 report.py RUN.bin --reference OLD.bin` | Same as above, but compared with another run |
| `python3 analyse.py list RUN.bin` | Lists the results of a run with their differences and times |
| `python3 analyse.py diff A.bin B.bin` | Compares two runs. `--png FOLDER` writes the images side by side |
| `python3 analyse.py png RUN.bin FOLDER` | Exports the images to png files |
| `python3 remote.py ADDRESS status` | Tells what the tool is doing on a console with `network=1`. `ADDRESS` is the IP address of the console |
| `python3 remote.py ADDRESS run CFG --out FOLDER` | Runs with the options in the file `CFG` and downloads the results |
| `python3 remote.py ADDRESS update` | Replaces the tool on the console with the one built on the project folder |

> [!NOTE]
> The network server has no password. While `network=1`, anyone in your local network can start runs and replace the files of the tool, the
> program included. Turn it off when you are done.

`expect.py`, `pack-answers.py`, `coverage.py` and `tables.py` are for maintaining the tests, see [CONTRIBUTING.md](CONTRIBUTING.md).

## Building

Install [devkitARM](https://devkitpro.org/wiki/Getting_Started) with the 3DS packages (`3ds-dev`), and Python 3. Then run `make`, which
writes `pica200-kats.3dsx` in this folder.

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) explains how the tool works inside, how to add a test and what is known about hanging the GPU.

## License

This tool was created with AI assistance, for that reason it is published under the [BSD Zero Clause License](LICENSE) (0BSD).
