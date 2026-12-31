#!/usr/libexec/flua

local stdio = require('stdio')
local unistd = require('unistd')

-- fdopen gives file handles; closing a handle closes its descriptor.
local r, w = assert(unistd.pipe())
do
	local input <close> = assert(stdio.fdopen(r))
	local output <close> = assert(stdio.fdopen(w, 'w'))
	assert(stdio.fileno(input) == r)
	assert(output:fileno() == w)
	assert(output:write('hello\n'))
	assert(output:close())
	assert(input:read('l') == 'hello')
	assert(input:read('l') == nil)
end
assert(not unistd.close(r))
assert(not unistd.close(w))

-- Failure returns nil, message, errno.
local f, err, code = stdio.fdopen(-1)
assert(f == nil and type(err) == 'string' and type(code) == 'number')
f = nil
collectgarbage()
