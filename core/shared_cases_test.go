package core

import (
	"encoding/json"
	"math/rand/v2"
	"os"
	"path/filepath"
	"reflect"
	"runtime"
	"testing"
)

// The cases in testdata/paths and testdata/ansi hold what this fzt answers
// for path handling (Go's filepath, which ItemFullPath, ExpandToPath and the
// providers go through) and ANSI parsing; the Rust fzt replays them
// (rust/tests/shared_cases.rs). FZT_CASES_RECORD=1 writes them again; without
// it this test checks the Go side still answers them. Path answers depend on
// the system, so each system's file is recorded on it: windows.json on
// Windows, unix.json elsewhere.

type pathCase struct {
	Path      string    `json:"path"`
	Clean     string    `json:"clean"`
	Split     [2]string `json:"split"`
	Dir       string    `json:"dir"`
	Base      string    `json:"base"`
	SplitPath []string  `json:"splitPath"`
}

type joinCase struct {
	Elems []string `json:"elems"`
	Join  string   `json:"join"`
}

type pathFile struct {
	About string     `json:"about"`
	Paths []pathCase `json:"paths"`
	Joins []joinCase `json:"joins"`
}

// styledRune is a parsed character: the character, then tcell's numbers for
// its foreground and background and its attributes.
type styledRune [4]any

type ansiCase struct {
	In    string       `json:"in"`
	Strip string       `json:"strip"`
	Runes []styledRune `json:"runes"`
}

type ansiFile struct {
	About string     `json:"about"`
	Cases []ansiCase `json:"cases"`
}

