package server

import (
	"bytes"
	"errors"
	"math/rand"
	"net"
	"sync"
	"time"

	"github.com/zhengxiongzhao/tailremote/public/sdp"
)

const relayIdle = 90 * time.Second

// relay forwards UDP between one browser and one agent through a single public port.
// Browser packets (STUN/DTLS/SRTP) never start with the hello prefix, so one socket serves both sides.
type relay struct {
	conn  *net.UDPConn
	port  int
	nonce string

	mu      sync.Mutex
	agent   *net.UDPAddr
	browser *net.UDPAddr
	last    time.Time
	done    bool
}

func newRelay(min, max int, pwd string) (*relay, error) {
	span := max - min + 1
	start := rand.Intn(span)
	for i := 0; i < span; i++ {
		port := min + (start+i)%span
		conn, err := net.ListenUDP("udp", &net.UDPAddr{Port: port})
		if err != nil {
			continue
		}
		r := &relay{conn: conn, port: port, nonce: randomHex(16), last: time.Now()}
		go r.loop(pwd)
		return r, nil
	}
	return nil, errors.New("no free relay UDP port")
}

func (r *relay) loop(pwd string) {
	// Several ICE candidates may be checked concurrently. Bound pending state per relay.
	var checks [64]struct {
		id   [12]byte
		addr *net.UDPAddr
	}
	next := 0
	buf := make([]byte, 2048)
	hello := []byte(sdp.Hello)
	for {
		n, src, err := r.conn.ReadFromUDP(buf)
		if err != nil {
			return
		}
		pkt := buf[:n]
		r.mu.Lock()
		var dst *net.UDPAddr
		switch {
		case bytes.HasPrefix(pkt, hello):
			if string(bytes.TrimSpace(pkt[len(hello):])) == r.nonce {
				r.agent = src
			}
		case r.agent != nil && udpEqual(src, r.agent):
			r.last = time.Now()
			dst = r.browser
			if binding(pkt, 0x101) {
				dst = nil
				id := [12]byte(pkt[8:20])
				for i := range checks {
					c := &checks[i]
					if c.addr != nil && c.id == id {
						pkt = bindingResponse(pkt, c.addr, pwd)
						if pkt != nil {
							dst = c.addr
							if r.browser == nil {
								r.browser = dst
							}
						}
						break
					}
				}
			}
		default:
			r.last = time.Now()
			if binding(pkt, 1) {
				checks[next].id = [12]byte(pkt[8:20])
				checks[next].addr = src
				next = (next + 1) % len(checks)
			} else {
				r.browser = src
			}
			dst = r.agent
		}
		r.mu.Unlock()
		if dst != nil {
			_, _ = r.conn.WriteToUDP(pkt, dst)
		}
	}
}

func udpEqual(a, b *net.UDPAddr) bool { return a.Port == b.Port && a.IP.Equal(b.IP) }

func (r *relay) idle() bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	return time.Since(r.last) > relayIdle
}

func (r *relay) close() {
	r.mu.Lock()
	defer r.mu.Unlock()
	if !r.done {
		r.done = true
		_ = r.conn.Close()
	}
}
