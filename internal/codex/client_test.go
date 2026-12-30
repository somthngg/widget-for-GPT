package codex

import (
	"bufio"
	"context"
	"crypto/sha1"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// A scripted peer connected only to the client under test. No live credentials.
func handshake(p net.Conn) error {
	r := bufio.NewReader(p)
	var key string
	for {
		s, err := r.ReadString('\n')
		if err != nil {
			return err
		}
		if s == "\r\n" {
			break
		}
		if strings.HasPrefix(s, "Sec-WebSocket-Key:") {
			key = strings.TrimSpace(strings.TrimPrefix(s, "Sec-WebSocket-Key:"))
		}
	}
	if key == "" {
		return ErrProtocol
	}
	sig := sha1.Sum([]byte(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
	_, err := fmt.Fprintf(p, "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: %s\r\n\r\n", base64.StdEncoding.EncodeToString(sig[:]))
	return err
}
func nextFrame(p net.Conn) (byte, []byte, error) {
	var b [2]byte
	if _, e := io.ReadFull(p, b[:]); e != nil {
		return 0, nil, e
	}
	if b[1]&128 == 0 {
		return 0, nil, ErrProtocol
	}
	op := b[0] & 15
	n := int(b[1] & 127)
	if n == 126 {
		if _, e := io.ReadFull(p, b[:]); e != nil {
			return 0, nil, e
		}
		n = int(binary.BigEndian.Uint16(b[:]))
	}
	var m [4]byte
	if _, e := io.ReadFull(p, m[:]); e != nil {
		return 0, nil, e
	}
	data := make([]byte, n)
	if _, e := io.ReadFull(p, data); e != nil {
		return 0, nil, e
	}
	for i := range data {
		data[i] ^= m[i%4]
	}
	return op, data, nil
}
func frame(p net.Conn, op byte, str string) error {
	h := []byte{op}
	if len(str) < 126 {
		h = append(h, byte(len(str)))
	} else {
		h = append(h, 126, byte(len(str)>>8), byte(len(str)))
	}
	_, e := p.Write(append(h, []byte(str)...))
	return e
}

type exchange struct{ want, reply string }

func serveFixture(r net.Conn, steps []exchange, done chan<- error) {
	defer r.Close()
	if e := handshake(r); e != nil {
		done <- e
		return
	}
	for _, step := range steps {
		if step.want == "" {
			if e := frame(r, 129, step.reply); e != nil {
				done <- e
				return
			}
			continue
		}
		_, b, e := nextFrame(r)
		if e != nil {
			done <- e
			return
		}
		var req struct {
			ID     int
			Method string
		}
		if json.Unmarshal(b, &req) != nil || step.want != req.Method {
			done <- fmt.Errorf("want %s, got %s", step.want, req.Method)
			return
		}
		if step.reply == "" {
			continue
		}
		reply := fmt.Sprintf(`{"id":%d,"result":%s}`, req.ID, step.reply)
		if e = frame(r, 129, reply); e != nil {
			done <- e
			return
		}
	}
	done <- nil
}

func scripted(t *testing.T, steps []exchange) ([]Update, error) {
	t.Helper()
	l, r := net.Pipe()
	defer l.Close()
	r.SetDeadline(time.Now().Add(4 * time.Second))
	done := make(chan error, 1)
	go serveFixture(r, steps, done)
	ws, e := upgrade(l, "localhost")
	if e != nil {
		t.Fatal(e)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	var got []Update
	e = Watch(ctx, ws, nil, false, func(u Update) { got = append(got, u) })
	if err := <-done; err != nil {
		t.Fatal(err)
	}
	return got, e
}

const profile = `{"account":{"type":"chatgpt","email":"a@example.invalid"}}`
const rate = `{"rateLimits":{"primary":{"usedPercent":55,"windowDurationMins":300},"secondary":{"usedPercent":0,"windowDurationMins":10080}}}`
const usage = `{"summary":{"lifetimeTokens":123456789012,"currentStreakDays":13},"dailyUsageBuckets":[{"startDate":"2024-02-29","tokens":0},{"startDate":"bad","tokens":22},{"startDate":"2024-02-27","tokens":7}]}`

func sequence() []exchange {
	return []exchange{
		{"initialize", "{}"}, {"initialized", ""}, {"account/read", profile}, {"account/rateLimits/read", rate}, {"account/usage/read", usage}, {"account/read", profile},
	}
}
func TestSession(t *testing.T) {
	updates, err := scripted(t, sequence())
	if err == nil {
		t.Fatal("did not detect disconnect")
	}
	u := updates[len(updates)-1]
	if u.State != Live || len(u.Snapshot.Limits) != 2 || u.Snapshot.Limits[0].Used != 55 || *u.Snapshot.Lifetime != 123456789012 || *u.Snapshot.Streak != 13 {
		t.Fatalf("%+v", u)
	}
	d := u.Snapshot.Days
	if len(d) != 2 || d[0].Tokens != 7 || d[1].Date != 20240229 || d[1].Tokens != 0 {
		t.Fatal(d)
	}
}
func TestPartial(t *testing.T) {
	s := sequence()
	s[4].reply = `{"dailyUsageBuckets":null,"summary":{"lifetimeTokens":null}}`
	u, _ := scripted(t, s)
	v := u[len(u)-1]
	if v.State != Incomplete || v.Snapshot.Streak != nil || len(v.Snapshot.Days) != 0 {
		t.Fatal(v)
	}
}
func TestAccountChangeDuringRead(t *testing.T) {
	s := sequence()
	s[5].reply = strings.Replace(profile, "a@", "b@", 1)
	u, e := scripted(t, s)
	if e != errSwitch {
		t.Fatal(e)
	}
	for _, x := range u {
		if x.Snapshot.Lifetime != nil {
			t.Fatal("leaked previous profile")
		}
	}
}
func TestLogout(t *testing.T) {
	s := append(sequence(), exchange{"", `{"method":"account/updated","params":{}}`}, exchange{"account/read", `{"account":null}`})
	u, _ := scripted(t, s)
	v := u[len(u)-1]
	if v.State != SignedOut || v.Snapshot.Streak != nil {
		t.Fatal(v)
	}
}
func TestNoSubscription(t *testing.T) {
	s := sequence()[:3]
	s[2].reply = `{"account":{"type":"apiKey"}}`
	u, _ := scripted(t, s)
	if u[len(u)-1].State != WrongLogin {
		t.Fatal(u)
	}
}
func TestSparseAndReset(t *testing.T) {
	var s Snapshot
	raw := `{"rateLimits":{"primary":{"usedPercent":200}},"rateLimitsByLimitId":{"codex":{"secondary":{"usedPercent":78,"resetsAt":115}}}}`
	if !parseLimits([]byte(raw), &s) || len(s.Limits) != 1 || s.Limits[0].Used != 78 {
		t.Fatal(s)
	}
	if s.nextCheck(time.Unix(100, 0), time.Minute) != 16*time.Second || s.nextCheck(time.Unix(200, 0), time.Minute) != time.Minute {
		t.Fatal("bad reset scheduling")
	}
}
func TestFragmentAndPing(t *testing.T) {
	l, r := net.Pipe()
	defer l.Close()
	go func() {
		defer r.Close()
		frame(r, 1, "tes")
		frame(r, 137, "abc")
		if op, data, e := nextFrame(r); e == nil && op == 10 && string(data) == "abc" {
			frame(r, 128, "t")
		}
	}()
	s := Socket{Conn: l, r: bufio.NewReader(l)}
	b, e := s.read()
	if e != nil || string(b) != "test" {
		t.Fatal(e)
	}
}
func TestRejectOversize(t *testing.T) {
	l, r := net.Pipe()
	defer l.Close()
	go func() { defer r.Close(); r.Write([]byte{129, 127, 0, 0, 0, 1, 0, 0, 0, 0}) }()
	s := Socket{Conn: l, r: bufio.NewReader(l)}
	if _, e := s.read(); e != ErrProtocol {
		t.Fatal(e)
	}
}

func TestUnavailableIsNotZero(t *testing.T) {
	var snap Snapshot
	if parseLimits([]byte(`{"rateLimits":{"primary":{"usedPercent":101},"secondary":{"usedPercent":null}}}`), &snap) ||
		parseUsage([]byte(`{"summary":{},"dailyUsageBuckets":[{"startDate":"2025-02-29","tokens":7}]}`), &snap) {
		t.Fatal("invented metrics for an absent window or invalid date")
	}
	if !parseUsage([]byte(`{"summary":{"currentStreakDays":0,"lifetimeTokens":0}}`), &snap) ||
		snap.Streak == nil || *snap.Streak != 0 || snap.Lifetime == nil || *snap.Lifetime != 0 {
		t.Fatal("explicit zeros were discarded")
	}
}

func TestNoServerStartsWhenMissing(t *testing.T) {
	home := t.TempDir()
	t.Setenv("CODEX_HOME", home)
	t.Setenv("PULSE_CODEX_SOCKET", "")
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	if ws, e := Dial(ctx, 0); ws != nil || e != ErrMissing {
		t.Fatalf("expected a missing socket, got %v", e)
	}
	if items, e := os.ReadDir(home); e != nil || len(items) > 0 {
		t.Fatal("touched the empty profile")
	}
}

func TestCancelInterruptsIdleConnection(t *testing.T) {
	l, r := net.Pipe()
	defer r.Close()
	ws := &Socket{Conn: l, r: bufio.NewReader(l)}
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan error, 1)
	go func() { done <- Watch(ctx, ws, nil, false, func(Update) {}) }()
	r.SetDeadline(time.Now().Add(2 * time.Second))
	if _, _, e := nextFrame(r); e != nil {
		t.Fatal(e)
	}
	cancel()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("an idle read blocked cancellation")
	}
}

func TestLocalTransport(t *testing.T) {
	t.Run("local TCP", func(t *testing.T) { checkTransport(t, "tcp4", "127.0.0.1:0") })
	t.Run("control socket", func(t *testing.T) {
		// The Windows AF_UNIX path is limited to 108 bytes, including NUL.
		dir, e := os.MkdirTemp(".", ".p")
		if e != nil {
			t.Fatal(e)
		}
		defer os.Remove(dir)
		p, e := filepath.Abs(filepath.Join(dir, "s"))
		if e != nil {
			t.Fatal(e)
		}
		if len(p) > 107 {
			t.Skip("test checkout exceeds AF_UNIX path limit")
		}
		t.Setenv("PULSE_CODEX_SOCKET", p)
		checkTransport(t, "unix", p)
	})
}
func checkTransport(t *testing.T, network, address string) {
	t.Helper()
	ln, e := net.Listen(network, address)
	if e != nil {
		t.Skipf("local transport unavailable: %v", e)
	}
	defer ln.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	server := make(chan error, 1)
	go func() {
		r, e := ln.Accept()
		if e != nil {
			server <- e
			return
		}
		r.SetDeadline(time.Now().Add(4 * time.Second))
		serveFixture(r, sequence(), server)
	}()
	port := 0
	if network == "tcp4" {
		port = ln.Addr().(*net.TCPAddr).Port
	}
	s, e := Dial(ctx, port)
	if e != nil {
		t.Fatal(e)
	}
	var latest Update
	_ = Watch(ctx, s, nil, false, func(u Update) { latest = u })
	if latest.State != Live || latest.Snapshot.Streak == nil || *latest.Snapshot.Streak != 13 ||
		len(latest.Snapshot.Limits) != 2 || len(latest.Snapshot.Days) != 2 {
		t.Fatal("missing or incorrect snapshot from local test endpoint")
	}
	if e = <-server; e != nil {
		t.Fatal(e)
	}
}
