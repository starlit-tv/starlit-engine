package engine

import (
	"context"
	"errors"
	"net/http"
	"testing"
)

func TestPublicPlaintextRejectedBeforeDial(t *testing.T) {
	for _, host := range []string{"example.com", "8.8.8.8", "localhost"} {
		for _, private := range []bool{false, true} {
			if err := checkPlaintextEndpoint(host, private); !errors.Is(err, errInsecureTransport) {
				t.Fatalf("plaintext %s allowed: %v", host, err)
			}
			p, err := Providers([]string{"nntp://" + host + "/1"}, Config{AllowPrivateNetwork: private}, nil)
			if err != nil {
				t.Fatal(err)
			}
			if conn, err := p[0].Factory(context.Background()); conn != nil || !errors.Is(err, errInsecureTransport) {
				t.Fatalf("insecure NNTP dial: %v", err)
			}
			client := nzbHTTPClient(http.DefaultClient, private)
			_, err = FetchNZB(context.Background(), client, "http://"+host+"/nzb", nil, nil, true)
			client.CloseIdleConnections()
			if !errors.Is(err, errInsecureTransport) {
				t.Fatalf("insecure NZB fetch: %v", err)
			}
		}
	}
}

func TestPlaintextRequiresExplicitLocalOptIn(t *testing.T) {
	for _, host := range []string{"127.0.0.1", "::1", "192.168.1.1"} {
		if err := checkPlaintextEndpoint(host, true); err != nil {
			t.Fatal(err)
		}
		if !errors.Is(checkPlaintextEndpoint(host, false), errPrivateNetwork) {
			t.Fatalf("unapproved local plaintext: %s", host)
		}
	}
	if !errors.Is(checkPlaintextEndpoint("169.254.169.254", true), errPrivateNetwork) {
		t.Fatal("link-local endpoint allowed")
	}
}
