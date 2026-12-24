// Package sdp holds the two SDP edits the public relay needs.
package sdp

import (
	"fmt"
	"net"
	"regexp"
	"strconv"
	"strings"
)

var candidatePort = regexp.MustCompile(`^a=candidate:\S+ \d+ udp \d+ \S+ (\d+) typ `)

// CandidatePort returns the UDP port of the first ICE candidate in an answer.
func CandidatePort(sdp string) (int, error) {
	for _, line := range strings.Split(sdp, "\n") {
		if m := candidatePort.FindStringSubmatch(strings.TrimRight(line, "\r")); m != nil {
			return strconv.Atoi(m[1])
		}
	}
	return 0, fmt.Errorf("no ICE candidate in SDP answer")
}

// Rewrite points every address of a host answer at the public relay endpoint.
// Only the first candidate is kept, because the relay is the single reachable address.
func Rewrite(sdp string, ip net.IP, port int) string {
	family := "IP4"
	if ip.To4() == nil {
		family = "IP6"
	}
	addr := ip.String()
	lines := strings.Split(sdp, "\r\n")
	out := lines[:0]
	emitted := false
	for _, line := range lines {
		switch {
		case strings.HasPrefix(line, "a=candidate:"):
			if emitted {
				continue
			}
			emitted = true
			line = fmt.Sprintf("a=candidate:1 1 udp 2122260223 %s %d typ host generation 0", addr, port)
		case strings.HasPrefix(line, "c=IN "):
			line = fmt.Sprintf("c=IN %s %s", family, addr)
		case strings.HasPrefix(line, "a=rtcp:"):
			line = fmt.Sprintf("a=rtcp:%d IN %s %s", port, family, addr)
		case strings.HasPrefix(line, "m="):
			fields := strings.SplitN(line, " ", 3)
			if len(fields) == 3 && fields[1] != "0" {
				line = fields[0] + " " + strconv.Itoa(port) + " " + fields[2]
			}
		}
		out = append(out, line)
	}
	return strings.Join(out, "\r\n")
}

// Hello is the first bytes of the agent's registration packet on a relay port.
// 'T' (0x54) is outside the STUN, DTLS and RTP first-byte ranges, so media never collides with it.
const Hello = "TRHELLO "
