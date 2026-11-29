# Onyx Editor (`odit`) — Modular WASM-Plugin Desktop IDE

> **"Window = WASM Plugin"** — A fast, hackable desktop IDE for the [Onyx programming language](https://onyxlang.io), written in **Onyx** and **Raylib** (`pkg-raylib`), where every tool window and inspector is a sandboxed WebAssembly (`.wasm`) mini-app loaded dynamically at runtime.

![ODIT Png](/docs/odit.png)

---

## Highlights

- **Sandboxed WASM Plugin Architecture:** Every panel (`File Explorer`, `Build & Run`, `Plugin Dev`, `WASM Inspector`, `Docs & Symbols`, `Live Debugger`, and any custom plugin in `.odit/plugins/`, `~/.config/odit/plugins/`, or `plugins/`) compiles to standalone WebAssembly (`onyx build -r js --wasm-mvp` or Rust `wasm32-unknown-unknown`) with zero OS/WASI imports and communicates exclusively through a versioned Host ABI ([`abi/abi.onyx`](abi/abi.onyx)). Author external plugins in **Onyx** (`onyx new odit-plugin`, [`odit_onyx_sdk`](https://github.com/pigeonowo/odit_onyx_sdk)) or **Rust** ([`odit_rust_sdk`](https://github.com/pigeonowo/odit_rust_sdk)).
- **Draggable, Dockable & Floating Window Manager:** Drag any plugin title bar to **swap** panes, snap into **Left**, **Right**, or **Bottom** dock zones with live drop previews, or pop out into z-ordered, corner-resizable **floating windows**. Layout persists automatically in `odit-layout.json`.
- **Core Onyx Code Editor:** Custom line buffer with cursor-preserving multi-step undo & redo, per-line Onyx syntax highlighting, selectable **Normal**, **Vim**, and **Helix** editing motions (configurable in `Ctrl+,` Settings, `odit.json`, or `Ctrl+P`), selection & copy/cut/paste, double/triple-click selection, pixel-accurate cursor & click alignment, gutter markers, horizontal scrolling (`Shift+Wheel` + auto-scroll), Find & Symbol Search (`Ctrl+F` / `Ctrl+T`), and inline animated Tenor/GIF comments (`// [TENOR](...)` / `// [GIF](...)`).
- **Onyx LSP Integration:** Non-blocking JSON-RPC client for `onyx lsp` (with async write queue so startup never stalls) powering live diagnostic underlines, inline error messages, gutter dots, multi-line wrapped hover tooltips (`K`), go-to-definition (`F12` / `gd`), autocomplete (`Ctrl+Space`), `Ctrl+T` symbol search, and symbol feeds to WASM plugins.
- **Built-In Core Mini-Apps (`.wasm` Plugins):**
  - **File Explorer** — Full workspace directory tree with live filter, single-click folder expand/collapse, and instant file opening.
  - **Build & Run** — Persistent per-project `odit-build.json`, OBV-inspired compiler flags drawer, extra `compiler_args` (e.g. `-DComponent_Build`), 2-stage Build → Run pipeline (capable of building & running `odit` inside `odit`), clickable `file.onyx:line:col` error jumps, and **interactive `stdin`** with live unflushed prompt rendering.
  - **Plugin Dev** — One-click plugin authoring workflow (`Dev + Reload`, `Install + Reload`, `Reload`, `Open <plugin>`, `Build`), auto-detecting `build.onyx` & `onyx-pkg.kdl`, streaming color-coded output with clickable compiler error jumps.
  - **WASM Inspector (`.wat`)** — Lists functions from the active file via Onyx LSP and disassembles them to syntax-colored WebAssembly Text Format (`.wat`) with horizontal scrolling & pan controls.
  - **Docs & Symbols Browser** — Live searchable reference indexing the **current project**, `./lib/` **dependencies**, `~/.onyx/core` **stdlib**, and built-in `#` compiler directives, with scope/category filters, multi-line doc wrapping, and an **Open** button to jump to definitions.
  - **Live Debugger (`Onyx <-> .wat`)** — Toggle breakpoints via editor gutter clicks or `F9`, customize run commands (`--param ...`), step through Onyx lines (`F10`), local/indirect calls (`In`/`Out`), or individual `.wat` instructions (`F11`), and inspect live variable & WASM local slot values.
  - **HTTP Routes Viewer (`http-server`)** — Scans `onyx pkg add http-server` projects (`router->get/post/put/patch/delete`, `router->route`, `@http.route`) into a filterable `Method | Path | Handler | Location` table with click-to-jump.
  - **Postgres-ORM Schema Viewer (`postgres-orm`)** — Scans `onyx pkg add postgres-orm` `@orm.model` structs and renders visual database schema cards (`PK`, `AUTO`, `NN`, `UNQ`, `FK` badges + Onyx types) with click-to-jump.
  - **Advent of Code Runner** — Day-by-day `test`/`real` runner with `.odit/aoc_state.json` persistence, expected vs. actual comparison, clipboard copy, and per-day boilerplate generator.
- **Command-First & Configurable:** Fuzzy Command Palette (`Ctrl+P`), Fuzzy File Finder (`Ctrl+O`), scrollable Settings panel (`Ctrl+,`) with 4 built-in themes (`mocha`, `tokyo_night`, `gruvbox`, `light`), font size & UI scaling, plugin-registered settings, and global CLI install (`odit [dir_or_file]`).

---

## Included Features & Plugins

| Area | Capabilities |
| :--- | :--- |
| **Core Host & Editor** | Native Onyx + Raylib host, draggable/dockable/floating window manager, `Ctrl+P` Command Palette, `Ctrl+O` Fuzzy File Finder, Settings (`Ctrl+,`) with plugin-registered settings, Onyx code editor with **Normal / Vim / Helix** motions, undo/redo, selection & copy/cut/paste, Wasmer `.wasm` plugin loader, Host ABI v1.0, declarative `@sdk.Plugin` SDK (UI, textures, audio, settings) |
| **Onyx LSP** | Non-blocking JSON-RPC client (`onyx lsp`): diagnostics, hover (`K`), go-to-definition (`F12`/`gd`), completion (`Ctrl+Space`), `ast_get_*` Host ABI |
| **Core Plugins** | **File Explorer**, **Build & Run** (`odit-build.json`, flags drawer, extra `compiler_args`, clickable errors, interactive `stdin`), **WASM Inspector** (`.wat`), **Onyx Docs & Core Browser** |
| **Debugging & Domain Plugins** | **Live Side-by-Side Onyx/WASM Debugger** (`F5`/`F9`/`F10`/`F11`, custom run command, live value inspection), **HTTP Routes Viewer** (`http-server`), **Postgres-ORM Schema Viewer** (`postgres-orm`), **Advent of Code Runner** |

---

## Quick Start

### Prerequisites & Tool Installation

ODIT contains no hardcoded user paths and discovers external tools automatically via environment variables and standard locations:

1. **Onyx Toolchain** (`onyx`, tested on `2611`):
   - Install from [onyxlang.io](https://onyxlang.io) (`curl https://get.onyxlang.io -sSfL | sh`).
   - Searched at `$ONYX_PATH/bin/onyx` (defaults to `~/.onyx/bin/onyx`).
2. **Wasmer C Library (`libwasmer.so`)** (loaded dynamically via `dlopen` to sandbox `.wasm` plugins):
   - Install from [wasmer.io](https://wasmer.io) (`curl https://get.wasmer.io -sSfL | sh`).
   - Searched at `$WASMER_DIR/lib/libwasmer.so`, `~/.wasmer/lib/libwasmer.so`, `/usr/local/lib/libwasmer.so`, `/usr/lib/libwasmer.so`, or system `LD_LIBRARY_PATH`.
3. **WABT (`wasm2wat`)** *(required for WASM Inspector & Live Debugger `.wat` disassembly)*:
   - Install via your package manager (`sudo apt install wabt`, `brew install wabt`, `sudo pacman -S wabt`) **or** place the `wasm2wat` binary into `./tools/wasm2wat`, `~/.local/share/odit/tools/wasm2wat`, `~/.local/bin/wasm2wat`, or point `$WASM2WAT=/path/to/wasm2wat`.
4. **C Compiler (`gcc` or `clang`)** — used to compile `bin/odit_wasm_host.so` and `bin/onyx_raylib.so`.
5. **Nushell (`nu`)** or **Bash** — to run `build.nu` or `build.sh`.

### Build, Test & Run (Nushell)
```nu
nu build.nu sync-raylib  # First-time setup: syncs packages & patches pkg-raylib for Onyx 2611
nu build.nu              # Build native Wasmer bridge, all WASM plugins, and host
nu build.nu unit         # Run onyx_testing_framework unit suite (tests/odit_test.onyx)
nu build.nu test         # Run unit tests + headless WASM plugin ABI & LSP self-test
nu build.nu run          # Launch Onyx Editor in this repo
nu build.nu install      # Install `odit` globally to ~/.local/bin/odit
```

### Build, Test & Run (Bash)
```bash
./build.sh sync-raylib
./build.sh
./build.sh test
./build.sh run
./build.sh install
```

### Use `odit` in Any Onyx Project
After running `nu build.nu install` (or `./build.sh install`), ensure `~/.local/bin` is on your `PATH`, then open any project from anywhere:
```bash
cd ~/my-onyx-project && odit
odit ~/my-onyx-project
odit ~/my-onyx-project/main.onyx
```
In installed mode:
- **Plugins & Host WASM:** `$ODIT_HOME` (`~/.local/share/odit`)
- **Native `.so` Libraries:** `$ONYX_PATH/lib` (`~/.onyx/lib`)
- **Global User Settings & Layout:** `~/.config/odit/odit.json` and `~/.config/odit/odit-layout.json`
- **Project Build Config:** `<project>/odit-build.json`

---

## Keybindings & Controls

| Shortcut / Input | Action |
| :--- | :--- |
| `Ctrl+P` | Open / close the fuzzy **Command Palette** (host actions, window docking, discovered `.wasm` plugins, and plugin-registered commands) |
| `Ctrl+O` | Open / close the **Fuzzy File Finder** to jump to any workspace file |
| `Ctrl+F` / `Ctrl+T` | **Find Text** in active file (prefix `@` for symbols) / **Go to Symbol** (LSP `documentSymbol` fuzzy search) |
| `Ctrl+,` | Open / close the interactive **Settings Panel** |
| `Ctrl+=` / `Ctrl+-` / `Ctrl+0` | Increase / decrease / reset editor font size (`10px – 36px`, auto-saved) |
| `F12` / `gd` | **LSP: Go to Definition** |
| `K` (Normal) | **LSP: Hover Info** tooltip |
| `Ctrl+Space` | **LSP: Autocomplete** (`Up`/`Down`, `Enter`/`Tab`, `Esc`) |
| `F8` | **LSP: Jump to Next Diagnostic** |
| `F9` / Gutter Click | **Debugger: Toggle Breakpoint** on line (red gutter dot) |
| `F5` / `Shift+F5` | **Debugger: Start / Continue** / **Stop** session |
| `F10` / `F11` | **Debugger: Step Over (Onyx line)** / **Step WAT Instruction** |
| `Ctrl+Tab` | Cycle focus between the Code Editor and plugin panes |
| `Ctrl+S` / `Ctrl+Z` / `Ctrl+Y` | Save active buffer (saving `odit.json` reloads live!) / Undo / Redo (`Ctrl+Shift+Z` also redoes) |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` / `Ctrl+A` | Copy / Cut / Paste / Select All (note: in Helix Normal/Select mode, `Ctrl+C` toggles `// ` comments and `y` yanks) |
| `Esc` | Return to modal **NORMAL** mode (or clear selection / close overlays / unfocus plugin input) |
| **Mouse** | Click/drag to select, **double-click** to select word, **triple-click** to select line, gutter click to toggle breakpoint |
| **Horizontal Scroll** | `Shift + MouseWheel` in the Editor or WASM Inspector (plus `<` / `>` pan buttons in WASM Inspector) |
| **Window Management** | **Drag any plugin title bar** to swap panes, dock to **Left / Right / Bottom** edges, or release in the center to **Float**; drag splitters or floating bottom-right corner grips to resize; click header `[ ]`/`v` to toggle Float/Dock or `x` to close |

### Editing Motions (`Normal` / `Vim` / `Helix`)

ODIT supports three editing motion styles. Switch live anytime via:
- **Settings Panel (`Ctrl+,`)** → **EDITOR BEHAVIOR** → **Editing Motions** (`Normal` | `Vim` | `Helix`)
- **Command Palette (`Ctrl+P`)** → `Editor: Cycle Motion Mode` or `Editor: Set Motions -> Normal / Vim / Helix`
- **`odit.json`** → `"motion_mode": "normal" | "vim" | "helix"`

#### 1. Normal (Standard CUA)
Always ready to type (no modal switching):
- **Navigation:** Arrow keys, `Ctrl+Left` / `Ctrl+Right` (word jump across lines), smart `Home` (toggles first non-whitespace ↔ col 0), `End`, `Ctrl+Home` / `Ctrl+End` (start/end of file), `PageUp` / `PageDown` (hold `Shift` on any to extend selection).
- **Editing:** `Ctrl+Backspace` / `Ctrl+Delete` (delete word backward/forward), `Tab` / `Shift+Tab` (indent/dedent lines), `Alt+Up` / `Alt+Down` (move line or selection up/down), `Ctrl+D` (duplicate line/selection), `Ctrl+Shift+K` (delete line/selection), `Ctrl+/` (toggle `// ` line comment), `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` (undo/redo).

#### 2. Vim (Modal)
Supports **Normal** (`VIM NOR`), **Insert** (`VIM INS`), **Visual** (`VIM VIS`), and **Visual-Line** (`VIM V-L`) modes with numeric count prefixes (e.g. `3j`, `2dd`, `5w`, `10G`):
- **Motions:** `h/j/k/l`, `w/b/e` & `W/B/E` & `ge` (words/WORDs), `0`/`^`/`_`/`$` (line start/indent/end), `gg`/`G`/`<n>G` (document/line jump), `{`/`}` (paragraphs), `%` (matching `()`, `[]`, `{}`), `f/F/t/T<ch>` + `;`/`,` (find char on line), `Ctrl+D`/`Ctrl+U`/`Ctrl+F`/`Ctrl+B` (half/full page).
- **Operators & Shorthands:** `d` (delete), `c` (change), `y` (yank), `>` (indent), `<` (dedent) — compose with any motion (`dw`, `c$`, `y%`, `3dj`) or double for linewise (`dd`, `cc`, `yy`, `>>`, `<<`), plus `D`, `C`, `Y`, `S`, `s`.
- **Text Objects (with `d`/`c`/`y` or Visual):** `iw`/`aw`, `iW`/`aW`, `i(`/`)`/`b` / `a(`, `i{`/`}`/`B` / `a{`, `i[`/`]` / `a[`, `i"`/`a"`, `i'`/`a'`, `` i` ``/`` a` ``.
- **Editing & Visual:** `i`/`a`/`I`/`A`/`o`/`O` (enter Insert), `v`/`V` (Visual / Visual-Line, `o` swaps ends), `x`/`X`, `r<ch>` (replace), `J` (join lines), `~` (toggle case), `p`/`P` (smart linewise/charwise paste), `u` (undo), `Ctrl+R` (redo), `gd` (LSP definition), `K` (LSP hover).

#### 3. Helix (Selection-First Modal)
Supports **Normal** (`HX NOR`), **Insert** (`HX INS`), and **Select / Extend** (`HX SEL`) modes with numeric counts:
- **Selection-First Motions:** `h/j/k/l` move cursor; `w/b/e` & `W/B/E` and `f/F/t/T<ch>` select the traversed span; `x` selects the current line (repeat `x` to extend downward); `X` extends to line bounds; `%` selects the entire file; `;` collapses selection; `Alt+;` flips anchor & cursor; `v` toggles **Select** (extend) mode; `Ctrl+D`/`Ctrl+U`/`Ctrl+F`/`Ctrl+B` scroll pages.
- **Goto Mode (`g`):** `gg` (top / `<n>gg` line), `ge` (end of file), `gh` (line start), `gl` (line end), `gs` (first non-whitespace), `gd` (LSP Go to Definition).
- **Match Mode (`m`):** `mm` (jump to matching bracket), `mi<obj>` / `ma<obj>` (select inner/around text object: `w`, `W`, `(`, `{`, `[`, `"`, `'`, `` ` ``).
- **Actions on Selection:** `d` (delete & yank), `Alt+d` (delete without yank), `c` (change), `y` (yank), `p`/`P` (paste after/before), `r<ch>` (replace), `>`/`<` (indent/dedent), `J` (join lines), `` ` ``/`Alt+`` ` ``/`~` (lower/upper/toggle case), `Ctrl+C` (toggle `// ` line comment), `i`/`a`/`I`/`A`/`o`/`O` (enter Insert), `u` (undo), `U` (redo), `K` (LSP hover).

---

## Repository Structure

```text
odit/
├── abi/abi.onyx                  # Single source of truth: Host <-> WASM Plugin ABI v1.0.0
├── sdk/plugin_sdk.onyx           # Guest SDK for writing zero-WASI Onyx WASM plugins
├── native/wasm_host.c            # C Wasmer bridge & POSIX process manager -> bin/odit_wasm_host.so
├── src/
│   ├── main.onyx                 # Native host entrypoint, CLI, event loop, plugin lifecycle, --self-test
│   ├── settings.onyx             # Persistent settings (`odit.json` / `~/.config/odit/odit.json`)
│   ├── theme.onyx                # 4 theme presets, crisp 48px TTF font loader, Raylib draw helpers
│   ├── wm/layout.onyx            # Draggable, dockable & floating window manager + `odit-layout.json`
│   ├── lsp/client.onyx           # Non-blocking JSON-RPC 2.0 client for `onyx lsp`
│   ├── services/
│   │   ├── workspace.onyx        # Recursive workspace file indexer
│   │   ├── compiler_wat.onyx     # `onyx --generate-name-section` + `wasm2wat` disassembly service
│   │   ├── debugger.onyx         # Live Onyx <-> WASM breakpoint & stepping service (opcodes 90-94)
│   │   ├── debugger_eval.onyx    # Live Onyx local expression & WAT slot evaluator
│   │   └── docs_index.onyx       # Project, `./lib/` deps, `~/.onyx/core`, & `#` directive indexer
│   ├── ui/
│   │   ├── renderer.onyx         # Host Raylib immediate UI renderer for WASM plugins (+ headless mode)
│   │   ├── palette.onyx          # Command-first `Ctrl+P` fuzzy command palette
│   │   ├── file_finder.onyx      # `Ctrl+O` fuzzy file finder
│   │   ├── find_overlay.onyx     # `Ctrl+F` text find & `Ctrl+T` LSP symbol search overlay
│   │   └── settings_view.onyx    # `Ctrl+,` scrollable interactive settings modal (core + plugin settings)
│   ├── editor/
│   │   ├── buffer.onyx           # Line buffer, selection, undo/redo, word/bracket/text-object primitives
│   │   ├── motions.onyx          # Unified Normal, Vim, and Helix motion & modal state machine
│   │   ├── gif_cache.onyx        # Async Tenor/GIF fetcher & animated frame player for comments
│   │   ├── lexer.onyx            # Per-line Onyx syntax highlighter
│   │   └── view.onyx             # Editor viewport, horizontal/vertical scroll, mouse & key dispatch
│   └── plugin/
│       ├── loader.onyx           # Foreign bindings to `odit_wasm_host.so` & guest memory helpers
│       └── host_abi.onyx         # Exported `__odit_host_dispatch` handling all `odit_host` opcodes
├── plugins/
│   ├── file_explorer/main.onyx   # File Explorer WASM plugin
│   ├── build_run/main.onyx       # Build & Run WASM plugin (persistent config + interactive stdin)
│   ├── plugin_dev/main.onyx      # Plugin Dev WASM plugin (one-click Dev/Install + hot-reload)
│   ├── wasm_inspector/main.onyx  # Live `.wat` WebAssembly Inspector WASM plugin
│   ├── docs_browser/main.onyx    # Project, Deps & Onyx Core Docs Browser WASM plugin
│   ├── debugger/main.onyx        # Live Side-by-Side Onyx <-> WAT Debugger WASM plugin
│   ├── http_routes/main.onyx     # HTTP-Server Route Viewer WASM plugin (`http-server`)
│   ├── orm_schema/main.onyx      # Postgres-ORM Schema Viewer WASM plugin (`postgres-orm`)
│   ├── aoc/main.onyx             # Advent of Code Runner & Dashboard WASM plugin
│   └── welcome/main.onyx         # Minimal reference/verification WASM plugin
├── templates/
│   └── odit-plugin.json          # `onyx new odit-plugin` project scaffold template
├── tests/
│   └── odit_test.onyx            # Unit test suite powered by `onyx_testing_framework`
├── docs/
│   ├── architecture.md           # Host, Wasmer isolation, WM, LSP & Editor internals
│   ├── debugging.md              # Quick-start guide for the Live Onyx <-> WASM Debugger
│   ├── plugin-abi.md             # Complete ABI v1.0 opcode reference & plugin authoring guide
│   └── roadmap.md                # Feature overview & Onyx 2611 / Wasmer engineering notes
├── build.nu                      # Nushell build/test/run/install script
└── build.sh                      # Bash build/test/run/install script
```

---

## Documentation

- **[`docs/architecture.md`](docs/architecture.md)** — How the native Onyx host, `dlopen`-isolated Wasmer C bridge, draggable window manager, Onyx LSP client, UI renderer, and code editor fit together.
- **[`docs/debugging.md`](docs/debugging.md)** — How to get started with breakpoints, Onyx line stepping, and `.wat` instruction stepping in the Live Debugger.
- **[`docs/plugin-abi.md`](docs/plugin-abi.md)** — Complete ABI v1.0 contract (`abi/abi.onyx`), opcode map, memory safety guidelines, and a quickstart template for authoring your own `.wasm` plugin.
- **[`docs/roadmap.md`](docs/roadmap.md)** — Implemented feature overview and Onyx 2611 / Wasmer engineering notes.
