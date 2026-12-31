#!/usr/libexec/flua

local limits = require('sys.limits')
local unistd = require('unistd')
local copy_file_range = unistd.copy_file_range

do
	local from <close> = assert(io.open('/COPYRIGHT'))
	local to <close> = assert(io.tmpfile())
	local len = assert(copy_file_range(from, 0, to, 0, limits.SSIZE_MAX, 0))
	local text = from:read('a')
	assert(len == #text)
	assert(to:read('a') == text)
end

-- exec*: run each in a child, read what it prints
local function exec(fn)
	local rd, wr = assert(unistd.pipe())
	local pid = assert(unistd.fork())
	if pid == 0 then
		unistd.dup2(wr, 1)
		unistd.close(rd)
		fn()
		unistd._exit(99)
	end
	unistd.close(wr)
	local out = unistd.read(rd, 100)
	unistd.close(rd)
	return out
end
local sh = {'sh', '-c', 'echo "$A$#$1"', 'sh', 'x'}
assert(exec(function() unistd.execv('/bin/sh', sh) end) == '1x\n')
assert(exec(function() unistd.execvp('sh', sh) end) == '1x\n')
assert(exec(function() unistd.execve('/bin/sh', sh, {'A=a'}) end) == 'a1x\n')
assert(exec(function() unistd.execve('/bin/sh', sh, {A = 'b'}) end) == 'b1x\n')
assert(exec(function() unistd.execve('/bin/sh', sh, {}) end) == '1x\n')
assert(exec(function()
	unistd.fexecve(assert(io.open('/bin/sh')), sh, {A = 'c'})
end) == 'c1x\n')
local ok, err, code = unistd.execv('/nonexistent', {'x'})
assert(not ok and code == 2)
assert(not pcall(unistd.execv, '/bin/sh', {'sh', 1}))
