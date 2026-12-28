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

-- vim: set et sw=4:
