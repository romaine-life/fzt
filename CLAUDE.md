# CLAUDE.md

## Overview

fzt (fuzzy tiered) is a pure scoring and state engine: depth-aware tiered scoring, tree state management, input handling, and pluggable data sources. Written in Go. No TUI, no terminal rendering, no frontend concerns -- those live in `ordos/fzt-terminal`.

### Package structure

The Rust fzt, kept identical to this one, is in `rust/`: see [Rust](#rust).

- **`core/`** -- Public library. Data types (`Item`, `ItemAction`, `TieredScore`, `StyledRune`), fuzzy scoring (`FuzzyMatch`, `ScoreItem`), column parsing (`ParseLines`, `ComputeWidths`, `FormatRow`), YAML loading (`LoadYAML`, `LoadYAMLFromString`), ANSI parsing (`ParseANSI`, `StripANSI`), tree state management (`State`, `TreeContext`, `PushScope`, `PopScope`, `FilterItems`, `TreeVisibleItems`, `UpdateQueryExpansion`, `SyncTreeCursorToTopMatch`, `BuildScopePath`, `ExpandToPath`, `SetTitle`, `ClearTitle`), tree editing (`AddItemAfter`, `AddChildTo`, `DeleteItem`, `CanDelete`, `SerializeTree`), key handlers (`HandleUnifiedKey`, `HandleKeyEvent`, `HandleTreeKey`, `HandleSearchKey`, `ClickUnifiedRow`, `syncQueryToCursor`, `handleRenameKey`), the `TreeProvider` interface for pluggable data sources, `DirProvider` for filesystem trees, `ListDriveRoots` (Windows), and `Config`.
- **`render/`** -- Headless rendering infrastructure. `Canvas` interface, `MemScreen` (in-memory grid with snapshot/styled-snapshot output), `Session`/`NewTreeSession` (headless wrapper for WASM/testing), ANSI serialization (`ToANSI`), structured data API (`GetVisibleRows`, `GetPromptState`, `GetUIState`), `Version` variable.
- **`cmd/ansicheck/`**, **`cmd/debuginput/`**, **`cmd/icontest/`** -- Dev utilities.

### Ecosystem

Interactive tools import fzt alongside `ordos/fzt-terminal` which provides terminal/browser renderers, style (Catppuccin, DOS font, CRT), and frontend behavior (command palette, identity, actions). See the architecture diagrams at `diagrams.romaine.life/fzt/final`.

Cross-repo references:

- Command palette injection and action routing: `fzt-terminal/command.go`
- WASM bridge exposing engine to browsers: `fzt-terminal/cmd/wasm/main.go`
- Bookmark data flow into fzt: `my-homepage/frontend/fzh-terminal.js` (bookmarksToYaml -> loadYAML -> init)
- Ancestor matching design implication: `core/scorer.go` ScoreItem comment

Repo: `D:\repos\fzt`

## Building

```sh
go build ./...
```

This repo ships no binary; a release is a Go-module tag. The `fzt` CLI (interactive picker, plus `--filter` for non-interactive ranking) is `cmd/fzt` in `ordos/fzt-terminal`.

Tests:

```sh
go test ./core/...
```

A change to how keys or the tree behave can break the tests of fzt-terminal (`tui`) and fzt-automate, which press keys through the real engine; their take-up of a release then fails. Before handing such a change over, run both repos' `go test ./...` with `go mod edit -replace forgejo.romaine.life/ordos/fzt=<this checkout>` (fzt-automate also replaces fzt-terminal), and ship any test or renderer change they need alongside.

## Rust

fzt exists twice: the Go engine here, and a Rust one in `rust/` (the crate `fzt`, a workspace from the root `Cargo.toml`, as logline has it). The Rust apps (tuimail, spotify-player, fisch's coach) build the Rust one in, taking it by git tag (`fzt = { git = "https://forgejo.romaine.life/ordos/fzt", tag = "v…" }`); the Go apps import the Go one. Nelson, 2026-12-01 (FT-17, FZT2-10): fzt is kept in both languages, identical, rather than the Rust apps loading fzt.dll, which no test tied to what they were built against.

The Rust crate is the Go engine plus the layers over it: fzt-terminal's `host` session (open a YAML menu, then key presses, clicks, resizes and prompts in, frames out as data), fzt-frontend's `:` palette, and fzt-terminal's renderer (ATT-68): the tree view drawn onto a cell screen (`rust/src/draw.rs`, from `tui/tree.go`, `tui/popup.go`, `tui/cells.go` and the border drawing in `tui/tui.go`), the screen and its ANSI text (`rust/src/screen.rs`, from `render/canvas.go` and `render/ansi.go`), the colours (`rust/src/style.rs`, tcell's numbering and `tui/style.go`'s roles), the headless session the browser build draws with (`rust/src/session.rs`, from `render.Session`, `tui.NewTreeSession` and `tui.ProcessAction`), and, with the crate's `terminal` feature, fzt full screen in a terminal on crossterm (`rust/src/terminal.rs`, from `tui.Run`, `tui.RunLoop` and `tui.Live`), reading the terminal as tcell does in `rust/src/vt.rs`: a Windows console in virtual terminal input mode, the escape sequences parsed by a port of tcell's input processor, and the terminal asked for the three keyboard protocols tcell asks for (xterm's modifyOtherKeys, kitty's CSI u, win32-input-mode), which is how Shift+Enter and Shift+Backspace reach fzt through tmux; colours 0 to 15 are written as tcell writes them, by their classic codes). Its APIs are `fzt::host::Session` (the same JSON shapes fzt.dll used), `fzt::session::Session` and `fzt::terminal::{run, run_loop}`. Folders loaded as they are entered are in `rust/src/provider.rs` (from `core/provider.go`, `core/drives_*.go`, `core/expand_path.go` and `PushScope`'s provider half): the `TreeProvider` a state holds, `DirProvider` over the filesystem, the drive roots, `item_full_path`, `expand_to_path` (a file picker's start folder, `Config::focused_dir`) and `enter_folder` (`Config::start_folder`), which the headless session and the terminal loop apply as the Go ones do. Their paths go through the gopath crate, the house's port of Go's `path/filepath` (ATT-52), and `rust/src/ansi.rs` is `core/ansi.go` (`strip_ansi`, `parse_ansi`). The loop also has what fzt-automate and the `fzt` command need (ATT-139): the item editor (`rust/src/edit.rs`: the palette's edit modes, Shift+Enter in them, inspect, rename and property edits, and `serialize_tree` for a save), fields in their own colours from ANSI input (`rust/src/column.rs`'s `parse_lines`, drawn as `tui/tree.go`'s `drawRowText`), the background check for a newer menu, and a served terminal (`terminal::served`, `run_on`, `run_loop_on`: a menu drawn to a byte stream with its keys handed in, as fzt-automate's resident draws the world's popups; Go's `tui.RunOn` over a `tcell.Tty`). The app hands in what the Go fzt-frontend did through `Config::frontend` (`state::FrontendHooks`): its own sync, save, validate and unload, and the menu check, since the crate can't depend on the frontend. Without a frontend the palette's commands answer as before. The loop wakes for a title's flash ending and the sync countdown when they are due, as Go's arms a timer. Left out, as no Rust app reaches them: the flat list and the palette's Go self-update.

The loop itself is held to the Go one by `testdata/loop/cases.json`, recorded by fzt-terminal's `tui/loopcases_test.go` (`FZT_LOOP_RECORD=<this checkout> go test ./tui -run TestLoopCases`): menus run through Go's `sessionLoop` with keys pressed, the screen after every key (drawn with the title's flash left out) and every pick; `rust/tests/loop_cases.rs` runs the same menus on `run_loop_on` with the keys sent as a terminal sends them.

Cells are measured as the Go fzt measures them: `rust/src/uniseg.rs` measures with the uniseg crate (ordos/uniseg, taken by tag), which is uniseg v0.4.7 in Rust on the same Unicode 15.0 tables, so an emoji, a joined family or a CJK character takes the same cells on both sides. fzt carried its own copy of the grapheme and width half until the crate had its own repo (ATT-79).

**Identical** means the shared cases in `testdata/host` pass on both sides: each is a menu, options and steps, with the hash of every frame the Go host session answered, byte for byte as fzt.dll writes it, and of every screen it drew (`screens`: the ANSI text and cursor, drawn again with the title's flash left out, since the flash lasts 350 ms after a key; `rust/tests/draw.rs` tests the flash). The options include how the menu is drawn (a border, the title's place, a label, headers, no palette, no search box, only as tall as its rows) and a step can be a click. A bordered random case has no palette: the border shows the title, which the palette's `validate` row sets from the machine's sign-in. `cases.json` holds the written cases, `random.json` generated ones. fzt-terminal's `host/suite_test.go` writes and records them and checks the Go side against them (for the fzt version its `go.mod` requires); `rust/tests/host_cases.rs` replays them in Rust, in this repo's CI. So a change to how fzt behaves, here or in fzt-terminal's host or renderer scrolling or fzt-frontend's palette, is a change to both:

1. Make it in Go, and the same in `rust/`.
2. In a fzt-terminal checkout replacing fzt with this one (`go mod edit -replace forgejo.romaine.life/ordos/fzt=<this checkout>`), record: `FZT_SUITE_RECORD=<this checkout> go test ./host -run TestSharedCases`. Add a written case there for the new behavior.
3. `cargo test` here must pass. On a difference it prints the Rust frame; `FZT_SUITE_DUMP=<case name> go test ./host -run TestSharedCases -v` in fzt-terminal prints the Go ones.

A case can be a file picker's instead of a menu: its `files` are a filesystem as slash paths, loaded through a provider both sides build the same way (`folderFixture` in the suite, `FolderFixture` in `rust/tests/host_cases.rs`), and its `os` names the one system it plays on, since a picker draws paths with the system's separator (the picker cases are recorded on Windows).

Path handling and ANSI parsing are held the same way inside this repo: `core/shared_cases_test.go` records Go's answers into `testdata/paths/windows.json` (filepath's Clean, Split, Dir, Base and Join, and `splitPath`, recorded on Windows) and `testdata/ansi/cases.json` (`StripANSI` and `ParseANSI`) with `FZT_CASES_RECORD=1 go test ./core -run TestSharedPathAndANSICases`, and checks them without it; `rust/tests/shared_cases.rs` replays them, Windows' path rules on any system. `rust/tests/provider.rs` holds the Go provider tests carried over, and with `FZT_DIRS_FILE` naming a listing of real folders written by the Go `DirProvider` it lists the same folders and fails on any difference.

To look beyond the recorded cases, generate fresh random ones on the Go side and replay them: `FZT_SUITE_FUZZ=20000 FZT_SUITE_OUT=<file> go test ./host -run TestSharedCases` in fzt-terminal, then `FZT_SUITE_FILE=<file> cargo test --release --test host_cases` here.

Go's string rules the results depend on (case folding, simple case mapping, `IsSpace`, `Fields`, `%q`) come from the gostrings crate, the house's port of them (ATT-52), under `rust/src/gostr.rs`'s names, which programs built on fzt call; and yaml.v3's reading of a menu in `rust/src/yaml.rs`. The palette's `version` row names the fzt release the crate was built from (`build.rs`: the release tag on the commit Cargo checked out; for a program taking fzt as a git dependency, Cargo keeps that tag only in its own database, which the checkout was cloned from, so `build.rs` reads that too, and `rust/tests/version.rs` builds such a program and checks the version it sees, FZT-83), as the Go one names its module version; the cases name `v0.0.0-suite` on both sides.

## Scoring Architecture

Scoring uses a `TieredScore` struct with three levels compared lexicographically (name first, then desc, then ancestor). Any name match always outranks any description match, which always outranks any ancestor match. No magic multipliers -- tier ordering is enforced by `TieredScore.Less()` comparison logic. Items whose scores are equal on all three tiers go to the shallower one, then keep the menu's order (a row, then what is under it, as the tree shows them), so a top-level folder beats an equally matching item inside another folder and a row higher in the menu beats an equal one lower down. The menu's order is the tree's, not the order rows are stored in: a folder a provider filled after the menu opened has its rows stored last but searched in its place (`DescendantsOfDepth`, FT-19).

### Match tiers (highest to lowest)

1. **Name** (field 0): Direct match against the item's name. Depth penalty applies here in tiered mode.
2. **Description** (fields 1+): Always searchable regardless of search columns. Search column restrictions only affect which fields qualify for the name tier.
3. **Ancestor**: Parent/grandparent folder names inherited via `ParentIdx` chain. Lets children be found by their parent's category name.

### Multi-term search

Queries are split on whitespace. Every term must match somewhere (AND logic). Each term independently finds its best match across the three tiers, preferring the highest tier available. Example: `git prune` -- "git" may match an ancestor name while "prune" matches the item's own name.

### Ancestor matching eliminates name collisions

Items with the same name in different folders are uniquely searchable. Ancestor names are inherited via `ParentIdx` chain and scored at the ancestor tier. Example: the command palette has "on"/"off" leaves under both `version` and `whoami` -- "whoami on" finds only whoami's "on" because "whoami" must match an ancestor, and only whoami's children have it. Do NOT rename items to avoid apparent collisions -- the scoring system handles disambiguation. This is the intended design. See `core/scorer.go` ScoreItem comment.

### Config field relationships

- `TreeMode` is a renderer flag consumed by fzt-terminal's tui package. The engine does not read it.
- `Tiered` enables hierarchical scoring in the engine: depth penalty, ancestor matching, scope-based search pools in FilterItems. TreeMode implies Tiered in practice (all tree-mode callers set both), but they are separate fields.
- `SearchCols` (1-based) restricts which fields qualify for the Name tier. If empty, falls back to `Nth`. Description fields (index 1+) are always searchable at the Desc tier regardless.
- `DepthPenalty` is subtracted from Name tier score as `relativeDepth * DepthPenalty`. Relative depth is measured from current scope, not absolute.
- `FrontendName`/`FrontendVersion`/`FrontendCommands` are set by the ecosystem (fzt-terminal ApplyConfig), not the engine. They drive the two-level `:` palette via InjectCommandFolder.
- `HidePalette` suppresses the `:` palette entirely. When set, `InjectCommandFolder` early-returns — no `:` root row, no palette items in `AllItems`, so typing `:` can't reach them via search either. Set by consumers where the palette is meaningless (my-homepage's unauthenticated playground visitors, for whom edit/logout make no sense). Default false; fzt-automate / fzt-picker / authenticated homepage keep the palette visible.
- `HidePromptBar` is a renderer flag: the tree view starts at the rows, with no search box. The query, cursor, breadcrumb and ghost still live in the state and reach the host through `GetPromptState`; keys still go to the session. Set by a host that types the query into its own text box (nudge's `/` palette in its chat input), so there is one box, not two.
- `FitHeight` is a renderer flag: the session draws the tree view in `FitRows` rows (its border, prompt bar, headers, a row per visible item and the border's bottom, with room for the `/` pop-up under its row while it is open), at most the host's height, and its frame has that many lines. Set by a host that places the box by its bottom row, so a short list leaves no empty rows in it (at-claude's menu and pickers over its composer, ATC-225).
- `InitialDisplay` maps to `State.IdentityLabel` -- shown via "whoami > on" in the command palette.
- `FoldersOnly` changes Enter key behavior: Enter on an already-scoped folder returns `"select:"` instead of no-op. Used by picker's folder-pick mode.
- `ScopedView` (copied to `State.ScopedView` by `NewState`) makes the view one folder at a time: `TreeVisibleItems` lists only the innermost scope's direct children, entering a folder (Enter, Right, Space, click) pushes scope instead of expanding in place, Left pops it, search covers direct children only, and `ExpandToPath` pushes a scope per path segment. A segment `ExpandToPath` can't find (deleted, or left out by the provider) stops the walk at the last folder found, with `no folder <path>` in red in the title until the next key or click (`SetNotice`), and it returns false. Each scope change leaves nothing under the cursor. With `FoldersOnly` too (a folder picker), Enter picks a folder rather than entering it: the cursor's folder, else the top match, else (empty query) the folder you are in; Right, Space, Tab or a click goes in. Used by fzt-picker.

- `TagMode` (copied to `State.TagMode` by `NewState`; the `:` palette flips it at runtime) switches search to tags. `Item.Tags` holds an item's labels: a YAML entry's `tags` list (kept by `SerializeTree`, edited as the item editor's `tags` property through `ParseTags`/`FormatTags`), or set by the host. `FilterItems` resolves the query's terms left to right, each to the closest tag (highest `FuzzyMatch` score, then the shortest tag, then alphabetical) among the tags of the items carrying every tag resolved before it, so a partly typed term narrows the results rather than emptying them. An item's name counts as one of its tags, so typing a row's name finds it. It records the pairs in `TreeContext.TagTerms` (empty tag: not found), and keeps the items carrying every resolved tag; one unresolved term leaves no results. `TreeVisibleItems` lists the results flat, Up/Down leave the query alone, Space types a space even with a folder on top (it doesn't enter it), and Tab completes the last term to its tag plus a space. A pool with no tags, or a query starting with `:`, is searched as usual, so an untagged menu still works with the toggle on and the palette (where it turns off) stays reachable. `GetVisibleRows` reports each row's `tags` and `matchedTags`; `GetPromptState` reports `tagTerms`.

### Per-character scoring (FuzzyMatch)

Left-to-right character scan: +1 per match, +2 if consecutive, +3 bonus at position 0 or after a word boundary (space, `/`, `-`, `_`, `>`). A hyphen and a space count as the same character (`runesMatch`), so `string-lab` finds `string lab` at the score of an exact match; the query is split on whitespace first, so in practice a typed hyphen matches a space.

## Tree State

Tree state lives in `core/`. `State` holds a stack of `TreeContext` values, each containing dataset, query, tree navigation, scope levels, and context identity. All tree operations read/write the top context via `s.TopCtx()`.

### Key concepts

- **Scope**: Entering a folder pushes a `ScopeLevel` that saves query/cursor/offset. `PopScope` restores state and conditionally collapses the folder. In the tree view (not `ScopedView`), `PushScope` leaves the cursor on the folder's first entry (on the folder when it is empty) and sets `TreeReveal` with `TreeRevealRow` on the folder's row, so the renderer places the folder two rows below the search box with its first entry under it. After a search, `TreeRevealRow` is the cursor's row.
- **Context stack**: `State.Contexts` is a stack of `TreeContext` values. Index 0 = primary dataset. The command palette pushes a second context on top with its own items, query, and scope. `PushContext`/`PopContext` manage the stack. `TopCtx()` always returns the active context.
- **Provider**: `TreeProvider` interface enables lazy-loading. When `PushScope` encounters a folder with no loaded children and a provider is set, it calls `LoadChildren` to splice items dynamically. A `VolatileProvider`'s folder is read again on every entry. A `SearchedProvider` names folders (`SearchedFolders`) a search from above them finds before anyone opens them: fzt-terminal's menu loop (and the Rust `terminal`) loads them on goroutines of their own each time a search starts at the top, and `FillFolder` puts the rows in, replacing the last ones, and runs the search on screen again (the cursor following the top match, or staying on its row in normal mode). A folder the person is in, or whose row holds the normal-mode cursor, keeps its rows. fzt-automate's open-windows folder is the one (FT-19).
- **Filtering**: `FilterItems` applies the current query to the search pool. In tiered mode, searches all descendants (optionally depth-limited via `SearchDepth`) with ancestor name inheritance. Results are sorted by `TieredScore.Less()`.
- **Auto-expansion**: `UpdateQueryExpansion` sets `QueryExpanded` flags to reveal the top match. `SyncTreeCursorToTopMatch` positions the cursor on it.
- **Rest**: with nothing typed, the cursor rests on the first row (`RestCursor`; a flat list's `Index` 0), so Enter at once acts on it. A scoped folder picker rests on nothing: Enter there picks the folder you are in.
- **Hidden folders**: Items with `Hidden: true` are excluded from the visible tree but participate in search. `TreeVisibleItems` starts from a hidden folder's children (exclusive "takeover" view) when the user is scoped inside it. The `:` palette folder used to be Hidden (2026-04-19: flipped to visible so it shows as a regular row at root — discoverability over stealth). No current consumer sets `Hidden: true` on any item — suppression of the `:` palette for browser contexts uses `Config.HidePalette` (skip-injection) instead, which takes the whole subtree out of `AllItems` rather than marking it hidden. The Hidden field stays available for future uses (nested takeover views, lazy-loaded subtrees, etc.).
- **Checklists** (`core/checklist.go`): a folder with `Item.Checklist` (YAML `checklist: true`, or set by the host) holds checkboxes. Enter, Shift+Enter or a click on one of its rows (`IsCheckRow`) ticks or unticks it (`Item.Ticked`, YAML `ticked`) instead of picking it, and the cursor moves on: to the next match while searching, with the search kept, else down a row. The rest of the menu works as usual, and a pick anywhere in a menu holding a checklist carries every ticked row (`withTicks`): `ActionResult.Items` lists them and `Action` adds each one's output on a line after the pick's. So the rows around the folder are the answers ("unsubscribe from these", "not now"). The `/` pop-up lists Enter on a checkbox as `tick` or `untick`; `render.VisibleRow` reports `checkbox` and `ticked`.

### Input handlers

All in `core/input.go`:

- `HandleUnifiedKey(s, key, ch, shift, cfg, searchCols)` -- Entry point for unified tree+search mode. Takes a `shift bool` so event sources can report modifier state (picker CGo via `GetKeyState`, WASM via browser events, tui.Run via `ev.Modifiers()`). Handles the `/` pop-up (below), rename-mode dispatch, Shift+Enter universal confirm-select, normal-mode lowercase `hjkl` + `` ` `` + Backspace routing, and delegates other keys to `HandleTreeKey` / `HandleSearchKey`. Ctrl+C is checked first, before the pop-up and every mode: it cancels from any depth (a rename in progress is put back first), where Escape unwinds one level per press; `quit` in `core/input.go`; `HandleKeyEvent` does the same for the flat list. Nelson, 2026-11-17, lifting the Shift-only rule of my-homepage#24 for it: "that was before i had guarantees that i could 'own' control". OpenProject FZT2-7. Ctrl+U is the second, the terminal's line-erase: it deletes the text before the cursor in whatever box is taking input. In the tree's search, which always types at the end, that empties the query and leaves you typing in the folder you are in (`clearQuery`; an empty query is left alone, and it never leaves a folder); the flat list and a prompt box keep what is after their cursor; a rename or property edit is emptied. It reaches the `/` pop-up's own search the same way, and the pop-up lists it as "clear search". Nelson, 2026-11-20, who hadn't known Ctrl+U was the universal line-erase when he started using fzt. OpenProject FT-13. No other Ctrl key is bound.
- `HandleKeyEvent(s, key, ch, shift, cfg, searchCols)` -- Flat (non-tree) mode. Same shift plumb. Shift+Enter commits the highlighted filtered item; Home/End move the query cursor; Escape cascades (clear query → pop scope → pop context → quit).
- `HandleTreeKey` -- Pure tree navigation when no query is active. Up/Down move cursor, Enter pushes scope on folders, landing on the first entry (selects the folder if `FoldersOnly` and already scoped, otherwise no-op), Left collapses/moves to parent. No shift param needed — the caller (`HandleUnifiedKey`) has already consumed Shift+Enter before delegating.
- `HandleSearchKey` -- Search-active mode. Typing edits query (capitals + shifted symbols literal — Shift is Shift); lowercase `hjkl` recursively routes to nav when NavMode is set; `` ` `` enters normal mode from search. Tab completes the query to the top match's name, and once a match is locked in, Tab and Shift+Tab step through the ranking from the query as typed (`tabStep`; any other key drops it). Tab never opens a folder, except in a folder picker (`ScopedView` + `FoldersOnly`), where it goes in. Space on folder pushes scope. Shift+Enter commits cursor's item.
- `HandlePromptModeKeyResult` -- The text box a frontend takes over with `EnterPromptMode`. `SetPromptText(text, selected)` opens it on text to edit with its first runes selected: the first character, Backspace or Delete replaces or removes them, and Left, Right, Home or End only drops the selection. Used to rename a file with its name selected and its extension left alone.
- `syncQueryToCursor` -- Called during Up/Down navigation in search mode. Updates the search query to match the highlighted item's name and clears stale Filtered results so the search bar follows the cursor.
- `normalModeNavBinding(ch)` -- Maps `'h'` / `'j'` / `'k'` / `'l'` to their tcell arrow keys + title-glyph strings. Used by both `HandleUnifiedKey`'s SA=false branch and `HandleSearchKey`'s NavMode branch so the hjkl vocabulary is centralized.

### The `/` pop-up (`core/keys.go`)

`/` opens a small fzt of its own over whatever you are in, in the tree and the flat list alike: `OpenKeyPopup` pushes a `ContextKeys` context whose rows are `KeyActions`, the things the keys do at that moment. Each row is a verb (`Item.Fields[0]`, what its search matches), a description of what it does now (`Fields[1]`) and the keys that do it (`Item.Keys`, drawn as keycaps). `/` is never typed into a query; a text box an app took over (prompt mode, a rename) keeps it as text. In the pop-up, keys work as in any fzt; `/` again, Esc or Backspace on an empty search closes it; picking a row (Enter, Shift+Enter, `ClickKeyPopupRow`, or a click through `ClickUnifiedRowResult` from a host that draws the rows) closes it and does the row's action in the fzt underneath, which kept its query and cursor. A row with no key of its own (normal mode's "search", back to typing with the query kept) runs a function instead.

`KeyActions` asks each of `keyPresses` what it would do now (`unifiedEffect`, `flatEffect`) and groups the keys by what they do. Those mirror the handlers in `input.go` branch for branch, so a change to a key's behavior changes its effect function too: `TestKeyActionsListExactlyWhatActs` presses every key in a set of fixture states and fails when a key is listed and changes nothing, or changes something and isn't listed. `KeyPopupBox` places the pop-up in the frame (below the row it acts on, above it when there's no room, centered over a flat list); renderers draw it there and `ClickUnifiedRowResult` maps clicks through it, a click outside closing it. Shift+Backspace is fzt-terminal's key; `GoHome` is what it does, and the pop-up's "go to top" row calls it. `render.Session` reports the rows' keys (`VisibleRow.Keys`) and the open pop-up (`PromptState.KeyPopup`, `KeyPopupFor`) to frontends that draw rows themselves.

## ANSI Parsing

`core/ansi.go` provides `ParseANSI` (string -> `[]StyledRune` with tcell styles) and `StripANSI` (removes all escape sequences). Supports SGR attributes (bold, dim, italic, underline, reverse, strikethrough), standard/bright 16 colors, 256-color palette, and true color RGB.

`render/ansi.go` provides `MemScreen.ToANSI()` which serializes the headless grid as ANSI-escaped text. Maps tcell styles to SGR codes (16-color, 256-color, true color). Used by WASM/web consumers.

## Structured Data API

`render/session.go` exposes three methods for DOM-based frontends that skip ANSI rendering entirely:

- `GetVisibleRows()` -- Returns `[]VisibleRow` with name, description, depth, folder/selected/topMatch flags, and match indices.
- `GetPromptState()` -- Returns mode (search/nav), scope breadcrumbs, query, cursor position, ghost autocomplete text, and hint.
- `GetUIState()` -- Returns title, version, label, border flag, tree offset, and total visible count.

## Dependencies

- `github.com/gdamore/tcell/v2` -- Used for `tcell.Style`, `tcell.Key`, and color types (core key handling and ANSI parsing). Not used for terminal I/O.
- `gopkg.in/yaml.v3` -- YAML tree loading.

## Change Log

### 2026-12-03 (search finds folders no one opened, and ties keep the menu's order)

- A search's tie went to the row stored first, not the row higher in the menu: a folder a provider filled after the menu opened has its rows stored last, so they lost every tie wherever the folder sat. The search walks the menu's own order now (`DescendantsOf`/`DescendantsOfDepth` from the top, `descendants_of`/`descendants_of_depth` in Rust), the same for a menu loaded from YAML. `SearchedProvider` and `FillFolder` (`fill_folder`, `TreeProvider::searched_folders` in Rust) let a menu search a provider's folder before it is opened, listed afresh as each search starts; the Rust `terminal` loop does that loading as fzt-terminal's does. Nelson's at menu keeps alt-tab above `open` so typing a program's name switches to its window rather than starting it again; until now the windows weren't searched until alt-tab was opened. OpenProject FT-19.

### 2026-12-03 (cells measured by the uniseg crate)

- The Rust fzt measures cells with the uniseg crate (ordos/uniseg, uniseg v0.4.7 in Rust, by tag) in place of the copy of its grapheme and width half that fzt carried in `rust/src/uniseg.rs` and `rust/src/uniseg_tables.rs`. The crate has its own repository, since buildinfo and the other converted programs measure text too; it matched the Go uniseg on 210,581 inputs through every function. `rust/src/uniseg.rs` keeps fzt's `width`, `clusters` and `first_cluster` over it. OpenProject ATT-79.

### 2026-12-03 (the Rust fzt names its release as a git dependency)

- A Rust program taking fzt by git tag got `dev` as fzt's version, so its palette showed `ERROR: use go run ./build` where the Go fzt shows its module version: Cargo's checkout of a git dependency has no tag on its commit; only Cargo's own database, which the checkout is cloned from, has it. `rust/build.rs` reads that database's tags too, and `rust/tests/version.rs` builds a program taking fzt by tag and checks the version it sees. Found by the fzt-browser conversion (ATT-70), which worked around it in its own build. OpenProject FZT-83.

### 2026-12-03 (the renderer in Rust)

- The Rust crate draws: the renderer, the headless session and the full-screen terminal loop are in `rust/`, and every shared case records the screen at each step, which the Rust fzt draws byte for byte (4,000 screens in the recorded cases, and 20,000 fresh random cases matched before it landed). Drawing found one difference in the Rust engine: the `/` pop-up's "search" row set an empty title where the Go one sets its search glyph; a written case holds it now. It is what fzt-emoji, fzt-browser and fzt-picker move to Rust on, as fzt becomes Rust only (Nelson, ATT-52). OpenProject ATT-68.

### 2026-11-29 (hyphen matches space)

- A typed hyphen matches a hyphen or a space. The at menu's `string lab` entry (program `string-lab`) vanished when `string-lab` was typed, since no name or description held the hyphen, and tmux bindings whose long descriptions happened to contain the letters took the top rows. Menu names use either style (`guitar tabs`, `fisch-coach`), so which one a name uses can't be predicted. Nelson: "hypen and space could probably just be counted as equivalent, its ambiguous when one will be chosen over the other". Underscore is left out. OpenProject FZT2-9.

### 2026-11-18 (checklists)

- `Item.Checklist` makes a folder of checkboxes inside an ordinary menu: Enter ticks its rows, and a pick elsewhere returns the pick plus every ticked row. Built so any Claude session can hand Nelson a list of yes/no choices (the first: email senders to unsubscribe from). A whole-menu checklist with a separate finish command came first; Nelson: *"i was kinda thinking it was just one type of entry in an fzt picker, kinda like how a scope can be configured to be a tag scope, this would be a checkbox scope, with normal stuff around it"*. OpenProject FT-11.

### 2026-11-14 (Enter at rest)

- Every list rests on its first row with nothing typed, so Enter at once acts on it: a flat list (`Index` 0), and the tree view at the top and in a scoped view (`RestCursor`, called by every frontend in place of `TreeCursor = -1`). Nelson: with nothing typed Enter has no other use, so it was wasted; the repo picker should start in `D:\repos` on Enter. A scoped folder picker still rests on nothing, since Enter there picks the folder you are in (FZT-51), and inside a tree-view folder Enter already acted on its top match. Replaces the opt-in `Config.SelectFirst` of the same day. OpenProject FZTA-21.

### 2026-11-11 (the `/` pop-up)

- `/` opens a pop-up listing what each key does at that moment, with the keys as keycaps, searchable by verb, and picking a row does it. It replaces fixed key tables that went stale and the old `/` bindings (start search, leave normal mode), and `/` is no longer typed into a query. Tab completes and then steps through the ranking from the query as typed, Shift+Tab back; it no longer opens a folder outside a folder picker. Nelson: "a big part of what's missing ... a lot of shortcuts that i don't have an easy way to tell people about". OpenProject FZT2-4.

### 2026-11-01 (tags in YAML)

- A YAML entry's `tags` list loads into `Item.Tags`, `SerializeTree` writes it back, and the item editor has a `tags` property, so a menu stored as YAML/JSON (the at menu) can carry tags and an in-menu edit keeps them. OpenProject FZT-67.

### 2026-11-01 (name is a tag)

- In tag search an item's name counts as one of its tags. Typing a row's exact name (`move-window`, an alias, a key binding's note) found nothing when no tag matched it. Nelson: "it feels a little silly that a direct match for a result doesn't find it". OpenProject FZT-67.

### 2026-11-11 (a tag term only narrows)

- A tag-search word matches every row with a tag (or name) that starts with it, not the one closest tag, so a row leaves the results only once what is typed rules it out, and each added letter keeps a subset. A finished word's tags are locked in and don't match later words. `TagTerm.Tags` lists what a word matched; `Tag` is the shortest, which Tab completes to. Before this, `re` picked `repo` and `rel` a key binding named "Resize the pane left" by its scattered letters. Nelson: "lock in tags once they're typed ... 'br' will match every row that has a tag that fits the first two letters br". OpenProject FZT-80.

### 2026-11-11 (tag-default folders)

- `Item.TagDefault` marks a folder searched by tag once you are inside it, with tag mode off; `TagSearchOn(s)` is the one test for whether a query searches by tag, and the renderer's tag icon reads it too. fzt-automate sets it on the tmux folder, so Ctrl+B opens in tag search while the rest of the at menu searches by name. Nelson, on the `:tags` toggle: "not going to be the best experience depending on the situation". OpenProject TMUX-196, FZT-68.

### 2026-11-01 (tag terms narrow)

- A tag-search term resolves among the tags of the items the earlier terms left, not the whole pool. Typing `session f` in the tmux palette emptied the list until `fin`: `f` and `fi` each picked the closest tag anywhere, which no session row carried. OpenProject FZT-67.

### 2026-11-01 (tag search mode)

- `Config.TagMode` / `State.TagMode` and `Item.Tags`: an opt-in search where each term is a tag. It finds items by what they are rather than what they are called, such as tmux's `switch-client` under `session`, across several categories at once, which a single folder tree can't express without a folder for every combination. Off by default; the `:` palette toggles it. OpenProject FZT-67.

### 2026-10-30 (DirProvider follows links)

- `DirProvider` resolves a symlink or junction to its target, so a folder reached through one has children instead of reading as a file. On macOS `/d` is a symlink (synthetic.conf), and fzt-picker's folder picker could not see it or enter `/d/repos`. OpenProject TMUX-21.

### 2026-10-30 (host-drawn query box)

- `Config.HidePromptBar`: a host that already has a text box (nudge's chat input) draws the query there, from `GetPromptState`, and fzt-terminal's tree view skips its own search box. Nelson, on fzt in nudge: "use the chatbox that's being typed into, and get rid of our extra top text box". OpenProject FZT-58, NUDGE-2.

### 2026-10-29 (folder picker Enter)

- In a scoped-view folder picker, Enter picks the highlighted or typed folder instead of entering it. Picking one meant entering it and pressing Enter again with nothing highlighted, and Shift+Enter (which commits the cursor's item) didn't reach the picker. Nelson: in a folder picker Enter should send the folder; navigating in is Right, Space, Tab or a click. File pickers keep Enter-enters-folders, where folders are never the answer. OpenProject FZT-51.

### 2026-10-29 (scoped view)

- Added `Config.ScopedView` for fzt-picker. The picker expanded folders in place under everything above them, so a folder's contents could land below the window, and the cursor-follow scroll didn't bring them up. Now a folder replaces the view. `render.NewTreeSession` applies `FocusedDir` as `tui.Run` already did, so the popup picker honors the start folder an app asks for. `SyncTreeCursorToTopMatch` clears the cursor when nothing matches; before, the cursor stayed on the last match and Enter acted on an item the query no longer matched.

### 2026-10-18 (retire scoring CLI)

- Removed `cmd/fzt` (the scoring-only CLI) and stopped attaching binaries to releases. Since the 2026-04-07 split it had been shipped under the name `fzt`, so shell scripts piping a list into `fzt` expecting a picker got a ranker that read their flags as a query. The interactive CLI is restored in fzt-terminal's `cmd/fzt`; its `--filter "query"` covers the ranking use. Releases remain as module tags, now gated on `go build ./...` and `go test ./core/...`. Next version now comes from git tags, not releases: a bare `v0.2.74` tag with no release made the release-based count reuse it, attaching the IsDir release to the old commit (fixed by cutting v0.2.75).

### 2026-10-18 (Item.IsDir)

- Added `Item.IsDir`: a flat item that renders with the folder icon but stays a selectable leaf. `HasChildren` couldn't be reused because it also makes Enter push scope. Motivation: the `fzt` CLI's Tab-completion picker showed directories (`.\journal-biking`) with the file icon, because a piped list has no tree. The CLI sets it for lines that are directories on disk; fzt-terminal's renderer reads it.

### 2026-04-20

In `core/input.go`:

- `HandleSearchKey` Escape handler: first Escape with a non-empty query and `NavMode=false` now flips `NavMode=true` and preserves the query (the same transition the backtick binding already performed). Second Escape falls through to the existing clear-query cascade. Mirrors Vim's insert→normal gesture so Vim muscle memory carries over to fzt's search. Fixes #12.

### 2026-04-09

In `core/input.go`:

- Enter-on-folder fix: Enter on a folder the user is already scoped into is now a no-op (or triggers the folder's link URL if it has one). Prevents repeated `PushScope` stacking scope levels. Guard added in both `HandleTreeKey` and `HandleSearchKey` Enter handlers.
- `syncQueryToCursor`: New function. When navigating Up/Down in search mode, the search query updates to match the highlighted item's name and stale `Filtered` results are cleared. Makes the search bar follow the cursor in nav mode.

In `core/tree.go`:

- `TitleOverride` + `TitleStyle` fields on `State`: `TitleOverride` replaces the default console title when set. `TitleStyle` controls color (0=default cyan, 1=green success, 2=red error). Added `SetTitle`/`ClearTitle` methods that evict all ambient displays (`SyncTimerShown` etc.).
- `SyncIcon`, `SyncNextCheck`, `SyncTimerShown` fields on `State`: Infrastructure for background sync check. `SyncIcon` shows in top-right corner when sync is available. `SyncNextCheck` tracks next check timestamp. `SyncTimerShown` enables live countdown display.
- `JWTSecret`, `ConfigDir` fields on `State`: JWT secret sourced from OS credential store. `ConfigDir` for sync state files.
- `RecalcNameColWidth` removed: Column width is no longer recalculated globally after command injection. The description column now flows naturally with visible content.

In `core/config.go`:

- `Config.ConfigDir` added: Plumbed from automate `main.go` through to `State` for sync operations.
- `Config.InitialMenuVersion` added: Persisted menu version for conflict detection on save.

### 2026-04-10

In `core/model.go`:

- `ItemAction` struct: `{Type, Target}` replaces the old `Item.URL` string and `Item.Action` string with a single structured pointer (`*ItemAction`). Type is "url", "command", or "function"; Target is the value. nil = informational or folder.
- `IsProperty`, `PropertyOf`, `PropertyKey` fields on `Item`: Support temporary property items for inspect mode. `PropertyKey` values: "name", "description", "url", "action".

In `core/tree.go`:

- `EditMode`, `EditBuffer`, `EditTargetIdx`, `EditOrigName` fields on `State`: Edit mode infrastructure for rename/property editing.
- `Dirty`, `MenuVersion` fields on `State`: Track unsaved changes and current menu version for conflict detection.
- `InspectTargetIdx`, `InspectItemIdxs` fields on `State`: Inspect mode state — which item is being inspected and the indices of its temporary property items.
- `AddItemAfter`, `AddChildTo`: Insert items into the flat tree, updating parent Children arrays.
- `DeleteItem`: Soft-delete (hide) items and mark tree dirty.
- `CanDelete`: Prevents deleting items in the active scope chain.
- `SerializeTree`: Converts AllItems back to nested `[]interface{}` for API persistence. Decomposes `*ItemAction` into separate "url"/"action" keys for backwards-compatible JSON.

In `core/input.go`:

- `handleRenameKey`: New key handler for rename/property edit mode. Processes typing, backspace, Enter (confirm), Escape (cancel). Property edits update the parent item's fields or `*ItemAction`.
- Folder-URL checks updated: `item.URL != ""` → `item.Action != nil && item.Action.Type == "url"`.

In `core/yaml.go`:

- `entryToAction`: Converts YAML `url`/`action` strings into `*ItemAction`. URL takes precedence (type "url"). Keeps YAML format backwards-compatible.

In `render/session.go`:

- `SelectedURL` updated: Reads from `Action.Target` when `Action.Type == "url"` instead of the removed `Item.URL` field.
