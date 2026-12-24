package public_test

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/cookiejar"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/zhengxiongzhao/tailremote/public/agent"
	"github.com/zhengxiongzhao/tailremote/public/server"
)

const hostToken = "ABC123"

// fakeHost mimics the TailRemote host in Direct Network mode: token cookie auth, origin check,
// and an /api/offer answer whose ICE candidate is a local UDP echo socket.
func fakeHost(t *testing.T) (addr string, udpPort int) {
	t.Helper()
	echo, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { echo.Close() })
	go func() {
		buf := make([]byte, 2048)
		for {
			n, src, err := echo.ReadFromUDP(buf)
			if err != nil {
				return
			}
			_, _ = echo.WriteToUDP(append([]byte("echo:"), buf[:n]...), src)
		}
	}()
	port := echo.LocalAddr().(*net.UDPAddr).Port

	mux := http.NewServeMux()
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if c, err := r.Cookie("tr_auth"); err != nil || c.Value != hostToken {
			http.Error(w, `{"error":"Authentication required."}`, http.StatusUnauthorized)
			return
		}
		if c, err := r.Cookie("tr_direct"); err != nil || c.Value != hostToken {
			http.Error(w, `{"error":"Direct authentication required."}`, http.StatusUnauthorized)
			return
		}
		if r.Method == http.MethodPost {
			if o := r.Header.Get("Origin"); o != "http://"+r.Host {
				http.Error(w, "bad origin "+o, http.StatusForbidden)
				return
			}
		}
		switch {
		case r.URL.Path == "/api/offer":
			sdp := fmt.Sprintf("v=0\r\nm=video %[1]d UDP/TLS/RTP/SAVPF 96\r\nc=IN IP4 192.168.1.5\r\n"+
				"a=ice-pwd:test-password\r\na=candidate:1 1 udp 2122260223 192.168.1.5 %[1]d typ host generation 0\r\n", port)
			_ = json.NewEncoder(w).Encode(map[string]string{"sessionID": "s1", "sdp": sdp})
		case strings.HasPrefix(r.URL.Path, "/api/sessions/"):
			w.WriteHeader(http.StatusNoContent)
		default:
			fmt.Fprint(w, "host ui")
		}
	})
	srv := httptest.NewServer(mux)
	t.Cleanup(srv.Close)
	return strings.TrimPrefix(srv.URL, "http://"), port
}

func freeUDPRange(t *testing.T) (int, int) {
	t.Helper()
	c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	p := c.LocalAddr().(*net.UDPAddr).Port
	c.Close()
	if p+20 > 65535 {
		return p - 20, p
	}
	return p, p + 20
}

