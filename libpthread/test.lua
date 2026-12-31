#!/usr/libexec/flua

local pthread = require('pthread')

-- The main thread has a cleanup stack, too.
pthread.cleanup.push(function() end)
assert(pthread.cleanup.pop(false))

local rendezvous = pthread.rendezvous.new()
local rcookie = rendezvous:cookie()

local function thread_main(ready_cookie, serial_cookie)
    local pthread = require('pthread')

    local threadid = pthread.getthreadid_np()

    local ready = assert(pthread.barrier.retain(ready_cookie))
    if assert(ready:wait()) == pthread.barrier.SERIAL_THREAD then
        local rendezvous = assert(pthread.rendezvous.retain(rcookie)) -- upvalue
        local message, x, b = rendezvous:exchange(threadid)
        print(message)
        assert(x == 0)
        assert(b)
    end

    local serial = assert(pthread.mutex.retain(serial_cookie))
    assert(serial:lock())
    print(('%q ready'):format(threadid))
    assert(serial:unlock())

    return threadid
end

local threads = {}
local nthreads = 8

local ready = assert(pthread.barrier.new(nthreads))
local ready_cookie = ready:cookie()

local serial = assert(pthread.mutex.new())
local serial_cookie = serial:cookie()

for i = 1, nthreads do
    local thread = assert(pthread.create(thread_main, ready_cookie, serial_cookie))
    table.insert(threads, thread)
end

local serial = rendezvous:exchange('success', 0, true)

for _, thread in ipairs(threads) do
    local _, threadid = assert(thread:join())
    print(('joined %q%s'):format(threadid, threadid == serial and ' (last)' or ''))
end

-- Cleanup handlers run last pushed first.
do
    local path = os.tmpname()
    local t = assert(pthread.create(function(path)
        local pthread = require('pthread')
        local f = assert(io.open(path, 'w'))
        pthread.cleanup.push(f.close, f)
        pthread.cleanup.push(f.write, f, 'a')
        pthread.cleanup.push(f.write, f, 'b')
        pthread.self():cancel()
        pthread.testcancel()
    end, path))
    local ok, why = t:join()
    assert(ok == false and why == 'canceled')
    local f = assert(io.open(path))
    assert(f:read('a') == 'ba')
    f:close()
    os.remove(path)
    print('cleanup order ok')
end

-- pthread.self() and pthread.create() return handles to the same record.
do
    local t = assert(pthread.create(function()
        return require('pthread').self():cookie()
    end))
    local ok, cookie = t:join()
    assert(ok and cookie == t:cookie())
    print('self ok')
end

-- Detaching a thread closes its Lua state, whether it has ended yet or not.
do
    local unistd = require('unistd')
    local function removed(path)
        for _ = 1, 1000 do
            local file = io.open(path)
            if not file then
                return true
            end
            file:close()
            unistd.usleep(10000)
        end
        return false
    end
    local function body(path, detach)
        keep = setmetatable({}, {__gc = function()
            os.remove(path)
        end})
        if detach then
            assert(require('pthread').self():detach())
        end
    end
    local path = os.tmpname()
    local t = assert(pthread.create(body, path))
    while not t:peekjoin_np() do
        unistd.usleep(1000)
    end
    assert(t:detach())
    assert(not io.open(path))

    path = os.tmpname()
    assert(pthread.create({detachstate = pthread.CREATE_DETACHED}, body, path))
    assert(removed(path))

    path = os.tmpname()
    assert(pthread.create(body, path, true))
    assert(removed(path))

    -- A thread that is canceled while it closes its state still finishes.
    path = os.tmpname()
    assert(pthread.create(function(path)
        local pthread = require('pthread')
        local self = pthread.self()
        keep = setmetatable({}, {__gc = function()
            self:cancel()
            pthread.testcancel()
            os.remove(path)
        end})
        assert(self:detach())
    end, path))
    assert(removed(path))
    print('detach ok')
end

-- A function passed twice is still one function.
do
    local f = function() end
    local ok, same = assert(pthread.create(function(a, b)
        return a == b
    end, f, f)):join()
    assert(ok and same)
    print('function identity ok')
end

-- Functions that share a variable still do after they are copied.
do
    local n = 0
    local function inc() n = n + 1 end
    local function get() return n end
    local ok, copy = assert(pthread.create(function(inc, get)
        inc()
        return get()
    end, inc, get)):join()
    assert(ok and copy == 1 and n == 0)
    print('shared upvalues ok')
end

