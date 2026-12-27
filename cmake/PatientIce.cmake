# PatientIce.cmake: a guest that waits a minute for the host to paste its reply code instead of 39.5 seconds.
#
# The two codes are carried by hand (a chat). The guest's connection checks start when it makes the reply code, but
# the host can't answer before it has pasted that code. libjuice is made for programs that swap both within a second:
# seven checks with doubling pauses, over after 39.5 s (players hit it: 2026-12-08, 2026-12-23). Its timers are fixed
# in agent.c, so this builds a changed copy of that one file; the submodule stays as it is upstream. Changed:
#
# - A check goes on for a minute, every 4 s at the longest. The pause matters as much as the time: the guest's
#   router lets the host in only while the guest itself keeps sending there, and some forget after 30 s.
# - The timer that ends the whole attempt (RFC 8863) is as long.
# - A host without the reply code no longer answers checks. It may (RFC 8445 7.3), and then the guest believes it is
#   connected and starts the encryption's handshake, whose own retries end after two minutes, with pauses of up to a
#   minute. Unanswered, the guest just asks again 4 s later.
# - cmake/ice_extra.c goes to its end: the connection's socket and its checks for src/net/connect_help.cpp
#   (src/net/ice_extra.h, 2026-12-24).
#
# Every text to replace has to be there: a newer libjuice stops the configure step instead of losing this silently.

set(patient_ice_from "${CMAKE_SOURCE_DIR}/thirdparty/libdatachannel/deps/libjuice/src/agent.c")
set(patient_ice_to "${CMAKE_BINARY_DIR}/patient_ice/agent.c")
set(patient_ice_extra "${CMAKE_SOURCE_DIR}/cmake/ice_extra.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patient_ice_from}" "${patient_ice_extra}")

file(READ "${patient_ice_from}" patient_ice_code)
string(REPLACE "\r\n" "\n" patient_ice_code "${patient_ice_code}")

function(patient_ice_replace old new)
  string(FIND "${patient_ice_code}" "${old}" first)
  string(FIND "${patient_ice_code}" "${old}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "PatientIce.cmake: libjuice's agent.c has changed, not exactly once in it: ${old}")
  endif()
  string(REPLACE "${old}" "${new}" patient_ice_code "${patient_ice_code}")
  set(patient_ice_code "${patient_ice_code}" PARENT_SCOPE)
endfunction()

# 0.5 + 1 + 2 s, then 4 s each: the last of 17 checks goes out after 55.5 s and has 8 s for its answer.
patient_ice_replace("#include \"agent.h\"\n" "#include \"agent.h\"
#undef MAX_STUN_CHECK_RETRANSMISSION_COUNT
#define MAX_STUN_CHECK_RETRANSMISSION_COUNT 16
#define MAX_STUN_CHECK_PAUSE 4000 // msecs
#undef ICE_PAC_TIMEOUT
#define ICE_PAC_TIMEOUT 63500 // msecs

// The functions at the end of this file (Core of Light's cmake/ice_extra.c).
typedef struct coop_ice_pair {
	int type;
	int ipv6;
	int answered;
} coop_ice_pair_t;
int coop_ice_send(uint16_t local_port, uint32_t ip, uint16_t port, const void *data, int size);
int coop_ice_check(uint16_t local_port, void *buffer, int size);
int coop_ice_pairs(uint16_t local_port, coop_ice_pair_t *pairs, int max, int *heard);
static void coop_ice_add(juice_agent_t *agent, uint16_t port);
static void coop_ice_remove(juice_agent_t *agent);
static void coop_ice_heard(juice_agent_t *agent);
")
patient_ice_replace("	int records_count = conn_get_addrs(agent, records, ICE_MAX_CANDIDATES_COUNT - 1);
" "	int records_count = conn_get_addrs(agent, records, ICE_MAX_CANDIDATES_COUNT - 1);
	if (records_count > 0)
		coop_ice_add(agent, addr_get_port((const struct sockaddr *)&records[0].addr));
")
patient_ice_replace("	JLOG_DEBUG(\"Destroying agent\");
" "	JLOG_DEBUG(\"Destroying agent\");
	coop_ice_remove(agent);
")
patient_ice_replace("			JLOG_WARN(\"STUN message verification failed\");
			return -1;
		}
" "			JLOG_WARN(\"STUN message verification failed\");
			return -1;
		}
		if (msg->msg_class == STUN_CLASS_REQUEST)
			coop_ice_heard(agent);
")
patient_ice_replace("						entry->retransmission_timeout *= 2;\n" "						entry->retransmission_timeout *= 2;
						if (entry->type == AGENT_STUN_ENTRY_TYPE_CHECK &&
						    entry->retransmission_timeout > MAX_STUN_CHECK_PAUSE)
							entry->retransmission_timeout = MAX_STUN_CHECK_PAUSE;
")
patient_ice_replace("		JLOG_VERBOSE(\"STUN message is from the remote peer\");\n" "		JLOG_VERBOSE(\"STUN message is from the remote peer\");
		if (msg->msg_class == STUN_CLASS_REQUEST && *agent->remote.ice_ufrag == '\\0') {
			JLOG_VERBOSE(\"No remote description yet, not answering\");
			return 0;
		}
")

file(READ "${patient_ice_extra}" patient_ice_extra_code)
string(REPLACE "\r\n" "\n" patient_ice_extra_code "${patient_ice_extra_code}")
string(APPEND patient_ice_code "${patient_ice_extra_code}")

file(CONFIGURE OUTPUT "${patient_ice_to}" CONTENT "@patient_ice_code@" @ONLY NEWLINE_STYLE UNIX)

get_target_property(patient_ice_sources juice-static SOURCES)
list(TRANSFORM patient_ice_sources REPLACE "^.*/src/agent\\.c$" "${patient_ice_to}")
if(NOT patient_ice_to IN_LIST patient_ice_sources)
  message(FATAL_ERROR "PatientIce.cmake: juice-static has no src/agent.c")
endif()
set_property(TARGET juice-static PROPERTY SOURCES ${patient_ice_sources})
