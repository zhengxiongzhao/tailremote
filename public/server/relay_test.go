package server

import (
	"net"
	"testing"
	"time"

	"github.com/zhengxiongzhao/tailremote/public/sdp"
)

func TestRelayHelloDoesNotRefreshIdle(t *testing.T) {
	c, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	p := c.LocalAddr().(*net.UDPAddr).Port
	c.Close()

	rl, err := newRelay(p, p+10, "test-password")
	if err != nil {
		t.Fatal(err)
	}
	defer rl.close()

	rl.mu.Lock()
	rl.last = time.Now().Add(-relayIdle - time.Second)
	rl.mu.Unlock()

	u, _ := net.DialUDP("udp", nil, &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: rl.port})
	defer u.Close()
	_, _ = u.Write([]byte(sdp.Hello + rl.nonce))
	time.Sleep(30 * time.Millisecond)
	if !rl.idle() {
		t.Fatal("TRHELLO keepalive should not prevent idle relay reaping")
	}
}