-- Functions are copied along with the functions they use.
do
    local seven = function() return 7 end
    local twice = function() return seven() * 2 end
    local ok, a, b = assert(pthread.create(function()
        return seven(), twice()
    end)):join()
    assert(ok and a == 7 and b == 14)

    -- They can also use each other.
    local even, odd
    function even(n) return n == 0 or odd(n - 1) end
    function odd(n) return n ~= 0 and even(n - 1) end
    ok, a, b = assert(pthread.create(function()
        return even(10), odd(10)
    end)):join()
    assert(ok and a == true and b == false)

    -- A function that uses itself is still one function.
    local function me() return me end
    ok, a = assert(pthread.create(function(f)
        return f() == f
    end, me)):join()
    assert(ok and a)
    print('function upvalues ok')
end

-- C functions still work when only the thread had their module loaded.
do
    local tostring = tostring
    local ok, s, gettime, clock = assert(pthread.create(function()
        local time = require('time')
        return tostring(7), time.clock_gettime, time.CLOCK_REALTIME
    end)):join()
    assert(ok and s == '7' and gettime(clock))
    print('C functions ok')
end

-- A copied function finds its globals wherever _ENV is among its upvalues.
do
    local prefix = 'n='
    local ok, v = assert(pthread.create(function()
        return prefix .. tostring(1)
    end)):join()
    assert(ok and v == 'n=1')

    -- The globals table is recognized by value, not by name.
    local G = _G
    ok, v = assert(pthread.create(function() return G.tostring(2) end)):join()
    assert(ok and v == '2')

    -- A custom environment is a table like any other.
    local f = load('return x', 'env', 't', {x = 1})
    assert(not pcall(pthread.create, f))
    print('function environments ok')
end

-- Cleanup handlers can have more arguments than fit in the initial stack.
pthread.cleanup.push(select, '#', ('x'):rep(5000):byte(1, -1))
assert(select(2, coroutine.wrap(pthread.cleanup.pop)(true)) == 5000)

-- The status comes before the results of a cleanup handler.
do
    pthread.cleanup.push(function(...) return ... end, 1, 2)
    local ok, one, two = pthread.cleanup.pop(true)
    assert(ok == true and one == 1 and two == 2)
    pthread.cleanup.push(error, 'failed', 0)
    local ok, err = pthread.cleanup.pop(true)
    assert(ok == false and err == 'failed')
end

-- A cleanup handler gets all of its arguments, nils included.
pthread.cleanup.push(select, '#', nil, 3, nil)
assert(select(2, pthread.cleanup.pop(true)) == 3)
print('cleanup arguments and status ok')

-- Threads take and return more values than fit in the initial stack.
do
    local t = assert(pthread.create(function(...) return ... end,
        table.unpack({}, 1, 1000)))
    assert(select('#', t:join()) == 1001)
end

-- join returns what was passed to pthread.exit, also from a coroutine.
do
    local function body(wrap)
        local exit = require('pthread').exit
        if wrap then
            exit = coroutine.wrap(exit)
        end
        exit(1, nil, 'x')
    end
    for _, wrap in ipairs({false, true}) do
        local t = assert(pthread.create(body, wrap))
        local r = table.pack(t:join())
        assert(r.n == 4 and r[1] == true)
        assert(r[2] == 1 and r[3] == nil and r[4] == 'x')
    end
    print('exit ok')
end

-- once calls its function the first time only.
do
    local once = pthread.once.new()
    local ok, a, b = once(function(x, y) return x + y, y end, 1, 2)
    assert(ok and a == 3 and b == 2)
    assert(select('#', once(error)) == 0)

    assert(pthread.once.new()(error) == false)
    ok = pthread.once.new()(function() end)
    assert(ok)

    -- From a coroutine, and one once inside another.
    local outer, inner = pthread.once.new(), pthread.once.new()
    coroutine.wrap(function()
        local ok, ok2, v = outer(function()
            return inner(function() return 'in' end)
        end)
        assert(ok and ok2 and v == 'in')

        -- A nested call that runs nothing doesn't hide the outer one.
        local ok, n = pthread.once.new()(function()
            return select('#', inner(error))
        end)
        assert(ok and n == 0)
    end)()
    print('once ok')
end

-- The main thread's cleanup handlers run when it exits, and joining it closes
-- its state, too.  This ends the test.
do
    local self = pthread.self()
    local cleaned = os.tmpname()
    pthread.cleanup.push(os.remove, cleaned)
    local marker = os.tmpname()
    keep = setmetatable({}, {__gc = function()
        os.remove(marker)
    end})
    assert(pthread.create(function(cookie, cleaned, marker)
        local ok, v = require('pthread').retain(cookie):join()
        ok = ok and v == 'x'
        ok = ok and not io.open(cleaned) and not io.open(marker)
        print('main thread', ok and 'ok' or 'failed')
        os.exit(ok)
    end, self:cookie(), cleaned, marker))
    pthread.exit('x')
end

-- vim: set et sw=4:
