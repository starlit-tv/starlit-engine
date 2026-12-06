package engine

// Keep a single freshly validated file's layout rather than inflate the same
// record immediately after writing it. The caller has verified the saved
// directory generation; all records in a pack and all spilled files remain
// lazy. A later cache hit still validates the stored record normally.
func reuseColdSingleFile(bound, parsed []*File) bool {
	if len(bound) != 1 || len(parsed) != 1 {
		return false
	}
	source, dest := parsed[0], bound[0]
	record := dest.cached.record
	if source.damaged != nil || len(source.segments) == 0 ||
		len(source.segments) != record.Count || source.Index != record.Index ||
		source.Name != record.Name || source.order != record.Order ||
		source.size != record.Size || source.password != record.Password ||
		len(source.prefix) != record.Count+1 {
		return false
	}
	dest.segments, dest.prefix = source.segments, source.prefix
	return true
}
