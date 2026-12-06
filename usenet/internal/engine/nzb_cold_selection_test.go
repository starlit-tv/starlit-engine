package engine

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

func TestColdSingleNZBReusesValidatedMetadataButWarmHitRemainsLazy(t *testing.T) {
	// Use a single ordinary file with multiple articles, independent of NNTP.
	xml, _ := fixture([]inputFile{{"movie.mkv", payload(300000), nil}})
	reference, err := ParseNZB(strings.NewReader(xml), nil)
	if err != nil {
		t.Fatal(err)
	}
	srv := serveNZB(t, xml)
	cache := newNZBCache(t.TempDir())
	store := NewStore(context.Background(), stalledBody{}, 32<<20)
	defer store.Close()
	files, err := fetchNZB(context.Background(), srv.Client(), srv.URL, nil, store, false, cache, nil, "", "", nil)
	if err != nil || len(files) != 1 {
		t.Fatalf("cold open: %v", err)
	}
	if files[0].cached == nil || !reflect.DeepEqual(files[0].segments, reference[0].segments) || !reflect.DeepEqual(files[0].prefix, reference[0].prefix) {
		t.Fatal("cold metadata was not retained exactly")
	}
	retained := &files[0].segments[0]
	if err := files[0].loadSegments(); err != nil {
		t.Fatal(err)
	}
	if &files[0].segments[0] != retained {
		t.Fatal("cold selection inflated the already validated record again")
	}
	key := store.nzb.key
	store.Close()
	warm := NewStore(context.Background(), stalledBody{}, 32<<20)
	defer warm.Close()
	files = cachedFiles(t, cache, key, warm)
	if len(files) != 1 || len(files[0].segments) != 0 {
		t.Fatal("cache hit no longer lazy")
	}
	if err := files[0].loadSegments(); err != nil || !reflect.DeepEqual(files[0].segments, reference[0].segments) {
		t.Fatalf("warm metadata: %v", err)
	}
	warm.Close()
	// Warm reads must still validate the persisted record. The optimization
	// only uses the current cold parse, not unchecked bytes from disk.
	path := filepath.Join(cache.dir, key+".nzb")
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	data[nzbIndexHeader] ^= 0xff
	if err := os.WriteFile(path, data, 0600); err != nil {
		t.Fatal(err)
	}
	bad := NewStore(context.Background(), stalledBody{}, 32<<20)
	defer bad.Close()
	files = cachedFiles(t, cache, key, bad)
	if err := files[0].loadSegments(); !errors.Is(err, errNZBIndex) {
		t.Fatalf("corrupt cached record accepted: %v", err)
	}
}

func TestColdNZBBindRejectsReplacedGeneration(t *testing.T) {
	xml, _ := fixture([]inputFile{{"movie.mkv", payload(1024), nil}})
	files, err := ParseNZB(strings.NewReader(xml), nil)
	if err != nil {
		t.Fatal(err)
	}
	cache, key := newNZBCache(t.TempDir()), strings.Repeat("a", 64)
	saveIndexed(t, cache, key, files)
	store := NewStore(context.Background(), stalledBody{}, 32<<20)
	defer store.Close()
	bound := cache.bindSaved(key, files, store, [32]byte{})
	if len(bound) != 1 || bound[0] != files[0] || store.nzb != nil || cache.active[key] != 0 {
		t.Fatal("replaced generation bound or left a live cache pin")
	}
}
