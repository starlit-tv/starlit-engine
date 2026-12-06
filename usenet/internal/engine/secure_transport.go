package engine

import (
	"errors"
	"net/http"
	"net/netip"
)

var errInsecureTransport = errors.New("public Usenet providers and NZB endpoints require TLS")

// Plaintext is restricted to explicit, permitted local numeric endpoints.
// A hostname cannot bypass this check by changing its DNS resolution.
func checkPlaintextEndpoint(host string, allowPrivate bool) error {
	ip, err := netip.ParseAddr(host)
	if err != nil || allowedAddress(ip, false) {
		return errInsecureTransport
	}
	if !allowPrivate || !allowedAddress(ip, true) {
		return errPrivateNetwork
	}
	return nil
}

type secureNZBTransport struct {
	*http.Transport
	allowPrivate bool
}

func (t secureNZBTransport) RoundTrip(req *http.Request) (*http.Response, error) {
	if req.URL.Scheme != "https" {
		if err := checkPlaintextEndpoint(req.URL.Hostname(), t.allowPrivate); err != nil {
			return nil, err
		}
	}
	return t.Transport.RoundTrip(req)
}
