// Package agent runs next to the TailRemote host. It dials the public server, serves the
// host's web UI through the tunnel and bridges WebRTC UDP between the server relay and the host.
package agent

import (
	"bufio"
	"bytes"
	"context"
	"crypto/tls"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/http"
	"net/http/httputil"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"github.com/hashicorp/yamux"
	"github.com/zhengxiongzhao/tailremote/public/proto"
	"github.com/zhengxiongzhao/tailremote/public/sdp"
)

type Config struct {
	Server       string // https://remote.example.com (or http:// for tests)
	ServerKey    string
	DeviceID     string
	Secret       string
	Password     string
	TempPassword string
	Name         string
	Platform     string
	HostAddr     string // host --direct listener, e.g. 127.0.0.1:7444
	HostToken    string // host --direct access token
	InsecureTLS  bool
	Logf         func(format string, args ...any)
}

// DetectPlatform returns a concise platform tag, recognizing Omarchy and Hyprland.
func DetectPlatform() string {
	if runtime.GOOS != "linux" {
		return runtime.GOOS
	}
	home, _ := os.UserHomeDir()
	stateDir := os.Getenv("XDG_STATE_HOME")
	if stateDir == "" && home != "" {
		stateDir = filepath.Join(home, ".local", "state")
	}
	cfgDir := os.Getenv("XDG_CONFIG_HOME")
	if cfgDir == "" && home != "" {
		cfgDir = filepath.Join(home, ".config")
	}
	for _, base := range []string{stateDir, cfgDir} {
		if base != "" {
			if _, err := os.Stat(filepath.Join(base, "omarchy", "current")); err == nil {
				return "linux/omarchy"
			}
		}
	}
	if os.Getenv("HYPRLAND_INSTANCE_SIGNATURE") != "" {
		return "linux/hyprland"
	}
	if os.Getenv("WAYLAND_DISPLAY") != "" {
		return "linux/wayland"
	}
	return "linux"
}

// DiscoverLocalHost finds the local TailRemote host's Direct Network address and token
// via local.key + /api/status (enabling Direct Network if needed), or settings.json.
func DiscoverLocalHost(configDir string, localPort int) (hostAddr, token string, err error) {
	if localPort <= 0 {
		if runtime.GOOS == "darwin" || runtime.GOOS == "windows" {
			localPort = 17581
		} else {
			localPort = 7442
		}
	}
	settingsPath := os.Getenv("TAILREMOTE_SETTINGS_PATH")
	if settingsPath == "" {
		if configDir == "" {
			if runtime.GOOS == "darwin" {
				if dir, derr := os.UserConfigDir(); derr == nil {
					configDir = filepath.Join(dir, "TailRemote")
				}
			} else if runtime.GOOS == "windows" {
				if dir, derr := os.UserCacheDir(); derr == nil {
					configDir = filepath.Join(dir, "TailRemote")
				}
			} else if xdg := os.Getenv("XDG_CONFIG_HOME"); xdg != "" {
				configDir = filepath.Join(xdg, "tailremote")
			} else if home, herr := os.UserHomeDir(); herr == nil {
				configDir = filepath.Join(home, ".config", "tailremote")
			}
		}
		settingsPath = filepath.Join(configDir, "settings.json")
	}
	keyPath := filepath.Join(filepath.Dir(settingsPath), "local.key")
	if rawKey, kerr := os.ReadFile(keyPath); kerr == nil {
		localKey := strings.TrimSpace(string(rawKey))
		if localKey != "" {
			if addr, tok, ok := queryLocalAPI(localPort, localKey); ok {
				return addr, tok, nil
			}
		}
	}
	raw, rerr := os.ReadFile(settingsPath)
	if rerr != nil {
		return "", "", fmt.Errorf("cannot discover local host token (start tailremote or pass --host-token): %w", rerr)
	}
	var doc struct {
		DirectNetwork struct {
			Port  int    `json:"port"`
			Token string `json:"token"`
		} `json:"directNetwork"`
	}
	if jerr := json.Unmarshal(raw, &doc); jerr != nil || doc.DirectNetwork.Token == "" {
		return "", "", errors.New("settings.json has no directNetwork token; pass --host-token or start tailremote")
	}
	port := doc.DirectNetwork.Port
	if port <= 0 {
		port = 7444
	}
	return fmt.Sprintf("127.0.0.1:%d", port), doc.DirectNetwork.Token, nil
}

