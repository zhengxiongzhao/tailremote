package agent

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
)

func TestDiscoverLocalHostViaAPIAndSettings(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	t.Setenv("TAILREMOTE_SETTINGS_PATH", settingsPath)

	// 1. Fallback to settings.json when local.key is absent.
	if err := os.WriteFile(settingsPath, []byte(`{"directNetwork":{"enabled":true,"port":7445,"token":"TOKSET"}}`), 0o600); err != nil {
		t.Fatal(err)
	}
	addr, tok, err := DiscoverLocalHost(dir, 7442)
	if err != nil || addr != "127.0.0.1:7445" || tok != "TOKSET" {
		t.Fatalf("settings fallback got (%q, %q, %v)", addr, tok, err)
	}

	// 2. Local API discovery auto-enables Direct Network when disabled.
	const localKey = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
	if err := os.WriteFile(filepath.Join(dir, "local.key"), []byte(localKey+"\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	enabled := false
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("X-TailRemote-Local") != localKey {
			http.Error(w, "forbidden", http.StatusForbidden)
			return
		}
		switch r.URL.Path {
		case "/api/status":
			_ = json.NewEncoder(w).Encode(map[string]any{
				"direct": map[string]any{"enabled": enabled, "port": 7444, "token": "TOKAPI"},
			})
		case "/api/direct":
			if !strings.HasPrefix(r.Header.Get("Origin"), "http://127.0.0.1:") {
				http.Error(w, "bad origin", http.StatusForbidden)
				return
			}
			enabled = true
			_ = json.NewEncoder(w).Encode(map[string]any{"enabled": true, "port": 7444, "token": "TOKAPI"})
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()
	u, _ := url.Parse(srv.URL)
	port, _ := strconv.Atoi(u.Port())

	addr, tok, err = DiscoverLocalHost(dir, port)
	if err != nil || addr != "127.0.0.1:7444" || tok != "TOKAPI" || !enabled {
		t.Fatalf("local API discovery got (%q, %q, %v, enabled=%v)", addr, tok, err, enabled)
	}
}

func TestDetectPlatformOmarchy(t *testing.T) {
	state := t.TempDir()
	if err := os.MkdirAll(filepath.Join(state, "omarchy", "current"), 0o755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("XDG_STATE_HOME", state)
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())
	got := DetectPlatform()
	if got != "linux/omarchy" && got != "darwin" && got != "windows" {
		t.Fatalf("unexpected platform %q", got)
	}
}
