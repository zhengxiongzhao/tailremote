// Package proto holds the wire constants shared by server and agent.
package proto

const (
	ConnectPath = "/_agent/connect"
	RelayPath   = "/_agent/relay"

	HeaderName         = "X-TR-Name"
	HeaderPlatform     = "X-TR-Platform"
	HeaderTempPassword = "X-TR-Temp-Password"
)

// RelayRequest asks the agent to bridge a host UDP port to a server relay port.
type RelayRequest struct {
	HostPort  int    `json:"hostPort"`
	RelayPort int    `json:"relayPort"`
	Nonce     string `json:"nonce"`
}