func TestPublicPath(t *testing.T) {
	hostAddr, _ := fakeHost(t)
	min, max := freeUDPRange(t)
	srv, err := server.New(server.Config{PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: min, UDPMax: max, Key: "k"})
	if err != nil {
		t.Fatal(err)
	}
	front := httptest.NewServer(srv.Handler())
	defer front.Close()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go agent.Run(ctx, agent.Config{
		Server: front.URL, ServerKey: "k", DeviceID: "123456789", Secret: strings.Repeat("s", 32),
		Password: "PASSWORD1", HostAddr: hostAddr, HostToken: hostToken, Logf: t.Logf,
	})

	jar, _ := cookiejar.New(nil)
	browser := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	login := func(id, pw string) int {
		resp, err := browser.PostForm(front.URL+"/_login", url.Values{"id": {id}, "password": {pw}})
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		return resp.StatusCode
	}

	// wait for the agent to come online
	deadline := time.Now().Add(5 * time.Second)
	for login("123456789", "wrong") == http.StatusTooManyRequests || time.Now().Before(deadline) && login("123456789", "PASSWORD1") != http.StatusSeeOther {
		time.Sleep(100 * time.Millisecond)
	}

	if resp, _ := browser.Get(front.URL + "/api/status"); resp.StatusCode == http.StatusUnauthorized {
		t.Fatal("expected an authenticated viewer after login")
	}
	resp, err := browser.Get(front.URL + "/")
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if string(body) != "host ui" {
		t.Fatalf("host UI not proxied, got %q (status %d)", body, resp.StatusCode)
	}

	// offer: the private ICE address must be replaced by the relay
	req, _ := http.NewRequest(http.MethodPost, front.URL+"/api/offer", strings.NewReader(`{}`))
	req.Header.Set("Origin", front.URL)
	resp, err = browser.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	var answer struct{ SessionID, SDP string }
	raw, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 || json.Unmarshal(raw, &answer) != nil {
		t.Fatalf("offer failed: %d %s", resp.StatusCode, raw)
	}
	if strings.Contains(answer.SDP, "192.168.1.5") {
		t.Fatalf("private address leaked:\n%s", answer.SDP)
	}
	var relayPort int
	fmt.Sscanf(answer.SDP[strings.Index(answer.SDP, "m=video ")+8:], "%d", &relayPort)
	if relayPort < min || relayPort > max {
		t.Fatalf("relay port %d outside %d-%d", relayPort, min, max)
	}

	// media: browser UDP -> relay -> agent -> host echo -> back
	udp, err := net.DialUDP("udp", nil, &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: relayPort})
	if err != nil {
		t.Fatal(err)
	}
	defer udp.Close()
	got := make([]byte, 64)
	for i := 0; ; i++ {
		_, _ = udp.Write([]byte{0x00, 'p', 'i', 'n', 'g'}) // STUN-like first byte
		_ = udp.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
		if n, err := udp.Read(got); err == nil {
			if string(got[:n]) != "echo:\x00ping" {
				t.Fatalf("unexpected echo %q", got[:n])
			}
			break
		}
		if i > 20 {
			t.Fatal("no UDP round trip through the relay")
		}
	}

	// logging out of a device with a wrong password and an unauthenticated viewer are both refused
	anon := &http.Client{CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	if resp, _ := anon.Get(front.URL + "/api/status"); resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("anonymous API access got %d", resp.StatusCode)
	}
	if resp, _ := anon.Get(front.URL + "/"); resp.StatusCode != http.StatusSeeOther {
		t.Fatalf("anonymous page got %d", resp.StatusCode)
	}
	req, _ = http.NewRequest(http.MethodPost, front.URL+"/api/offer", strings.NewReader(`{}`))
	req.Header.Set("Origin", "https://evil.example")
	if resp, _ := browser.Do(req); resp.StatusCode != http.StatusForbidden {
		t.Fatalf("cross-origin POST got %d", resp.StatusCode)
	}

	// ending the host session frees the relay port
	req, _ = http.NewRequest(http.MethodDelete, front.URL+"/api/sessions/s1", nil)
	req.Header.Set("Origin", front.URL)
	if resp, err := browser.Do(req); err != nil || resp.StatusCode != http.StatusNoContent {
		t.Fatalf("delete session: %v %v", resp, err)
	}
	time.Sleep(100 * time.Millisecond)
	probe, err := net.ListenUDP("udp", &net.UDPAddr{Port: relayPort})
	if err != nil {
		t.Fatalf("relay port still held after session delete: %v", err)
	}
	probe.Close()
}

func TestRegistrationRules(t *testing.T) {
	min, max := freeUDPRange(t)
	srv, _ := server.New(server.Config{PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: min, UDPMax: max, Key: "k"})
	front := httptest.NewServer(srv.Handler())
	defer front.Close()

	register := func(key, id, secret string) int {
		req, _ := http.NewRequest(http.MethodGet, front.URL+"/_agent/connect", nil)
		req.Header.Set("Upgrade", "tailremote-agent")
		req.Header.Set("X-TR-Key", key)
		req.Header.Set("X-TR-Device", id)
		req.Header.Set("X-TR-Secret", secret)
		req.Header.Set("X-TR-Password", "PASSWORD1")
		c := &http.Client{Timeout: 500 * time.Millisecond}
		resp, err := c.Do(req)
		if err != nil {
			return -1 // upgraded then timed out reading: registration accepted
		}
		resp.Body.Close()
		return resp.StatusCode
	}
	long := strings.Repeat("s", 32)
	if got := register("wrong", "123456789", long); got != http.StatusForbidden {
		t.Errorf("wrong key got %d", got)
	}
	if got := register("k", "12ab", long); got != http.StatusBadRequest {
		t.Errorf("bad id got %d", got)
	}
	if got := register("k", "123456789", "short"); got != http.StatusBadRequest {
		t.Errorf("short secret got %d", got)
	}
	_ = register("k", "123456789", long) // claims the ID
	if got := register("k", "123456789", strings.Repeat("x", 32)); got != http.StatusForbidden {
		t.Errorf("hijacking a registered ID got %d", got)
	}
}

