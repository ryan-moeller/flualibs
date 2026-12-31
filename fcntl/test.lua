#!/usr/libexec/flua

local fcntl = require('fcntl')
local socket = require('sys.socket')
local unistd = require('unistd')
local user = require('sys.user')

-- A regular file.
do
	local path = os.tmpname()
	local f <close> = assert(io.open(path, 'w+'))
	assert(os.remove(path))
	assert(f:write('hello'))
	assert(f:flush())

	local kif = assert(fcntl.fcntl(f, fcntl.F_KINFO))
	assert(kif.structsize > 0)
	assert(kif.type == user.KF_TYPE_VNODE)
	assert(kif.flags & user.KF_FLAG_READ ~= 0)
	assert(kif.flags & user.KF_FLAG_WRITE ~= 0)
	assert(kif.ref_count >= 1)
	assert(kif.offset == 5)
	assert(kif.file.type == user.KF_VTYPE_VREG)
	assert(kif.file.size == 5)
	assert(kif.file.mode & tonumber('0600', 8) == tonumber('0600', 8))
	-- The other union members are not valid for this type.
	assert(kif.sock == nil)
	assert(kif.pipe == nil)
	assert(kif.nonexistent == nil)
end

-- A pipe.
do
	local r, w = assert(unistd.pipe())
	local kif = assert(fcntl.fcntl(r, fcntl.F_KINFO))
	assert(kif.type == user.KF_TYPE_PIPE)
	assert(kif.fd == r)
	assert(kif.pipe.buffer_size >= 0)
	assert(kif.file == nil)
	assert(kif.sock == nil)
	assert(assert(fcntl.fcntl(w, fcntl.F_KINFO)).fd == w)
	assert(unistd.close(r))
	assert(unistd.close(w))
end

-- A socket.
do
	local a, b = assert(socket.socketpair(socket.AF_UNIX,
	    socket.SOCK_STREAM, 0))
	local kif = assert(fcntl.fcntl(a, fcntl.F_KINFO))
	assert(kif.type == user.KF_TYPE_SOCKET)
	assert(kif.sock.domain == socket.AF_UNIX)
	assert(kif.sock.type == socket.SOCK_STREAM)
	assert(kif.sock.protocol == 0)
	assert(kif.pipe == nil)
	assert(kif.file == nil)
	assert(unistd.close(a))
	assert(unistd.close(b))
end

-- A closed descriptor fails.
do
	local kif, err, code = fcntl.fcntl(1000000, fcntl.F_KINFO)
	assert(kif == nil and err ~= nil and code == 9) -- EBADF
end

-- Objects stay usable after collection of everything else.
do
	local kif = assert(fcntl.fcntl(0, fcntl.F_KINFO))
	collectgarbage()
	collectgarbage()
	assert(kif.fd == 0)
end
