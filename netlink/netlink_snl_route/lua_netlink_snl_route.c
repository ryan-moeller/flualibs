/*
 * Copyright (c) 2026 Ryan Moeller
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netlink/netlink.h>
#include <netlink/netlink_route.h>
#include <netlink/netlink_snl.h>
#include <netlink/netlink_snl_route.h>
#include <netlink/netlink_snl_route_parsers.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "netlink/netlink_snl/lua_snl.h"
#include "sys/socket/lua_socket.h"
#include "luaerror.h"

int luaopen_netlink_netlink_snl_route(lua_State *);

#define INT(f)		LUA_SNL_INT(p, f)
#define BOOL(f)		LUA_SNL_BOOL(p, f)
#define STRING(f)	LUA_SNL_STRING(p, f)
#define NLA(f)		LUA_SNL_NLA(p, f)
#define ADDR(f) ({			\
	pushaddr(L, p->f);		\
	lua_setfield(L, -2, #f);	\
})

typedef void push_item_f(lua_State *, const void *);

static void
pushparray(lua_State *L, uint32_t count, void **items, push_item_f *push)
{
	lua_createtable(L, count, 0);
	for (uint32_t i = 0; i < count; i++) {
		push(L, items[i]);
		lua_rawseti(L, -2, i + 1);
	}
}

/*
 * RTA_IFA came with RTA_PREFSRC support, which also added the
 * rta_pref_src and rta_metric fields; older headers have neither.
 */
#ifdef RTA_IFA
#define HAVE_RTA_PREFSRC
#endif

/*
 * Which parser structures exist depends on the release; the
 * __FreeBSD_version values are the first bump of each branch that has
 * them.  Before HAVE_PARRAY arrays were structs of their own, with
 * differently named members.
 */
#if __FreeBSD_version >= 1600013 || \
    (__FreeBSD_version >= 1500507 && __FreeBSD_version < 1600000)
#define HAVE_MPATH_NH_EXPIRE
#endif
#if __FreeBSD_version >= 1600021 || \
    (__FreeBSD_version >= 1501507 && __FreeBSD_version < 1600000)
#define HAVE_PARRAY
#define HAVE_IFLAF_GROUP
#endif
#if __FreeBSD_version >= 1600024 || \
    (__FreeBSD_version >= 1501507 && __FreeBSD_version < 1600000)
#define HAVE_IFLA_NUM_VF
#define HAVE_IFLAF_VF
#endif

#define PARRAYX(f, count, items, push) ({				\
	pushparray(L, p->f.count, (void **)p->f.items, push);		\
	lua_setfield(L, -2, #f);					\
})
#define PARRAY(f, push)	PARRAYX(f, count, items, push)

static void
push_mpath_nh(lua_State *L, const void *item)
{
	const struct rta_mpath_nh *p = item;

	lua_newtable(L);
	ADDR(gw);
	INT(ifindex);
	INT(rtnh_flags);
	INT(rtnh_weight);
	INT(rtax_mtu);
	INT(rta_rtflags);
#ifdef HAVE_MPATH_NH_EXPIRE
	INT(rta_expire);
#endif
#ifdef HAVE_RTA_PREFSRC
	INT(rta_metric);
#endif
}

static void
push_route(lua_State *L, const void *target)
{
	const struct snl_parsed_route *p = target;

	lua_newtable(L);
	ADDR(rta_dst);
	ADDR(rta_gw);
#ifdef HAVE_RTA_PREFSRC
	ADDR(rta_pref_src);
#endif
	NLA(rta_metrics);
#ifdef HAVE_PARRAY
	PARRAY(rta_multipath, push_mpath_nh);
#else
	PARRAYX(rta_multipath, num_nhops, nhops, push_mpath_nh);
#endif
	INT(rta_oif);
	INT(rta_expire);
	INT(rta_table);
	INT(rta_knh_id);
	INT(rta_nh_id);
	INT(rta_rtflags);
	INT(rtax_mtu);
	INT(rtax_weight);
#ifdef HAVE_RTA_PREFSRC
	INT(rta_metric);
#endif
	INT(rtm_family);
	INT(rtm_type);
	INT(rtm_protocol);
	INT(rtm_dst_len);
}

static void
push_stats64(lua_State *L, const struct rtnl_link_stats64 *p)
{
	if (p == NULL) {
		lua_pushnil(L);
		return;
	}
	lua_newtable(L);
	INT(rx_packets);
	INT(tx_packets);
	INT(rx_bytes);
	INT(tx_bytes);
	INT(rx_errors);
	INT(tx_errors);
	INT(rx_dropped);
	INT(tx_dropped);
	INT(multicast);
	INT(collisions);
	INT(rx_length_errors);
	INT(rx_over_errors);
	INT(rx_crc_errors);
	INT(rx_frame_errors);
	INT(rx_fifo_errors);
	INT(rx_missed_errors);
	INT(tx_aborted_errors);
	INT(tx_carrier_errors);
	INT(tx_fifo_errors);
	INT(tx_heartbeat_errors);
	INT(tx_window_errors);
	INT(rx_compressed);
	INT(tx_compressed);
	INT(rx_nohandler);
}

