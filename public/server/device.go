package server

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httputil"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/hashicorp/yamux"
	"github.com/zhengxiongzhao/tailremote/public/proto"
	"github.com/zhengxiongzhao/tailremote/public/sdp"
)

type device struct {
	srv         *Server
	id          string
	name        string
	platform    string
	pwHash      string
	tempPwHash  string
	onlineSince time.Time
	sess        *yamux.Session
	client      *http.Client
	proxy       *httputil.ReverseProxy

	mu     sync.Mutex
	relays map[string]*relay // host session ID -> relay
}

func newDevice(s *Server, id, name, platform, pwHash, tempPwHash string, sess *yamux.Session) *device {
	d := &device{
		srv: s, id: id, name: name, platform: platform,
		pwHash: pwHash, tempPwHash: tempPwHash, onlineSince: time.Now().UTC(),
		sess: sess, relays: map[string]*relay{},
	}
	tr := &http.Transport{
		DialContext:       func(context.Context, string, string) (net.Conn, error) { return sess.Open() },
		DisableKeepAlives: true,
	}
	d.client = &http.Client{Transport: tr, Timeout: 15 * time.Second}
	d.proxy = &httputil.ReverseProxy{
		Transport:     tr,
		FlushInterval: -1,
		Director: func(r *http.Request) {
			r.URL.Scheme, r.URL.Host = "http", "agent"
			r.Header.Del("X-Forwarded-For")
			if r.URL.Path == "/api/offer" {
				r.Header.Del("Accept-Encoding") // the answer body is rewritten below
			}
		},
		ModifyResponse: d.modifyResponse,
		ErrorHandler: func(w http.ResponseWriter, _ *http.Request, err error) {
			s.cfg.Logf("device %s proxy: %v", id, err)
			http.Error(w, "device unreachable", http.StatusBadGateway)
		},
	}
	go d.reap()
	return d
}

func (d *device) close() {
	_ = d.sess.Close()
	d.mu.Lock()
	defer d.mu.Unlock()
	for id, rl := range d.relays {
		rl.close()
		delete(d.relays, id)
	}
}

func (d *device) reap() {
	t := time.NewTicker(10 * time.Second)
	defer t.Stop()
	for {
		select {
		case <-d.sess.CloseChan():
			return
		case <-t.C:
			d.mu.Lock()
			for id, rl := range d.relays {
				if rl.idle() {
					rl.close()
					delete(d.relays, id)
				}
			}
			d.mu.Unlock()
		}
	}
}

func (d *device) closeRelay(sessionID string) {
	d.mu.Lock()
	rl := d.relays[sessionID]
	delete(d.relays, sessionID)
	d.mu.Unlock()
	if rl != nil {
		rl.close()
	}
}

func (d *device) relayCount() int {
	d.mu.Lock()
	defer d.mu.Unlock()
	return len(d.relays)
}

// modifyResponse swaps the host's private ICE address in /api/offer answers for a relay port on this server.
func (d *device) modifyResponse(resp *http.Response) error {
	req := resp.Request
	resp.Header.Del("Set-Cookie")
	if req.Method != http.MethodPost || req.URL.Path != "/api/offer" || resp.StatusCode != http.StatusOK {
		return nil
	}
	raw, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	resp.Body.Close()
	if err != nil {
		return err
	}
	var answer map[string]any
	if err := json.Unmarshal(raw, &answer); err != nil {
		return fmt.Errorf("bad offer answer: %w", err)
	}
	answerSDP, _ := answer["sdp"].(string)
	sessionID, _ := answer["sessionID"].(string)
	hostPort, err := sdp.CandidatePort(answerSDP)
	if err != nil || sessionID == "" {
		return errors.New("offer answer lacks a candidate or session ID")
	}

	d.mu.Lock()
	if len(d.relays) >= maxRelaysDev {
		d.mu.Unlock()
		return errors.New("too many relay sessions")
	}
	d.mu.Unlock()
	var pwd string
	for _, line := range strings.Split(answerSDP, "\n") {
		if v, ok := strings.CutPrefix(line, "a=ice-pwd:"); ok {
			pwd = strings.TrimSpace(v)
			break
		}
	}
	if pwd == "" {
		return errors.New("offer answer lacks ICE password")
	}
	rl, err := newRelay(d.srv.cfg.UDPMin, d.srv.cfg.UDPMax, pwd)
	if err != nil {
		return err
	}
	if err := d.startAgentRelay(rl, hostPort); err != nil {
		rl.close()
		return err
	}
	d.mu.Lock()
	d.relays[sessionID] = rl
	d.mu.Unlock()

	answer["sdp"] = sdp.Rewrite(answerSDP, d.srv.cfg.PublicIP, rl.port)
	body, _ := json.Marshal(answer)
	resp.Body = io.NopCloser(bytes.NewReader(body))
	resp.ContentLength = int64(len(body))
	resp.Header.Set("Content-Length", strconv.Itoa(len(body)))
	resp.Header.Del("Content-Encoding")
	return nil
}

func (d *device) startAgentRelay(rl *relay, hostPort int) error {
	body, _ := json.Marshal(proto.RelayRequest{HostPort: hostPort, RelayPort: rl.port, Nonce: rl.nonce})
	resp, err := d.client.Post("http://agent"+proto.RelayPath, "application/json", bytes.NewReader(body))
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusNoContent {
		return fmt.Errorf("agent refused relay: %s", resp.Status)
	}
	return nil
}
