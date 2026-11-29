# Getting Started with Live Debugging in ODIT

ODIT includes a **Real Live Onyx Debugger** (`debugger.wasm`) that runs your program with `onyx run --debug` and talks to the OVM debug socket. Source is never rewritten, and there is no shadow workspace.

Because your real program runs under the Onyx VM:
- **All control flow executes faithfully**: `for` / `while` loops, `break`, `continue`, `if` / `elseif` / `else`, `switch`, recursion, `defer`, `use`, indirect dispatch (such as `aoc.run()` calling `@aoc.part1` / `@aoc.part2`), `--param` compiler flags, and file I/O.
- **Live runtime state**: Inspect real in-scope local variables and parameters (with change highlighting), real call stack frames, live `stdout` / `stderr`, and OVM disassembly of the paused instruction.

The launch line odit builds is:

```text
onyx run --no-colors --debug --debug-socket /tmp/odit-debug-<pid> [your flags...] <entry.onyx> [-- program args]
```

Odit connects to that Unix socket and speaks the OVM binary protocol (little-endian `u32` messages): breakpoints, continue, step, stack trace, locals, and disassembly. On the entry pause, breakpoints are installed and the program resumes when any are set. With none set, the session stays paused at that location.

---

## Prerequisites

- **Onyx toolchain** (`onyx` on `PATH` or `$ONYX_PATH/bin/onyx`), built with the OVM debugger (`onyx run --debug` must open the socket).

---

## Quick Start (5 Steps)

1. **Open an Onyx file** in the editor (e.g. via `Ctrl+O` Fuzzy File Finder or the File Explorer pane).
2. **Open the Live Debugger plugin**:
   - Press `Ctrl+P` to open the Command Palette.
   - Type `debugger` and select **`Plugin: Open debugger.wasm`**.
   - *(Tip: Drag the Live Debugger title bar to dock it to the Right or Bottom, or release in the center to float it.)*
3. **Set one or more breakpoints** (even across multiple files):
   - **Click the editor gutter** (left of the line numbers), **or**
   - Move the cursor to a line and press **`F9`**, **or**
   - Click the gutter of any line in the Live Debugger's source pane.
   - A red dot appears in both the editor gutter and the Live Debugger. You can also toggle breakpoints dynamically while paused or running.
4. **Configure the Run Command (optional) & Start debugging**:
   - Use the **`Cmd:`** input bar at the top of the Live Debugger to customize compiler flags, entry file, or program arguments—for example, in an Advent of Code project:
     ```text
     onyx run --param 'aoc.day=1' --param 'aoc.part=0' src/day1.onyx
     ```
     Program arguments after `--` are also forwarded to your binary (e.g. `onyx run src/main.onyx -- --verbose`).
   - Press **`Enter`** in the `Cmd:` box, press **`F5`**, or click **`Debug (F5)`** in the toolbar. (Unsaved edits in the active editor buffer are saved automatically before launch.)
   - If you have breakpoints set, execution runs until a breakpoint hits; otherwise it pauses at the VM's entry stop.
5. **Step & inspect live state**:
   - **`F10` / `Over`**: Step Over to the next executed line in the current function.
   - **`F11` / `Into`**: Step Into called Onyx procedures.
   - **`Shift+F11` / `Out`**: Step Out back to the caller frame.
   - **`F5` / `Cont` / `Pause`**: Continue execution to the next breakpoint (or pause a running program).
   - **`Shift+F5` / `Stop`**: Terminate the live debug session.

---

## Live Inspector Tabs

The right half of the Live Debugger panel provides five live tabs:

| Tab | What it shows |
| :--- | :--- |
| **`Locals(N)`** | In-scope parameters and local variables from the OVM `VARS` reply. Values that changed since the previous pause are highlighted; hover for the full `name: type = value` tooltip or click a row to copy the value. |
| **`Stack(N)`** | Call stack from the OVM `TRACE` reply, innermost frame first. Click a frame to jump the debugger source view and the main editor. |
| **`BPs(N)`** | All breakpoints across the workspace. Click a breakpoint to jump to it, or click `x` to remove it. |
| **`Out`** | Live captured `stdout` and `stderr` from the debugged program (automatically selected if the program exits with a non-zero code). |
| **`Disasm`** | OVM disassembly around the paused instruction pointer. |

---

## Keyboard Shortcuts & Controls

| Shortcut / Action | Effect |
| :--- | :--- |
| `F9` / Click Editor Gutter | Toggle breakpoint on line |
| `F5` | Start debug session, Continue when paused, or Pause when running |
| `F10` | Step Over |
| `F11` | Step Into |
| `Shift+F11` | Step Out |
| `Shift+F5` | Stop debug session |
| `Ctrl+P` → `Debug: ...` | Run any debugger command from the Command Palette |

---

## Troubleshooting

- **Compile error on launch**: Check the bottom error banner and the **`Out`** tab for the full Onyx compiler diagnostic. The debug socket is created only after the program starts, so a failed compile shows up as process output and an exited session.
- **`--debug` does nothing**: The installed `onyx` was built without the OVM debugger. Rebuild the toolchain with `USE_OVM_DEBUGGER` and try again.
- **No breakpoints hit**: Make sure the entry file in **`Cmd:`** reaches the procedure containing your breakpoint (for example, pass `--param 'aoc.day=1' --param 'aoc.part=0'` for AoC projects). File matching is by path suffix, so a workspace-relative path is enough.
- **Empty `Disasm` tab**: The program needs to be paused. Click **Disassemble** to request the listing again.