func queryLocalAPI(localPort int, localKey string) (string, string, bool) {
	base := fmt.Sprintf("http://127.0.0.1:%d", localPort)
	client := &http.Client{Timeout: 2 * time.Second}
	req, _ := http.NewRequest(http.MethodGet, base+"/api/status", nil)
	req.Header.Set("X-TailRemote-Local", localKey)
	resp, err := client.Do(req)
	if err != nil {
		return "", "", false
	}
	var st struct {
		Direct struct {
			Enabled bool   `json:"enabled"`
			Port    int    `json:"port"`
			Token   string `json:"token"`
		} `json:"direct"`
	}
	decErr := json.NewDecoder(resp.Body).Decode(&st)
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK || decErr != nil {
		return "", "", false
	}
	if !st.Direct.Enabled {
		preq, _ := http.NewRequest(http.MethodPost, base+"/api/direct", bytes.NewBufferString(`{"enabled":true}`))
		preq.Header.Set("Origin", base)
		preq.Header.Set("Content-Type", "application/json")
		preq.Header.Set("X-TailRemote-Local", localKey)
		presp, perr := client.Do(preq)
		if perr != nil {
			return "", "", false
		}
		var dr struct {
			Enabled bool   `json:"enabled"`
			Port    int    `json:"port"`
			Token   string `json:"token"`
		}
		derr := json.NewDecoder(presp.Body).Decode(&dr)
		presp.Body.Close()
		if presp.StatusCode != http.StatusOK || derr != nil || !dr.Enabled || dr.Token == "" {
			return "", "", false
		}
		return fmt.Sprintf("127.0.0.1:%d", dr.Port), dr.Token, true
	}
	if st.Direct.Token == "" || st.Direct.Port <= 0 {
		return "", "", false
	}
	return fmt.Sprintf("127.0.0.1:%d", st.Direct.Port), st.Direct.Token, true
}

// Run keeps the tunnel up until ctx ends, reconnecting with backoff.
func Run(ctx context.Context, cfg Config) error {
	if cfg.Logf == nil {
		cfg.Logf = func(string, ...any) {}
	}
	delay := time.Second
	for ctx.Err() == nil {
		started := time.Now()
		err := connectOnce(ctx, cfg)
		cfg.Logf("tunnel closed: %v", err)
		if time.Since(started) > time.Minute {
			delay = time.Second
		}
		select {
		case <-ctx.Done():
		case <-time.After(delay):
		}
		if delay < 30*time.Second {
			delay *= 2
		}
	}
	return ctx.Err()
}

func dial(ctx context.Context, cfg Config) (net.Conn, *url.URL, error) {
	u, err := url.Parse(cfg.Server)
	if err != nil || u.Host == "" {
		return nil, nil, fmt.Errorf("invalid server URL %q", cfg.Server)
	}
	host := u.Host
	var d net.Dialer
	switch u.Scheme {
	case "https":
		if u.Port() == "" {
			host += ":443"
		}
		conn, err := (&tls.Dialer{NetDialer: &d, Config: &tls.Config{InsecureSkipVerify: cfg.InsecureTLS, ServerName: u.Hostname()}}).DialContext(ctx, "tcp", host)
		return conn, u, err
	case "http":
		if u.Port() == "" {
			host += ":80"
		}
		conn, err := d.DialContext(ctx, "tcp", host)
		return conn, u, err
	}
	return nil, nil, fmt.Errorf("unsupported scheme %q", u.Scheme)
}

