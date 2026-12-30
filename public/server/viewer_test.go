package server

import (
	"net"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"testing"
	"time"
)

func TestViewerHandoff(t *testing.T) {
	s, err := New(Config{PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: 40000, UDPMax: 40001, Key: "group", AdminKey: "admin"})
	if err != nil {
		t.Fatal(err)
	}
	const id = "001234567"
	dev := &device{id: id, pwHash: sha("a+#&% ="), onlineSince: time.Now()}
	s.online[id] = dev
	s.known[id] = knownRecord{Name: "office", SecretHash: "never disclose"}
	s.known["999999999"] = knownRecord{Name: "offline"}
	h := s.Handler()
	send := func(path, key string, form url.Values) *httptest.ResponseRecorder {
		method := "GET"
		if form != nil {
			method = "POST"
		}
		r := httptest.NewRequest(method, "https://example.org"+path, strings.NewReader(form.Encode()))
		r.Header.Set("Origin", "https://example.org")
		r.Header.Set("Content-Type", "application/x-www-form-urlencoded")
		r.Header.Set("X-TR-Key", key)
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		return w
	}
	if send("/_api/peers", "", nil).Code != 403 || send("/_api/devices", "group", nil).Code != 403 {
		t.Fatal("device list authorization")
	}
	hidden := send("/_api/peers", "group", nil)
	if hidden.Code != 200 || strings.TrimSpace(hidden.Body.String()) != `{"devices":[]}` {
		t.Fatal("sharing disabled", hidden.Code, hidden.Body)
	}
	if admin := send("/_api/devices", "admin", nil); admin.Code != 200 || !strings.Contains(admin.Body.String(), "offline") {
		t.Fatal("admin inventory unavailable")
	}
	s.cfg.AdminKey = ""
	if send("/_api/devices", "group", nil).Code != 403 {
		t.Fatal("registration key bypassed disabled sharing")
	}
	s.cfg.ShareDevices = true
	if send("/_api/devices", "group", nil).Code != 403 {
		t.Fatal("sharing must not grant admin access")
	}
	peers := send("/_api/peers", "group", nil)
	if peers.Code != 200 || !strings.Contains(peers.Body.String(), `"online":true`) || !strings.Contains(peers.Body.String(), `"online":false`) || !strings.Contains(peers.Body.String(), "office") || !strings.Contains(peers.Body.String(), "offline") || strings.Contains(peers.Body.String(), "never disclose") {
		t.Fatal(peers.Body)
	}
	issue := func() string {
		w := send("/_login", "", url.Values{"id": {id}, "password": {"a+#&% ="}, "handoff": {"1"}})
		if w.Code != 200 || w.Body.Len() != 48 || w.Header().Get("Set-Cookie") != "" {
			t.Fatal("issue", w.Code)
		}
		return w.Body.String()
	}
	use := func(token string) *httptest.ResponseRecorder {
		return send("/_open", "", url.Values{"ticket": {token}})
	}
	token := issue()
	w := use(token)
	if w.Code != 303 || w.Header().Get("Location") != "/" || len(w.Result().Cookies()) != 1 || !w.Result().Cookies()[0].HttpOnly || !w.Result().Cookies()[0].Secure {
		t.Fatal("exchange", w.Code)
	}
	if use(token).Code != 401 {
		t.Fatal("replay")
	}
	token = issue()
	s.tickets[token] = loginTicket{dev, time.Now().Add(-time.Minute)}
	if use(token).Code != http.StatusUnauthorized {
		t.Fatal("expiry")
	}
	token = issue()
	delete(s.online, id)
	if use(token).Code != 401 {
		t.Fatal("stale device")
	}
}

func TestClientIPAndSeparateRateLimitBuckets(t *testing.T) {
	r := httptest.NewRequest(http.MethodPost, "/_login", nil)
	r.RemoteAddr = "127.0.0.1:43210"
	r.Header.Set("X-Real-IP", "203.0.113.9")
	if got := clientIP(r); got != "203.0.113.9" {
		t.Fatalf("loopback proxy clientIP = %q, want 203.0.113.9", got)
	}

	rExt := httptest.NewRequest(http.MethodPost, "/_login", nil)
	rExt.RemoteAddr = "198.51.100.2:43210"
	rExt.Header.Set("X-Real-IP", "203.0.113.9")
	if got := clientIP(rExt); got != "198.51.100.2" {
		t.Fatalf("external clientIP = %q, want 198.51.100.2", got)
	}

	s := &Server{fails: map[string]*failCount{}}
	for i := 0; i < maxFails; i++ {
		s.fail("login", r)
	}
	if !s.limited("login", r) {
		t.Fatal("expected login bucket to be limited")
	}
	if s.limited("reg", r) {
		t.Fatal("login failures must not rate-limit registration bucket")
	}
}
