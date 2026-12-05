local efivar = require('efivar')

assert(efivar.variables_supported())

local guid = assert(efivar.name_to_guid("global"))
assert(guid == efivar.GLOBAL_GUID)
assert(efivar.guid_to_name(guid) == "global")
assert(not efivar.name_to_guid("no such guid"))
assert(not pcall(efivar.get_variable, "bogus", "BootOrder"))

local data, attributes = assert(efivar.get_variable(guid, "BootOrder"))
assert(#data == efivar.get_variable_size(guid, "BootOrder"))
assert(attributes == efivar.get_variable_attributes(guid, "BootOrder"))
assert(not efivar.get_variable(guid, "NoSuchVariable"))

local count, found = 0, false
for g, name in efivar.variables() do
	count = count + 1
	found = found or (g == guid and name == "BootOrder")
end
assert(count > 0 and found)
for _ in efivar.variables() do break end
collectgarbage()
print("variables:", count)

-- Writing is opt-in. Uses a volatile variable under a private GUID.
if os.getenv("EFIVAR_TEST_WRITE") then
	local test = "7d1c9a52-3e0f-4b8a-9f61-2c4d5e6a7b80"
	local access = efivar.VARIABLE_BOOTSERVICE_ACCESS |
	    efivar.VARIABLE_RUNTIME_ACCESS
	assert(efivar.set_variable(test, "flualibs", "a\0b", access))
	assert(efivar.get_variable(test, "flualibs") == "a\0b")
	assert(efivar.del_variable(test, "flualibs"))
	assert(not efivar.get_variable(test, "flualibs"))
	print("write test passed")
end
