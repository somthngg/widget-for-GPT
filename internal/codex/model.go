package codex

import (
	"encoding/json"
	"sort"
	"time"
)

// Each option is independent. A missing day is not an observed zero.
type Day struct {
	Date   int
	Tokens int64
}
type Quota struct {
	Minutes int
	Used    int
	Reset   int64
}
type Snapshot struct {
	Limits          []Quota
	Days            []Day
	Streak          *int
	Lifetime        *int64
	Updated         int64
	ActivityUpdated int64
	Partial         bool
}

type limitWindow struct {
	Used    *int   `json:"usedPercent"`
	Minutes *int   `json:"windowDurationMins"`
	Reset   *int64 `json:"resetsAt"`
}
type limitGroup struct {
	Primary   *limitWindow
	Secondary *limitWindow
}
type rateReply struct {
	RateLimits          *limitGroup
	RateLimitsByLimitID map[string]*limitGroup
}

func parseLimits(raw []byte, snap *Snapshot) bool {
	var r rateReply
	if json.Unmarshal(raw, &r) != nil {
		return false
	}
	g := r.RateLimits
	if codex := r.RateLimitsByLimitID["codex"]; codex != nil {
		g = codex
	}
	if g == nil {
		return false
	}
	for _, w := range []*limitWindow{g.Primary, g.Secondary} {
		if w == nil || w.Used == nil || *w.Used < 0 || *w.Used > 100 {
			continue
		}
		q := Quota{Used: *w.Used}
		if w.Minutes != nil && *w.Minutes > 0 && *w.Minutes <= 525600 {
			q.Minutes = *w.Minutes
		}
		if w.Reset != nil && *w.Reset > 0 && *w.Reset < 253402300800 {
			q.Reset = *w.Reset
		}
		snap.Limits = append(snap.Limits, q)
	}
	return len(snap.Limits) > 0
}

type usageReply struct {
	Summary struct {
		Lifetime *int64 `json:"lifetimeTokens"`
		Streak   *int   `json:"currentStreakDays"`
	}
	Buckets []struct {
		StartDate string
		Tokens    *int64
	} `json:"dailyUsageBuckets"`
}

func dateKey(t time.Time) int { return t.Year()*10000 + int(t.Month())*100 + t.Day() }

func parseUsage(raw []byte, snap *Snapshot) bool {
	var r usageReply
	if json.Unmarshal(raw, &r) != nil {
		return false
	}
	if n := r.Summary.Lifetime; n != nil && *n >= 0 {
		snap.Lifetime = n
	}
	if n := r.Summary.Streak; n != nil && *n >= 0 && *n <= 100000 {
		snap.Streak = n
	}
	byDay := make(map[int]int64, len(r.Buckets))
	for _, b := range r.Buckets {
		d, e := time.Parse("2006-01-02", b.StartDate)
		if e != nil || d.Year() < 1970 || b.Tokens == nil || *b.Tokens < 0 {
			continue
		}
		byDay[dateKey(d)] = *b.Tokens
	}
	for date, value := range byDay {
		snap.Days = append(snap.Days, Day{date, value})
	}
	sort.Slice(snap.Days, func(i, j int) bool { return snap.Days[i].Date < snap.Days[j].Date })
	return snap.Streak != nil || snap.Lifetime != nil || len(snap.Days) > 0
}

func (s Snapshot) nextCheck(now time.Time, interval time.Duration) time.Duration {
	for _, l := range s.Limits {
		if d := time.Unix(l.Reset, 0).Sub(now); d > 0 && d < interval {
			interval = d + time.Second
		}
	}
	return interval
}
