package engine

import (
	"bytes"
	"context"
	"io"
	"testing"
	"time"

	"github.com/javi11/nntppool/v4"
)

type promotedRetryBody struct {
	started chan struct{}
	retry   chan struct{}
	data    []byte
}

func (c *promotedRetryBody) BodyStream(ctx context.Context, _ string, w io.Writer, meta ...func(nntppool.YEncMeta)) (*nntppool.ArticleBody, error) {
	select {
	case <-c.started:
		return nil, io.ErrUnexpectedEOF
	default:
		close(c.started)
	}
	select {
	case <-c.retry:
		return nil, io.ErrUnexpectedEOF
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

func (c *promotedRetryBody) BodyStreamPriority(_ context.Context, _ string, w io.Writer, meta ...func(nntppool.YEncMeta)) (*nntppool.ArticleBody, error) {
	meta[0](nntppool.YEncMeta{FileSize: int64(len(c.data))})
	_, err := w.Write(c.data)
	return &nntppool.ArticleBody{Encoding: nntppool.EncodingYEnc}, err
}

func TestPromotedPrefetchRetriesAsDemand(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	client := &promotedRetryBody{make(chan struct{}), make(chan struct{}), payload(1024)}
	store := NewStore(ctx, client, 4<<20)
	defer store.Close()
	speculative := store.acquire("promote@test", true)
	if speculative == nil {
		t.Fatal("speculative fetch rejected")
	}
	defer store.release(speculative)
	select {
	case <-client.started:
	case <-ctx.Done():
		t.Fatal("speculative fetch did not start")
	}
	demand := store.acquire("promote@test", false)
	defer store.release(demand)
	if demand != speculative {
		t.Fatal("demand started a second article")
	}
	close(client.retry)
	got := make([]byte, len(client.data))
	if _, err := demand.metadata(ctx); err != nil {
		t.Fatal(err)
	}
	if n, err := demand.readAt(ctx, got, 0); err != nil || n != len(got) || !bytes.Equal(got, client.data) {
		t.Fatalf("promoted retry: n=%d err=%v", n, err)
	}
}
