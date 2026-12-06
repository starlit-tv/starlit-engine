package engine

import (
	"bytes"
	"context"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"github.com/starlit-tv/starlit-engine/usenet/internal/testsupport/nntpserver"
)

func TestTLSNZBAndNNTPStream(t *testing.T) {
	want := payload(2 << 20)
	xml, articles := fixture([]inputFile{{"movie.mkv", want, nil}})
	nzb := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		io.WriteString(w, xml)
	}))
	defer nzb.Close()
	roots := x509.NewCertPool()
	roots.AddCert(nzb.Certificate())
	provider, err := nntpserver.New(nntpserver.Config{
		Articles: articles, RequireAuth: true,
		TLSConfig: &tls.Config{Certificates: nzb.TLS.Certificates, MinVersion: tls.VersionTLS12},
	})
	if err != nil {
		t.Fatal(err)
	}
	defer provider.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	cfg := Config{AllowPrivateNetwork: true}
	endpoint := "nntps://fixture:synthetic@" + provider.Addr() + "/4"
	// The production factory must reject the same provider without its CA.
	untrusted, err := Providers([]string{endpoint}, cfg, x509.NewCertPool())
	if err != nil {
		t.Fatal(err)
	}
	if conn, err := untrusted[0].Factory(ctx); err == nil {
		conn.Close()
		t.Fatal("untrusted NNTPS certificate accepted")
	}
	token := RandomToken()
	app := NewServer(ctx, token, roots, nzb.Client())
	defer app.Close()
	srv := httptest.NewServer(app)
	defer srv.Close()
	body, _ := json.Marshal(OpenRequest{NZBURL: nzb.URL, Servers: []string{endpoint}, Config: cfg})
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, srv.URL+"/sessions", bytes.NewReader(body))
	if err != nil {
		t.Fatal(err)
	}
	req.Header.Set("Authorization", "Bearer "+token)
	resp, err := srv.Client().Do(req)
	if err != nil {
		t.Fatal(err)
	}
	var result struct{ Path string }
	decodeErr := json.NewDecoder(resp.Body).Decode(&result)
	resp.Body.Close()
	if resp.StatusCode != 200 || decodeErr != nil || result.Path == "" {
		t.Fatalf("encrypted open: status=%d decode=%v", resp.StatusCode, decodeErr)
	}
	req, err = http.NewRequestWithContext(ctx, http.MethodGet, srv.URL+result.Path, nil)
	if err != nil {
		t.Fatal(err)
	}
	req.Header.Set("Range", "bytes=12345-456789")
	resp, err = srv.Client().Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	got, err := io.ReadAll(resp.Body)
	if err != nil || resp.StatusCode != 206 || !bytes.Equal(got, want[12345:456790]) {
		t.Fatalf("encrypted range: status=%d bytes=%d err=%v", resp.StatusCode, len(got), err)
	}
}