func connectOnce(ctx context.Context, cfg Config) error {
	conn, u, err := dial(ctx, cfg)
	if err != nil {
		return err
	}
	req, _ := http.NewRequest(http.MethodGet, u.Scheme+"://"+u.Host+proto.ConnectPath, nil)
	req.Header.Set("Connection", "Upgrade")
	req.Header.Set("Upgrade", "tailremote-agent")
	req.Header.Set("X-TR-Device", cfg.DeviceID)
	req.Header.Set("X-TR-Secret", cfg.Secret)
	req.Header.Set("X-TR-Password", cfg.Password)
	if cfg.TempPassword != "" {
		req.Header.Set(proto.HeaderTempPassword, cfg.TempPassword)
	}
	if cfg.Name != "" {
		req.Header.Set(proto.HeaderName, cfg.Name)
	}
	if cfg.Platform != "" {
		req.Header.Set(proto.HeaderPlatform, cfg.Platform)
	}
	req.Header.Set("X-TR-Key", cfg.ServerKey)
	if err := req.Write(conn); err != nil {
		conn.Close()
		return err
	}
	br := bufio.NewReader(conn)
	resp, err := http.ReadResponse(br, req)
	if err != nil {
		conn.Close()
		return err
	}
	if resp.StatusCode != http.StatusSwitchingProtocols {
		conn.Close()
		return fmt.Errorf("server refused registration: %s", resp.Status)
	}
	sess, err := yamux.Server(&bufferedConn{Conn: conn, r: br}, nil)
	if err != nil {
		conn.Close()
		return err
	}
	go func() { <-ctx.Done(); sess.Close() }()
	cfg.Logf("online as device %s", cfg.DeviceID)
	a := &agent{cfg: cfg, ctx: ctx, serverUDP: u.Hostname()}
	a.proxy = &httputil.ReverseProxy{
		FlushInterval: -1,
		Director: func(r *http.Request) {
			r.URL.Scheme, r.URL.Host = "http", cfg.HostAddr
			r.Host = cfg.HostAddr
			if r.Header.Get("Origin") != "" {
				r.Header.Set("Origin", "http://"+cfg.HostAddr) // the host only accepts its own origin
			}
				r.Header.Set("Cookie", "tr_auth="+cfg.HostToken+"; tr_direct="+cfg.HostToken)
		},
		ModifyResponse: func(resp *http.Response) error { resp.Header.Del("Set-Cookie"); return nil },
	}
	mux := http.NewServeMux()
	mux.HandleFunc(proto.RelayPath, a.handleRelay)
	mux.Handle("/", a.proxy)
	err = (&http.Server{Handler: mux}).Serve(sess)
	return err
}

type bufferedConn struct {
	net.Conn
	r *bufio.Reader
}

func (b *bufferedConn) Read(p []byte) (int, error) { return b.r.Read(p) }

type agent struct {
	cfg       Config
	ctx       context.Context
	serverUDP string
	proxy     *httputil.ReverseProxy
}

func (a *agent) handleRelay(w http.ResponseWriter, r *http.Request) {
	var req proto.RelayRequest
	if r.Method != http.MethodPost || json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<10)).Decode(&req) != nil ||
		req.HostPort < 1 || req.HostPort > 65535 || req.RelayPort < 1 || req.RelayPort > 65535 || req.Nonce == "" ||
		strings.ContainsAny(req.Nonce, " \r\n") {
		http.Error(w, "bad relay request", http.StatusBadRequest)
		return
	}
	if err := a.bridge(req); err != nil {
		http.Error(w, err.Error(), http.StatusBadGateway)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

// bridge copies UDP between the server relay port and the host's loopback port.
func (a *agent) bridge(req proto.RelayRequest) error {
	hostIP, _, err := net.SplitHostPort(a.cfg.HostAddr)
	if err != nil {
		return err
	}
	relayAddr, err := net.ResolveUDPAddr("udp", net.JoinHostPort(a.serverUDP, fmt.Sprint(req.RelayPort)))
	if err != nil {
		return err
	}
	hostAddr := &net.UDPAddr{IP: net.ParseIP(hostIP), Port: req.HostPort}
	if hostAddr.IP == nil {
		return errors.New("host address must be an IP")
	}
	toServer, err := net.DialUDP("udp", nil, relayAddr)
	if err != nil {
		return err
	}
	toHost, err := net.DialUDP("udp", nil, hostAddr)
	if err != nil {
		toServer.Close()
		return err
	}
	hello := []byte(sdp.Hello + req.Nonce)
	if _, err := toServer.Write(hello); err != nil {
		toServer.Close()
		toHost.Close()
		return err
	}
	go func() {
		for _, d := range []time.Duration{50 * time.Millisecond, 150 * time.Millisecond} {
			time.Sleep(d)
			if _, err := toServer.Write(hello); err != nil {
				return
			}
		}
	}()
	var once sync.Once
	stop := func() { once.Do(func() { toServer.Close(); toHost.Close() }) }
	pump := func(src, dst *net.UDPConn) {
		defer stop()
		buf := make([]byte, 2048)
		for {
			_ = src.SetReadDeadline(time.Now().Add(2 * time.Minute))
			n, err := src.Read(buf)
			if err != nil {
				return
			}
			if _, err := dst.Write(buf[:n]); err != nil {
				return
			}
		}
	}
	go pump(toServer, toHost)
	go pump(toHost, toServer)
	go func() { // keeps the agent's NAT mapping and the relay's agent address fresh
		t := time.NewTicker(10 * time.Second)
		defer t.Stop()
		for {
			select {
			case <-a.ctx.Done():
				stop()
				return
			case <-t.C:
				if _, err := toServer.Write(hello); err != nil {
					return
				}
			}
		}
	}()
	return nil
}
