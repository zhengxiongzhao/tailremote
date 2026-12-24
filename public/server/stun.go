package server

import (
	"crypto/hmac"
	"crypto/sha1"
	"crypto/sha256"
	"encoding/binary"
	"hash/crc32"
	"net"
)

const cookie = 0x2112a442

func binding(p []byte, typ uint16) bool {
	be := binary.BigEndian
	return len(p) >= 20 && be.Uint16(p) == typ && int(be.Uint16(p[2:])) == len(p)-20 && be.Uint32(p[4:]) == cookie
}

// TailRTC sends exactly XOR-MAPPED-ADDRESS, MESSAGE-INTEGRITY and FINGERPRINT.
// Only translate a verified success response from the host.
func bindingResponse(p []byte, dst *net.UDPAddr, pwd string) []byte {
	be := binary.BigEndian
	if pwd == "" || !binding(p, 0x101) || len(p) < 64 || be.Uint16(p[20:]) != 32 {
		return nil
	}
	pos := 32
	if be.Uint16(p[24:]) == 2 {
		pos = 44
	} else if be.Uint16(p[24:]) != 1 {
		return nil
	}
	if int(be.Uint16(p[22:])) != pos-24 || len(p) < pos+32 {
		return nil
	}
	hash := sha1.New
	if be.Uint16(p[pos:]) == 0x1c {
		hash = sha256.New
	} else if be.Uint16(p[pos:]) != 8 {
		return nil
	}
	mac := hmac.New(hash, []byte(pwd))
	end := len(p) - 8
	if end != pos+4+mac.Size() || int(be.Uint16(p[pos+2:])) != mac.Size() ||
		be.Uint32(p[end:]) != 0x80280004 || be.Uint32(p[end+4:]) != crc32.ChecksumIEEE(p[:end])^0x5354554e {
		return nil
	}
	var header [20]byte
	copy(header[:], p)
	be.PutUint16(header[2:], uint16(end-20))
	mac.Write(header[:])
	mac.Write(p[20:pos])
	if !hmac.Equal(mac.Sum(nil), p[pos+4:end]) {
		return nil
	}

	ip, family := dst.IP.To4(), uint16(1)
	if ip == nil {
		ip, family = dst.IP.To16(), 2
	}
	if ip == nil {
		return nil
	}
	offset := 28 + len(ip)
	out := make([]byte, offset+4+mac.Size()+8)
	copy(out, p[:22])
	be.PutUint16(out[22:], uint16(len(ip)+4))
	be.PutUint16(out[24:], family)
	be.PutUint16(out[26:], uint16(dst.Port)^(cookie>>16))
	for i, b := range ip {
		out[28+i] = b ^ out[4+i]
	}
	copy(out[offset:], p[pos:pos+4])
	be.PutUint16(out[2:], uint16(len(out)-28))
	mac.Reset()
	mac.Write(out[:offset])
	mac.Sum(out[:offset+4])
	be.PutUint16(out[2:], uint16(len(out)-20))
	be.PutUint32(out[len(out)-8:], 0x80280004)
	be.PutUint32(out[len(out)-4:], crc32.ChecksumIEEE(out[:len(out)-8])^0x5354554e)
	return out
}
