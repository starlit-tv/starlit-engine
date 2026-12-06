package engine

import (
	"bytes"
	"context"
	"io"
	"testing"
)

func TestArticleSlabClasses(t *testing.T) {
	for _, tc := range []struct {
		size int64
		want int
	}{
		{1, 64 << 10}, {64 << 10, 64 << 10},
		{730019, 768 << 10}, {768 << 10, 768 << 10},
		{(1 << 20) + 1, 1280 << 10},
		{(4 << 20) + 1, 5 << 20}, {maxArticleBytes, maxArticleBytes},
	} {
		if got := articleSlabSize(tc.size); got != tc.want {
			t.Fatalf("size %d: slab %d, want %d", tc.size, got, tc.want)
		}
	}
}

func TestOrdinaryArticlesRetainedWithoutPowerOfTwoPadding(t *testing.T) {
	const size = 768 << 10
	want := payload(8 * size)
	sizes := make([]int, 8)
	for i := range sizes {
		sizes[i] = size
	}
	files, store, provider := setup(t, []inputFile{{"cache.mkv", want, sizes}}, 0, 4, 4)
	store.limit = 8 * size
	for range 2 {
		r := files[0].Reader(context.Background(), 0)
		got, err := io.ReadAll(r)
		r.Close()
		if err != nil || !bytes.Equal(got, want) {
			t.Fatalf("cached payload: bytes=%d err=%v", len(got), err)
		}
	}
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.allocated != 8*size || provider.Counters().Bodies != 8 {
		t.Fatalf("allocated=%d BODY calls=%d", store.allocated, provider.Counters().Bodies)
	}
}
