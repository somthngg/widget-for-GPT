package main

/*
#cgo CXXFLAGS: -std=c++20 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00
#cgo LDFLAGS: -static -ldcomp -ld3d11 -ldxgi -ldxguid -ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -luser32 -lgdi32 -lshell32 -ladvapi32 -lwtsapi32 -ldwmapi -lpowrprof
#include "bridge.h"
*/
import "C"

import (
	"context"
	"errors"
	"os"
	"runtime"
	"syscall"
	"time"

	"github.com/somthngg/widget-for-GPT/internal/codex"
)

func main() {
	runtime.LockOSThread()
	go supervise()
	if C.pulseRun() != 0 {
		os.Exit(1)
	}
}

type activation struct {
	settings int
	epoch    C.uint32_t
}

var modes = make(chan activation, 1)
var refresh = make(chan struct{}, 1)

//export goActivate
func goActivate(config C.int, epoch C.uint32_t) {
	// Only the Windows message thread writes to this mailbox.
	select {
	case <-modes:
	default:
	}
	modes <- activation{int(config), epoch}
}

//export goRefresh
func goRefresh() {
	select {
	case refresh <- struct{}{}:
	default:
	}
}

func supervise() {
	var cancel context.CancelFunc
	var epoch C.uint32_t
	var messages chan codex.Update
	for {
		select {
		case cfg := <-modes:
			settings := cfg.settings
			epoch = cfg.epoch
			if cancel != nil {
				cancel()
				cancel = nil
			}
			messages = nil
			if settings < 0 {
				continue
			}
			var ctx context.Context
			ctx, cancel = context.WithCancel(context.Background())
			messages = make(chan codex.Update, 4)
			go monitor(ctx, settings&65535, settings > 65535, messages)
		case u := <-messages:
			publish(u, epoch)
		}
	}
}

func monitor(ctx context.Context, port int, slow bool, out chan<- codex.Update) {
	emit := func(u codex.Update) {
		select {
		case out <- u:
		case <-ctx.Done():
		}
	}
	signal := func(s codex.State) { emit(codex.Update{State: s}) }
	delay := 3 * time.Second
	for ctx.Err() == nil {
		dial, stop := context.WithTimeout(ctx, 5*time.Second)
		ws, err := codex.Dial(dial, port)
		stop()
		if ctx.Err() != nil {
			if ws != nil {
				ws.Close()
			}
			return
		}
		switch {
		case errors.Is(err, codex.ErrMissing):
			signal(codex.Waiting)
		case errors.Is(err, os.ErrPermission) || errors.Is(err, syscall.Errno(10013)):
			signal(codex.Denied)
		case errors.Is(err, codex.ErrProtocol):
			signal(codex.Unavailable)
		case err != nil:
			signal(codex.Disconnected)
		default:
			start := time.Now()
			err = codex.Watch(ctx, ws, refresh, slow, emit)
			if ctx.Err() != nil {
				return
			}
			if time.Since(start) > time.Minute {
				delay = 3 * time.Second
			}
			if errors.Is(err, codex.ErrProtocol) {
				signal(codex.Unavailable)
			} else {
				signal(codex.Disconnected)
			}
		}
		timer := time.NewTimer(delay)
		select {
		case <-ctx.Done():
			timer.Stop()
			return
		case <-refresh:
			timer.Stop()
			delay = 3 * time.Second
		case <-timer.C:
			ceiling := time.Minute
			if slow {
				ceiling = 3 * time.Minute
			}
			delay = min(delay*2, ceiling)
		}
	}
}

func publish(u codex.Update, epoch C.uint32_t) {
	var v C.PulseData
	v.state = C.int32_t(u.State)
	s := u.Snapshot
	v.streak = -1
	v.lifetime = -1
	v.updated = C.int64_t(s.Updated)
	v.activityUpdated = C.int64_t(s.ActivityUpdated)
	if s.Streak != nil {
		v.streak = C.int32_t(*s.Streak)
	}
	if s.Lifetime != nil {
		v.lifetime = C.int64_t(*s.Lifetime)
	}
	for i, x := range s.Limits[:min(len(s.Limits), len(v.quotas))] {
		v.quotas[i] = C.PulseQuota{minutes: C.int32_t(x.Minutes), used: C.int32_t(x.Used), reset: C.int64_t(x.Reset)}
		v.quotaCount++
	}
	for i, d := range s.Days[max(0, len(s.Days)-len(v.days)):] {
		v.days[i].date = C.int32_t(d.Date)
		v.days[i].tokens = C.int64_t(d.Tokens)
		v.count++
	}
	C.pulsePublish(&v, epoch)
}
