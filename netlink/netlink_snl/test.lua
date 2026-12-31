#!/usr/libexec/flua

local nl = require('netlink.netlink')
local rt = require('netlink.netlink_route')
local snl = require('netlink.netlink_snl')

local ss = assert(snl.snl_init(nl.NETLINK_ROUTE))
assert(ss:fileno() >= 0)
local seq = ss:get_seq()

-- The writer's encoding: header, family header, attributes, nesting.
local w = assert(ss:init_writer())
assert(w:create_msg_request(rt.RTM_GETLINK))
assert(w:reserve_msg_data(string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0)))
assert(w:add_msg_attr_u8(1, 0x12))
assert(w:add_msg_attr_u32(2, 0x12345678))
assert(w:add_msg_attr_s16(3, -2))
assert(w:add_msg_attr_string(4, 'abc'))
assert(w:add_msg_attr_flag(5))
local off = assert(w:add_msg_attr_nested(6))
assert(w:add_msg_attr_u64(7, 1 << 40))
w:end_attr_nested(off)
local msg = assert(w:finalize_msg())
assert(msg.nlmsg_type == rt.RTM_GETLINK)
assert(msg.nlmsg_flags == nl.NLM_F_REQUEST | nl.NLM_F_ACK)
assert(msg.nlmsg_seq > seq)
assert(msg.nlmsg_len == 16 + #msg:data())
local expect = string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0) ..
    string.pack('I2I2Bxxx', 5, 1, 0x12) ..
    string.pack('I2I2I4', 8, 2, 0x12345678) ..
    string.pack('I2I2i2xx', 6, 3, -2) ..
    string.pack('I2I2z', 8, 4, 'abc') ..
    string.pack('I2I2', 4, 5) ..
    string.pack('I2I2', 16, 6) .. string.pack('I2I2I8', 12, 7, 1 << 40)
assert(msg:data() == expect)
assert(not pcall(w.end_attr_nested, w, 9999))
w:abort_msg()

-- Every integer writer, with negative and boundary values.
assert(w:create_msg_request(rt.RTM_GETLINK))
assert(w:add_msg_attr_u16(1, 0xbeef))
assert(w:add_msg_attr_s8(2, -3))
assert(w:add_msg_attr_s32(3, -0x12345678))
assert(w:add_msg_attr_s64(4, -(1 << 40)))
assert(w:add_msg_attr_u64(5, -1))
assert(w:add_msg_attr(6, 'raw'))
if w.add_msg_attr_bool then
	assert(w:add_msg_attr_bool(7, true))
	assert(w:add_msg_attr_bool(8, false))
	assert(not pcall(w.add_msg_attr_bool, w, 9, 1))
end
msg = assert(w:finalize_msg())
expect = string.pack('I2I2I2xx', 6, 1, 0xbeef) ..
    string.pack('I2I2i1xxx', 5, 2, -3) ..
    string.pack('I2I2i4', 8, 3, -0x12345678) ..
    string.pack('I2I2i8', 12, 4, -(1 << 40)) ..
    string.pack('I2I2I8', 12, 5, -1) ..
    string.pack('I2I2c3x', 7, 6, 'raw')
if w.add_msg_attr_bool then
	expect = expect .. string.pack('I2I2Bxxx', 5, 7, 1) ..
	    string.pack('I2I2Bxxx', 5, 8, 0)
end
assert(msg:data() == expect)
w:abort_msg()

-- Argument checking.
assert(not pcall(w.create_msg_request, w, 'x'))
assert(not pcall(w.add_msg_attr_u8, w, 1, 'x'))
assert(not pcall(w.add_msg_attr_string, w, 1, {}))
assert(not pcall(w.add_msg_attr, w, 1, ('x'):rep(70000)))
assert(not pcall(ss.send, ss, nil))
assert(not pcall(ss.read_reply, ss, 'x'))
assert(not pcall(ss.parse_nlmsg, ss, 'x', 'x'))
assert(not pcall(snl.snl_init, 'x'))
assert(snl.snl_init(-1) == nil)

-- A dump through the writer.
assert(w:create_msg_request(rt.RTM_GETLINK, nl.NLM_F_REQUEST | nl.NLM_F_DUMP))
assert(w:reserve_msg_data(string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0)))
msg = assert(w:finalize_msg())
assert(ss:send_message(msg))
local n = 0
while true do
	local m, e = ss:read_reply_multi(msg.nlmsg_seq)
	if not m then
		assert(e.error == 0, e.error_str)
		break
	end
	assert(m.nlmsg_type == rt.RTM_NEWLINK)
	assert(m.nlmsg_seq == msg.nlmsg_seq)
	n = n + 1
end
assert(n > 0)

-- The same dump read message by message, up to NLMSG_DONE.
assert(w:create_msg_request(rt.RTM_GETLINK, nl.NLM_F_REQUEST | nl.NLM_F_DUMP))
assert(w:reserve_msg_data(string.pack('BBI2i4I4I4', 0, 0, 0, 0, 0, 0)))
msg = assert(w:finalize_msg())
assert(ss:send_message(msg))
n = 0
while true do
	local m = assert(ss:read_message())
	if m.nlmsg_type == nl.NLMSG_DONE then
		break
	end
	assert(m.nlmsg_type == rt.RTM_NEWLINK)
	assert(m.nlmsg_len == 16 + #m:data())
	n = n + 1
end
assert(n > 0)

-- An error reply: RTM_GETLINK for a missing ifindex.
assert(w:create_msg_request(rt.RTM_GETLINK))
assert(w:reserve_msg_data(string.pack('BBI2i4I4I4', 0, 0, 0, 99999, 0, 0)))
msg = assert(w:finalize_msg())
assert(ss:send_message(msg))
local ok, e = ss:read_reply_code(msg.nlmsg_seq)
assert(not ok and e.error ~= 0)

-- The same request sent with send_msgs, its reply parsed by parse_errmsg.
assert(w:create_msg_request(rt.RTM_GETLINK))
assert(w:reserve_msg_data(string.pack('BBI2i4I4I4', 0, 0, 0, 99999, 0, 0)))
msg = assert(w:finalize_msg())
assert(w:send_msgs())
local m = assert(ss:read_reply(msg.nlmsg_seq))
assert(m.nlmsg_type == nl.NLMSG_ERROR)
assert(ss:parse_errmsg(m).error == e.error)

-- clear_lb makes the writer stale; free is idempotent.
ss:clear_lb()
assert(not pcall(w.finalize_msg, w))
-- A writer made after the clear is current.
w = assert(ss:init_writer())
assert(w:create_msg_request(rt.RTM_GETLINK))
w:abort_msg()
-- A writer whose state is freed is unusable.
ss:free()
assert(not pcall(w.get_msg_offset, w))
ss:free()
assert(not pcall(ss.fileno, ss))
assert(not pcall(ss.get_seq, ss))
assert(not pcall(ss.init_writer, ss))
local fd
do
	local ss2 <close> = assert(snl.snl_init(nl.NETLINK_ROUTE))
	fd = ss2:fileno()
end
-- __close released the descriptor, so the next socket reuses it.
local ss3 = assert(snl.snl_init(nl.NETLINK_ROUTE))
assert(ss3:fileno() == fd, 'closed descriptor was not released')
-- A collected state releases its socket too.
ss3 = nil
collectgarbage()
ss3 = assert(snl.snl_init(nl.NETLINK_ROUTE))
assert(ss3:fileno() == fd, 'collected descriptor was not released')
ss3:free()
ss = nil
w = nil
collectgarbage()
print('ok')
