#!/usr/libexec/flua

local event = require('sys.event')

local kq <close> = assert(event.kqueue())
local threads = {}

local function user(ident, flags, fflags, udata)
	return {ident = ident, filter = event.EVFILT_USER, flags = flags,
	    fflags = fflags, udata = udata}
end

-- nevents = 0 applies the changes without waiting for an event.
local got = {}
local thread = coroutine.create(function(ev)
	repeat
		table.insert(got, ev.ident)
		ev = coroutine.yield()
	until false
end)
threads[thread] = true
local evs = assert(kq:kevent({user(1, event.EV_ADD | event.EV_CLEAR, 0, thread),
    user(2, event.EV_ADD | event.EV_CLEAR, 0, thread),
    user(3, event.EV_ADD | event.EV_CLEAR, 0, thread)}, 0))
assert(type(evs) == 'table' and #evs == 0)

-- Timeouts: whole seconds or {sec, nsec}.
assert(#assert(kq:kevent(nil, 4, 0)) == 0)
assert(#assert(kq:kevent(nil, 4, {0, 1000000})) == 0)
-- The single form returns nothing on a timeout.
assert(select('#', kq:kevent(nil, nil, 0)) == 0)

-- Several events in one call, each delivered to its coroutine.
-- A change replaces udata (unless EV_KEEPUDATA), so pass it again.
assert(#assert(kq:kevent({user(1, 0, event.NOTE_TRIGGER, thread),
    user(2, 0, event.NOTE_TRIGGER, thread),
    user(3, 0, event.NOTE_TRIGGER, thread)}, 0)) == 0)
evs = assert(kq:kevent(nil, 8, 1))
assert(#evs == 3, #evs)
for _, ev in ipairs(evs) do
	assert(ev.filter == event.EVFILT_USER and ev.udata == thread)
	assert(coroutine.resume(ev.udata, ev))
end
table.sort(got)
assert(table.concat(got, ',') == '1,2,3')

-- A batch with EV_RECEIPT answers every change, even a failed one.
evs = assert(kq:kevent({
    {ident = 99999, filter = event.EVFILT_READ, flags = event.EV_ADD | event.EV_RECEIPT},
    user(4, event.EV_ADD | event.EV_RECEIPT, 0)}, 2))
assert(#evs == 2)
assert(evs[1].ident == 99999 and evs[1].flags & event.EV_ERROR ~= 0)
assert(evs[1].data == 9)	-- EBADF
assert(evs[2].ident == 4 and evs[2].flags & event.EV_ERROR ~= 0 and evs[2].data == 0)

-- The single form is unchanged: it waits for and returns one event.
assert(#assert(kq:kevent({user(4, 0, event.NOTE_TRIGGER)}, 0)) == 0)
local ev = assert(kq:kevent())
assert(ev.ident == 4 and ev.filter == event.EVFILT_USER and ev.udata == nil)

-- More changes than fit in the stack buffer.
local many = {}
for i = 100, 199 do
	table.insert(many, user(i, event.EV_ADD | event.EV_ONESHOT | event.EV_RECEIPT, 0))
end
evs = assert(kq:kevent(many, #many))
assert(#evs == 100 and evs[100].ident == 199 and evs[100].data == 0)

-- Bad arguments.
assert(not pcall(kq.kevent, kq, nil, -1))
assert(not pcall(kq.kevent, kq, nil, 1, 'soon'))
assert(not pcall(kq.kevent, kq, {{ident = 1}}, 0))

assert(coroutine.close(thread))
threads[thread] = nil

-- Make sure <close> + :close() isn't a problem.
kq:close()
print('ok')
