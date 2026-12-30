// Pulse is only a client. It never opens a listener or launches Codex.
package codex

import (
	"bufio"
	"context"
	"crypto/rand"
	"crypto/sha1" // RFC 6455 section 4.2.2, not used for authentication
	"encoding/base64"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
	"unicode/utf8"
)

var (
	ErrProtocol = errors.New("invalid local WebSocket exchange")
	ErrMissing  = errors.New("no local Codex endpoint")
)

const maxMessage = 2 << 20

// Port 0 selects the per-user app-server control socket. Only local endpoints
// are accepted. No port discovery, proxy settings, credentials or redirects.
func Dial(ctx context.Context, port int) (*Socket, error) {
	var d net.Dialer
	var c net.Conn
	var err error
	host := "localhost"
	switch {
	case port == 0:
		path := os.Getenv("PULSE_CODEX_SOCKET")
		if path == "" {
			home := os.Getenv("CODEX_HOME")
			if home == "" {
				p, e := os.UserHomeDir()
				if e != nil {
					return nil, ErrMissing
				}
				home = filepath.Join(p, ".codex")
			}
			path = filepath.Join(home, "app-server-control", "app-server-control.sock")
		}
		if !filepath.IsAbs(path) || strings.HasPrefix(filepath.ToSlash(path), "//") {
			return nil, ErrMissing
		}
		if _, e := os.Lstat(path); os.IsNotExist(e) {
			return nil, ErrMissing
		}
		c, err = d.DialContext(ctx, "unix", path)
	case port > 0 && port <= 65535:
		host = fmt.Sprintf("127.0.0.1:%d", port)
		c, err = d.DialContext(ctx, "tcp4", host)
	default:
		return nil, ErrMissing
	}
	if err != nil {
		return nil, err
	}
	stop := context.AfterFunc(ctx, func() { c.Close() })
	defer stop()
	ws, err := upgrade(c, host)
	if err != nil {
		c.Close()
	}
	return ws, err
}

type Socket struct {
	net.Conn
	r  *bufio.Reader
	mu sync.Mutex
}

func upgrade(c net.Conn, host string) (*Socket, error) {
	c.SetDeadline(time.Now().Add(4 * time.Second))
	defer c.SetDeadline(time.Time{})
	var nonce [16]byte
	if _, e := rand.Read(nonce[:]); e != nil {
		return nil, e
	}
	key := base64.StdEncoding.EncodeToString(nonce[:])
	if _, e := fmt.Fprintf(c, "GET / HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", host, key); e != nil {
		return nil, e
	}
	ack := sha1.Sum([]byte(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
	ws := &Socket{Conn: c, r: bufio.NewReader(c)}
	status, e := ws.r.ReadSlice('\n')
	if e != nil || !strings.HasPrefix(string(status), "HTTP/1.1 101 ") {
		return nil, ErrProtocol
	}
	var upgraded, connection, accepted bool
	for n := 0; n < 16384; {
		line, e := ws.r.ReadSlice('\n')
		if e != nil {
			return nil, e
		}
		n += len(line)
		if string(line) == "\r\n" {
			if !upgraded || !accepted || !connection {
				return nil, ErrProtocol
			}
			return ws, nil
		}
		k, v, ok := strings.Cut(string(line), ":")
		if !ok {
			return nil, ErrProtocol
		}
		v = strings.TrimSpace(v)
		switch strings.ToLower(k) {
		case "upgrade":
			upgraded = strings.EqualFold(v, "websocket")
		case "connection":
			for _, token := range strings.Split(v, ",") {
				if strings.EqualFold(strings.TrimSpace(token), "upgrade") {
					connection = true
				}
			}
		case "sec-websocket-accept":
			accepted = v == base64.StdEncoding.EncodeToString(ack[:])
		case "sec-websocket-extensions", "sec-websocket-protocol":
			return nil, ErrProtocol
		}
	}
	return nil, ErrProtocol
}

// Pulse sends only small, masked text requests and replies to control frames.
func (s *Socket) write(op byte, p []byte) error {
	if len(p) > 65535 || (op >= 8 && len(p) > 125) {
		return ErrProtocol
	}
	var mask [4]byte
	if _, err := rand.Read(mask[:]); err != nil {
		return err
	}
	b := make([]byte, 0, len(p)+8)
	b = append(b, 0x80|op)
	if len(p) < 126 {
		b = append(b, 0x80|byte(len(p)))
	} else {
		b = append(b, 0xfe, byte(len(p)>>8), byte(len(p)))
	}
	b = append(b, mask[:]...)
	for i, v := range p {
		b = append(b, v^mask[i%4])
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	s.SetWriteDeadline(time.Now().Add(3 * time.Second))
	n, err := s.Write(b)
	if n != len(b) && err == nil {
		return io.ErrShortWrite
	}
	return err
}

func (s *Socket) read() ([]byte, error) {
	var out []byte
	started := false
	for {
		var h [8]byte
		if _, e := io.ReadFull(s.r, h[:2]); e != nil {
			return nil, e
		}
		if h[0]&0x70 != 0 || h[1]&0x80 != 0 {
			return nil, ErrProtocol
		}
		fin, op := h[0]&128 != 0, h[0]&15
		n := uint64(h[1])
		if op >= 8 && (!fin || n > 125) {
			return nil, ErrProtocol
		}
		switch n {
		case 126:
			if _, e := io.ReadFull(s.r, h[:2]); e != nil {
				return nil, e
			}
			n = uint64(binary.BigEndian.Uint16(h[:]))
			if n < 126 {
				return nil, ErrProtocol
			}
		case 127:
			if _, e := io.ReadFull(s.r, h[:]); e != nil {
				return nil, e
			}
			n = binary.BigEndian.Uint64(h[:])
			if n < 65536 {
				return nil, ErrProtocol
			}
		}
		if n > maxMessage || n+uint64(len(out)) > maxMessage {
			return nil, ErrProtocol
		}
		p := make([]byte, int(n))
		if _, e := io.ReadFull(s.r, p); e != nil {
			return nil, e
		}
		switch op {
		case 8:
			_ = s.write(8, nil)
			return nil, io.EOF
		case 9:
			if e := s.write(10, p); e != nil {
				return nil, e
			}
			continue
		case 10:
			continue
		case 1:
			if started {
				return nil, ErrProtocol
			}
			started = true
		case 0:
			if !started {
				return nil, ErrProtocol
			}
		default:
			return nil, ErrProtocol
		}
		if out == nil {
			out = p
		} else {
			out = append(out, p...)
		}
		if fin {
			if !utf8.Valid(out) {
				return nil, ErrProtocol
			}
			return out, nil
		}
	}
}
