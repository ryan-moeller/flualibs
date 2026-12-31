#!/usr/libexec/flua

local nl = require('netlink.netlink')
local genl = require('netlink.netlink_generic')
local snl = require('netlink.netlink_snl')
local snlgen = require('netlink.netlink_snl_generic')

local ss <close> = assert(snl.snl_init(nl.NETLINK_GENERIC))
assert(snlgen.snl_get_genl_family(ss, 'nlctrl') == genl.GENL_ID_CTRL)
assert(snlgen.snl_get_genl_family(ss, 'no_such_family') == nil)
if snlgen.snl_get_genl_mcast_group then
	local group, family =
	    snlgen.snl_get_genl_mcast_group(ss, 'nlctrl', 'notify')
	assert(group and family == genl.GENL_ID_CTRL)
	assert(snlgen.snl_get_genl_mcast_group(ss, 'nlctrl',
	    'no_such_group') == nil)
end

-- A CTRL_CMD_GETFAMILY dump lists nlctrl.
local w = assert(ss:init_writer())
assert(snlgen.snl_create_genl_msg_request(w, genl.GENL_ID_CTRL,
    genl.CTRL_CMD_GETFAMILY, nl.NLM_F_REQUEST | nl.NLM_F_DUMP))
local msg = assert(w:finalize_msg())
assert(msg.nlmsg_type == genl.GENL_ID_CTRL)
assert(string.unpack('B', msg:data()) == genl.CTRL_CMD_GETFAMILY)
assert(ss:send_message(msg))
local n = 0
while true do
	local m, e = ss:read_reply_multi(msg.nlmsg_seq)
	if not m then
		assert(e.error == 0, e.error_str)
		break
	end
	n = n + 1
end
assert(n > 0)
print('ok')
