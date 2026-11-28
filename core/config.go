package core

// Config holds all options derived from CLI flags.
//
// Key relationships:
//   - TreeMode is a renderer flag (consumed by fzt-terminal tui package, not the engine).
//     Tiered enables hierarchical scoring (depth penalty, ancestor matching) in the engine.
//     TreeMode implies Tiered in practice — all tree-mode callers also set Tiered.
//   - SearchCols overrides Nth for scoring. Nth restricts which fields are searched in flat mode.
//     Description fields (index 1+) are always searchable at the desc tier regardless of either.
//   - FrontendName/Version/Commands are set by the ecosystem layer (fzt-terminal ApplyConfig).
//     They drive the two-level `:` command palette structure in InjectCommandFolder.
type Config struct {
	Layout       string // "reverse" (prompt at top) or "default" (prompt at bottom). Renderer-only.
	Border       bool   // draw box border around the TUI. Renderer-only.
	HeaderLines  int    // number of leading items treated as column headers (not scored)
	Nth          []int  // 1-based field indices for search scope in flat mode. Fallback for SearchCols.
	AcceptNth    []int  // 1-based field indices to include in the output string on selection
	Prompt       string // custom prompt prefix string
	Delimiter    string // field delimiter for ParseLines (e.g. "\t")
	Tiered       bool   // enable hierarchical scoring: depth penalty, ancestor matching, scope-based search pools
	DepthPenalty int    // per-level penalty subtracted from Name tier score (relative to current scope).
	SearchCols   []int  // 1-based: restricts which fields qualify for the Name tier. Overrides Nth for scoring.
	ShowScores   bool   // annotate filter output with raw scores (debugging)
	ANSI         bool   // preserve ANSI escape codes from input in StyledFields
	Title        string // border title text
	TitlePos     string // title position within border
	TreeMode     bool   // renderer flag: use drawUnified (tree view). Not read by the engine.
	Label        string // secondary label shown in the border (top-left, e.g. user name)
	SearchDepth  int    // 0 = unlimited, N = search only N levels deep from current scope
	// Frontend identity — populated by ecosystem layer (fzt-terminal ApplyConfig), not the engine.
	FrontendName     string        // e.g. "automate", "homepage" — shown as "X ctl" scope title
	FrontendVersion  string        // displayed via "version > on" in the : palette
	FrontendCommands []CommandItem // registered commands for the first level of the : palette
	InitialDisplay   string        // mapped to State.IdentityLabel — shown via "whoami > on" in : palette
	// HidePalette suppresses the `:` command palette entirely. The palette
	// items aren't injected into the tree at all — no `:` row at root, and
	// typing `:` won't reach any palette commands since they aren't in
	// AllItems for search to find. Set by consumers where the palette is
	// meaningless to the current user — e.g. unauthenticated homepage
	// visitors for whom "edit"/"logout" make no sense.
	HidePalette bool
	// HidePromptBar leaves the search box out of the tree view: the host
	// draws the query in its own text box, from Session.GetPromptState, and
	// keeps sending keys to the session. Renderer-only.
	HidePromptBar bool
	// FitHeight draws the tree view no taller than it needs (FitRows,
	// at most the host's height), so a short list leaves no empty rows
	// in its box: the session's frame is that many rows, for a host that
	// places the box by its bottom row (at-claude's menu over its composer).
	FitHeight bool
	// ShowPanel reserves PanelRows rows above the search box for State.Panel,
	// the latest command result (fzt-automate --popup). Renderer layout, and
	// the click row math here, account for it.
	ShowPanel   bool
	FoldersOnly bool // folders are the selectable items — Enter on an already-scoped folder returns "select:" instead of no-op
	// ScopedView shows only the folder you are in. Entering a folder replaces
	// the view with its children instead of expanding it in place, Left goes
	// up a level, and search covers the folder's direct children. With
	// FoldersOnly, Enter picks a folder instead of entering it (the cursor's
	// folder, the top match, or with neither the folder you are in), and
	// Right, Space, Tab or a click goes in.
	ScopedView bool
	// TagMode starts the session in tag search (State.TagMode): each query
	// term resolves to the closest tag in the search pool, and the results are
	// the items carrying every resolved tag, as a flat list. A pool with no
	// tags, or a query starting with ':', is searched as usual.
	TagMode bool
	EnvTags []string // environment capabilities (e.g. "terminal", "wasm", "browser") — items with DisplayCondition are shown only if their tag is in this set
	// Provider for lazy tree loading (e.g. DirProvider for file picker mode).
	// PushScope calls Provider.LoadChildren when entering a folder with no loaded children.
	Provider   TreeProvider
	FocusedDir string // path to pre-expand on startup when using Provider (e.g. current working directory)
	// StartFolder is the folder the menu opens inside, by name from the root
	// (["tmux"]), as if the user had entered it; backing out reaches the root.
	// The renderer applies it with EnterFolder once the tree is complete.
	StartFolder        []string
	ConfigDir          string // directory containing sync state files (.last-sync-check, .identity, identities.json, cache)
	InitialMenuVersion int    // persisted menu version for conflict detection on save
	// Self-update target — consumed by fzt-terminal's RunUpdate when the
	// user triggers ::update in the core palette. Each consumer binary
	// (fzt-automate, fzt-picker, fzt) points at its own GitHub releases
	// so the update pulls the right asset. Empty strings fall back to
	// the fzt defaults for backward compat.
	UpdateRepo        string // "owner/name", e.g. "romaine-life/fzt-automate"
	UpdateAssetPrefix string // release asset prefix, e.g. "fzt-automate" (builds "-<os>-<arch>[.exe]")
	UpdateBinaryName  string // on-disk final name, e.g. "fzt-automate"
}
