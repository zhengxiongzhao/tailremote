// Package server is the public TailRemote rendezvous server.
// Agents dial in over a yamux tunnel; viewers log in with device ID + password
// and get the host web UI proxied through the tunnel, with WebRTC media relayed over UDP.
package server

import (
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/http"
	"net/url"
	"os"
	"regexp"
	"sort"
	"strings"
	"sync"
	"time"

	"github.com/hashicorp/yamux"
)

const (
	cookieName   = "trs"
	sessionTTL   = 12 * time.Hour
	maxFails     = 5
	failWindow   = time.Minute
	maxRelaysDev = 4
)

var idPattern = regexp.MustCompile(`^[0-9]{6,12}$`)

type Config struct {
	ShareDevices bool
	PublicIP     net.IP // address browsers use for media; written into SDP answers
	UDPMin       int
	UDPMax       int
	Key          string // optional shared registration key (RustDesk-style); empty means open registration
	AdminKey     string // independent admin API key
	StatePath    string // JSON file holding device ID -> secret hash; empty keeps it in memory
	Logf         func(format string, args ...any)
}

type knownRecord struct {
	SecretHash string    `json:"secretHash"`
	Name       string    `json:"name,omitempty"`
	Platform   string    `json:"platform,omitempty"`
	LastSeen   time.Time `json:"lastSeen,omitempty"`
}

type Server struct {
	cfg     Config
	started time.Time

	mu       sync.Mutex
	known    map[string]knownRecord
	online   map[string]*device
	tickets  map[string]loginTicket
	sessions map[string]viewerSession
	fails    map[string]*failCount
}

type viewerSession struct {
	deviceID string
	expires  time.Time
}

type failCount struct {
	n     int
	since time.Time
}

func New(cfg Config) (*Server, error) {
	if cfg.PublicIP == nil {
		return nil, errors.New("PublicIP is required")
	}
	if cfg.UDPMin <= 0 || cfg.UDPMax < cfg.UDPMin || cfg.UDPMax > 65535 {
		return nil, errors.New("invalid UDP port range")
	}
	if cfg.Logf == nil {
		cfg.Logf = func(string, ...any) {}
	}
	s := &Server{
		cfg:      cfg,
		started:  time.Now().UTC(),
		known:    map[string]knownRecord{},
		online:   map[string]*device{},
		tickets:  map[string]loginTicket{},
		sessions: map[string]viewerSession{},
		fails:    map[string]*failCount{},
	}
	if cfg.StatePath != "" {
		raw, err := os.ReadFile(cfg.StatePath)
		switch {
		case err == nil:
			var recs map[string]knownRecord
			if err := json.Unmarshal(raw, &recs); err == nil && hasKnownRecords(recs) {
				s.known = recs
			} else {
				var legacy map[string]string
				if err2 := json.Unmarshal(raw, &legacy); err2 == nil {
					for id, h := range legacy {
						s.known[id] = knownRecord{SecretHash: h}
					}
				} else if err != nil {
					return nil, fmt.Errorf("read %s: %w", cfg.StatePath, err)
				} else {
					s.known = recs
				}
			}
		case !errors.Is(err, os.ErrNotExist):
			return nil, err
		}
	}
	return s, nil
}

func hasKnownRecords(m map[string]knownRecord) bool {
	for _, r := range m {
		if r.SecretHash != "" {
			return true
		}
	}
	return len(m) == 0
}

func sha(s string) string {
	sum := sha256.Sum256([]byte(s))
	return hex.EncodeToString(sum[:])
}

func equal(a, b string) bool { return subtle.ConstantTimeCompare([]byte(a), []byte(b)) == 1 }

func randomHex(n int) string {
	buf := make([]byte, n)
	if _, err := rand.Read(buf); err != nil {
		panic(err) // the OS entropy source failing is unrecoverable
	}
	return hex.EncodeToString(buf)
}

func (s *Server) saveLocked() error {
	if s.cfg.StatePath == "" {
		return nil
	}
	raw, _ := json.Marshal(s.known)
	tmp := s.cfg.StatePath + ".tmp"
	if err := os.WriteFile(tmp, raw, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, s.cfg.StatePath)
}

func cleanMeta(v string) string {
	v = strings.TrimSpace(v)
	out := make([]byte, 0, len(v))
	for i := 0; i < len(v) && len(out) < 64; i++ {
		if v[i] >= 0x20 && v[i] != 0x7f {
			out = append(out, v[i])
		}
	}
	return string(out)
}

func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("/_agent/connect", s.handleAgentConnect)
	mux.HandleFunc("/_login", s.handleLogin)
	mux.HandleFunc("/_open", s.handleOpen)
	mux.HandleFunc("/_api/peers", s.handleAPIDevices)
	mux.HandleFunc("/_logout", s.handleLogout)
	mux.HandleFunc("/_api/status", s.handleAPIStatus)
	mux.HandleFunc("/_api/devices", s.handleAPIDevices)
	mux.HandleFunc("/_api/devices/", s.handleAPIDeviceByID)
	mux.HandleFunc("/", s.handleViewer)
	return mux
}

// ---- agent side ----

func (s *Server) handleAgentConnect(w http.ResponseWriter, r *http.Request) {
	if !strings.EqualFold(r.Header.Get("Upgrade"), "tailremote-agent") {
		http.Error(w, "upgrade required", http.StatusUpgradeRequired)
		return
	}
	id := r.Header.Get("X-TR-Device")
	secret := r.Header.Get("X-TR-Secret")
	password := r.Header.Get("X-TR-Password")
	tempPassword := r.Header.Get("X-TR-Temp-Password")
	name := cleanMeta(r.Header.Get("X-TR-Name"))
	platform := cleanMeta(r.Header.Get("X-TR-Platform"))
	if !idPattern.MatchString(id) || len(secret) < 16 || (len(password) < 6 && len(tempPassword) < 6) {
		http.Error(w, "invalid registration", http.StatusBadRequest)
		return
	}
	if s.cfg.Key != "" && !equal(r.Header.Get("X-TR-Key"), s.cfg.Key) {
		http.Error(w, "bad server key", http.StatusForbidden)
		return
	}
	if s.limited("reg", r) {
		http.Error(w, "too many attempts", http.StatusTooManyRequests)
		return
	}

	s.mu.Lock()
	stored, seen := s.known[id]
	if seen && !equal(stored.SecretHash, sha(secret)) {
		s.mu.Unlock()
		s.fail("reg", r)
		http.Error(w, "device ID is registered with another secret", http.StatusForbidden)
		return
	}
	prev := stored
	rec := knownRecord{
		SecretHash: sha(secret),
		Name:       name,
		Platform:   platform,
		LastSeen:   time.Now().UTC(),
	}
	s.known[id] = rec
	if err := s.saveLocked(); err != nil {
		if !seen {
			delete(s.known, id)
		} else {
			s.known[id] = prev
		}
		s.mu.Unlock()
		http.Error(w, "cannot persist registration", http.StatusInternalServerError)
		return
	}
	s.mu.Unlock()

	hj, ok := w.(http.Hijacker)
	if !ok {
		http.Error(w, "hijack unsupported", http.StatusInternalServerError)
		return
	}
	conn, rw, err := hj.Hijack()
	if err != nil {
		return
	}
	_, _ = rw.WriteString("HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: tailremote-agent\r\n\r\n")
	if rw.Flush() != nil {
		conn.Close()
		return
	}
	sess, err := yamux.Client(conn, nil) // the server opens streams toward the agent, so it is the yamux client
	if err != nil {
		conn.Close()
		return
	}
	var pwHash, tempHash string
	if len(password) >= 6 {
		pwHash = sha(password)
	}
	if len(tempPassword) >= 6 {
		tempHash = sha(tempPassword)
	}
	dev := newDevice(s, id, name, platform, pwHash, tempHash, sess)
	s.mu.Lock()
	old := s.online[id]
	s.online[id] = dev
	s.mu.Unlock()
	if old != nil {
		old.close()
	}
	s.cfg.Logf("device %s online", id)
	<-sess.CloseChan()
	dev.close()
	s.mu.Lock()
	if s.online[id] == dev {
		delete(s.online, id)
		if rec, ok := s.known[id]; ok {
			rec.LastSeen = time.Now().UTC()
			s.known[id] = rec
			_ = s.saveLocked()
		}
	}
	s.mu.Unlock()
	s.cfg.Logf("device %s offline", id)
}

// ---- viewer side ----

func clientIP(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	if ip := net.ParseIP(host); ip != nil && ip.IsLoopback() {
		if realIP := strings.TrimSpace(r.Header.Get("X-Real-IP")); realIP != "" {
			if parsed := net.ParseIP(realIP); parsed != nil {
				return parsed.String()
			}
		}
		if xff := r.Header.Get("X-Forwarded-For"); xff != "" {
			first, _, _ := strings.Cut(xff, ",")
			if parsed := net.ParseIP(strings.TrimSpace(first)); parsed != nil {
				return parsed.String()
			}
		}
	}
	return host
}

func (s *Server) limited(bucket string, r *http.Request) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	key := bucket + ":" + clientIP(r)
	f := s.fails[key]
	if f == nil {
		return false
	}
	if time.Since(f.since) > failWindow {
		delete(s.fails, key)
		return false
	}
	return f.n >= maxFails
}

func (s *Server) fail(bucket string, r *http.Request) {
	s.mu.Lock()
	defer s.mu.Unlock()
	key := bucket + ":" + clientIP(r)
	f := s.fails[key]
	if f == nil || time.Since(f.since) > failWindow {
		f = &failCount{since: time.Now()}
		s.fails[key] = f
	}
	f.n++
}

const loginPage = `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>TailRemote</title>
<style>
:root{color-scheme:light dark}
body{font:15px/1.5 system-ui,-apple-system,sans-serif;max-width:24rem;margin:14vh auto;padding:0 1rem}
h2{margin:0 0 1rem;font-size:1.35rem}
input,button{width:100%%;padding:.72rem .8rem;margin:.35rem 0;font:inherit;box-sizing:border-box;border-radius:8px;border:1px solid #8884}
button{background:#2563eb;color:#fff;border:0;font-weight:600;cursor:pointer}
.e{color:#dc2626;min-height:1.2em;font-size:.9rem}
.rec{margin-top:1.2rem;display:flex;flex-wrap:wrap;gap:.4rem}
.chip{width:auto;padding:.3rem .65rem;font-size:.85rem;background:#8882;color:inherit;border:1px solid #8884}
</style>
<h2>TailRemote</h2>
<form method="post" action="/_login">
<input id="did" name="id" value="%s" inputmode="numeric" placeholder="Device ID" autocomplete="username" required>
<input name="password" type="password" placeholder="Access password" autocomplete="current-password" required>
<button>Connect</button>
</form><p class="e">%s</p>
<div id="rec" class="rec"></div>
<script>
if(document.getElementById('did').value)document.querySelector('input[name=password]').focus();
try{
  var k='tr_recent_ids',ids=JSON.parse(localStorage.getItem(k)||'[]'),box=document.getElementById('rec'),inp=document.getElementById('did');
  if(Array.isArray(ids))ids.slice(0,6).forEach(function(id){if(/^[0-9]{6,12}$/.test(id)){var b=document.createElement('button');b.type='button';b.className='chip';b.textContent=id;b.onclick=function(){inp.value=id};box.appendChild(b)}});
  document.querySelector('form').addEventListener('submit',function(){var v=inp.value.trim();if(/^[0-9]{6,12}$/.test(v)){var next=[v].concat((Array.isArray(ids)?ids:[]).filter(function(x){return x!==v})).slice(0,6);localStorage.setItem(k,JSON.stringify(next))}});
}catch(e){}
</script>`

