package server

import (
	"bytes"
	"encoding/hex"
	"net"
	"testing"
)

func TestBindingResponse(t *testing.T) {
	for _, tc := range []struct{ ip, input, want string }{
		{"203.0.113.9", "0101002c2112a442000102030405060708090a0b00200008000125c05e12a443000800149d58725ec2f48d01f31555cd347b9bccd6ba6bda802800047b04e13f", "0101002c2112a442000102030405060708090a0b00200008000130c5ea12d54b000800141614e83397767584aa08b1d70c7e87523a595fd380280004b52bff13"},
		{"2001:db8::a", "010100382112a442000102030405060708090a0b00200008000125c05e12a443001c002058e21eb7ae77561bfb713a5c160e670bf0836c83bf6cbe329ff8f8ee79cff63b80280004860ac4b7", "010100442112a442000102030405060708090a0b00200014000230c50113a9fa000102030405060708090a01001c00207f79f4e9ad01e8c00c2cae4a6069c0c196cfa1b02bc3bf702c6fbd15047f7e3e80280004662a610c"},
	} {
		in, _ := hex.DecodeString(tc.input)
		want, _ := hex.DecodeString(tc.want)
		dst := &net.UDPAddr{IP: net.ParseIP(tc.ip), Port: 4567}
		if got := bindingResponse(in, dst, "test-password"); !bytes.Equal(got, want) {
			t.Errorf("unexpected mapping for %s: %x", tc.ip, got)
		}
		if bindingResponse(in, dst, "wrong") != nil {
			t.Fatal("accepted wrong key")
		}
		in[len(in)-1] ^= 1
		if bindingResponse(in, dst, "test-password") != nil {
			t.Fatal("accepted invalid fingerprint")
		}
	}
}