static void
push_words(lua_State *L, const uint32_t *words, uint32_t n)
{
	if (words == NULL) {
		lua_pushnil(L);
		return;
	}
	lua_createtable(L, n, 0);
	for (uint32_t i = 0; i < n; i++) {
		lua_pushinteger(L, words[i]);
		lua_rawseti(L, -2, i + 1);
	}
}

static void
push_bit(lua_State *L, const void *item)
{
	const struct snl_attr_bit *p = item;

	lua_newtable(L);
	INT(bit_index);
	STRING(bit_name);
	BOOL(bit_value);
}

/* The mask and value are arrays of 32-bit words. */
static void
push_bitset(lua_State *L, const struct snl_attr_bitset *p)
{
	uint32_t n = roundup2(p->nla_bitset_size, 32) / 32;

	lua_newtable(L);
	INT(nla_bitset_size);
	push_words(L, p->nla_bitset_mask, n);
	lua_setfield(L, -2, "nla_bitset_mask");
	push_words(L, p->nla_bitset_value, n);
	lua_setfield(L, -2, "nla_bitset_value");
#ifdef HAVE_PARRAY
	PARRAY(bits, push_bit);
#else
	PARRAYX(bits, num_bits, bits, push_bit);
#endif
}

#ifdef HAVE_IFLAF_GROUP
static void
push_ifgroup(lua_State *L, const void *item)
{
	lua_pushstring(L, item);
}
#endif

#ifdef HAVE_IFLAF_VF
static void
push_vf_driver_field(lua_State *L, const void *item)
{
	const struct snl_parsed_vf_driver_field *p = item;

	lua_newtable(L);
	STRING(name);
	INT(type);
	BOOL(boolean);
	INT(number);
	STRING(string);
	NLA(binary);
}

static void
push_vf_driver(lua_State *L, const void *item)
{
	const struct snl_parsed_vf_driver *p = item;

	lua_newtable(L);
	STRING(name);
	INT(version);
	BOOL(version_present);
	PARRAY(fields, push_vf_driver_field);
}

static void
push_vf(lua_State *L, const void *item)
{
	const struct snl_parsed_vf *p = item;

	lua_newtable(L);
	INT(attrs);
	INT(min_tx_rate_bps);
	INT(max_tx_rate_bps);
	INT(index);
	BOOL(index_present);
	INT(vlan_count);
	INT(vlan_limit);
	INT(tx_queue_count);
	INT(rx_queue_count);
	INT(vlan);
	INT(vlan_proto);
	INT(vlan_pcp);
	BOOL(configured);
	BOOL(initialized);
	INT(vlan_mode);
	BOOL(allow_set_mac);
	BOOL(allow_set_vlan);
	BOOL(mac_anti_spoof);
	BOOL(allow_promisc);
	BOOL(traffic_allowed);
	BOOL(fault_blocked);
	BOOL(quarantined);
	INT(link_state_policy);
	STRING(api_version);
	NLA(mac);
	PARRAY(drivers, push_vf_driver);
}

static void
push_vf_status(lua_State *L, const struct snl_parsed_vf_status *p)
{
	lua_newtable(L);
	INT(pf_link_speed);
	INT(error);
	INT(pf_link_state);
	BOOL(present);
	BOOL(pf_link_state_present);
	PARRAY(vfs, push_vf);
}
#endif

static void
push_link(lua_State *L, const void *target)
{
	const struct snl_parsed_link *p = target;

	lua_newtable(L);
	INT(ifi_index);
	INT(ifi_flags);
	INT(ifi_change);
	INT(ifi_type);
	INT(ifla_operstate);
	INT(ifla_carrier);
	INT(ifla_mtu);
	STRING(ifla_ifname);
	NLA(ifla_address);
	NLA(ifla_broadcast);
	STRING(ifla_ifalias);
	INT(ifla_promiscuity);
#ifdef HAVE_IFLA_NUM_VF
	INT(ifla_num_vf);
#endif
	push_stats64(L, p->ifla_stats64);
	lua_setfield(L, -2, "ifla_stats64");
	NLA(iflaf_orig_hwaddr);
	push_bitset(L, &p->iflaf_caps);
	lua_setfield(L, -2, "iflaf_caps");
#ifdef HAVE_IFLAF_GROUP
	PARRAY(iflaf_groups, push_ifgroup);
#endif
#ifdef HAVE_IFLAF_VF
	push_vf_status(L, &p->iflaf_vf_status);
	lua_setfield(L, -2, "iflaf_vf_status");
#endif
}

static void
push_link_simple(lua_State *L, const void *target)
{
	const struct snl_parsed_link_simple *p = target;

	lua_newtable(L);
	INT(ifi_index);
	INT(ifla_mtu);
	INT(ifi_type);
	INT(ifi_flags);
	STRING(ifla_ifname);
}

