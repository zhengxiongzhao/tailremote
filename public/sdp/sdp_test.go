package sdp

import (
	"net"
	"strings"
	"testing"
)

const answer = "v=0\r\n" +
	"m=video 41234 UDP/TLS/RTP/SAVPF 96\r\n" +
	"c=IN IP4 192.168.1.5\r\n" +
	"a=rtcp:41234 IN IP4 192.168.1.5\r\n" +
	"a=ice-ufrag:abcd\r\n" +
	"a=candidate:1 1 udp 2122260223 192.168.1.5 41234 typ host generation 0\r\n" +
	"a=candidate:2 1 udp 2122260223 10.0.0.2 41234 typ host generation 0\r\n" +
	"a=end-of-candidates\r\n" +
	"m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\n"

func TestCandidatePort(t *testing.T) {
	port, err := CandidatePort(answer)
	if err != nil || port != 41234 {
		t.Fatalf("port=%d err=%v", port, err)
	}
	if _, err := CandidatePort("v=0\r\n"); err == nil {
		t.Fatal("expected error without candidates")
	}
}

func TestRewrite(t *testing.T) {
	got := Rewrite(answer, net.ParseIP("203.0.113.9"), 40007)
	for _, want := range []string{
		"m=video 40007 UDP/TLS/RTP/SAVPF 96",
		"c=IN IP4 203.0.113.9",
		"a=rtcp:40007 IN IP4 203.0.113.9",
		"a=candidate:1 1 udp 2122260223 203.0.113.9 40007 typ host generation 0",
		"a=ice-ufrag:abcd",
		"a=end-of-candidates",
		"m=application 0 UDP/DTLS/SCTP webrtc-datachannel",
	} {
		if !strings.Contains(got, want+"\r\n") {
			t.Errorf("missing %q in\n%s", want, got)
		}
	}
	if strings.Count(got, "a=candidate:") != 1 || strings.Contains(got, "192.168.1.5") {
		t.Errorf("old addresses leaked:\n%s", got)
	}
	v6 := Rewrite(answer, net.ParseIP("2001:db8::1"), 40007)
	if !strings.Contains(v6, "c=IN IP6 2001:db8::1") {
		t.Errorf("ipv6 family not set:\n%s", v6)
	}
}
