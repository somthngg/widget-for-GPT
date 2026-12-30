package codex

import (
	"context"
	"encoding/json"
	"errors"
	"strconv"
	"time"
)

// State contains no account names, credentials, conversation or thread data.
type State int

const (
	Connecting State = iota
	Live
	Waiting
	Unavailable
	SignedOut
	WrongLogin
	Incomplete
	Disconnected
	Denied
)

type Update struct {
	State    State
	Snapshot Snapshot
}

type event struct {
	ID     json.RawMessage
	Method string
	Result json.RawMessage
	Error  *struct{ Code int }
	err    error
}
type session struct {
	ctx     context.Context
	ws      *Socket
	events  chan event
	seq     int
	changed bool
}

var (
	errSwitch = errors.New("account changed")
	errLogin  = errors.New("sign in required")
	errKey    = errors.New("subscription required")
	errMethod = errors.New("unsupported method")
	errRemote = errors.New("data unavailable")
)

func (s *session) receive() {
	for {
		b, e := s.ws.read()
		var m event
		if e == nil {
			e = json.Unmarshal(b, &m)
		}
		if e == nil && m.Method != "" && m.Method != "account/updated" && m.Method != "account/rateLimits/updated" {
			continue
		}
		m.err = e
		select {
		case s.events <- m:
		case <-s.ctx.Done():
			return
		}
		if e != nil {
			return
		}
	}
}

func (s *session) call(method string, params any) (json.RawMessage, error) {
	s.seq++
	b, e := json.Marshal(struct {
		ID     int    `json:"id"`
		Method string `json:"method"`
		Params any    `json:"params,omitempty"`
	}{s.seq, method, params})
	if e != nil {
		return nil, e
	}
	if e = s.ws.write(1, b); e != nil {
		return nil, e
	}
	timeout := time.NewTimer(12 * time.Second)
	defer timeout.Stop()
	for {
		select {
		case <-s.ctx.Done():
			return nil, s.ctx.Err()
		case <-timeout.C:
			return nil, context.DeadlineExceeded
		case m := <-s.events:
			if m.err != nil {
				return nil, m.err
			}
			switch m.Method {
			case "account/updated":
				return nil, errSwitch
			case "account/rateLimits/updated":
				s.changed = true
				continue
			}
			if string(m.ID) != strconv.Itoa(s.seq) {
				continue
			}
			if m.Error != nil {
				if m.Error.Code == -32601 {
					return nil, errMethod
				}
				return nil, errRemote
			}
			if len(m.Result) == 0 {
				return nil, ErrProtocol
			}
			return m.Result, nil
		}
	}
}

type identity struct{ Type, Email, WorkspaceName string }

func (s *session) account() (identity, error) {
	var r struct{ Account *identity }
	b, e := s.call("account/read", map[string]bool{"refreshToken": false})
	if e != nil {
		return identity{}, e
	}
	if json.Unmarshal(b, &r) != nil {
		return identity{}, ErrProtocol
	}
	if r.Account == nil {
		return identity{}, errLogin
	}
	if r.Account.Type != "chatgpt" {
		return identity{}, errKey
	}
	return *r.Account, nil
}

func recoverable(e error) bool { return e == nil || e == errRemote || e == errMethod }

// Recheck the identity before publishing. A switch invalidates all old data,
// including in-flight requests. Nothing is written to a log or a token file.
func (s *session) sync(prev Update, owner identity, full bool, emit func(Update)) (Update, identity, error) {
	acct, e := s.account()
	if e != nil {
		return Update{}, identity{}, e
	}
	if acct != owner {
		emit(Update{State: Connecting})
		prev = Update{}
		full = true
	}
	var snapshot Snapshot
	rate, re := s.call("account/rateLimits/read", nil)
	if !recoverable(re) {
		return Update{}, acct, re
	}
	limitsOK := re == nil && parseLimits(rate, &snapshot)
	var usageOK bool
	if !full && prev.Snapshot.ActivityUpdated > 0 && acct.Email != "" {
		snapshot.Days = prev.Snapshot.Days
		snapshot.Streak = prev.Snapshot.Streak
		snapshot.Lifetime = prev.Snapshot.Lifetime
		snapshot.ActivityUpdated = prev.Snapshot.ActivityUpdated
		usageOK = true
	} else {
		usage, ue := s.call("account/usage/read", nil)
		if !recoverable(ue) {
			return Update{}, acct, ue
		}
		usageOK = ue == nil && parseUsage(usage, &snapshot)
		if usageOK {
			snapshot.ActivityUpdated = time.Now().Unix()
		}
	}
	check, e := s.account()
	if e != nil {
		return Update{}, acct, e
	}
	if check != acct {
		return Update{}, acct, errSwitch
	}
	if !usageOK && !limitsOK {
		return Update{State: Unavailable}, acct, nil
	}
	snapshot.Updated = time.Now().Unix()
	snapshot.Partial = !limitsOK || !usageOK
	st := Live
	if snapshot.Partial {
		st = Incomplete
	}
	return Update{st, snapshot}, acct, nil
}

// Watch owns one connection. It never submits a turn, requests auth tokens,
// opens a browser or reads session history.
func Watch(ctx context.Context, ws *Socket, manual <-chan struct{}, slow bool, emit func(Update)) error {
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	defer ws.Close()
	stop := context.AfterFunc(ctx, func() { ws.Close() })
	defer stop()
	s := session{ctx: ctx, ws: ws, events: make(chan event, 8)}
	go s.receive()
	_, e := s.call("initialize", map[string]any{"clientInfo": map[string]string{"name": "pulse_widget", "title": "Pulse", "version": "0.1.0"}})
	if e != nil {
		return e
	}
	if e = ws.write(1, []byte(`{"method":"initialized"}`)); e != nil {
		return e
	}

	var prev Update
	var owner identity
	var last time.Time
	interval := 5 * time.Minute
	if slow {
		interval = 15 * time.Minute
	}
	refresh := func(full bool) error {
		out, id, e := s.sync(prev, owner, full, emit)
		switch e {
		case errSwitch:
			emit(Update{State: Connecting})
			return e
		case errLogin:
			out = Update{State: SignedOut}
		case errKey:
			out = Update{State: WrongLogin}
		case errMethod:
			out = Update{State: Unavailable}
		case nil:
		default:
			return e
		}
		prev, owner, last = out, id, time.Now()
		emit(out)
		return nil
	}
	if e = refresh(true); e != nil {
		return e
	}
	for {
		delay := prev.Snapshot.nextCheck(time.Now(), interval)
		if s.changed {
			delay = max(time.Second, 15*time.Second-time.Since(last))
		}
		timer := time.NewTimer(delay)
		force := false
		select {
		case <-ctx.Done():
			timer.Stop()
			return ctx.Err()
		case <-manual:
			force = true
		case m := <-s.events:
			timer.Stop()
			if m.err != nil {
				return m.err
			}
			switch m.Method {
			case "account/updated":
				emit(Update{State: Connecting})
				prev, owner = Update{}, identity{}
				force = true
			case "account/rateLimits/updated":
				s.changed = true
				continue
			default:
				continue
			}
		case <-timer.C:
		}
		timer.Stop()
		s.changed = false
		full := force || time.Since(time.Unix(prev.Snapshot.ActivityUpdated, 0)) >= 10*time.Minute
		if e = refresh(full); e != nil {
			return e
		}
	}
}