static void
push_neigh(lua_State *L, const void *target)
{
	const struct snl_parsed_neigh *p = target;

	lua_newtable(L);
	INT(ndm_family);
	INT(ndm_flags);
	INT(ndm_state);
	INT(nda_ifindex);
	INT(nda_probes);
	INT(ndaf_next_ts);
	ADDR(nda_dst);
	NLA(nda_lladdr);
}

static void
push_cacheinfo(lua_State *L, const struct ifa_cacheinfo *p)
{
	if (p == NULL) {
		lua_pushnil(L);
		return;
	}
	lua_newtable(L);
	INT(ifa_prefered);
	INT(ifa_valid);
	INT(cstamp);
	INT(tstamp);
}

static void
push_addr(lua_State *L, const void *target)
{
	const struct snl_parsed_addr *p = target;

	lua_newtable(L);
	INT(ifa_family);
	INT(ifa_prefixlen);
	INT(ifa_index);
	ADDR(ifa_local);
	ADDR(ifa_address);
	ADDR(ifa_broadcast);
	STRING(ifa_label);
	push_cacheinfo(L, p->ifa_cacheinfo);
	lua_setfield(L, -2, "ifa_cacheinfo");
	INT(ifaf_vhid);
	INT(ifaf_flags);
}

static void
push_nhop(lua_State *L, const void *target)
{
	const struct snl_parsed_nhop *p = target;

	lua_newtable(L);
	INT(nha_id);
	INT(nha_blackhole);
	INT(nha_groups);
	INT(nhaf_knhops);
	INT(nhaf_family);
	INT(nha_oif);
	ADDR(nha_gw);
	INT(nh_family);
	INT(nh_protocol);
	INT(nhaf_table);
	INT(nhaf_kid);
	INT(nhaf_aif);
}

#undef INT
#undef BOOL
#undef STRING
#undef NLA
#undef ADDR
#undef PARRAY
#undef PARRAYX

static int
l_add_msg_attr_ip4(lua_State *L)
{
	struct snl_writer *nw;
	const char *addr;
	size_t len;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	addr = luaL_checklstring(L, 3, &len);
	luaL_argcheck(L, len == sizeof(struct in_addr), 3,
	    "expected a 4-byte in_addr");
	lua_pushboolean(L, snl_add_msg_attr_ip4(nw, type,
	    (const struct in_addr *)(const void *)addr));
	return (1);
}

static int
l_add_msg_attr_ip6(lua_State *L)
{
	struct snl_writer *nw;
	const char *addr;
	size_t len;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	addr = luaL_checklstring(L, 3, &len);
	luaL_argcheck(L, len == sizeof(struct in6_addr), 3,
	    "expected a 16-byte in6_addr");
	lua_pushboolean(L, snl_add_msg_attr_ip6(nw, type,
	    (const struct in6_addr *)(const void *)addr));
	return (1);
}

static int
l_add_msg_attr_ip(lua_State *L)
{
	struct sockaddr_storage ss;
	struct snl_writer *nw;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	checkaddr(L, 3, &ss);
	lua_pushboolean(L, snl_add_msg_attr_ip(nw, type,
	    (const struct sockaddr *)&ss));
	return (1);
}

static int
l_add_msg_attr_ipvia(lua_State *L)
{
	struct sockaddr_storage ss;
	struct snl_writer *nw;
	int type;

	nw = lua_snl_checkwriter(L, 1);
	type = luaL_checkinteger(L, 2);
	checkaddr(L, 3, &ss);
	lua_pushboolean(L, snl_add_msg_attr_ipvia(nw, type,
	    (const struct sockaddr *)&ss));
	return (1);
}

static const struct luaL_Reg l_snl_route_funcs[] = {
	{"snl_add_msg_attr_ip4", l_add_msg_attr_ip4},
	{"snl_add_msg_attr_ip6", l_add_msg_attr_ip6},
	{"snl_add_msg_attr_ip", l_add_msg_attr_ip},
	{"snl_add_msg_attr_ipvia", l_add_msg_attr_ipvia},
	{NULL, NULL}
};

int
luaopen_netlink_netlink_snl_route(lua_State *L)
{
	/* Registers the metatables the parsers and writers use. */
	lua_getglobal(L, "require");
	lua_pushliteral(L, "netlink.netlink_snl");
	lua_call(L, 1, 0);

	luaL_newlib(L, l_snl_route_funcs);
#define PARSER(name, type, push) ({				\
	lua_snl_pushparser(L, &name, sizeof(type), push);	\
	lua_setfield(L, -2, #name);					\
})
	PARSER(snl_rtm_route_parser, struct snl_parsed_route, push_route);
	PARSER(snl_rtm_link_parser, struct snl_parsed_link, push_link);
	PARSER(snl_rtm_link_parser_simple, struct snl_parsed_link_simple,
	    push_link_simple);
	PARSER(snl_rtm_neigh_parser, struct snl_parsed_neigh, push_neigh);
	PARSER(snl_rtm_addr_parser, struct snl_parsed_addr, push_addr);
	PARSER(snl_nhmsg_parser, struct snl_parsed_nhop, push_nhop);
#undef PARSER
	return (1);
}
