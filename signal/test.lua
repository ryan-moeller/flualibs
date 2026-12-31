#!/usr/libexec/flua

local signal = require('signal')
local unistd = require('unistd')

assert(signal.kill(unistd.getpid(), 0))
local ok, err, code = signal.kill(unistd.getpid(), 9999)
assert(not ok and code == 22)
local pid = assert(unistd.fork())
if pid == 0 then
	unistd.pause()
	unistd._exit(1)
end
assert(signal.kill(pid, signal.SIGKILL))
