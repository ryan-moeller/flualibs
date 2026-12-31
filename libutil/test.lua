#!/usr/libexec/flua

local util = require('util')

local quantity = '123456789K'
local number = assert(util.expand_number(quantity))
print("number:", number)
-- Before FreeBSD 15.0, expand_number is the unsigned one and there is no other.
if util.expand_unsigned then
	assert(util.expand_unsigned(quantity) == number)
	assert(util.expand_number("-1K") == -1024)
end
local human = assert(util.humanize_number(#quantity, number, "",
    util.HN_AUTOSCALE, util.HN_NOSPACE))
print("human:", human)
assert(quantity == human)