// pathInputs are paths worth asking about: drives, UNC shares, device
// paths, dots, doubled and mixed separators, then random ones.
func pathInputs() []string {
	in := []string{
		"", ".", "..", "/", `\`, "//", `\\`, "a", "a/b", `a\b`, "a/b/", `a\b\`, "/a", `\a`,
		"C:", `C:\`, "C:/", `C:\a`, "C:a", `C:\a\b\..\c`, `C:\..\a`, `c:a\..\..\b`, `D:\repos\my-homepage`,
		`D:\repos\fzt\.claude`, `\\host\share`, `\\host\share\`, `\\host\share\a\b`, `//host/share/a`,
		`\\.\C:\a`, `\\?\C:\a\..\b`, `\??\C:\x`, `\\.\UNC\host\share\a`, `a/../c:`, `a/../c:/x`, "foo:bar", "foo:bar/",
		"/home/user", "/home/user/../x", "abc/./def", "abc//def", "./a", "../a", "a/..", "a/../..", `\\NelsonNAS\files`,
		"/a/../??/b", `C:\Users\Nelson\AppData\Local`, `C:\Program Files\at-home`, "d/repos", "/d/repos", "ü/ö", `C:\ü\.\ö`,
	}
	r := rand.New(rand.NewPCG(1, 2))
	parts := []string{"a", "b", "C:", "c:", ".", "..", "/", `\`, "//", `\\`, "?", "??", "UNC", ":", "ü", " ", "x.y"}
	for range 3000 {
		s := ""
		for range r.IntN(8) {
			s += parts[r.IntN(len(parts))]
		}
		in = append(in, s)
	}
	return in
}

func joinInputs() [][]string {
	in := [][]string{
		{}, {""}, {"", ""}, {"a", "b"}, {"a", ""}, {"", "b"}, {"/", "a"}, {"C:", "a"}, {`C:\`, "a"}, {"C:", `\a`},
		{"C:", "", "b"}, {`\\host\share`, "a"}, {`\`, "??", "a"}, {`\\`, "a", "b"}, {"D:", "repos"}, {`D:\`, "repos", "fzt"},
		{"/", "home", "user"}, {"a/", "/b"}, {"x", "..", "..", "y"},
	}
	r := rand.New(rand.NewPCG(3, 4))
	parts := []string{"a", "b", "C:", "C:\\", "", ".", "..", "/", `\`, "//", `\\`, "??", ":", "x/y", `x\y`, "ü"}
	for range 1500 {
		var e []string
		for range r.IntN(5) {
			e = append(e, parts[r.IntN(len(parts))])
		}
		in = append(in, e)
	}
	return in
}

func ansiInputs() []string {
	in := []string{
		"", "plain", "\x1b[0m", "\x1b[1mbold\x1b[22m", "\x1b[38;5;229mx\x1b[0m", "\x1b[38;2;57;186;230mbuild\x1b[39m!",
		"\x1b[48;2;1;2;3mx", "\x1b[31;42;1;4;7mx\x1b[24;27;23mx", "\x1b[91m\x1b[101mx", "\x1b[38;5mx", "\x1b[38;2;1;2mx",
		"\x1b[38;5;300mx", "\x1b[38;2;300;-1;256mx", "\x1b[99999999999999999999mx", "\x1b[38;5;99999999999999999999mx",
		"\x1b[2Kx", "\x1b]0;title\x07x", "\x1b]8;;http://a\x1b\\link\x1b]8;;\x1b\\", "\x1b(Bx", "\x1b)0x", "\x1b",
		"\x1b[", "\x1b[12", "\x1b]unterminated", "x\x1by", "\x1b[;;1;mx", "\x1b[;mx", "\x1b[0;mx", "\x1b[3;23mx",
		"ü\x1b[1m→\x1b[0m✓", "\x1b[2;22mx", "\x1b[39;49mx", "\x1b[30m\x1b[37m\x1b[40m\x1b[47m\x1b[90m\x1b[97m\x1b[100m\x1b[107mx",
	}
	r := rand.New(rand.NewPCG(5, 6))
	parts := []string{"\x1b", "[", "]", "(", ")", ";", "m", "K", "H", "\x07", `\`, "0", "1", "2", "3", "4", "5", "7", "8",
		"9", "22", "38", "48", "39", "49", "97", "107", "255", "a", "Z", " ", "ü", "✓", "38;5;", "38;2;", "\x1b["}
	for range 2000 {
		s := ""
		for range r.IntN(12) {
			s += parts[r.IntN(len(parts))]
		}
		in = append(in, s)
	}
	return in
}

func recordPaths() pathFile {
	f := pathFile{About: "Go's filepath answers on " + runtime.GOOS + " (Clean, Split, Dir, Base, Join) and fzt's splitPath, recorded by core/shared_cases_test.go; the Rust fzt replays them (rust/tests/shared_cases.rs). Generated: record again rather than edit."}
	for _, p := range pathInputs() {
		d, b := filepath.Split(p)
		f.Paths = append(f.Paths, pathCase{
			Path: p, Clean: filepath.Clean(p), Split: [2]string{d, b}, Dir: filepath.Dir(p), Base: filepath.Base(p),
			SplitPath: splitPath(filepath.Clean(p)),
		})
	}
	for _, e := range joinInputs() {
		f.Joins = append(f.Joins, joinCase{Elems: e, Join: filepath.Join(e...)})
	}
	return f
}

func recordANSI() ansiFile {
	f := ansiFile{About: "fzt's StripANSI and ParseANSI answers, recorded by core/shared_cases_test.go; the Rust fzt replays them (rust/tests/shared_cases.rs). Colours are tcell's numbers. Generated: record again rather than edit."}
	for _, s := range ansiInputs() {
		c := ansiCase{In: s, Strip: StripANSI(s), Runes: []styledRune{}}
		for _, sr := range ParseANSI(s) {
			fg, bg, attrs := sr.Style.Decompose()
			c.Runes = append(c.Runes, styledRune{string(sr.Char), uint64(fg), uint64(bg), int(attrs)})
		}
		f.Cases = append(f.Cases, c)
	}
	return f
}

func pathsFileName() string {
	if runtime.GOOS == "windows" {
		return "windows.json"
	}
	return "unix.json"
}

func TestSharedPathAndANSICases(t *testing.T) {
	files := []struct {
		path string
		got  any
		want any
	}{
		{filepath.Join("..", "testdata", "paths", pathsFileName()), recordPaths(), &pathFile{}},
		{filepath.Join("..", "testdata", "ansi", "cases.json"), recordANSI(), &ansiFile{}},
	}
	for _, f := range files {
		if os.Getenv("FZT_CASES_RECORD") != "" {
			data, err := marshalLines(f.got)
			if err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(filepath.Dir(f.path), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(f.path, append(data, '\n'), 0o644); err != nil {
				t.Fatal(err)
			}
			continue
		}
		data, err := os.ReadFile(f.path)
		if os.IsNotExist(err) {
			t.Logf("%s: not recorded on this system", f.path)
			continue
		}
		if err != nil {
			t.Fatal(err)
		}
		if err := json.Unmarshal(data, f.want); err != nil {
			t.Fatal(err)
		}
		got, _ := json.Marshal(f.got)
		want, _ := json.Marshal(f.want)
		var g, w any
		_ = json.Unmarshal(got, &g)
		_ = json.Unmarshal(want, &w)
		if !reflect.DeepEqual(g, w) {
			t.Errorf("%s: the Go fzt no longer answers as recorded; record again with FZT_CASES_RECORD=1", f.path)
		}
	}
}

// marshalLines writes a case file with one case per line, so a file of
// thousands stays small and a change to one case is one line of a diff.
func marshalLines(v any) ([]byte, error) {
	data, err := json.Marshal(v)
	if err != nil {
		return nil, err
	}
	var top map[string]json.RawMessage
	if err := json.Unmarshal(data, &top); err != nil {
		return nil, err
	}
	out := []byte("{\n")
	first := true
	for _, k := range []string{"about", "paths", "joins", "cases"} {
		raw, ok := top[k]
		if !ok {
			continue
		}
		if !first {
			out = append(out, ",\n"...)
		}
		first = false
		name, _ := json.Marshal(k)
		out = append(out, ' ')
		out = append(out, name...)
		out = append(out, ": "...)
		var list []json.RawMessage
		if json.Unmarshal(raw, &list) != nil {
			out = append(out, raw...)
			continue
		}
		out = append(out, "[\n"...)
		for i, item := range list {
			out = append(out, "  "...)
			out = append(out, item...)
			if i < len(list)-1 {
				out = append(out, ',')
			}
			out = append(out, '\n')
		}
		out = append(out, " ]"...)
	}
	return append(out, "\n}"...), nil
}
