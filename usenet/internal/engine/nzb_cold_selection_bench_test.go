package engine

import (
	"bytes"
	"compress/gzip"
	"context"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
)

// Include the first selected file's metadata, not just the index directory.
func BenchmarkNZBColdSelectedMetadata(b *testing.B) {
	var compressed bytes.Buffer
	gz := gzip.NewWriter(&compressed)
	if _, err := io.WriteString(gz, benchmarkNZBXML(1, 160000)); err != nil {
		b.Fatal(err)
	}
	if err := gz.Close(); err != nil {
		b.Fatal(err)
	}
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.Write(compressed.Bytes())
	}))
	defer srv.Close()
	cache := newNZBCache(b.TempDir())
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		store := NewStore(context.Background(), stalledBody{}, 32<<20)
		files, err := fetchNZB(context.Background(), srv.Client(), srv.URL, nil, store, true, cache, nil, "", "", nil)
		if err != nil || len(files) != 1 {
			store.Close()
			b.Fatal("cold open", err)
		}
		if err := files[0].loadSegments(); err != nil || len(files[0].segments) != 160000 {
			store.Close()
			b.Fatal("selected metadata", err)
		}
		if store.nzb == nil {
			store.Close()
			b.Fatal("cache not bound")
		}
		key := store.nzb.key
		store.Close()
		if !cache.remove(key) {
			b.Fatal("cache not removed between trials")
		}
	}
}
