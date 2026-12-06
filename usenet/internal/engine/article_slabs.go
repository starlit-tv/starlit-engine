package engine

// Keep a small, bounded set of reusable size classes. Usenet articles often
// contain 768 KiB of payload: power-of-two rounding wastes a quarter of every
// 1 MiB slab. Finer classes save memory without one allocation class per byte.
func articleSlabSize(size int64) int {
	quantum := int64(64 << 10)
	switch {
	case size > 4<<20:
		quantum = 1 << 20
	case size > 1<<20:
		quantum = 256 << 10
	}
	return int((size + quantum - 1) / quantum * quantum)
}
