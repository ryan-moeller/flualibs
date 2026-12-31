#!/usr/libexec/flua

local socket = require('sys.socket')
local nl = require('netlink.netlink')
local rt = require('netlink.netlink_route')
local ifcfg = require('ifconfig').open()

local s = assert(socket.socket(socket.AF_NETLINK, socket.SOCK_RAW,
    nl.NETLINK_ROUTE))
assert(socket.setsockopt(s, nl.SOL_NETLINK, nl.NETLINK_ADD_MEMBERSHIP,
    string.pack('i', rt.RTNLGRP_LINK)))
local sa = nl.sockaddr_nl(assert(socket.getsockname(s)))
assert(sa.pid and sa.groups)

-- RTM_GETLINK dump: struct nlmsghdr, then struct ifinfomsg.
local ifi = string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0)
local hdr = string.pack('I4I2I2I4I4', 16 + #ifi, rt.RTM_GETLINK,
    nl.NLM_F_REQUEST | nl.NLM_F_DUMP, 1, 0)
assert(socket.send(s, hdr .. ifi))

local links = {}
local done = false
while not done do
	local buf = assert(socket.recv(s, 65536))
	local off = 1
	while off <= #buf do
		local len, type = string.unpack('I4I2', buf, off)
		if type == nl.NLMSG_DONE then
			done = true
			break
		end
		assert(type == rt.RTM_NEWLINK, 'unexpected type ' .. type)
		local p = off + 16 + #ifi
		while p < off + len do
			local alen, atype = string.unpack('I2I2', buf, p)
			if atype == rt.IFLA_IFNAME then
				links[string.unpack('z', buf, p + 4)] = true
			end
			p = p + ((alen + 3) & ~3)
		end
		off = off + ((len + 3) & ~3)
	end
end

ifcfg:foreach_iface(function(_, iface)
	local name = iface:name()
	assert(links[name], name .. ' missing from RTM_GETLINK dump')
	print(name)
end)
