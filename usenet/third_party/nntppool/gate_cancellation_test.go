package nntppool

import (
	"context"
	"testing"
	"time"
)

func TestConnGateRejectsCancelledRequestsAndWakesWaiters(t *testing.T) {
	g := newConnGate(1, time.Second)
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	if g.enter(context.Background(), ctx) {
		t.Fatal("cancelled request admitted despite an available slot")
	}
	if !g.enter(context.Background(), context.Background()) {
		t.Fatal("initial slot not admitted")
	}
	defer g.exit()
	for range 100 {
		waitCtx, stop := context.WithCancel(context.Background())
		done := make(chan bool, 1)
		go func() { done <- g.enter(context.Background(), waitCtx) }()
		stop()
		select {
		case admitted := <-done:
			if admitted {
				t.Fatal("cancelled waiter admitted")
			}
		case <-time.After(time.Second):
			t.Fatal("cancelled waiter did not wake")
		}
	}
}