func (s *Server) handleLogin(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	w.Header().Set("Referrer-Policy", "no-referrer")
	r.Body = http.MaxBytesReader(w, r.Body, 4096)
	id := strings.TrimSpace(r.FormValue("id"))
	if !idPattern.MatchString(id) {
		id = ""
	}
	if r.Method == http.MethodGet {
		fmt.Fprintf(w, loginPage, id, "")
		return
	}
	if r.Method != http.MethodPost {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	deny := func(code int, msg string) {
		w.WriteHeader(code)
		fmt.Fprintf(w, loginPage, id, msg)
	}
	if s.limited("login", r) {
		deny(http.StatusTooManyRequests, "Too many attempts. Try again in a minute.")
		return
	}
	password := r.PostFormValue("password")
	s.mu.Lock()
	dev := s.online[id]
	s.mu.Unlock()
	pwHash := sha(password)
	ok := dev != nil && ((dev.pwHash != "" && equal(pwHash, dev.pwHash)) ||
		(dev.tempPwHash != "" && equal(pwHash, dev.tempPwHash)))
	// Offline and wrong-password cases share one message so device IDs cannot be probed.
	if !ok {
		s.fail("login", r)
		deny(http.StatusUnauthorized, "Device offline or wrong credentials.")
		return
	}
	if r.PostFormValue("handoff") == "1" {
		s.issueTicket(w, dev)
		return
	}
	s.startViewer(w, r, id)
}

func (s *Server) startViewer(w http.ResponseWriter, r *http.Request, id string) {
	token := randomHex(24)
	now := time.Now()
	s.mu.Lock()
	for k, vs := range s.sessions {
		if now.After(vs.expires) {
			delete(s.sessions, k)
		}
	}
	s.sessions[token] = viewerSession{deviceID: id, expires: time.Now().Add(sessionTTL)}
	s.mu.Unlock()
	http.SetCookie(w, &http.Cookie{
		Name: cookieName, Value: token, Path: "/", HttpOnly: true, SameSite: http.SameSiteStrictMode,
		Secure: r.TLS != nil || r.Header.Get("X-Forwarded-Proto") == "https", MaxAge: int(sessionTTL.Seconds()),
	})
	http.Redirect(w, r, "/", http.StatusSeeOther)
}

func (s *Server) handleLogout(w http.ResponseWriter, r *http.Request) {
	if c, err := r.Cookie(cookieName); err == nil {
		s.mu.Lock()
		delete(s.sessions, c.Value)
		s.mu.Unlock()
	}
	http.SetCookie(w, &http.Cookie{
		Name: cookieName, Value: "", Path: "/", HttpOnly: true, SameSite: http.SameSiteStrictMode,
		Secure: r.TLS != nil || r.Header.Get("X-Forwarded-Proto") == "https", MaxAge: -1,
	})
	http.Redirect(w, r, "/_login", http.StatusSeeOther)
}

func (s *Server) isAdmin(r *http.Request) bool {
	key := s.cfg.AdminKey
	if key == "" {
		return false
	}
	if equal(r.Header.Get("X-TR-Key"), key) {
		return true
	}
	auth := r.Header.Get("Authorization")
	if strings.HasPrefix(auth, "Bearer ") {
		return equal(strings.TrimPrefix(auth, "Bearer "), key)
	}
	return false
}

func (s *Server) handleAPIStatus(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	s.mu.Lock()
	onlineCount := len(s.online)
	relays := 0
	for _, d := range s.online {
		relays += d.relayCount()
	}
	s.mu.Unlock()
	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(map[string]any{
		"ok":           true,
		"onlineCount":  onlineCount,
		"activeRelays": relays,
		"uptimeSec":    int64(time.Since(s.started).Seconds()),
	})
}

type deviceInfo struct {
	ID           string     `json:"id"`
	Name         string     `json:"name,omitempty"`
	Platform     string     `json:"platform,omitempty"`
	Online       bool       `json:"online"`
	OnlineSince  *time.Time `json:"onlineSince,omitempty"`
	LastSeen     *time.Time `json:"lastSeen,omitempty"`
	ActiveRelays int        `json:"activeRelays"`
}

func (s *Server) handleAPIDevices(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	peers := r.URL.Path == "/_api/peers"
	w.Header().Set("Cache-Control", "no-store")
	if peers && (s.cfg.Key == "" || !equal(r.Header.Get("X-TR-Key"), s.cfg.Key)) || !peers && !s.isAdmin(r) {
		http.Error(w, "forbidden", http.StatusForbidden)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	if peers && !s.cfg.ShareDevices {
		_ = json.NewEncoder(w).Encode(map[string]any{"devices": []deviceInfo{}})
		return
	}
	s.mu.Lock()
	list := make([]deviceInfo, 0, len(s.known))
	for id, rec := range s.known {
		info := deviceInfo{ID: id, Name: rec.Name, Platform: rec.Platform}
		if !rec.LastSeen.IsZero() {
			t := rec.LastSeen
			info.LastSeen = &t
		}
		if dev := s.online[id]; dev != nil {
			info.Online = true
			t := dev.onlineSince
			info.OnlineSince = &t
			info.ActiveRelays = dev.relayCount()
		}
		if peers {
			info.LastSeen = nil
			info.OnlineSince = nil
			info.ActiveRelays = 0
		}
		list = append(list, info)
	}
	s.mu.Unlock()
	sort.Slice(list, func(i, j int) bool {
		if peers && list[i].Online != list[j].Online {
			return list[i].Online
		}
		return list[i].ID < list[j].ID
	})
	_ = json.NewEncoder(w).Encode(map[string]any{"devices": list})
}

func (s *Server) handleAPIDeviceByID(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodDelete {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	if !s.isAdmin(r) {
		http.Error(w, "forbidden", http.StatusForbidden)
		return
	}
	id := strings.TrimPrefix(r.URL.Path, "/_api/devices/")
	if !idPattern.MatchString(id) {
		http.Error(w, "invalid device id", http.StatusBadRequest)
		return
	}
	s.mu.Lock()
	dev := s.online[id]
	delete(s.online, id)
	delete(s.known, id)
	_ = s.saveLocked()
	s.mu.Unlock()
	if dev != nil {
		dev.close()
	}
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) deviceFor(r *http.Request) *device {
	c, err := r.Cookie(cookieName)
	if err != nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	vs, ok := s.sessions[c.Value]
	if !ok || time.Now().After(vs.expires) {
		delete(s.sessions, c.Value)
		return nil
	}
	return s.online[vs.deviceID]
}

func sameOrigin(r *http.Request) bool {
	switch r.Method {
	case http.MethodGet, http.MethodHead, http.MethodOptions:
		return true
	}
	origin := r.Header.Get("Origin")
	if origin == "" {
		return false
	}
	u, err := url.Parse(origin)
	return err == nil && u.Host == r.Host
}

func (s *Server) handleViewer(w http.ResponseWriter, r *http.Request) {
	if strings.HasPrefix(r.URL.Path, "/_agent") {
		http.NotFound(w, r)
		return
	}
	dev := s.deviceFor(r)
	if dev == nil {
		if strings.HasPrefix(r.URL.Path, "/api/") {
			http.Error(w, `{"error":"Authentication required."}`, http.StatusUnauthorized)
			return
		}
		http.Redirect(w, r, "/_login", http.StatusSeeOther)
		return
	}
	if !sameOrigin(r) {
		http.Error(w, "cross-origin request refused", http.StatusForbidden)
		return
	}
	if r.Method == http.MethodDelete && strings.HasPrefix(r.URL.Path, "/api/sessions/") {
		dev.closeRelay(strings.TrimPrefix(r.URL.Path, "/api/sessions/"))
	}
	dev.proxy.ServeHTTP(w, r)
}
