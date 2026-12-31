#!/usr/libexec/flua

local sysctl = require('sys.sysctl')
local unistd = require('unistd')

for mib in sysctl.sysctl():iter_noskip() do
	print(mib:name(), mib:format(), mib:description())
end

-- Only present when ZFS is loaded.
local kstat = sysctl.sysctl('kstat.zfs')
if kstat then
	for mib in kstat:iter() do
		print(mib:name(), mib:value())
	end
end

local ostype = sysctl.sysctl('kern.ostype')
assert(ostype:value() == 'FreeBSD')
assert(ostype:value({}) == 'FreeBSD')
assert(ostype:value({raw=false}) == 'FreeBSD')
assert(ostype:value({raw=true}) == 'FreeBSD\0')

local osreldate = sysctl.sysctl('kern.osreldate')
assert(osreldate:value({raw=true}) == string.pack('i', osreldate:value()))
assert(not pcall(osreldate.value, osreldate, 1024, {raw=true}))
assert(not pcall(osreldate.value, osreldate, {}, {raw=true}))

-- Only change the hostname when it is private to a jail.
if sysctl.sysctl('security.jail.jailed'):value() == 1 and
    unistd.geteuid() == 0 then
	local hostname = sysctl.sysctl('kern.hostname')
	local original = hostname:value()
	hostname:value('cooked')
	assert(hostname:value() == 'cooked')
	hostname:value('raw', {raw=true})
	assert(hostname:value() == 'raw')
	hostname:value(original)
	assert(hostname:value() == original)
end
