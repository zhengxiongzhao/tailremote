package main

import (
	"context"
	"crypto/rand"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"math/big"
	"os"
	"os/signal"
	"path/filepath"
	"strings"

	"github.com/zhengxiongzhao/tailremote/public/agent"
)

type identity struct {
	DeviceID string `json:"deviceId"`
	Secret   string `json:"secret"`
	Password string `json:"password"`
}

func randomDigits(n int) string {
	out := make([]byte, n)
	for i := range out {
		d, err := rand.Int(rand.Reader, big.NewInt(10))
		if err != nil {
			log.Fatal(err)
		}
		out[i] = byte('0' + d.Int64())
	}
	return string(out)
}

func randomToken(n int) string {
	const alphabet = "ABCDEFGHJKMNPQRSTVWXYZ23456789"
	out := make([]byte, n)
	for i := range out {
		d, err := rand.Int(rand.Reader, big.NewInt(int64(len(alphabet))))
		if err != nil {
			log.Fatal(err)
		}
		out[i] = alphabet[d.Int64()]
	}
	return string(out)
}

func loadIdentity(path string) identity {
	var id identity
	if raw, err := os.ReadFile(path); err == nil && json.Unmarshal(raw, &id) == nil && id.DeviceID != "" {
		return id
	}
	id = identity{DeviceID: randomDigits(9), Secret: randomToken(32), Password: randomToken(10)}
	raw, _ := json.MarshalIndent(id, "", "  ")
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		log.Fatal(err)
	}
	if err := os.WriteFile(path, raw, 0o600); err != nil {
		log.Fatal(err)
	}
	return id
}

func main() {
	dir, _ := os.UserConfigDir()
	server := flag.String("server", os.Getenv("TR_SERVER"), "public server URL, e.g. https://remote.example.com")
	key := flag.String("key", os.Getenv("TR_SERVER_KEY"), "server key, if the server requires one")
	password := flag.String("password", os.Getenv("TR_PASSWORD"), "override fixed unattended password")
	tempPass := flag.Bool("temp-password", false, "also generate a per-run temporary password")
	localPort := flag.Int("local-port", 0, "local tailremote host HTTP port for auto-discovery (0 = platform default)")
	hostAddr := flag.String("host", os.Getenv("TR_HOST_ADDR"), "tailremote host Direct Network address (auto-discovered if empty)")
	hostToken := flag.String("host-token", os.Getenv("TR_HOST_TOKEN"), "token of `tailremote up --direct --token <TOKEN>` (auto-discovered if empty)")
	identityPath := flag.String("identity", filepath.Join(dir, "tailremote", "public.json"), "device identity file")
	envInsecure := os.Getenv("TR_INSECURE_TLS") == "1" || strings.EqualFold(os.Getenv("TR_INSECURE_TLS"), "true")
	insecure := flag.Bool("insecure-tls", envInsecure, "skip server certificate verification (testing only)")
	flag.Parse()
	if *server == "" {
		log.Fatal("--server (or TR_SERVER) is required")
	}
	addr, tok := *hostAddr, *hostToken
	if tok == "" {
		discoveredAddr, discoveredTok, err := agent.DiscoverLocalHost("", *localPort)
		if err != nil {
			log.Fatal(err)
		}
		if addr == "" {
			addr = discoveredAddr
		}
		tok = discoveredTok
	} else if addr == "" {
		addr = "127.0.0.1:7444"
	}
	id := loadIdentity(*identityPath)
	fixedPw := id.Password
	if *password != "" {
		fixedPw = *password
	}
	var tempPw string
	if *tempPass {
		tempPw = randomToken(8)
	}
	hostname, _ := os.Hostname()
	platform := agent.DetectPlatform()
	fmt.Printf("Device ID: %s\nPlatform:  %s\nPassword:  %s\n", id.DeviceID, platform, fixedPw)
	if tempPw != "" {
		fmt.Printf("Temp Pass: %s\n", tempPw)
	}

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	_ = agent.Run(ctx, agent.Config{
		Server: *server, ServerKey: *key, DeviceID: id.DeviceID, Secret: id.Secret,
		Password: fixedPw, TempPassword: tempPw, Name: hostname, Platform: platform,
		HostAddr: addr, HostToken: tok, InsecureTLS: *insecure, Logf: log.Printf,
	})
}