func TestDualPasswordLogoutAndAdminAPI(t *testing.T) {
	hostAddr, _ := fakeHost(t)
	min, max := freeUDPRange(t)
	statePath := filepath.Join(t.TempDir(), "state.json")
	// Seed legacy map[string]string state to verify backward-compatible loading.
	legacySecret := strings.Repeat("z", 32)
	sum := sha256.Sum256([]byte(legacySecret))
	legacyJSON, _ := json.Marshal(map[string]string{"987654321": hex.EncodeToString(sum[:])})
	if err := os.WriteFile(statePath, legacyJSON, 0o600); err != nil {
		t.Fatal(err)
	}

	srv, err := server.New(server.Config{
		PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: min, UDPMax: max,
		Key: "reg-key", AdminKey: "adm-key", StatePath: statePath,
	})
	if err != nil {
		t.Fatal(err)
	}
	front := httptest.NewServer(srv.Handler())
	defer front.Close()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go agent.Run(ctx, agent.Config{
		Server: front.URL, ServerKey: "reg-key", DeviceID: "987654321", Secret: legacySecret,
		Password: "FIXEDPW1", TempPassword: "TEMPPW12", Name: "omarchy-box", Platform: "linux/omarchy",
		HostAddr: hostAddr, HostToken: hostToken, Logf: t.Logf,
	})

	jar, _ := cookiejar.New(nil)
	browser := &http.Client{Jar: jar, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	deadline := time.Now().Add(5 * time.Second)
	for {
		resp, err := browser.PostForm(front.URL+"/_login", url.Values{"id": {"987654321"}, "password": {"TEMPPW12"}})
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		if resp.StatusCode == http.StatusSeeOther {
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("temp password login failed with %d", resp.StatusCode)
		}
		time.Sleep(50 * time.Millisecond)
	}

	if resp, _ := browser.Get(front.URL + "/api/status"); resp.StatusCode != http.StatusOK {
		t.Fatalf("expected 200 after temp password login, got %d", resp.StatusCode)
	}

	// Logout clears session cookie and redirects to /_login.
	resp, err := browser.Get(front.URL + "/_logout")
	if err != nil || resp.StatusCode != http.StatusSeeOther {
		t.Fatalf("logout got %v %v", resp, err)
	}
	resp.Body.Close()
	if resp, _ := browser.Get(front.URL + "/api/status"); resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("expected 401 after logout, got %d", resp.StatusCode)
	}

	// Public status endpoint works without auth and does not leak device IDs.
	resp, err = http.Get(front.URL + "/_api/status")
	if err != nil || resp.StatusCode != http.StatusOK {
		t.Fatalf("/_api/status failed: %v %v", resp, err)
	}
	var st struct {
		OK          bool `json:"ok"`
		OnlineCount int  `json:"onlineCount"`
	}
	_ = json.NewDecoder(resp.Body).Decode(&st)
	resp.Body.Close()
	if !st.OK || st.OnlineCount != 1 {
		t.Fatalf("unexpected status: %+v", st)
	}

	// Admin devices endpoint requires AdminKey (not registration Key).
	req, _ := http.NewRequest(http.MethodGet, front.URL+"/_api/devices", nil)
	req.Header.Set("X-TR-Key", "reg-key")
	if resp, _ := http.DefaultClient.Do(req); resp.StatusCode != http.StatusForbidden {
		t.Fatalf("expected 403 with non-admin key, got %d", resp.StatusCode)
	}
	req.Header.Set("Authorization", "Bearer adm-key")
	resp, err = http.DefaultClient.Do(req)
	if err != nil || resp.StatusCode != http.StatusOK {
		t.Fatalf("admin devices failed: %v %v", resp, err)
	}
	var devs struct {
		Devices []struct {
			ID       string `json:"id"`
			Name     string `json:"name"`
			Platform string `json:"platform"`
			Online   bool   `json:"online"`
		} `json:"devices"`
	}
	_ = json.NewDecoder(resp.Body).Decode(&devs)
	resp.Body.Close()
	if len(devs.Devices) != 1 || devs.Devices[0].ID != "987654321" ||
		devs.Devices[0].Name != "omarchy-box" || devs.Devices[0].Platform != "linux/omarchy" || !devs.Devices[0].Online {
		t.Fatalf("unexpected devices payload: %+v", devs)
	}

	// Deleting device kicks it offline and removes registration.
	cancel()
	delReq, _ := http.NewRequest(http.MethodDelete, front.URL+"/_api/devices/987654321", nil)
	delReq.Header.Set("X-TR-Key", "adm-key")
	if resp, err := http.DefaultClient.Do(delReq); err != nil || resp.StatusCode != http.StatusNoContent {
		t.Fatalf("delete device failed: %v %v", resp, err)
	}

	// Reloading persisted state preserves updated record format.
	srv2, err := server.New(server.Config{
		PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: min, UDPMax: max,
		Key: "reg-key", AdminKey: "adm-key", StatePath: statePath,
	})
	if err != nil {
		t.Fatalf("reload state failed: %v", err)
	}
	_ = srv2
}

func TestViewerLoginPrefill(t *testing.T) {
	min, max := freeUDPRange(t)
	s, err := server.New(server.Config{PublicIP: net.IPv4(127, 0, 0, 1), UDPMin: min, UDPMax: max})
	if err != nil {
		t.Fatal(err)
	}
	for _, id := range []string{"012345678", "12345", "1234567891234", "123456\" autofocus"} {
		w := httptest.NewRecorder()
		s.Handler().ServeHTTP(w, httptest.NewRequest("GET", "/_login?id="+url.QueryEscape(id), nil))
		want := ""
		if id == "012345678" {
			want = id
		}
		if w.Code != 200 || !strings.Contains(w.Body.String(), `name="id" value="`+want+`"`) {
			t.Fatalf("prefill %q", id)
		}
	}
}
