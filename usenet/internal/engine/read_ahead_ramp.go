package engine

// Small, discontinuous extractor reads often probe a header or tail before
// playback settles. Keep those probes from occupying the entire provider pool.
// The existing byte and memory budgets still bound the mature read window.
const (
	coldReadAhead       = 1
	sequentialWarmBytes = 32 << 10
)

type readAheadRamp struct {
	nextOffset int64
	delivered  int64
}

func (r *readAheadRamp) limit(offset int64, ahead int) int {
	if offset != r.nextOffset {
		r.delivered = 0
	}
	if r.delivered < sequentialWarmBytes {
		return min(ahead, coldReadAhead)
	}
	return ahead
}

func (r *readAheadRamp) advance(offset int64, n int) {
	if offset != r.nextOffset {
		r.delivered = 0
	}
	r.nextOffset = offset + int64(n)
	r.delivered = min(sequentialWarmBytes, r.delivered+int64(n))
}

func (r *readAheadRamp) reset() {
	*r = readAheadRamp{}
}
