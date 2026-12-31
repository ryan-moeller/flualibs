#!/usr/libexec/flua

local socket = require('sys.socket')
local inet = require('netinet.in')
local nl = require('netlink.netlink')
local rt = require('netlink.netlink_route')
local snl = require('netlink.netlink_snl')
local snlrt = require('netlink.netlink_snl_route')
local ifcfg = require('ifconfig').open()

local ss <close> = assert(snl.snl_init(nl.NETLINK_ROUTE))

local function dump(type, body, parser, f)
	local w = assert(ss:init_writer())
	assert(w:create_msg_request(type, nl.NLM_F_REQUEST | nl.NLM_F_DUMP))
	assert(w:reserve_msg_data(body))
	local msg = assert(w:finalize_msg())
	assert(ss:send_message(msg))
	while true do
		local m, e = ss:read_reply_multi(msg.nlmsg_seq)
		if not m then
			assert(e.error == 0, e.error_str)
			break
		end
		f(assert(ss:parse_nlmsg(m, parser)))
	end
	ss:clear_lb()
end

-- Links, by both parsers, match ifconfig's interfaces.
local ifinfomsg = string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0)
local links, simple = {}, {}
dump(rt.RTM_GETLINK, ifinfomsg, snlrt.snl_rtm_link_parser, function(l)
	assert(l.ifi_index > 0 and l.ifla_mtu > 0)
	if rt.IFLAF_GROUP then
		assert(type(l.iflaf_groups) == 'table')
	end
	assert(type(l.iflaf_caps) == 'table')
	links[l.ifla_ifname] = l
end)
dump(rt.RTM_GETLINK, ifinfomsg, snlrt.snl_rtm_link_parser_simple, function(l)
	assert(links[l.ifla_ifname].ifi_index == l.ifi_index)
	simple[l.ifla_ifname] = true
end)
ifcfg:foreach_iface(function(_, iface)
	local name = iface:name()
	assert(links[name], name .. ' missing from RTM_GETLINK dump')
	assert(simple[name], name .. ' missing from the simple dump')
end)

-- lo0 has 127.0.0.1.
local lo = assert(links.lo0)
local loopback = false
local loaddr
local ifaddrmsg = string.pack('BBBBI4', socket.AF_INET, 0, 0, 0, 0)
dump(rt.RTM_GETADDR, ifaddrmsg, snlrt.snl_rtm_addr_parser, function(a)
	assert(a.ifa_family == socket.AF_INET)
	if a.ifa_index == lo.ifi_index and
	    inet.sockaddr_in(a.ifa_local).addr == 0x7f000001 then
		loopback = true
		loaddr = a.ifa_local
	end
end)
assert(loopback, 'no 127.0.0.1 on lo0')

-- Routes and neighbours parse.
local rtmsg = string.pack('BBBBBBBBI4', socket.AF_INET, 0, 0, 0, 0, 0, 0, 0, 0)
local routes = 0
dump(rt.RTM_GETROUTE, rtmsg, snlrt.snl_rtm_route_parser, function(r)
	assert(r.rtm_family == socket.AF_INET)
	assert(type(r.rta_multipath) == 'table')
	routes = routes + 1
end)
assert(routes > 0)
local ndmsg = string.pack('BBBBi4I2BB', socket.AF_INET, 0, 0, 0, 0, 0, 0, 0)
dump(rt.RTM_GETNEIGH, ndmsg, snlrt.snl_rtm_neigh_parser, function(n)
	assert(n.ndm_family == socket.AF_INET)
end)

-- The address attribute helpers.
local w = assert(ss:init_writer())
assert(w:create_msg_request(rt.RTM_GETROUTE))
assert(snlrt.snl_add_msg_attr_ip4(w, rt.RTA_DST, '\127\0\0\1'))
assert(snlrt.snl_add_msg_attr_ip(w, rt.RTA_GATEWAY, loaddr))
assert(snlrt.snl_add_msg_attr_ip6(w, rt.RTA_DST, ('\0'):rep(15) .. '\1'))
assert(not pcall(snlrt.snl_add_msg_attr_ip4, w, rt.RTA_DST, '\127'))
local msg = assert(w:finalize_msg())
assert(msg:data() ==
    string.pack('I2I2', 8, rt.RTA_DST) .. '\127\0\0\1' ..
    string.pack('I2I2', 8, rt.RTA_GATEWAY) .. '\127\0\0\1' ..
    string.pack('I2I2', 20, rt.RTA_DST) .. ('\0'):rep(15) .. '\1')

-- RTA_VIA carries the family and the address, padded.
w = assert(ss:init_writer())
assert(w:create_msg_request(rt.RTM_GETROUTE))
assert(snlrt.snl_add_msg_attr_ipvia(w, rt.RTA_VIA, loaddr))
msg = assert(w:finalize_msg())
assert(msg:data() ==
    string.pack('I2I2', 9, rt.RTA_VIA) .. string.char(socket.AF_INET) ..
    '\127\0\0\1\0\0\0')
print('ok')
