package engine

import (
	"bytes"
	"context"
	"io"
	"testing"
)

func TestReadAheadRampTracksDeliveredContiguousBytes(t *testing.T) {
	var ramp readAheadRamp
	if got := ramp.limit(0, 16); got != coldReadAhead {
		t.Fatalf("cold window = %d", got)
	}
	ramp.advance(0, sequentialWarmBytes/2)
	if got := ramp.limit(sequentialWarmBytes/2, 16); got != coldReadAhead {
		t.Fatalf("probe window = %d", got)
	}
	ramp.advance(sequentialWarmBytes/2, sequentialWarmBytes/2)
	if got := ramp.limit(sequentialWarmBytes, 16); got != 16 {
		t.Fatalf("mature window = %d", got)
	}
	if got := ramp.limit(10<<20, 16); got != coldReadAhead {
		t.Fatalf("cold random seek window = %d", got)
	}
	ramp.reset()
	if got := ramp.limit(0, 0); got != 0 {
		t.Fatalf("disabled read-ahead = %d", got)
	}
}

func TestSmallProbeDoesNotOccupyFullReadAhead(t *testing.T) {
	const segmentSize = 768 << 10
	want := payload(20 * segmentSize)
	sizes := make([]int, 20)
	for i := range sizes {
		sizes[i] = segmentSize
	}
	files, store, _ := setup(t, []inputFile{{"probe.mkv", want, sizes}}, 0, 16, 4)
	r := files[0].Reader(context.Background(), 16)
	defer r.Close()
	prefix := make([]byte, 32<<10)
	if _, err := io.ReadFull(r, prefix); err != nil || !bytes.Equal(prefix, want[:len(prefix)]) {
		t.Fatalf("probe: %v", err)
	}
	if len(r.leases) > 1+coldReadAhead {
		t.Fatalf("probe reserved %d articles", len(r.leases))
	}
	rest := make([]byte, 256<<10)
	if _, err := io.ReadFull(r, rest); err != nil || !bytes.Equal(rest, want[len(prefix):len(prefix)+len(rest)]) {
		t.Fatalf("sequential read: %v", err)
	}
	if len(r.leases) <= 1+coldReadAhead {
		// A single large read may cross the warm threshold in its last chunk.
		// The next sequential read must admit the mature window.
		if _, err := io.ReadFull(r, prefix); err != nil {
			t.Fatal(err)
		}
	}
	if len(r.leases) <= 1+coldReadAhead {
		t.Fatal("sequential playback never widened its window")
	}
	// A seek inside the old window must retire the now-obsolete speculative
	// leases immediately, rather than waiting for the next article boundary.
	if _, err := r.Seek(2*segmentSize, io.SeekStart); err != nil {
		t.Fatal(err)
	}
	if len(r.leases) > 1+coldReadAhead {
		t.Fatalf("in-window seek kept %d leases", len(r.leases))
	}
	if _, err := r.Seek(19*segmentSize, io.SeekStart); err != nil {
		t.Fatal(err)
	}
	if _, err := io.ReadFull(r, prefix); err != nil || !bytes.Equal(prefix, want[19*segmentSize:19*segmentSize+len(prefix)]) {
		t.Fatalf("seek: %v", err)
	}
	if len(r.leases) > 1+coldReadAhead {
		t.Fatalf("seek did not bound its window: %d", len(r.leases))
	}
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.allocated > store.limit {
		t.Fatal("article memory budget exceeded")
	}
}
