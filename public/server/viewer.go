package server

import (
	"net/http"
	"time"
)

type loginTicket struct {
	device  *device
	expires time.Time
}

func (s *Server) issueTicket(w http.ResponseWriter, dev *device) {
	now := time.Now()
	token := randomHex(24)
	s.mu.Lock()
	for k, v := range s.tickets {
		if !v.expires.After(now) {
			delete(s.tickets, k)
		}
	}
	if len(s.tickets) >= 1024 {
		s.mu.Unlock()
		w.WriteHeader(429)
		return
	}
	s.tickets[token] = loginTicket{dev, now.Add(30 * time.Second)}
	s.mu.Unlock()
	w.Header().Set("Content-Type", "text/plain")
	w.Write([]byte(token))
}

func (s *Server) handleOpen(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Referrer-Policy", "same-origin")
	if r.Method == "GET" {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'")
		w.Write([]byte(`<!doctype html><meta charset=utf-8><form method=post action="/_open"><input type=hidden name=ticket></form><script>
 const t=location.hash.slice(1);history.replaceState(null,'','/_open');
 if(/^[a-f0-9]{48}$/.test(t)){document.forms[0].elements.ticket.value=t;document.forms[0].submit()}else location.replace('/_login')
 </script>`))
		return
	}
	if r.Method != "POST" || !sameOrigin(r) {
		w.WriteHeader(403)
		return
	}
	r.Body = http.MaxBytesReader(w, r.Body, 256)
	token := r.PostFormValue("ticket")
	s.mu.Lock()
	ticket, ok := s.tickets[token]
	delete(s.tickets, token)
	valid := ok && time.Now().Before(ticket.expires) && s.online[ticket.device.id] == ticket.device
	s.mu.Unlock()
	if !valid {
		http.Error(w, "Session expired. Connect again from TailRemote.", 401)
		return
	}
	s.startViewer(w, r, ticket.device.id)
}
