package main

import (
	"flag"
	"log"
	"net"
	"net/http"
	"os"
	"strings"

	"github.com/zhengxiongzhao/tailremote/public/server"
)

func main() {
	listen := flag.String("listen", ":8080", "HTTP listen address (put Caddy/nginx with TLS in front)")
	publicIP := flag.String("public-ip", os.Getenv("TR_PUBLIC_IP"), "public IP address browsers use for media")
	udpMin := flag.Int("udp-min", 40000, "first relay UDP port")
	udpMax := flag.Int("udp-max", 40199, "last relay UDP port")
	key := flag.String("key", os.Getenv("TR_SERVER_KEY"), "shared key agents must present (empty allows any agent to register)")
	adminKey := flag.String("admin-key", os.Getenv("TR_ADMIN_KEY"), "admin API key for /_api/devices (empty disables admin access)")
	state := flag.String("state", "tailremote-server.json", "file storing device registrations")
	share := os.Getenv("TR_SHARE_DEVICES")
	shareDevices := flag.Bool("share-devices", share == "1" || strings.EqualFold(share, "true"), "list registered devices for clients with the server key")
	flag.Parse()

	srv, err := server.New(server.Config{
		PublicIP: net.ParseIP(*publicIP), UDPMin: *udpMin, UDPMax: *udpMax,
		ShareDevices: *shareDevices, Key: *key, AdminKey: *adminKey, StatePath: *state, Logf: log.Printf,
	})
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("listening on %s, relay UDP %d-%d, public IP %s", *listen, *udpMin, *udpMax, *publicIP)
	log.Fatal(http.ListenAndServe(*listen, srv.Handler()))
}
