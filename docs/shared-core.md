# Shared switching core

The portable C++17 core is used by the Windows/Linux desktop app and standalone
Linux CLI. The original Win32 tray/dialog frontend and its Visual Studio project
are retired. Substantial Codex AI assistance was used for implementation and tests.

## Data flow

The Qt desktop dispatches saved profile/action IDs, resolves each monitor's current
connection, then sends its command through the selected platform transport. Grouped
actions retain per-monitor results and retry only failed members.

- Windows AMD connections use `AdlTransport` and the installed AMD driver.
- Native Windows connections use a bounded child process. Standard switching uses
  Windows DDC/CI. Compatible NVIDIA and Intel connections can send the LG alternate command.
- Linux uses the installed ddcutil through `DdcutilTransport` and bounded processes.
- The CLI uses the portable command/cycle helpers and the Linux transport directly.

`core/input_switcher.*` owns input definitions, commands, results and the
`InputTransport` interface, with no OS or UI headers. A transport is bound to one
selected target; adapter/display indices and Linux display/bus selectors are not
interchanged. Commands keep full unsigned values until validation. LG alternate
`0xF4` commands retain their custom source; standard `0x60` writes use source `0x51`.
The standard Windows DDC/CI API has no custom source address. The NVIDIA and
Intel driver backends use the configured source address for LG alternate switching.
The [Intel IGCL adapter](../platform/windows/intel_igcl.cpp) checks the display
against the active Windows configuration before writing. See the
[Intel hardware test](desktop-ui.md#intel-igcl-hardware-test) for the privilege boundary.

The [AMD input test](../desktop/amd_input_test.cpp) checks the live LG identity and AMD connection before each write.
The two AMD methods send the same command for each destination. Only the DDC2 test sets
[ADL_DDC_OPTION_SWITCHDDC2](https://gpuopen-librariesandsdks.github.io/adl/group__define__misc.html).
The Windows method requires one matching EDID on an AMD output. It uses standard VCP 0x60.
The test never selects a raw I²C bus or retries a write.

The [test sequence](../desktop/amd_input_trace.cpp) uses a separate process for each operation.
Each read has a three-second timeout. A write has a 15-second timeout.
The native Windows probe finds the monitor again before each read.
Each sample has independent reads for input (VCP 0x60) and brightness (VCP 0x10).
A brightness timeout cannot remove an input reading.
A read-only test takes one sample. A switch test takes a sample before the write and another when the write process exits.
The final sample starts at least three seconds after that process exits. The ADL write includes a 700 ms delay.
The report gives the process times relative to the start of each test. These times do not measure the physical switch.

The [test report](desktop-ui.md#amd-input-switching-test) includes the requested command and the driver result.
If the app cannot safely select a display, the report records where selection stopped and why.
Windows writes also record the display number selected for the write when available.
The packet describes the request to ADL. The app cannot detect the bytes on the cable.
The connector describes the GPU output. The tester reports the visible input.
The app excludes monitor names and local identity hashes from the exported test results.

Results distinguish invalid arguments, backend failure and command sent without
physical readback verification. `OrderInputs` retains configured enabled labels,
then appends remaining enabled inputs alphabetically. `CycleInputs` commits the
next position only after an accepted send.

## Configuration and OS services

`desktop/profiles.*` owns versioned workspace persistence, validation, monitor
identity resolution and profile history. Saves remain atomic and preserve
unreadable/newer files. `desktop/legacy_config.*` is a read-only importer for old
Windows config.json and pre-profile Qt settings; the desktop no longer depends
on the retired frontend or its JSON library/writers.

`desktop/windows_hotkeys.*` parses native Windows shortcuts independently of the
Windows SDK. Platform startup helpers remain separate from monitor transports.
The Qt window, tray and native shortcuts share the same saved action dispatch.

## Build and verification

CMake builds the portable core and hardware-free regressions. Enable
`LG_BUILD_DESKTOP=ON` for the Qt app; Linux also builds the standalone CLI. Windows
uses CMake with the Visual Studio toolchain, without a separate solution file.
The Linux qmake application, smoke-test and KDE probe entry points are also built
in CI. See [desktop builds](desktop-ui.md#build).

Regressions cover strict command parsing and wire packets, cycle/history state,
AMD transport guards and fake driver failures, native Windows routing, shortcut
parsing, read-only settings migration, workspace preservation, grouped switching,
diagnostic privacy and update verification. Tests use synthetic displays, fake
drivers/processes and simulated network replies. Hardware support still requires
feedback from owners of the affected monitor, GPU and connection.
